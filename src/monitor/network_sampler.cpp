#include "monitor/network_sampler.h"

#include <winsock2.h>
#include <ws2ipdef.h>
#include <windows.h>
#include <iphlpapi.h>
#include <netioapi.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <string>
#include <unordered_map>
#include <vector>

namespace system_monitor {
namespace {

uint64_t monotonicMilliseconds() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

std::wstring formatGuid(const GUID& guid) {
    wchar_t text[40]{};
    swprintf_s(text, L"%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X",
               static_cast<unsigned long>(guid.Data1), guid.Data2, guid.Data3, guid.Data4[0],
               guid.Data4[1], guid.Data4[2], guid.Data4[3], guid.Data4[4], guid.Data4[5],
               guid.Data4[6], guid.Data4[7]);
    return text;
}

std::wstring formatIpv4(const SOCKADDR_IN& address) {
    wchar_t text[24]{};
    const auto* bytes = reinterpret_cast<const unsigned char*>(&address.sin_addr.S_un.S_addr);
    swprintf_s(text, L"%u.%u.%u.%u", static_cast<unsigned>(bytes[0]), static_cast<unsigned>(bytes[1]),
               static_cast<unsigned>(bytes[2]), static_cast<unsigned>(bytes[3]));
    return text;
}

struct Counters {
    uint64_t received = 0;
    uint64_t sent = 0;
};

} // namespace

struct NetworkSampler::Impl {
    std::unordered_map<std::wstring, Counters> previousCounters;
    uint64_t previousTickMs = 0;
    bool haveBaseline = false;
};

NetworkSampler::NetworkSampler() : impl_(std::make_unique<Impl>()) {}
NetworkSampler::~NetworkSampler() = default;

void NetworkSampler::reset() {
    impl_->previousCounters.clear();
    impl_->previousTickMs = 0;
    impl_->haveBaseline = false;
}

bool NetworkSampler::baselineReady() const { return impl_->haveBaseline; }

std::vector<NetworkAdapterSample> NetworkSampler::sample() {
    std::vector<NetworkAdapterSample> result;
    const uint64_t nowMs = monotonicMilliseconds();

    MIB_IF_TABLE2* rawTable = nullptr;
    if (GetIfTable2(&rawTable) != NO_ERROR || !rawTable)
        return result;
    const std::unique_ptr<MIB_IF_TABLE2, decltype(&FreeMibTable)> table(rawTable, FreeMibTable);

    // 沿用既有口径：只统计已连接、非回环、非隧道的物理网卡；无物理网卡环境退回可用虚拟接口。
    const auto isUsable = [](const MIB_IF_ROW2& row) {
        return row.OperStatus == IfOperStatusUp && row.Type != IF_TYPE_SOFTWARE_LOOPBACK &&
               row.Type != IF_TYPE_TUNNEL && !row.InterfaceAndOperStatusFlags.FilterInterface;
    };
    bool havePhysical = false;
    for (ULONG i = 0; i < table->NumEntries; ++i) {
        const MIB_IF_ROW2& row = table->Table[i];
        if (isUsable(row) && row.InterfaceAndOperStatusFlags.HardwareInterface) {
            havePhysical = true;
            break;
        }
    }

    // 默认出口接口：用于自动选择的优先项与连接信息。
    DWORD defaultInterfaceIndex = 0;
    SOCKADDR_IN destination{};
    destination.sin_family = AF_INET;
    destination.sin_addr.S_un.S_addr = htonl(0x08080808u);
    GetBestInterfaceEx(reinterpret_cast<SOCKADDR*>(&destination), &defaultInterfaceIndex);

    // 本机 IPv4 地址按接口 LUID 归属。
    std::unordered_map<uint64_t, std::wstring> ipv4ByLuid;
    PMIB_UNICASTIPADDRESS_TABLE addressTable = nullptr;
    if (GetUnicastIpAddressTable(AF_INET, &addressTable) == NO_ERROR && addressTable) {
        const std::unique_ptr<MIB_UNICASTIPADDRESS_TABLE, decltype(&FreeMibTable)> addresses(
            addressTable, FreeMibTable);
        for (ULONG i = 0; i < addresses->NumEntries; ++i) {
            const MIB_UNICASTIPADDRESS_ROW& row = addresses->Table[i];
            if (row.Address.si_family != AF_INET || row.DadState != IpDadStatePreferred)
                continue;
            const uint64_t luid = row.InterfaceLuid.Value;
            if (ipv4ByLuid.contains(luid))
                continue;
            ipv4ByLuid.emplace(luid, formatIpv4(row.Address.Ipv4));
        }
    }

    // 首次采样只记录基线；之后按两次采样的时间差计算速率。
    const uint64_t elapsedMs =
        impl_->previousTickMs != 0 && nowMs > impl_->previousTickMs
            ? nowMs - impl_->previousTickMs
            : 0;
    std::unordered_map<std::wstring, Counters> currentCounters;

    for (ULONG i = 0; i < table->NumEntries; ++i) {
        const MIB_IF_ROW2& row = table->Table[i];
        if (!isUsable(row))
            continue;
        if (havePhysical && !row.InterfaceAndOperStatusFlags.HardwareInterface)
            continue;

        NetworkAdapterSample adapter;
        adapter.id = formatGuid(row.InterfaceGuid);
        adapter.description = row.Description;
        wchar_t alias[256]{};
        if (ConvertInterfaceLuidToAlias(&row.InterfaceLuid, alias, _countof(alias)) == NO_ERROR &&
            alias[0] != L'\0')
            adapter.name = alias;
        else
            adapter.name = row.Description;
        adapter.connected = true;
        adapter.physical = row.InterfaceAndOperStatusFlags.HardwareInterface != 0;
        adapter.isDefaultRoute = defaultInterfaceIndex != 0 &&
                                 row.InterfaceIndex == defaultInterfaceIndex;
        adapter.linkSpeedBitsPerSecond = row.TransmitLinkSpeed;
        adapter.totalReceivedBytes = row.InOctets;
        adapter.totalSentBytes = row.OutOctets;
        if (const auto ip = ipv4ByLuid.find(row.InterfaceLuid.Value); ip != ipv4ByLuid.end())
            adapter.ipv4 = ip->second;

        const Counters counters{row.InOctets, row.OutOctets};
        currentCounters.emplace(adapter.id, counters);
        if (elapsedMs > 0) {
            if (const auto previous = impl_->previousCounters.find(adapter.id);
                previous != impl_->previousCounters.end()) {
                if (counters.received >= previous->second.received)
                    adapter.downloadBytesPerSecond = static_cast<uint64_t>(std::llround(
                        static_cast<long double>(counters.received - previous->second.received) *
                        1000.0L / static_cast<long double>(elapsedMs)));
                if (counters.sent >= previous->second.sent)
                    adapter.uploadBytesPerSecond = static_cast<uint64_t>(std::llround(
                        static_cast<long double>(counters.sent - previous->second.sent) *
                        1000.0L / static_cast<long double>(elapsedMs)));
            }
        }
        result.push_back(std::move(adapter));
    }

    if (elapsedMs > 0)
        impl_->haveBaseline = true;
    impl_->previousCounters.swap(currentCounters);
    impl_->previousTickMs = nowMs;
    return result;
}

} // namespace system_monitor
