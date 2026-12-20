#pragma once

#include "monitor/resource_types.h"
#include <memory>

namespace system_monitor {

bool sampleMemory(MemoryDetails& details, unsigned& loadPercentOut, bool& availableOut);

// CPU 汇总与分核利用率、turbo 感知频率、进程/线程/句柄数与运行时间。
class CpuSampler {
public:
    CpuSampler();
    ~CpuSampler();

    CpuSampler(const CpuSampler&) = delete;
    CpuSampler& operator=(const CpuSampler&) = delete;

    void reset();
    bool sample(CpuDetails& details, double& totalPercentOut, double& frequencyGHzOut,
                bool& frequencyAvailableOut);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace system_monitor
