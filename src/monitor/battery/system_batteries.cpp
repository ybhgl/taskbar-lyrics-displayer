#include "monitor/battery/system_batteries.h"

#include <windows.h>
#include <objbase.h>
#include <cfgmgr32.h>

#include <algorithm>
#include <array>
#include <cwchar>
#include <cwctype>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <vector>

namespace system_monitor::battery_system {
namespace {

constexpr ULONG kFilterEnumerator = 0x1;
constexpr ULONG kFilterPresent = 0x100;
constexpr ULONG kFilterClass = 0x200;

constexpr wchar_t kBluetoothClass[] = L"{e0cbf06c-cd8b-4647-bb8a-263b43f0f974}";
constexpr wchar_t kSystemClass[] = L"{4d36e97d-e325-11ce-bfc1-08002be10318}";
constexpr wchar_t kKeyboardClass[] = L"{4d36e96b-e325-11ce-bfc1-08002be10318}";
constexpr wchar_t kMouseClass[] = L"{4d36e96f-e325-11ce-bfc1-08002be10318}";

constexpr wchar_t kBatteryFmtid[] = L"{104EA319-6EE2-4701-BD47-8DDBF425BBE5}";
constexpr wchar_t kConnectedFmtid[] = L"{83DA6326-97A6-4088-9453-A1923F573B29}";
constexpr wchar_t kNameFmtid[] = L"{b725f130-47ef-101a-a5f1-02608c9eebac}";
constexpr wchar_t kContainerFmtid[] = L"{8c7ed206-3f8a-4827-b3ab-ae9e1faefc6c}";

GUID guidFromString(const wchar_t* text) {
    GUID guid{};
    CLSIDFromString(text, &guid);
    return guid;
}

DEVPROPKEY propertyKey(const wchar_t* fmtid, unsigned pid) {
    DEVPROPKEY key{};
    key.fmtid = guidFromString(fmtid);
    key.pid = pid;
    return key;
}

std::vector<unsigned char> readPropertyKey(unsigned node, const DEVPROPKEY& key) {
    DEVPROPTYPE type = 0;
    ULONG size = 512;
    std::vector<unsigned char> buffer(size, 0);
    if (CM_Get_DevNode_PropertyW(node, &key, &type, buffer.data(), &size, 0) != CR_SUCCESS)
        return {};
    if (size <= buffer.size())
        buffer.resize(size);
    return buffer;
}

std::vector<unsigned char> batteryProperty(unsigned node) {
    static const DEVPROPKEY key = propertyKey(kBatteryFmtid, 2);
    return readPropertyKey(node, key);
}
std::vector<unsigned char> connectedProperty(unsigned node) {
    static const DEVPROPKEY key = propertyKey(kConnectedFmtid, 15);
    return readPropertyKey(node, key);
}
std::vector<unsigned char> nameProperty(unsigned node) {
    static const DEVPROPKEY key = propertyKey(kNameFmtid, 10);
    return readPropertyKey(node, key);
}
std::vector<unsigned char> containerProperty(unsigned node) {
    static const DEVPROPKEY key = propertyKey(kContainerFmtid, 2);
    return readPropertyKey(node, key);
}

using ContainerKey = std::array<unsigned char, 16>;

bool containerOf(unsigned node, ContainerKey& out) {
    const auto bytes = containerProperty(node);
    if (bytes.size() != 16)
        return false;
    std::copy(bytes.begin(), bytes.end(), out.begin());
    return true;
}

std::map<ContainerKey, int> containerKinds() {
    std::map<ContainerKey, int> kinds;
    const auto addClass = [&](const wchar_t* classGuid, int bit) {
        for (const auto& id : pnpDeviceIds(classGuid, kFilterPresent | kFilterClass)) {
            unsigned node = 0;
            if (!pnpLocate(id, node))
                continue;
            ContainerKey key{};
            if (containerOf(node, key))
                kinds[key] |= bit;
        }
    };
    addClass(kKeyboardClass, 1);
    addClass(kMouseClass, 2);
    return kinds;
}

std::wstring typeOfNode(unsigned node, const std::map<ContainerKey, int>& kinds) {
    ContainerKey key{};
    if (!containerOf(node, key))
        return {};
    const auto found = kinds.find(key);
    if (found == kinds.end())
        return {};
    if (found->second == 1)
        return L"keyboard";
    if (found->second == 2)
        return L"mouse";
    return {};
}

BatteryDeviceSample makeSample(const std::wstring& id, const std::wstring& name, int percent,
                               bool connected, const std::wstring& deviceType) {
    BatteryDeviceSample sample;
    sample.id = id;
    sample.name = name;
    sample.kind = BatteryDeviceKind::External;
    sample.present = connected;
    sample.percent = percent;
    sample.chargingKnown = false;
    sample.deviceType = deviceType;
    return sample;
}

bool startsWithIgnoreCase(const std::wstring& text, const wchar_t* prefix) {
    const size_t length = wcslen(prefix);
    return text.size() >= length && _wcsnicmp(text.c_str(), prefix, length) == 0;
}

// ---- 蓝牙经典设备（Windows 设备属性） ----
void bluetoothSamples(std::vector<BatteryDeviceSample>& found) {
    const auto kinds = containerKinds();
    std::map<std::wstring, unsigned> devices; // MAC（大写）→ devnode
    try {
        static const std::wregex devicePattern(L"^BTHENUM\\\\DEV_([0-9A-F]{12})\\\\",
                                               std::regex_constants::icase);
        for (const auto& id : pnpDeviceIds(kBluetoothClass, kFilterPresent | kFilterClass)) {
            unsigned node = 0;
            if (!pnpLocate(id, node))
                continue;
            std::wsmatch match;
            if (std::regex_search(id, match, devicePattern) && match.size() > 1) {
                std::wstring mac = match[1].str();
                for (auto& ch : mac)
                    ch = static_cast<wchar_t>(towupper(ch));
                devices[mac] = node;
            }
            const auto battery = batteryProperty(node);
            if (battery.empty())
                continue;
            const auto connected = connectedProperty(node);
            std::wstring label = pnpText(nameProperty(node));
            if (label.empty())
                label = L"Bluetooth device";
            std::wstring type = typeOfNode(node, kinds);
            if (type.empty())
                type = L"bluetooth";
            found.push_back(makeSample(L"bt:" + id, label, battery[0],
                                       connected.empty() || connected[0] != 0, type));
        }

        static const std::wregex headsetPattern(L"&([0-9A-F]{12})_C[0-9A-F]+$",
                                                std::regex_constants::icase);
        for (const auto& id : pnpDeviceIds(kSystemClass, kFilterPresent | kFilterClass)) {
            if (!startsWithIgnoreCase(id, L"BTHENUM\\"))
                continue;
            unsigned node = 0;
            if (!pnpLocate(id, node))
                continue;
            const auto battery = batteryProperty(node);
            if (battery.empty())
                continue;
            std::wsmatch match;
            if (!std::regex_search(id, match, headsetPattern) || match.size() <= 1)
                continue;
            std::wstring mac = match[1].str();
            for (auto& ch : mac)
                ch = static_cast<wchar_t>(towupper(ch));
            const auto device = devices.find(mac);
            if (device == devices.end())
                continue;
            if (!batteryProperty(device->second).empty())
                continue;
            const auto connected = connectedProperty(device->second);
            std::wstring label = pnpText(nameProperty(device->second));
            if (label.empty())
                label = pnpText(nameProperty(node));
            if (label.empty())
                label = L"Bluetooth headset";
            std::wstring type = typeOfNode(device->second, kinds);
            if (type.empty())
                type = L"bluetooth";
            found.push_back(makeSample(L"bt:" + id, label, battery[0],
                                       connected.empty() || connected[0] != 0, type));
        }
    } catch (...) {
    }
}

// ---- Xbox 控制器（XInput） ----
void xInputSamples(std::vector<BatteryDeviceSample>& found) {
    struct PadBattery {
        unsigned char type;
        unsigned char level;
    };
    using XInputGetBatteryInformationFn = DWORD(WINAPI*)(DWORD, BYTE, PadBattery*);
    HMODULE module = LoadLibraryW(L"xinput1_4.dll");
    if (!module)
        return;
    auto getBattery = reinterpret_cast<XInputGetBatteryInformationFn>(
        reinterpret_cast<void*>(GetProcAddress(module, "XInputGetBatteryInformation")));
    if (!getBattery) {
        FreeLibrary(module);
        return;
    }
    static const int levels[] = {5, 35, 65, 100};
    for (DWORD slot = 0; slot < 4; ++slot) {
        PadBattery info{};
        if (getBattery(slot, 0, &info) != 0)
            continue;
        if (info.type != 2 && info.type != 3)
            continue;
        const int index = std::min(static_cast<int>(info.level), 3);
        found.push_back(makeSample(L"xinput:" + std::to_wstring(slot),
                                   L"Xbox controller " + std::to_wstring(slot + 1), levels[index],
                                   true, L"controller"));
    }
    FreeLibrary(module);
}

// ---- Misiom 音频设备（xmosctl IOCTL） ----
constexpr DWORD kMisiomIoctl = 0x002214D3;

long long driverTick() { return static_cast<long long>(GetTickCount64()); }

std::vector<std::wstring> interfaceList(const GUID& guid, unsigned long flags = 0) {
    std::vector<std::wstring> result;
    GUID copy = guid;
    ULONG length = 0;
    if (CM_Get_Device_Interface_List_SizeW(&length, &copy, nullptr, flags) != CR_SUCCESS ||
        length <= 1)
        return result;
    std::vector<wchar_t> buffer(length + 1, 0);
    if (CM_Get_Device_Interface_ListW(&copy, nullptr, buffer.data(), length, flags) != CR_SUCCESS)
        return result;
    const wchar_t* cursor = buffer.data();
    const wchar_t* end = buffer.data() + length;
    while (cursor < end && *cursor) {
        result.emplace_back(cursor);
        cursor += wcslen(cursor) + 1;
    }
    return result;
}

std::wstring lowerCopy(std::wstring text) {
    for (auto& ch : text)
        ch = static_cast<wchar_t>(towlower(ch));
    return text;
}

std::wstring misiomPath(const wchar_t* vid, const wchar_t* pid) {
    const std::wstring needle = std::wstring(L"vid_") + vid + L"&pid_" + pid + L"&mi_";
    const GUID kscategoryAudio = guidFromString(L"{6994AD04-93EF-11D0-A3CC-00A0C9223196}");
    for (const auto& path : interfaceList(kscategoryAudio)) {
        const std::wstring lower = lowerCopy(path);
        if (lower.find(needle) == std::wstring::npos)
            continue;
        if (lower.size() >= 8 && lower.compare(lower.size() - 8, 8, L"\\xmosctl") == 0)
            return path;
    }
    const GUID kscategoryDeviceControl = guidFromString(L"{50894FA4-9206-4A91-8728-CF6F268F271D}");
    for (const auto& path : interfaceList(kscategoryDeviceControl)) {
        const std::wstring lower = lowerCopy(path);
        if (lower.find(needle) != std::wstring::npos)
            return path;
    }
    return {};
}

void putWord(std::vector<unsigned char>& buffer, size_t offset, unsigned value) {
    for (int i = 0; i < 4; ++i)
        buffer[offset + static_cast<size_t>(i)] = static_cast<unsigned char>((value >> (8 * i)) & 0xff);
}

int misiomLevel(const std::vector<unsigned char>& reply) {
    if (reply.size() < 2)
        return -1;
    if (reply[0] == 0 && reply[1] == 0)
        return 0;
    if (reply[0] != 0x87 || reply[1] < 1 || reply[1] > 100)
        return -1;
    return reply[1];
}

int askMisiom(const std::wstring& path) {
    HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0,
                                nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return -1;
    std::vector<unsigned char> request(128, 0);
    putWord(request, 0, 23);
    putWord(request, 4, 67);
    putWord(request, 8, 23);
    putWord(request, 12, 0x87);
    putWord(request, 24, 1);
    for (int attempt = 0; attempt < 3; ++attempt) {
        std::vector<unsigned char> reply(128, 0);
        DWORD returned = 0;
        if (DeviceIoControl(handle, kMisiomIoctl, request.data(), static_cast<DWORD>(request.size()),
                            reply.data(), static_cast<DWORD>(reply.size()), &returned, nullptr)) {
            const int level = misiomLevel(reply);
            if (level >= 0) {
                CloseHandle(handle);
                return level;
            }
        }
        Sleep(500);
    }
    CloseHandle(handle);
    return -1;
}

void misiomSamples(std::vector<BatteryDeviceSample>& found) {
    struct Model {
        const wchar_t* vid;
        const wchar_t* pid;
        const wchar_t* name;
    };
    static const Model models[] = {
        {L"39a5", L"3ff1", L"Misiom Alpha Pro"},
        {L"3206", L"7015", L"Misiom Scorpio"},
    };
    static std::map<std::wstring, long long> askedAt;
    static std::map<std::wstring, int> levels;
    static std::map<std::wstring, bool> online;
    for (const auto& model : models) {
        const std::wstring id = std::wstring(L"audio:") + model.vid + L":" + model.pid;
        const std::wstring path = misiomPath(model.vid, model.pid);
        if (path.empty()) {
            levels.erase(id);
            continue;
        }
        const long long now = driverTick();
        const auto lastAsked = askedAt.find(id);
        if (lastAsked == askedAt.end() || now - lastAsked->second >= 60000) {
            askedAt[id] = now;
            const int level = askMisiom(path);
            if (level > 0) {
                levels[id] = level;
                online[id] = true;
            } else if (level == 0) {
                online[id] = false;
            }
        }
        const auto level = levels.find(id);
        if (level != levels.end()) {
            const auto state = online.find(id);
            const bool connected = state != online.end() ? state->second : false;
            found.push_back(makeSample(id, model.name, level->second, connected, L"audio"));
        }
    }
}

} // namespace

std::vector<std::wstring> pnpDeviceIds(const wchar_t* filter, unsigned long flags) {
    std::vector<std::wstring> result;
    ULONG length = 0;
    if (CM_Get_Device_ID_List_SizeW(&length, filter, flags) != CR_SUCCESS || length <= 1)
        return result;
    std::vector<wchar_t> buffer(length + 1, 0);
    if (CM_Get_Device_ID_ListW(filter, buffer.data(), length, flags) != CR_SUCCESS)
        return result;
    const wchar_t* cursor = buffer.data();
    const wchar_t* end = buffer.data() + length;
    while (cursor < end && *cursor) {
        result.emplace_back(cursor);
        cursor += wcslen(cursor) + 1;
    }
    return result;
}

bool pnpLocate(const std::wstring& id, unsigned& node) {
    DEVINST instance = 0;
    if (CM_Locate_DevNodeW(&instance, const_cast<wchar_t*>(id.c_str()), 0) != CR_SUCCESS)
        return false;
    node = instance;
    return true;
}

std::vector<unsigned char> pnpReadProperty(unsigned node, const wchar_t* fmtid, unsigned pid) {
    const DEVPROPKEY key = propertyKey(fmtid, pid);
    return readPropertyKey(node, key);
}

std::wstring pnpText(const std::vector<unsigned char>& bytes) {
    if (bytes.size() < 2)
        return {};
    std::wstring text(bytes.size() / 2, L'\0');
    memcpy(text.data(), bytes.data(), text.size() * sizeof(wchar_t));
    while (!text.empty() && text.back() == L'\0')
        text.pop_back();
    return text;
}

std::vector<BatteryDeviceSample> sampleSystemBatteries() {
    std::vector<BatteryDeviceSample> found;
    try {
        bluetoothSamples(found);
    } catch (...) {
    }
    xInputSamples(found);
    try {
        misiomSamples(found);
    } catch (...) {
    }
    return found;
}

} // namespace system_monitor::battery_system
