#include "monitor/cpu_memory_sampler.h"

#include <windows.h>
#include <pdh.h>
#include <powrprof.h>
#include <psapi.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace system_monitor {
namespace {

uint64_t fileTimeValue(const FILETIME& value) {
    ULARGE_INTEGER combined{};
    combined.LowPart = value.dwLowDateTime;
    combined.HighPart = value.dwHighDateTime;
    return combined.QuadPart;
}

struct ProcessorPowerInformation {
    ULONG number = 0;
    ULONG maxMhz = 0;
    ULONG currentMhz = 0;
    ULONG mhzLimit = 0;
    ULONG maxIdleState = 0;
    ULONG currentIdleState = 0;
};

struct ProcessorPerformanceInfo {
    LARGE_INTEGER idleTime{};
    LARGE_INTEGER kernelTime{};
    LARGE_INTEGER userTime{};
    LARGE_INTEGER dpcTime{};
    LARGE_INTEGER interruptTime{};
    ULONG interruptCount = 0;
};

using NtQuerySystemInformationFn = LONG(NTAPI*)(ULONG, PVOID, ULONG, PULONG);
constexpr ULONG kSystemProcessorPerformanceInformation = 8;
constexpr LONG kStatusInfoLengthMismatch = static_cast<LONG>(0xC0000004u);

struct CoreCounters {
    uint64_t idle = 0;
    uint64_t kernel = 0;
    uint64_t user = 0;
};

uint32_t countPhysicalCores() {
    DWORD length = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &length);
    if (length > 0) {
        std::vector<std::uint8_t> buffer(length);
        if (GetLogicalProcessorInformationEx(
                RelationProcessorCore,
                reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.data()),
                &length)) {
            uint32_t count = 0;
            size_t offset = 0;
            while (offset + sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX) <= buffer.size()) {
                const auto* entry = reinterpret_cast<
                    const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data() + offset);
                if (entry->Size == 0 || offset + entry->Size > buffer.size())
                    break;
                if (entry->Relationship == RelationProcessorCore)
                    ++count;
                offset += entry->Size;
            }
            if (count > 0)
                return count;
        }
    }
    DWORD legacyLength = 0;
    GetLogicalProcessorInformation(nullptr, &legacyLength);
    if (legacyLength == 0)
        return 0;
    std::vector<std::uint8_t> legacy(legacyLength);
    const auto* items =
        reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION*>(legacy.data());
    if (!GetLogicalProcessorInformation(
            reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION>(legacy.data()),
            &legacyLength))
        return 0;
    uint32_t count = 0;
    const size_t itemCount = legacyLength / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION);
    for (size_t i = 0; i < itemCount; ++i) {
        if (items[i].Relationship == RelationProcessorCore)
            ++count;
    }
    return count;
}

double readBaseFrequencyGHz() {
    DWORD mhz = 0;
    DWORD size = sizeof(mhz);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                     L"~MHz", RRF_RT_REG_DWORD, nullptr, &mhz, &size) == ERROR_SUCCESS &&
        mhz > 0)
        return static_cast<double>(mhz) / 1000.0;

    const DWORD processorCount = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if (processorCount > 0) {
        std::vector<ProcessorPowerInformation> processors(processorCount);
        if (CallNtPowerInformation(
                ProcessorInformation, nullptr, 0, processors.data(),
                static_cast<ULONG>(processors.size() * sizeof(ProcessorPowerInformation))) ==
            ERROR_SUCCESS) {
            double maxMhz = 0.0;
            for (const auto& processor : processors)
                maxMhz = std::max(maxMhz, static_cast<double>(processor.maxMhz));
            if (maxMhz > 0.0)
                return maxMhz / 1000.0;
        }
    }
    return 0.0;
}

} // namespace

bool sampleMemory(MemoryDetails& details, unsigned& loadPercentOut, bool& availableOut) {
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if (!GlobalMemoryStatusEx(&status))
        return false;

    details = {};
    details.loadPercent = std::min<unsigned>(status.dwMemoryLoad, 100U);
    details.totalBytes = status.ullTotalPhys;
    details.availableBytes = status.ullAvailPhys;
    details.usedBytes = status.ullTotalPhys > status.ullAvailPhys
                            ? status.ullTotalPhys - status.ullAvailPhys
                            : 0;

    PERFORMANCE_INFORMATION performance{};
    uint64_t pageSize = 4096;
    if (GetPerformanceInfo(&performance, sizeof(performance))) {
        pageSize = performance.PageSize;
        details.committedBytes = static_cast<uint64_t>(performance.CommitTotal) * pageSize;
        details.commitLimitBytes = static_cast<uint64_t>(performance.CommitLimit) * pageSize;
        details.cachedBytes = static_cast<uint64_t>(performance.SystemCache) * pageSize;
        details.pagedPoolBytes = static_cast<uint64_t>(performance.KernelPaged) * pageSize;
        details.nonPagedBytes = static_cast<uint64_t>(performance.KernelNonpaged) * pageSize;
    }

    // SystemMemoryListInformation (class 80)：已修改页 @0x10、备用（待命）页聚合 @0x28..0x60。
    // 两项之和即任务管理器“已缓存”口径；结构或数值异常时保留 SystemCache 回退值。
    if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
        const auto ntQuery = reinterpret_cast<NtQuerySystemInformationFn>(
            GetProcAddress(ntdll, "NtQuerySystemInformation"));
        alignas(8) std::uint8_t memoryList[0x400]{};
        ULONG returned = 0;
        if (ntQuery && pageSize > 0 && ntQuery(80, memoryList, sizeof(memoryList), &returned) == 0) {
            int64_t modifiedPages = 0;
            memcpy(&modifiedPages, memoryList + 0x10, sizeof(int64_t));
            int64_t standbyPages = 0;
            for (int offset = 0x28; offset <= 0x60; offset += 8) {
                int64_t pages = 0;
                memcpy(&pages, memoryList + offset, sizeof(int64_t));
                standbyPages += pages;
            }
            if (modifiedPages >= 0 && standbyPages >= 0) {
                const uint64_t modifiedBytes = static_cast<uint64_t>(modifiedPages) * pageSize;
                const uint64_t standbyBytes = static_cast<uint64_t>(standbyPages) * pageSize;
                if (modifiedBytes + standbyBytes <= details.totalBytes + pageSize * 2) {
                    details.modifiedBytes = modifiedBytes;
                    details.standbyBytes = standbyBytes;
                    details.cachedBytes = modifiedBytes + standbyBytes;
                }
            }
        }
    }

    loadPercentOut = details.loadPercent;
    availableOut = true;
    return true;
}

struct CpuSampler::Impl {
    bool haveCpuBaseline = false;
    uint64_t previousIdle = 0;
    uint64_t previousKernel = 0;
    uint64_t previousUser = 0;

    bool haveCoreBaseline = false;
    std::vector<CoreCounters> previousCores;

    NtQuerySystemInformationFn ntQuery = nullptr;
    bool ntQueryResolved = false;

    HQUERY frequencyQuery = nullptr;
    HCOUNTER frequencyCounter = nullptr;
    bool frequencyPrimed = false;
    bool frequencyOpened = false;
    double baseFrequencyGHz = 0.0;

    uint32_t physicalCores = 0;
    bool physicalCoresCounted = false;
    uint32_t logicalProcessors = 0;

    void closeFrequencyQuery() {
        if (frequencyQuery) {
            PdhCloseQuery(frequencyQuery);
            frequencyQuery = nullptr;
            frequencyCounter = nullptr;
        }
        frequencyPrimed = false;
        frequencyOpened = false;
    }

    void ensureFrequencyQuery() {
        if (frequencyOpened)
            return;
        frequencyOpened = true;
        baseFrequencyGHz = readBaseFrequencyGHz();
        if (PdhOpenQueryW(nullptr, 0, &frequencyQuery) != ERROR_SUCCESS) {
            frequencyQuery = nullptr;
            return;
        }
        // "% Processor Performance" 相对基准频率，可反映睿频后的实际频率。
        if (PdhAddEnglishCounterW(frequencyQuery, L"\\Processor Information(_Total)\\% Processor Performance",
                                  0, &frequencyCounter) != ERROR_SUCCESS)
            frequencyCounter = nullptr;
        PdhCollectQueryData(frequencyQuery);
    }
};

CpuSampler::CpuSampler() : impl_(std::make_unique<Impl>()) {}

CpuSampler::~CpuSampler() {
    if (impl_)
        impl_->closeFrequencyQuery();
}

void CpuSampler::reset() {
    impl_->haveCpuBaseline = false;
    impl_->previousIdle = 0;
    impl_->previousKernel = 0;
    impl_->previousUser = 0;
    impl_->haveCoreBaseline = false;
    impl_->previousCores.clear();
    impl_->frequencyPrimed = false;
    if (impl_->frequencyQuery)
        PdhCollectQueryData(impl_->frequencyQuery);
}

bool CpuSampler::sample(CpuDetails& details, double& totalPercentOut, double& frequencyGHzOut,
                        bool& frequencyAvailableOut) {
    details = {};
    totalPercentOut = 0.0;
    frequencyGHzOut = 0.0;
    frequencyAvailableOut = false;

    if (!impl_->physicalCoresCounted) {
        impl_->physicalCores = countPhysicalCores();
        impl_->physicalCoresCounted = true;
    }

    bool cpuAvailable = false;
    FILETIME idle{};
    FILETIME kernel{};
    FILETIME user{};
    if (GetSystemTimes(&idle, &kernel, &user)) {
        const uint64_t idleValue = fileTimeValue(idle);
        const uint64_t kernelValue = fileTimeValue(kernel);
        const uint64_t userValue = fileTimeValue(user);
        if (impl_->haveCpuBaseline && idleValue >= impl_->previousIdle &&
            kernelValue >= impl_->previousKernel && userValue >= impl_->previousUser) {
            const uint64_t idleDelta = idleValue - impl_->previousIdle;
            const uint64_t kernelDelta = kernelValue - impl_->previousKernel;
            const uint64_t userDelta = userValue - impl_->previousUser;
            const uint64_t totalDelta = kernelDelta + userDelta;
            if (totalDelta > 0) {
                const uint64_t busyDelta = totalDelta > idleDelta ? totalDelta - idleDelta : 0;
                totalPercentOut = std::clamp(
                    static_cast<double>(busyDelta) * 100.0 / static_cast<double>(totalDelta), 0.0,
                    100.0);
                cpuAvailable = true;
            }
        }
        impl_->previousIdle = idleValue;
        impl_->previousKernel = kernelValue;
        impl_->previousUser = userValue;
        impl_->haveCpuBaseline = true;
    }

    // 逐逻辑核利用率：SystemProcessorPerformanceInformation 提供每个逻辑处理器的累计时间。
    if (!impl_->ntQueryResolved) {
        impl_->ntQueryResolved = true;
        if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll"))
            impl_->ntQuery = reinterpret_cast<NtQuerySystemInformationFn>(
                GetProcAddress(ntdll, "NtQuerySystemInformation"));
    }
    const DWORD activeProcessors = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    details.logicalProcessors = activeProcessors;
    if (impl_->ntQuery && activeProcessors > 0) {
        std::vector<ProcessorPerformanceInfo> buffer(
            static_cast<size_t>(activeProcessors) + 8);
        ULONG returned = 0;
        LONG status = impl_->ntQuery(kSystemProcessorPerformanceInformation, buffer.data(),
                                     static_cast<ULONG>(buffer.size() * sizeof(buffer[0])),
                                     &returned);
        for (int attempt = 0; attempt < 3 && status == kStatusInfoLengthMismatch; ++attempt) {
            const ULONG needed = std::max<ULONG>(returned, sizeof(buffer[0])) / sizeof(buffer[0]);
            buffer.assign(static_cast<size_t>(needed) + 8, {});
            status = impl_->ntQuery(kSystemProcessorPerformanceInformation, buffer.data(),
                                    static_cast<ULONG>(buffer.size() * sizeof(buffer[0])),
                                    &returned);
        }
        if (status == 0 && returned >= sizeof(ProcessorPerformanceInfo)) {
            const size_t count = returned / sizeof(ProcessorPerformanceInfo);
            details.logicalProcessors = static_cast<uint32_t>(count);
            details.corePercent.resize(count, 0.0);
            std::vector<CoreCounters> current(count);
            for (size_t i = 0; i < count; ++i) {
                const auto& info = buffer[i];
                current[i] = {
                    static_cast<uint64_t>(info.idleTime.QuadPart < 0 ? 0 : info.idleTime.QuadPart),
                    static_cast<uint64_t>(info.kernelTime.QuadPart < 0 ? 0
                                                                        : info.kernelTime.QuadPart),
                    static_cast<uint64_t>(info.userTime.QuadPart < 0 ? 0
                                                                      : info.userTime.QuadPart),
                };
                if (impl_->haveCoreBaseline && impl_->previousCores.size() == count) {
                    const auto& prev = impl_->previousCores[i];
                    if (current[i].idle >= prev.idle && current[i].kernel >= prev.kernel &&
                        current[i].user >= prev.user) {
                        const uint64_t idleDelta = current[i].idle - prev.idle;
                        const uint64_t kernelDelta = current[i].kernel - prev.kernel;
                        const uint64_t userDelta = current[i].user - prev.user;
                        const uint64_t totalDelta = kernelDelta + userDelta;
                        if (totalDelta > 0) {
                            const uint64_t busyDelta =
                                totalDelta > idleDelta ? totalDelta - idleDelta : 0;
                            details.corePercent[i] = std::clamp(
                                static_cast<double>(busyDelta) * 100.0 /
                                    static_cast<double>(totalDelta),
                                0.0, 100.0);
                        }
                    }
                }
            }
            impl_->previousCores.swap(current);
            impl_->haveCoreBaseline = true;
        }
    }
    if (details.corePercent.empty() && activeProcessors > 0)
        details.corePercent.assign(activeProcessors, 0.0);

    // 频率：优先 PDH % Processor Performance × 基准频率，失败时退回 CallNtPowerInformation。
    impl_->ensureFrequencyQuery();
    details.baseFrequencyGHz = impl_->baseFrequencyGHz;
    if (impl_->frequencyQuery && impl_->frequencyCounter) {
        if (PdhCollectQueryData(impl_->frequencyQuery) == ERROR_SUCCESS) {
            if (!impl_->frequencyPrimed) {
                impl_->frequencyPrimed = true;
            } else {
                PDH_FMT_COUNTERVALUE value{};
                if (PdhGetFormattedCounterValue(impl_->frequencyCounter, PDH_FMT_DOUBLE, nullptr,
                                                &value) == ERROR_SUCCESS &&
                    value.CStatus == ERROR_SUCCESS && std::isfinite(value.doubleValue) &&
                    value.doubleValue > 0.0 && impl_->baseFrequencyGHz > 0.0) {
                    const double ghz =
                        impl_->baseFrequencyGHz * std::clamp(value.doubleValue, 0.0, 2000.0) / 100.0;
                    if (ghz > 0.0) {
                        frequencyGHzOut = ghz;
                        frequencyAvailableOut = true;
                    }
                }
            }
        }
    }
    if (!frequencyAvailableOut && activeProcessors > 0) {
        std::vector<ProcessorPowerInformation> processors(activeProcessors);
        if (CallNtPowerInformation(
                ProcessorInformation, nullptr, 0, processors.data(),
                static_cast<ULONG>(processors.size() * sizeof(ProcessorPowerInformation))) ==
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
                frequencyGHzOut = totalMhz / static_cast<double>(validCount) / 1000.0;
                frequencyAvailableOut = true;
            }
        }
    }
    details.frequencyGHz = frequencyGHzOut;
    details.frequencyAvailable = frequencyAvailableOut;

    details.physicalCores = impl_->physicalCores;
    details.uptimeSeconds = GetTickCount64() / 1000;
    PERFORMANCE_INFORMATION performance{};
    if (GetPerformanceInfo(&performance, sizeof(performance))) {
        details.processCount = static_cast<uint32_t>(performance.ProcessCount);
        details.threadCount = static_cast<uint32_t>(performance.ThreadCount);
        details.handleCount = static_cast<uint32_t>(performance.HandleCount);
    }
    return cpuAvailable;
}

} // namespace system_monitor
