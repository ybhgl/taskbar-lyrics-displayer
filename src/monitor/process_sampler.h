#pragma once

#include "monitor/resource_types.h"

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

namespace system_monitor {

// 一次 NtQuerySystemInformation(SystemProcessInformation) 遍历同时产出 CPU、内存、磁盘 Top8，
// 以及 PID→内核映像名映射（供进程 GPU/网络列表补全名称）。
class ProcessSampler {
public:
    ProcessSampler();
    ~ProcessSampler();

    ProcessSampler(const ProcessSampler&) = delete;
    ProcessSampler& operator=(const ProcessSampler&) = delete;

    void reset();
    // compressedBytes 为 Memory Compression 伪进程的私有工作集；失败时列表为空、返回 false。
    bool sample(std::vector<ProcessUsageSample>& cpuTop,
                std::vector<ProcessUsageSample>& memoryTop,
                std::vector<ProcessUsageSample>& diskTop, uint64_t& compressedBytes,
                std::unordered_map<uint32_t, std::wstring>& pidNames);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace system_monitor
