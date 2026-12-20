#include "monitor/net_info_sampler.h"

#include "logging/runtime_logger.h"

#include <winsock2.h>
#include <ws2ipdef.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <ipexport.h>
#include <icmpapi.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <objbase.h>
#include <wlanapi.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cwchar>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace system_monitor {
namespace {

constexpr uint64_t kPollIntervalMs = 1000;
constexpr int kIcmpTimeoutMs = 800;
constexpr int kHttpTimeoutMs = 1200;
constexpr uint64_t kHttpTotalBudgetMs = 2400;
constexpr uint64_t kPublicIpRefreshMs = 10 * 60 * 1000;
constexpr uint64_t kPublicIpRetryMs = 60 * 1000;
constexpr uint64_t kWifiCacheTimeoutMs = 5 * 60 * 1000;
constexpr uint64_t kProbeAddressCacheMs = 5 * 60 * 1000;
constexpr wchar_t kPublicProbeHost[] = L"www.baidu.com";

uint64_t steadyMs() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

std::wstring formatIpv4(const IN_ADDR& addr) {
    wchar_t text[32]{};
    InetNtopW(AF_INET, &addr, text, static_cast<DWORD>(std::size(text)));
    return text;
}

std::wstring formatIpv6(const IN6_ADDR& addr) {
    wchar_t text[80]{};
    InetNtopW(AF_INET6, &addr, text, static_cast<DWORD>(std::size(text)));
    return text;
}

const wchar_t* phyTypeToStandard(DOT11_PHY_TYPE phyType) {
    switch (static_cast<int>(phyType)) {
    case dot11_phy_type_ht:
        return L"Wi-Fi 4 (802.11n)";
    case dot11_phy_type_vht:
        return L"Wi-Fi 5 (802.11ac)";
    case dot11_phy_type_he:
        return L"Wi-Fi 6 (802.11ax)";
    case dot11_phy_type_eht:
        return L"Wi-Fi 7 (802.11be)";
    case dot11_phy_type_dmg:
        return L"802.11ad";
    case dot11_phy_type_ofdm:
        return L"802.11a";
    case dot11_phy_type_hrdsss:
        return L"802.11b";
    case dot11_phy_type_erp:
        return L"802.11g";
    default:
        return L"802.11";
    }
}

std::wstring bandFromFrequencyKhz(uint32_t khz) {
    if (khz == 0)
        return {};
    if (khz < 3'000'000)
        return L"2.4 GHz";
    if (khz < 5'925'000)
        return L"5 GHz";
    return L"6 GHz";
}

bool guidEquals(const GUID& a, const GUID& b) {
    return memcmp(&a, &b, sizeof(GUID)) == 0;
}

bool parseGuidString(const std::wstring& text, GUID& out) {
    if (text.empty())
        return false;
    // 接口 GUID 可能以无花括号形式保存；CLSIDFromString 仅接受 {xxxxxxxx-...} 或 ProgID。
    if (text.front() == L'{') {
        if (SUCCEEDED(CLSIDFromString(text.c_str(), &out)))
            return true;
    } else {
        const std::wstring wrapped = L"{" + text + L"}";
        if (SUCCEEDED(CLSIDFromString(wrapped.c_str(), &out)))
            return true;
    }
    // 兜底手工解析：8-4-4-4-12 十六进制，允许花括号包裹。
    std::wstring body = text;
    if (body.size() >= 2 && body.front() == L'{' && body.back() == L'}')
        body = body.substr(1, body.size() - 2);
    if (body.size() != 36)
        return false;
    unsigned long long parts[5]{};
    int part = 0;
    size_t index = 0;
    for (int i = 0; i < 5; ++i) {
        const size_t digits = i == 0 ? 8 : i == 4 ? 12 : 4;
        for (size_t d = 0; d < digits; ++d, ++index) {
            const wchar_t ch = body[index];
            int value = -1;
            if (ch >= L'0' && ch <= L'9')
                value = ch - L'0';
            else if (ch >= L'a' && ch <= L'f')
                value = ch - L'a' + 10;
            else if (ch >= L'A' && ch <= L'F')
                value = ch - L'A' + 10;
            if (value < 0)
                return false;
            parts[i] = (parts[i] << 4) | static_cast<unsigned long long>(value);
        }
        ++part;
        if (i < 4) {
            if (index >= body.size() || body[index] != L'-')
                return false;
            ++index;
        }
    }
    (void)part;
    out.Data1 = static_cast<unsigned long>(parts[0]);
    out.Data2 = static_cast<unsigned short>(parts[1]);
    out.Data3 = static_cast<unsigned short>(parts[2]);
    out.Data4[0] = static_cast<unsigned char>((parts[3] >> 8) & 0xFF);
    out.Data4[1] = static_cast<unsigned char>(parts[3] & 0xFF);
    out.Data4[2] = static_cast<unsigned char>((parts[4] >> 40) & 0xFF);
    out.Data4[3] = static_cast<unsigned char>((parts[4] >> 32) & 0xFF);
    out.Data4[4] = static_cast<unsigned char>((parts[4] >> 24) & 0xFF);
    out.Data4[5] = static_cast<unsigned char>((parts[4] >> 16) & 0xFF);
    out.Data4[6] = static_cast<unsigned char>((parts[4] >> 8) & 0xFF);
    out.Data4[7] = static_cast<unsigned char>(parts[4] & 0xFF);
    return true;
}

std::wstring decodeSsid(const DOT11_SSID& ssid) {
    const size_t length = std::min<size_t>(ssid.uSSIDLength, sizeof(ssid.ucSSID));
    if (length == 0)
        return {};
    int chars = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                    reinterpret_cast<const char*>(ssid.ucSSID),
                                    static_cast<int>(length), nullptr, 0);
    UINT codePage = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    if (chars <= 0) {
        codePage = CP_ACP;
        flags = 0;
        chars = MultiByteToWideChar(codePage, flags,
                                    reinterpret_cast<const char*>(ssid.ucSSID),
                                    static_cast<int>(length), nullptr, 0);
        if (chars <= 0)
            return {};
    }
    std::wstring result(static_cast<size_t>(chars), L'\0');
    MultiByteToWideChar(codePage, flags, reinterpret_cast<const char*>(ssid.ucSSID),
                        static_cast<int>(length), result.data(), chars);
    return result;
}

// ---------- wlanapi 动态加载 ----------

struct WlanApi {
    HMODULE module = nullptr;
    decltype(&WlanOpenHandle) openHandle = nullptr;
    decltype(&WlanCloseHandle) closeHandle = nullptr;
    decltype(&WlanFreeMemory) freeMemory = nullptr;
    decltype(&WlanEnumInterfaces) enumInterfaces = nullptr;
    decltype(&WlanQueryInterface) queryInterface = nullptr;
    decltype(&WlanGetNetworkBssList) getNetworkBssList = nullptr;
    bool resolved = false;

    bool ensure() {
        if (resolved)
            return module && openHandle && closeHandle && freeMemory && enumInterfaces &&
                   queryInterface && getNetworkBssList;
        resolved = true;
        module = LoadLibraryW(L"wlanapi.dll");
        if (!module)
            return false;
        openHandle = reinterpret_cast<decltype(openHandle)>(
            GetProcAddress(module, "WlanOpenHandle"));
        closeHandle = reinterpret_cast<decltype(closeHandle)>(
            GetProcAddress(module, "WlanCloseHandle"));
        freeMemory = reinterpret_cast<decltype(freeMemory)>(
            GetProcAddress(module, "WlanFreeMemory"));
        enumInterfaces = reinterpret_cast<decltype(enumInterfaces)>(
            GetProcAddress(module, "WlanEnumInterfaces"));
        queryInterface = reinterpret_cast<decltype(queryInterface)>(
            GetProcAddress(module, "WlanQueryInterface"));
        getNetworkBssList = reinterpret_cast<decltype(getNetworkBssList)>(
            GetProcAddress(module, "WlanGetNetworkBssList"));
        return openHandle && closeHandle && freeMemory && enumInterfaces && queryInterface &&
               getNetworkBssList;
    }
};

WlanApi& sharedWlanApi() {
    static WlanApi api;
    return api;
}

struct WifiDetails {
    std::wstring ssid;
    std::wstring standard;
    std::wstring band;
    std::wstring channelWidth;
    uint32_t rxKbps = 0;
    uint32_t txKbps = 0;
};

void parseChannelWidth(const std::uint8_t* ies, size_t size, WifiDetails& out) {
    int htWidth = 0;
    int channelWidth = 0;
    bool eightyPlusEighty = false;
    size_t i = 0;
    while (i + 2 <= size) {
        const std::uint8_t id = ies[i];
        const size_t length = ies[i + 1];
        if (i + 2 + length > size)
            break;
        if (id == 192 && length >= 3) {
            switch (ies[i + 2]) {
            case 1:
                channelWidth = 80;
                break;
            case 2:
                channelWidth = 160;
                break;
            case 3:
                channelWidth = 80;
                eightyPlusEighty = true;
                break;
            default:
                break;
            }
            if (channelWidth != 0)
                break;
        } else if (id == 61 && length >= 2) {
            htWidth = (ies[i + 3] & 0x03) != 0 ? 40 : 20;
        }
        i += 2 + length;
    }
    if (channelWidth == 0)
        channelWidth = htWidth;
    if (channelWidth <= 0)
        return;
    if (channelWidth == 80 && eightyPlusEighty) {
        out.channelWidth = L"80+80 MHz";
        return;
    }
    out.channelWidth = std::to_wstring(channelWidth) + L" MHz";
}

// 一次性的 WLAN 查询：打开客户端 → 读取连接属性与 BSS 信息 → 关闭。
bool queryWifiLive(const GUID& interfaceGuid, WifiDetails& out) {
    WlanApi& api = sharedWlanApi();
    if (!api.ensure())
        return false;
    HANDLE client = nullptr;
    DWORD negotiated = 0;
    if (api.openHandle(2, nullptr, &negotiated, &client) != ERROR_SUCCESS || !client)
        return false;
    struct HandleCloser {
        HANDLE handle;
        decltype(&WlanCloseHandle) close;
        ~HandleCloser() {
            if (handle && close)
                close(handle, nullptr);
        }
    } closer{client, api.closeHandle};

    PWLAN_INTERFACE_INFO_LIST list = nullptr;
    if (api.enumInterfaces(client, nullptr, &list) != ERROR_SUCCESS || !list)
        return false;
    struct ListFreer {
        void* ptr;
        decltype(&WlanFreeMemory) free;
        ~ListFreer() {
            if (ptr && free)
                free(ptr);
        }
    } listFreer{list, api.freeMemory};

    GUID target{};
    bool matched = false;
    for (DWORD i = 0; i < list->dwNumberOfItems; ++i) {
        const auto& interfaceInfo = list->InterfaceInfo[i];
        if (guidEquals(interfaceInfo.InterfaceGuid, interfaceGuid)) {
            target = interfaceInfo.InterfaceGuid;
            matched = true;
            break;
        }
        if (list->dwNumberOfItems == 1) {
            target = interfaceInfo.InterfaceGuid;
            matched = true;
        }
    }
    if (!matched)
        return false;

    WLAN_CONNECTION_ATTRIBUTES* connection = nullptr;
    DWORD dataSize = 0;
    if (api.queryInterface(client, &target, wlan_intf_opcode_current_connection, nullptr,
                           &dataSize, reinterpret_cast<PVOID*>(&connection), nullptr) !=
            ERROR_SUCCESS ||
        !connection)
        return false;
    struct ConnectionFreer {
        void* ptr;
        decltype(&WlanFreeMemory) free;
        ~ConnectionFreer() {
            if (ptr && free)
                free(ptr);
        }
    } connectionFreer{connection, api.freeMemory};
    if (connection->isState != wlan_interface_state_connected)
        return false;
    const auto& association = connection->wlanAssociationAttributes;
    out.ssid = decodeSsid(association.dot11Ssid);
    out.standard = phyTypeToStandard(association.dot11PhyType);
    out.rxKbps = association.ulRxRate;
    out.txKbps = association.ulTxRate;

    // 频段与信道宽度来自当前连接的 BSS 缓存条目（不触发新扫描）。
    PWLAN_BSS_LIST bssList = nullptr;
    if (api.getNetworkBssList(client, &target, nullptr, dot11_BSS_type_any, FALSE, nullptr,
                              &bssList) != ERROR_SUCCESS ||
        !bssList)
        return true;
    struct BssFreer {
        void* ptr;
        decltype(&WlanFreeMemory) free;
        ~BssFreer() {
            if (ptr && free)
                free(ptr);
        }
    } bssFreer{bssList, api.freeMemory};
    for (DWORD i = 0; i < bssList->dwNumberOfItems; ++i) {
        const auto& entry = bssList->wlanBssEntries[i];
        if (memcmp(entry.dot11Bssid, association.dot11Bssid, sizeof(entry.dot11Bssid)) != 0)
            continue;
        out.band = bandFromFrequencyKhz(entry.ulChCenterFrequency);
        const auto* entryBytes = reinterpret_cast<const std::uint8_t*>(&entry);
        if (entry.ulIeSize > 0 && entry.ulIeOffset >= sizeof(WLAN_BSS_ENTRY) &&
            entry.ulIeSize <= 4096) {
            // IeOffset 相对条目起始地址。
            parseChannelWidth(entryBytes + entry.ulIeOffset, entry.ulIeSize, out);
        }
        break;
    }
    return true;
}

// ---------- ICMP 与 HTTP 探测 ----------

long long probeIcmpRttMs(const std::wstring& address, int timeoutMs) {
    IN_ADDR target{};
    if (InetPtonW(AF_INET, address.c_str(), &target) != 1)
        return -1;
    HANDLE icmp = IcmpCreateFile();
    if (icmp == INVALID_HANDLE_VALUE)
        return -1;
    std::uint8_t reply[sizeof(ICMP_ECHO_REPLY) + 64]{};
    const DWORD received =
        IcmpSendEcho(icmp, target.S_un.S_addr, nullptr, 0, nullptr, reply, sizeof(reply),
                     static_cast<DWORD>(timeoutMs));
    IcmpCloseHandle(icmp);
    if (received == 0)
        return -1;
    const auto* echo = reinterpret_cast<const ICMP_ECHO_REPLY*>(reply);
    if (echo->Status != IP_SUCCESS)
        return -1;
    return static_cast<long long>(echo->RoundTripTime);
}

std::wstring resolveHostIpv4(const wchar_t* host) {
    ADDRINFOW hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    PADDRINFOW result = nullptr;
    if (GetAddrInfoW(host, nullptr, &hints, &result) != 0 || !result)
        return {};
    std::wstring address;
    if (result->ai_addr && result->ai_addr->sa_family == AF_INET) {
        const auto* sockaddr = reinterpret_cast<const SOCKADDR_IN*>(result->ai_addr);
        address = formatIpv4(sockaddr->sin_addr);
    }
    FreeAddrInfoW(result);
    return address;
}

bool isValidIpv4Text(const std::wstring& text) {
    int groups = 0;
    size_t i = 0;
    while (i < text.size()) {
        size_t length = 0;
        int value = 0;
        while (i < text.size() && text[i] >= L'0' && text[i] <= L'9' && length < 3) {
            value = value * 10 + (text[i] - L'0');
            ++i;
            ++length;
        }
        if (length == 0 || value > 255)
            return false;
        ++groups;
        if (i == text.size())
            break;
        if (text[i] != L'.')
            return false;
        ++i;
    }
    return groups == 4;
}

std::wstring asciiToWide(const std::string& text) {
    if (text.empty())
        return {};
    const int chars = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                          nullptr, 0);
    if (chars <= 0)
        return {};
    std::wstring result(static_cast<size_t>(chars), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(),
                        chars);
    return result;
}

std::string httpGetText(const wchar_t* host, const wchar_t* path, int timeoutMs) {
    HINTERNET session = WinHttpOpen(L"WindowsTaskbarLyrics/1.0",
                                    WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session)
        return {};
    struct HandleCloser {
        HINTERNET handle;
        ~HandleCloser() {
            if (handle)
                WinHttpCloseHandle(handle);
        }
    } sessionCloser{session};
    WinHttpSetTimeouts(session, timeoutMs, timeoutMs, timeoutMs, timeoutMs);
    HINTERNET connect =
        WinHttpConnect(session, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!connect)
        return {};
    HandleCloser connectCloser{connect};
    HINTERNET request =
        WinHttpOpenRequest(connect, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                           WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!request)
        return {};
    HandleCloser requestCloser{request};
    if (!WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA,
                            0, 0, 0) ||
        !WinHttpReceiveResponse(request, nullptr))
        return {};
    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize,
                             WINHTTP_NO_HEADER_INDEX) ||
        status != 200)
        return {};

    std::string body;
    for (;;) {
        char chunk[256]{};
        DWORD read = 0;
        if (!WinHttpReadData(request, chunk, sizeof(chunk), &read) || read == 0)
            break;
        body.append(chunk, read);
        if (body.size() > 1024)
            break;
    }
    return body;
}

// 从任意文本响应中提取首个合法 IPv4 点分地址（部分端点返回“当前 IP：x.x.x.x 来自于…”）。
std::wstring extractFirstIpv4(const std::string& body) {
    for (size_t i = 0; i < body.size();) {
        if (body[i] < '0' || body[i] > '9') {
            ++i;
            continue;
        }
        size_t j = i;
        int dots = 0;
        while (j < body.size() &&
               ((body[j] >= '0' && body[j] <= '9') || body[j] == '.')) {
            if (body[j] == '.')
                ++dots;
            ++j;
        }
        if (dots == 3) {
            const std::wstring candidate = asciiToWide(body.substr(i, j - i));
            if (isValidIpv4Text(candidate))
                return candidate;
        }
        i = j > i ? j : i + 1;
    }
    return {};
}

std::wstring trimAscii(const std::string& body) {
    size_t begin = 0;
    size_t end = body.size();
    while (begin < end && (body[begin] == ' ' || body[begin] == '\r' || body[begin] == '\n' ||
                           body[begin] == '\t'))
        ++begin;
    while (end > begin &&
           (body[end - 1] == ' ' || body[end - 1] == '\r' || body[end - 1] == '\n' ||
            body[end - 1] == '\t'))
        --end;
    return asciiToWide(body.substr(begin, end - begin));
}

// 依次尝试公共 IP 端点；首个返回合法 IPv4 的结果生效，总耗时受预算限制。
std::wstring fetchPublicIp() {
    struct Endpoint {
        const wchar_t* host;
        const wchar_t* path;
    };
    static constexpr Endpoint kEndpoints[] = {
        {L"ipv4.icanhazip.com", L"/"},
        {L"api.ipify.org", L"/"},
        {L"ifconfig.me", L"/ip"},
        {L"ipv4.tulu.ax", L"/"},
        {L"myip.ipip.net", L"/"},
        {L"4.ipw.cn", L"/"},
    };
    const uint64_t start = steadyMs();
    for (const auto& endpoint : kEndpoints) {
        if (steadyMs() - start >= kHttpTotalBudgetMs)
            break;
        const std::string body = httpGetText(endpoint.host, endpoint.path, kHttpTimeoutMs);
        if (body.empty())
            continue;
        const std::wstring trimmed = trimAscii(body);
        if (isValidIpv4Text(trimmed))
            return trimmed;
        const std::wstring extracted = extractFirstIpv4(body);
        if (!extracted.empty())
            return extracted;
    }
    return {};
}

} // namespace

struct NetInfoSampler::Impl {
    std::thread thread;
    std::thread probeThread;
    mutable std::mutex controlMutex;
    std::condition_variable wake;
    bool stopRequested = false;
    bool adapterWake = false;
    std::wstring adapterId;
    std::atomic<bool> publicProbe{false};
    std::atomic<bool> wifiRequested{false};
    bool winsockStarted = false;

    // 公网/延迟探测独立线程控制；结果只通过锁共享，不阻塞本地 IP/网关/网卡详情轮询。
    std::mutex probeMutex;
    std::condition_variable probeWake;
    bool probeStopRequested = false;
    bool probeWakeFlag = false;
    std::wstring probeResultAdapter;
    std::wstring probeResultPublicIp;
    long long probeResultGatewayRtt = -1;
    long long probeResultPublicRtt = -1;
    bool probeResultPublicEnabled = false;

    mutable std::mutex latestMutex;
    NetworkConnectionInfo latest;

    struct WifiCache {
        std::wstring adapterId;
        WifiDetails details;
        uint64_t refreshedAtMs = 0;
    } wifiCache;

    void publish(const NetworkConnectionInfo& info) {
        std::lock_guard lock(latestMutex);
        latest = info;
    }

    std::wstring currentAdapterId() {
        std::lock_guard lock(controlMutex);
        return adapterId;
    }

    void refreshWifiCache(const std::wstring& id, const GUID& guid, uint64_t nowMs) {
        if (!wifiCache.adapterId.empty() && wifiCache.adapterId == id &&
            nowMs - wifiCache.refreshedAtMs <= kWifiCacheTimeoutMs)
            return;
        WifiDetails fresh;
        if (queryWifiLive(guid, fresh)) {
            wifiCache.adapterId = id;
            wifiCache.details = std::move(fresh);
            wifiCache.refreshedAtMs = nowMs;
        }
    }

    void fillWifiFromCache(NetworkConnectionInfo& info, const std::wstring& id) const {
        if (wifiCache.adapterId != id)
            return;
        const auto& wifi = wifiCache.details;
        info.ssid = wifi.ssid;
        info.wifiStandard = wifi.standard;
        info.wifiBand = wifi.band;
        info.wifiChannelWidth = wifi.channelWidth;
        if (wifi.rxKbps > 0)
            info.linkRxBitsPerSecond = static_cast<uint64_t>(wifi.rxKbps) * 1000;
        if (wifi.txKbps > 0)
            info.linkTxBitsPerSecond = static_cast<uint64_t>(wifi.txKbps) * 1000;
    }

    void wakeProbe() {
        {
            std::lock_guard lock(probeMutex);
            probeWakeFlag = true;
        }
        probeWake.notify_all();
    }

    void probeLoop() {
        std::wstring publicIp;
        uint64_t publicNextTryMs = 0;
        std::wstring lastAdapter;
        std::wstring probeAddress;
        uint64_t probeAddressExpiryMs = 0;
        for (;;) {
            {
                std::unique_lock lock(probeMutex);
                probeWake.wait_for(lock, std::chrono::milliseconds(1000),
                                   [this] { return probeStopRequested || probeWakeFlag; });
                probeWakeFlag = false;
                if (probeStopRequested)
                    break;
            }
            NetworkConnectionInfo local;
            {
                std::lock_guard lock(latestMutex);
                local = latest;
            }
            const bool probeEnabled = publicProbe.load(std::memory_order_relaxed);
            if (local.adapterId.empty() || !local.available) {
                std::lock_guard lock(probeMutex);
                probeResultAdapter.clear();
                probeResultPublicIp.clear();
                probeResultGatewayRtt = -1;
                probeResultPublicRtt = -1;
                probeResultPublicEnabled = probeEnabled;
                continue;
            }
            if (local.adapterId != lastAdapter) {
                lastAdapter = local.adapterId;
                publicNextTryMs = 0;
            }
            const uint64_t nowMs = steadyMs();
            const long long gatewayRtt =
                local.gateway.empty() ? -1 : probeIcmpRttMs(local.gateway, kIcmpTimeoutMs);
            long long publicRtt = -1;
            std::wstring publicIpOut;
            if (probeEnabled) {
                if (nowMs >= probeAddressExpiryMs || probeAddress.empty()) {
                    probeAddress = resolveHostIpv4(kPublicProbeHost);
                    if (probeAddress.empty())
                        probeAddress = L"223.5.5.5"; // DNS 不可用时直接探测公共 DNS 延迟
                    probeAddressExpiryMs = nowMs + kProbeAddressCacheMs;
                }
                publicRtt = probeIcmpRttMs(probeAddress, kIcmpTimeoutMs);
                if (nowMs >= publicNextTryMs) {
                    const std::wstring fetched = fetchPublicIp();
                    publicNextTryMs =
                        nowMs + (fetched.empty() ? kPublicIpRetryMs : kPublicIpRefreshMs);
                    if (!fetched.empty()) {
                        publicIp = fetched;
                        runtime_log::writef(L"[net-info] public ip=%s", publicIp.c_str());
                    }
                }
                publicIpOut = publicIp;
            } else {
                publicIp.clear();
                publicNextTryMs = 0;
            }
            {
                std::lock_guard lock(probeMutex);
                probeResultAdapter = local.adapterId;
                probeResultPublicIp = publicIpOut;
                probeResultGatewayRtt = gatewayRtt;
                probeResultPublicRtt = probeEnabled ? publicRtt : -1;
                probeResultPublicEnabled = probeEnabled;
            }
            {
                std::lock_guard lock(latestMutex);
                if (latest.adapterId == local.adapterId && latest.available) {
                    latest.gatewayRttMs = gatewayRtt;
                    latest.publicRttMs = probeEnabled ? publicRtt : -1;
                    latest.publicIp = probeEnabled ? publicIpOut : L"";
                    latest.publicProbeEnabled = probeEnabled;
                }
            }
        }
    }

    void pollOnce() {
        const std::wstring id = currentAdapterId();
        if (id.empty()) {
            publish(NetworkConnectionInfo{});
            return;
        }
        if (!wifiCache.adapterId.empty() && wifiCache.adapterId != id)
            wifiCache = WifiCache{};
        wakeProbe();

        GUID guid{};
        if (!parseGuidString(id, guid)) {
            runtime_log::writef(L"[net-info] invalid adapter guid=%s", id.c_str());
            publish(NetworkConnectionInfo{});
            return;
        }
        NET_LUID luid{};
        if (ConvertInterfaceGuidToLuid(&guid, &luid) != NO_ERROR) {
            publish(NetworkConnectionInfo{});
            return;
        }
        MIB_IF_ROW2 row{};
        row.InterfaceLuid = luid;
        if (GetIfEntry2(&row) != NO_ERROR || row.OperStatus != IfOperStatusUp) {
            publish(NetworkConnectionInfo{});
            return;
        }

        const uint64_t nowMs = steadyMs();
        NetworkConnectionInfo info;
        info.adapterId = id;
        info.available = true;
        info.wifi = row.Type == 71; // IF_TYPE_IEEE80211
        if (info.wifi)
            info.connectionType = L"WLAN";
        else if (row.Type == 6 || row.Type == 62 || row.Type == 117)
            info.connectionType = L"有线";
        else
            info.connectionType = L"其他";
        info.linkRxBitsPerSecond = row.ReceiveLinkSpeed;
        info.linkTxBitsPerSecond = row.TransmitLinkSpeed;

        const bool wifiDetailRequested = wifiRequested.exchange(false);
        if (wifiDetailRequested && info.wifi)
            refreshWifiCache(id, guid, nowMs);
        if (info.wifi)
            fillWifiFromCache(info, id);

        // IPv6 与默认网关。
        PMIB_UNICASTIPADDRESS_TABLE addresses = nullptr;
        if (GetUnicastIpAddressTable(AF_INET6, &addresses) == NO_ERROR && addresses) {
            const std::unique_ptr<MIB_UNICASTIPADDRESS_TABLE, decltype(&FreeMibTable)> holder(
                addresses, FreeMibTable);
            for (ULONG i = 0; i < holder->NumEntries; ++i) {
                const auto& entry = holder->Table[i];
                if (entry.InterfaceLuid.Value != luid.Value ||
                    entry.DadState != IpDadStatePreferred)
                    continue;
                const auto& addr = entry.Address.Ipv6.sin6_addr;
                if (IN6_IS_ADDR_LOOPBACK(&addr) || IN6_IS_ADDR_LINKLOCAL(&addr))
                    continue;
                info.ipv6 = formatIpv6(addr);
                if (!info.ipv6.empty())
                    break;
            }
        }
        PMIB_IPFORWARD_TABLE2 routes = nullptr;
        if (GetIpForwardTable2(AF_INET, &routes) == NO_ERROR && routes) {
            const std::unique_ptr<MIB_IPFORWARD_TABLE2, decltype(&FreeMibTable)> holder(
                routes, FreeMibTable);
            DWORD bestMetric = MAXDWORD;
            for (ULONG i = 0; i < holder->NumEntries; ++i) {
                const auto& row2 = holder->Table[i];
                if (row2.InterfaceLuid.Value != luid.Value)
                    continue;
                if (row2.DestinationPrefix.PrefixLength != 0)
                    continue;
                if (row2.NextHop.si_family != AF_INET)
                    continue;
                if (row2.Metric < bestMetric) {
                    bestMetric = row2.Metric;
                    info.gateway = formatIpv4(row2.NextHop.Ipv4.sin_addr);
                }
            }
        }

        const bool probeEnabled = publicProbe.load(std::memory_order_relaxed);
        info.publicProbeEnabled = probeEnabled;
        info.gatewayRttMs = -1;
        info.publicRttMs = -1;
        info.publicIp.clear();
        if (probeEnabled) {
            std::lock_guard lock(probeMutex);
            if (probeResultAdapter == id) {
                info.gatewayRttMs = probeResultGatewayRtt;
                info.publicRttMs = probeResultPublicEnabled ? probeResultPublicRtt : -1;
                info.publicIp = probeResultPublicEnabled ? probeResultPublicIp : L"";
            }
        }
        publish(info);
    }

    void loop() {
        while (true) {
            const uint64_t start = steadyMs();
            pollOnce();
            const uint64_t elapsed = steadyMs() - start;
            const uint64_t delay = elapsed < kPollIntervalMs ? kPollIntervalMs - elapsed : 250;
            std::unique_lock lock(controlMutex);
            wake.wait_for(lock, std::chrono::milliseconds(delay),
                          [this] { return stopRequested || adapterWake; });
            adapterWake = false;
            if (stopRequested)
                break;
        }
    }
};

NetInfoSampler::NetInfoSampler() : impl_(std::make_unique<Impl>()) {}

NetInfoSampler::~NetInfoSampler() {
    stop();
}

void NetInfoSampler::start() {
    if (impl_->thread.joinable())
        return;
    {
        std::lock_guard lock(impl_->controlMutex);
        impl_->stopRequested = false;
        impl_->adapterWake = false;
    }
    {
        std::lock_guard lock(impl_->probeMutex);
        impl_->probeStopRequested = false;
        impl_->probeWakeFlag = false;
        impl_->probeResultAdapter.clear();
        impl_->probeResultPublicIp.clear();
        impl_->probeResultGatewayRtt = -1;
        impl_->probeResultPublicRtt = -1;
    }
    if (!impl_->winsockStarted) {
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data) == 0)
            impl_->winsockStarted = true;
    }
    impl_->thread = std::thread([this] { impl_->loop(); });
    impl_->probeThread = std::thread([this] { impl_->probeLoop(); });
}

void NetInfoSampler::stop() {
    {
        std::lock_guard lock(impl_->controlMutex);
        if (!impl_->thread.joinable() && !impl_->probeThread.joinable())
            return;
        impl_->stopRequested = true;
    }
    {
        std::lock_guard lock(impl_->probeMutex);
        impl_->probeStopRequested = true;
    }
    impl_->wake.notify_all();
    impl_->probeWake.notify_all();
    if (impl_->thread.joinable())
        impl_->thread.join();
    if (impl_->probeThread.joinable())
        impl_->probeThread.join();
    if (impl_->winsockStarted) {
        WSACleanup();
        impl_->winsockStarted = false;
    }
    impl_->publish(NetworkConnectionInfo{});
}

void NetInfoSampler::setAdapter(const std::wstring& adapterId) {
    bool changed = false;
    {
        std::lock_guard lock(impl_->controlMutex);
        if (impl_->adapterId != adapterId) {
            impl_->adapterId = adapterId;
            impl_->adapterWake = true;
            changed = true;
        }
    }
    if (changed) {
        impl_->wake.notify_all();
        impl_->wakeProbe();
    }
}

void NetInfoSampler::setPublicProbeEnabled(bool enabled) {
    impl_->publicProbe.store(enabled, std::memory_order_relaxed);
    impl_->wakeProbe();
}

void NetInfoSampler::requestWifiDetails() {
    impl_->wifiRequested.store(true, std::memory_order_relaxed);
}

NetworkConnectionInfo NetInfoSampler::latest() const {
    std::lock_guard lock(impl_->latestMutex);
    return impl_->latest;
}

} // namespace system_monitor
