#include "monitor/process_sampler.h"

#include <windows.h>
#include <winternl.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace system_monitor {
namespace {

constexpr size_t kTopProcessCount = 8;
// x64 下 SYSTEM_THREAD_INFORMATION 步长（每个线程 0x50 字节）。
constexpr size_t kThreadInfoStride = 0x50;

// SYSTEM_PROCESS_INFORMATION（x64）。标准字段到 OtherTransferCount 共 0x100 字节，
// 其后紧跟线程数组。
struct SystemProcessEntry {
    ULONG NextEntryOffset;
    ULONG NumberOfThreads;
    LARGE_INTEGER WorkingSetPrivateSize;
    ULONG HardFaultCount;
    ULONG NumberOfThreadsHighWatermark;
    ULONGLONG CycleTime;
    LARGE_INTEGER CreateTime;
    LARGE_INTEGER UserTime;
    LARGE_INTEGER KernelTime;
    UNICODE_STRING ImageName;
    KPRIORITY BasePriority;
    HANDLE UniqueProcessId;
    HANDLE InheritedFromUniqueProcessId;
    ULONG HandleCount;
    ULONG SessionId;
    ULONG_PTR UniqueProcessKey;
    SIZE_T PeakVirtualSize;
    SIZE_T VirtualSize;
    ULONG PageFaultCount;
    SIZE_T PeakWorkingSetSize;
    SIZE_T WorkingSetSize;
    SIZE_T QuotaPeakPagedPoolUsage;
    SIZE_T QuotaPagedPoolUsage;
    SIZE_T QuotaPeakNonPagedPoolUsage;
    SIZE_T QuotaNonPagedPoolUsage;
    SIZE_T PagefileUsage;
    SIZE_T PeakPagefileUsage;
    SIZE_T PrivatePageCount;
    LARGE_INTEGER ReadOperationCount;
    LARGE_INTEGER WriteOperationCount;
    LARGE_INTEGER OtherOperationCount;
    LARGE_INTEGER ReadTransferCount;
    LARGE_INTEGER WriteTransferCount;
    LARGE_INTEGER OtherTransferCount;
};
static_assert(sizeof(SystemProcessEntry) == 0x100, "unexpected SYSTEM_PROCESS_INFORMATION size");

using NtQuerySystemInformationFn = LONG(NTAPI*)(ULONG, PVOID, ULONG, PULONG);
constexpr ULONG kSystemProcessInformation = 5;
constexpr LONG kStatusInfoLengthMismatch = static_cast<LONG>(0xC0000004u);

NtQuerySystemInformationFn resolveNtQuery() {
    static const NtQuerySystemInformationFn fn = [] {
        HMODULE module = GetModuleHandleW(L"ntdll.dll");
        if (!module)
            return static_cast<NtQuerySystemInformationFn>(nullptr);
        return reinterpret_cast<NtQuerySystemInformationFn>(
            GetProcAddress(module, "NtQuerySystemInformation"));
    }();
    return fn;
}

uint64_t monotonicMilliseconds() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

struct RawProcess {
    uint32_t pid = 0;
    std::wstring name;
    uint64_t cycleTime = 0;
    int64_t workingSet = 0;
    uint64_t diskRead = 0;
    uint64_t diskWrite = 0;
    uint64_t cycleDelta = 0;
    uint64_t readRate = 0;
    uint64_t writeRate = 0;
};

bool equalsIgnoreCase(const std::wstring& value, const wchar_t* expected) {
    return _wcsicmp(value.c_str(), expected) == 0;
}

bool parseProcessEntries(const std::uint8_t* buffer, size_t bytes, std::vector<RawProcess>& out) {
    size_t offset = 0;
    while (offset + sizeof(SystemProcessEntry) <= bytes) {
        const auto* entry =
            reinterpret_cast<const SystemProcessEntry*>(buffer + offset);
        const uint32_t pid = static_cast<uint32_t>(
            reinterpret_cast<uintptr_t>(entry->UniqueProcessId));
        std::wstring name;
        if (entry->ImageName.Buffer && entry->ImageName.Length > 0) {
            const size_t chars = entry->ImageName.Length / sizeof(wchar_t);
            name.assign(entry->ImageName.Buffer, chars);
        } else if (pid == 0) {
            name = L"System Idle Process";
        } else {
            name = L"PID " + std::to_wstring(pid);
        }

        // 24H2+ 在进程条目尾部（线程数组之后）附带 PROCESS_DISK_COUNTERS：
        // { BytesRead, BytesWritten, ... }；不可用时退回条目头的全部 I/O 计数。
        const size_t trailerOffset =
            offset + sizeof(SystemProcessEntry) +
            static_cast<size_t>(entry->NumberOfThreads) * kThreadInfoStride;
        const size_t entryEnd = entry->NextEntryOffset != 0
                                    ? offset + entry->NextEntryOffset
                                    : bytes;
        int64_t diskRead = entry->ReadTransferCount.QuadPart;
        int64_t diskWrite = entry->WriteTransferCount.QuadPart;
        if (entryEnd >= trailerOffset + 2 * sizeof(int64_t) && trailerOffset + 16 <= bytes) {
            memcpy(&diskRead, buffer + trailerOffset, sizeof(int64_t));
            memcpy(&diskWrite, buffer + trailerOffset + sizeof(int64_t), sizeof(int64_t));
        }

        RawProcess process;
        process.pid = pid;
        process.name = std::move(name);
        process.cycleTime = entry->CycleTime;
        process.workingSet = entry->WorkingSetPrivateSize.QuadPart;
        process.diskRead = diskRead > 0 ? static_cast<uint64_t>(diskRead) : 0;
        process.diskWrite = diskWrite > 0 ? static_cast<uint64_t>(diskWrite) : 0;
        out.push_back(std::move(process));

        if (entry->NextEntryOffset == 0)
            break;
        if (offset + entry->NextEntryOffset <= offset ||
            offset + entry->NextEntryOffset > bytes)
            break;
        offset += entry->NextEntryOffset;
    }
    return !out.empty();
}

} // namespace

struct ProcessSampler::Impl {
    std::unordered_map<uint32_t, uint64_t> previousCycles;
    std::unordered_map<uint32_t, uint64_t> previousRead;
    std::unordered_map<uint32_t, uint64_t> previousWrite;
    uint64_t previousTickMs = 0;

    bool enumerate(std::vector<RawProcess>& out) {
        const auto query = resolveNtQuery();
        if (!query)
            return false;
        ULONG size = 1u << 20;
        for (int attempt = 0; attempt < 6; ++attempt) {
            std::vector<std::uint8_t> buffer(size);
            ULONG returned = 0;
            const LONG status =
                query(kSystemProcessInformation, buffer.data(), size, &returned);
            if (status == 0) {
                const size_t used = returned > 0 ? static_cast<size_t>(returned) : buffer.size();
                return parseProcessEntries(buffer.data(), std::min(used, buffer.size()), out);
            }
            if (status != kStatusInfoLengthMismatch)
                return false;
            size <<= 1;
            if (size > (64u << 20))
                break;
        }
        return false;
    }
};

ProcessSampler::ProcessSampler() : impl_(std::make_unique<Impl>()) {}
ProcessSampler::~ProcessSampler() = default;

void ProcessSampler::reset() {
    impl_->previousCycles.clear();
    impl_->previousRead.clear();
    impl_->previousWrite.clear();
    impl_->previousTickMs = 0;
}

bool ProcessSampler::sample(std::vector<ProcessUsageSample>& cpuTop,
                            std::vector<ProcessUsageSample>& memoryTop,
                            std::vector<ProcessUsageSample>& diskTop, uint64_t& compressedBytes,
                            std::unordered_map<uint32_t, std::wstring>& pidNames) {
    cpuTop.clear();
    memoryTop.clear();
    diskTop.clear();
    compressedBytes = 0;
    pidNames.clear();

    std::vector<RawProcess> entries;
    if (!impl_->enumerate(entries))
        return false;

    for (const auto& entry : entries)
        pidNames.emplace(entry.pid, entry.name);

    const uint64_t nowMs = monotonicMilliseconds();
    const double ioSeconds =
        impl_->previousTickMs != 0 && nowMs > impl_->previousTickMs
            ? static_cast<double>(nowMs - impl_->previousTickMs) / 1000.0
            : 0.0;

    uint64_t totalCycles = 0;
    for (auto& entry : entries) {
        if (equalsIgnoreCase(entry.name, L"Memory Compression") && entry.workingSet > 0)
            compressedBytes = static_cast<uint64_t>(entry.workingSet);

        const auto previousCycle = impl_->previousCycles.find(entry.pid);
        if (previousCycle != impl_->previousCycles.end() &&
            entry.cycleTime >= previousCycle->second)
            entry.cycleDelta = entry.cycleTime - previousCycle->second;
        totalCycles += entry.cycleDelta;

        if (ioSeconds > 0.0) {
            const auto readIt = impl_->previousRead.find(entry.pid);
            if (readIt != impl_->previousRead.end() && entry.diskRead >= readIt->second) {
                entry.readRate = static_cast<uint64_t>(
                    std::llround(static_cast<double>(entry.diskRead - readIt->second) /
                                 ioSeconds));
            }
            const auto writeIt = impl_->previousWrite.find(entry.pid);
            if (writeIt != impl_->previousWrite.end() && entry.diskWrite >= writeIt->second) {
                entry.writeRate = static_cast<uint64_t>(
                    std::llround(static_cast<double>(entry.diskWrite - writeIt->second) /
                                 ioSeconds));
            }
        }
    }

    impl_->previousCycles.clear();
    impl_->previousRead.clear();
    impl_->previousWrite.clear();
    for (const auto& entry : entries) {
        impl_->previousCycles.emplace(entry.pid, entry.cycleTime);
        impl_->previousRead.emplace(entry.pid, entry.diskRead);
        impl_->previousWrite.emplace(entry.pid, entry.diskWrite);
    }
    impl_->previousTickMs = nowMs;

    const auto eligible = [](const RawProcess& entry) {
        return entry.pid != 0 && !equalsIgnoreCase(entry.name, L"Memory Compression");
    };

    // CPU Top：按周期增量占比（整机 100%）。
    std::sort(entries.begin(), entries.end(), [](const RawProcess& a, const RawProcess& b) {
        if (a.cycleDelta != b.cycleDelta)
            return a.cycleDelta > b.cycleDelta;
        return a.name < b.name;
    });
    for (const auto& entry : entries) {
        if (!eligible(entry))
            continue;
        ProcessUsageSample process;
        process.name = entry.name;
        process.pid = entry.pid;
        if (totalCycles > 0) {
            const double pct =
                static_cast<double>(entry.cycleDelta) / static_cast<double>(totalCycles) * 100.0;
            process.cpuPercent = std::clamp(pct, 0.0, 100.0);
        }
        cpuTop.push_back(std::move(process));
        if (cpuTop.size() >= kTopProcessCount)
            break;
    }

    // 内存 Top：私有工作集（与任务管理器“内存”列同口径）。
    std::sort(entries.begin(), entries.end(), [](const RawProcess& a, const RawProcess& b) {
        if (a.workingSet != b.workingSet)
            return a.workingSet > b.workingSet;
        return a.name < b.name;
    });
    for (const auto& entry : entries) {
        if (!eligible(entry))
            continue;
        ProcessUsageSample process;
        process.name = entry.name;
        process.pid = entry.pid;
        process.privateWorkingSetBytes =
            entry.workingSet > 0 ? static_cast<uint64_t>(entry.workingSet) : 0;
        memoryTop.push_back(std::move(process));
        if (memoryTop.size() >= kTopProcessCount)
            break;
    }

    // 磁盘 Top：按进程磁盘读写速率之和。
    std::sort(entries.begin(), entries.end(), [](const RawProcess& a, const RawProcess& b) {
        const uint64_t totalA = a.readRate + a.writeRate;
        const uint64_t totalB = b.readRate + b.writeRate;
        if (totalA != totalB)
            return totalA > totalB;
        return a.name < b.name;
    });
    for (const auto& entry : entries) {
        if (!eligible(entry))
            continue;
        ProcessUsageSample process;
        process.name = entry.name;
        process.pid = entry.pid;
        process.diskReadBytesPerSecond = entry.readRate;
        process.diskWriteBytesPerSecond = entry.writeRate;
        diskTop.push_back(std::move(process));
        if (diskTop.size() >= kTopProcessCount)
            break;
    }
    return true;
}

} // namespace system_monitor
