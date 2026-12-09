#include "resource_monitor.h"

#include <winsock2.h>
#include <ws2ipdef.h>
#include <windows.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <powrprof.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

namespace system_monitor {
namespace {

// 当前 Windows SDK 的 powrprof.h 不总是公开这个结构体，但
// CallNtPowerInformation(ProcessorInformation) 仍要求使用该固定布局。
struct ProcessorPowerInformation {
    ULONG number = 0;
    ULONG maxMhz = 0;
    ULONG currentMhz = 0;
    ULONG mhzLimit = 0;
    ULONG maxIdleState = 0;
    ULONG currentIdleState = 0;
};

uint64_t fileTimeValue(const FILETIME& value) {
    ULARGE_INTEGER combined{};
    combined.LowPart = value.dwLowDateTime;
    combined.HighPart = value.dwHighDateTime;
    return combined.QuadPart;
}

uint64_t monotonicMilliseconds() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

} // namespace

struct ResourceMonitor::PerformanceCounters {
    HQUERY query = nullptr;
    HCOUNTER gpuUsage = nullptr;
    HCOUNTER diskRead = nullptr;
    HCOUNTER diskWrite = nullptr;
    bool primed = false;

    ~PerformanceCounters() {
        if (query)
            PdhCloseQuery(query);
    }

    void open() {
        if (PdhOpenQueryW(nullptr, 0, &query) != ERROR_SUCCESS)
            return;

        PdhAddEnglishCounterW(query, L"\\GPU Engine(*)\\Utilization Percentage", 0,
                              &gpuUsage);
        PdhAddEnglishCounterW(query, L"\\PhysicalDisk(_Total)\\Disk Read Bytes/sec", 0,
                              &diskRead);
        PdhAddEnglishCounterW(query, L"\\PhysicalDisk(_Total)\\Disk Write Bytes/sec", 0,
                              &diskWrite);
    }

    static bool readCounter(HCOUNTER counter, double& value) {
        if (!counter)
            return false;
        PDH_FMT_COUNTERVALUE formatted{};
        if (PdhGetFormattedCounterValue(counter, PDH_FMT_DOUBLE, nullptr, &formatted) !=
                ERROR_SUCCESS ||
            formatted.CStatus != ERROR_SUCCESS || !std::isfinite(formatted.doubleValue))
            return false;
        value = formatted.doubleValue;
        return true;
    }

    static bool readMaximum(HCOUNTER counter, double& value) {
        if (!counter)
            return false;

        DWORD bufferSize = 0;
        DWORD itemCount = 0;
        PDH_STATUS status = PdhGetFormattedCounterArrayW(
            counter, PDH_FMT_DOUBLE, &bufferSize, &itemCount, nullptr);
        if (status != PDH_MORE_DATA || bufferSize == 0 || itemCount == 0)
            return false;

        std::vector<std::uint8_t> buffer(bufferSize);
        auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
        status = PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &bufferSize, &itemCount,
                                              items);
        if (status != ERROR_SUCCESS)
            return false;

        bool found = false;
        double maximum = 0.0;
        for (DWORD i = 0; i < itemCount; ++i) {
            const auto& item = items[i];
            if (item.FmtValue.CStatus != ERROR_SUCCESS ||
                !std::isfinite(item.FmtValue.doubleValue))
                continue;
            maximum = found ? std::max(maximum, item.FmtValue.doubleValue)
                            : item.FmtValue.doubleValue;
            found = true;
        }
        if (!found)
            return false;
        value = maximum;
        return true;
    }

    bool collect(ResourceSnapshot& result) {
        if (!query || PdhCollectQueryData(query) != ERROR_SUCCESS) {
            primed = false;
            return false;
        }
        if (!primed) {
            primed = true;
            return false;
        }

        bool any = false;
        double value = 0.0;
        if (readMaximum(gpuUsage, value)) {
            result.gpuPercent = std::clamp(value, 0.0, 100.0);
            result.gpuAvailable = true;
            any = true;
        }

        double readBytes = 0.0;
        double writeBytes = 0.0;
        const bool haveRead = readCounter(diskRead, readBytes);
        const bool haveWrite = readCounter(diskWrite, writeBytes);
        if (haveRead || haveWrite) {
            result.diskReadBytesPerSecond = haveRead
                                                ? static_cast<uint64_t>(std::llround(
                                                      std::max(0.0, readBytes)))
                                                : 0;
            result.diskWriteBytesPerSecond = haveWrite
                                                 ? static_cast<uint64_t>(std::llround(
                                                       std::max(0.0, writeBytes)))
                                                 : 0;
            result.diskAvailable = true;
            any = true;
        }

        return any;
    }
};

ResourceMonitor::ResourceMonitor() = default;

ResourceMonitor::~ResourceMonitor() {
    stop();
}

void ResourceMonitor::start() {
    std::lock_guard lock(mutex_);
    if (running_)
        return;

    haveCpuBaseline_ = false;
    previousNetworkCounters_.clear();
    previousNetworkTickMs_.reset();
    stopRequested_ = false;
    ResourceSnapshot empty;
    empty.revision = snapshot_.revision + 1;
    snapshot_ = empty;
    running_ = true;
    worker_ = std::thread([this] { run(); });
}

void ResourceMonitor::stop() {
    {
        std::lock_guard lock(mutex_);
        if (!running_)
            return;
        stopRequested_ = true;
    }
    wake_.notify_all();
    if (worker_.joinable())
        worker_.join();

    std::lock_guard lock(mutex_);
    running_ = false;
}

ResourceSnapshot ResourceMonitor::snapshot() const {
    std::lock_guard lock(mutex_);
    return snapshot_;
}

void ResourceMonitor::run() {
    performanceCounters_ = std::make_unique<PerformanceCounters>();
    performanceCounters_->open();
    for (;;) {
        ResourceSnapshot next = sample();
        {
            std::lock_guard lock(mutex_);
            next.revision = snapshot_.revision + 1;
            snapshot_ = next;
        }

        std::unique_lock lock(mutex_);
        if (wake_.wait_for(lock, std::chrono::seconds(1), [this] { return stopRequested_; }))
            break;
    }
    performanceCounters_.reset();
}

void ResourceMonitor::sampleNetwork(ResourceSnapshot& result) {
    const uint64_t nowMs = monotonicMilliseconds();
    MIB_IF_TABLE2* rawTable = nullptr;
    if (GetIfTable2(&rawTable) != NO_ERROR || !rawTable)
        return;
    const std::unique_ptr<MIB_IF_TABLE2, decltype(&FreeMibTable)> table(rawTable, FreeMibTable);

    // 基础过滤：已连接、非回环、非隧道，以及会重复上报所属网卡计数的 NDIS 过滤驱动伪接口。
    const auto isUsable = [](const MIB_IF_ROW2& row) {
        return row.OperStatus == IfOperStatusUp && row.Type != IF_TYPE_SOFTWARE_LOOPBACK &&
               row.Type != IF_TYPE_TUNNEL && !row.InterfaceAndOperStatusFlags.FilterInterface;
    };
    // 代理/VPN 的虚拟适配器（IF_TYPE_PROP_VIRTUAL，HardwareInterface=false）会把同一条代理
    // 流量的收发都累加进自己的计数器，与物理网卡叠加后上下行读数几乎相同。因此优先只统计
    // 物理网卡；虚拟机等没有物理网卡的场景退回全部可用接口，避免完全没有读数。
    bool havePhysical = false;
    for (ULONG i = 0; i < table->NumEntries; ++i) {
        const MIB_IF_ROW2& row = table->Table[i];
        if (isUsable(row) && row.InterfaceAndOperStatusFlags.HardwareInterface) {
            havePhysical = true;
            break;
        }
    }

    std::unordered_map<uint64_t, NetworkCounters> currentCounters;
    uint64_t receivedDelta = 0;
    uint64_t sentDelta = 0;
    for (ULONG i = 0; i < table->NumEntries; ++i) {
        const MIB_IF_ROW2& row = table->Table[i];
        // 只统计物理网卡：虚拟接口转发的流量同时会计入底层物理网卡。
        // 没有物理网卡的环境（如虚拟机）退回全部可用接口，避免完全没有读数。
        if (!isUsable(row))
            continue;
        if (havePhysical && !row.InterfaceAndOperStatusFlags.HardwareInterface)
            continue;

        const uint64_t luid = row.InterfaceLuid.Value;
        const NetworkCounters counters{row.InOctets, row.OutOctets};
        currentCounters.emplace(luid, counters);
        const auto previous = previousNetworkCounters_.find(luid);
        if (previous == previousNetworkCounters_.end())
            continue;
        if (counters.received >= previous->second.received)
            receivedDelta += counters.received - previous->second.received;
        if (counters.sent >= previous->second.sent)
            sentDelta += counters.sent - previous->second.sent;
    }

    if (previousNetworkTickMs_ && nowMs > *previousNetworkTickMs_) {
        const auto elapsedMs = static_cast<long double>(nowMs - *previousNetworkTickMs_);
        result.downloadBytesPerSecond = static_cast<uint64_t>(
            std::llround(static_cast<long double>(receivedDelta) * 1000.0L / elapsedMs));
        result.uploadBytesPerSecond = static_cast<uint64_t>(
            std::llround(static_cast<long double>(sentDelta) * 1000.0L / elapsedMs));
        result.networkAvailable = true;
    }
    previousNetworkCounters_.swap(currentCounters);
    previousNetworkTickMs_ = nowMs;
}

ResourceSnapshot ResourceMonitor::sample() {
    ResourceSnapshot result;

    if (performanceCounters_)
        performanceCounters_->collect(result);

    FILETIME idle{};
    FILETIME kernel{};
    FILETIME user{};
    if (GetSystemTimes(&idle, &kernel, &user)) {
        const uint64_t idleValue = fileTimeValue(idle);
        const uint64_t kernelValue = fileTimeValue(kernel);
        const uint64_t userValue = fileTimeValue(user);
        if (haveCpuBaseline_ && idleValue >= previousCpuIdle_ &&
            kernelValue >= previousCpuKernel_ && userValue >= previousCpuUser_) {
            const uint64_t idleDelta = idleValue - previousCpuIdle_;
            const uint64_t kernelDelta = kernelValue - previousCpuKernel_;
            const uint64_t userDelta = userValue - previousCpuUser_;
            const uint64_t totalDelta = kernelDelta + userDelta;
            if (totalDelta > 0) {
                const uint64_t busyDelta = totalDelta > idleDelta ? totalDelta - idleDelta : 0;
                result.cpuPercent = std::clamp(
                    static_cast<double>(busyDelta) * 100.0 / static_cast<double>(totalDelta),
                    0.0, 100.0);
                result.cpuAvailable = true;
            }
        }
        previousCpuIdle_ = idleValue;
        previousCpuKernel_ = kernelValue;
        previousCpuUser_ = userValue;
        haveCpuBaseline_ = true;
    }

    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    if (GlobalMemoryStatusEx(&memory)) {
        result.memoryPercent = std::min<unsigned>(memory.dwMemoryLoad, 100U);
        result.memoryAvailable = true;
    }

    sampleNetwork(result);

    SYSTEM_POWER_STATUS powerStatus{};
    if (GetSystemPowerStatus(&powerStatus) && powerStatus.BatteryFlag != 128 &&
        powerStatus.BatteryLifePercent <= 100) {
        result.batteryPercent = powerStatus.BatteryLifePercent;
        result.batteryCharging = powerStatus.ACLineStatus == 1 &&
                                 result.batteryPercent < 100;
        result.batteryAvailable = true;
    }

    const DWORD processorCount = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if (processorCount > 0) {
        std::vector<ProcessorPowerInformation> processors(processorCount);
        if (CallNtPowerInformation(ProcessorInformation, nullptr, 0, processors.data(),
                                   static_cast<ULONG>(processors.size() *
                                                      sizeof(ProcessorPowerInformation))) ==
            ERROR_SUCCESS) {
            double totalMhz = 0.0;
            size_t validCount = 0;
            for (const auto& processor : processors) {
                if (processor.currentMhz > 0) {
                    totalMhz += processor.currentMhz;
                    ++validCount;
                }
            }
            if (validCount > 0) {
                result.cpuFrequencyGHz = totalMhz / static_cast<double>(validCount) / 1000.0;
                result.cpuFrequencyAvailable = true;
            }
        }
    }

    return result;
}

} // namespace system_monitor
