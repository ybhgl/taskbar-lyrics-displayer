#pragma once

#include "monitor/resource_types.h"
#include <memory>
#include <vector>

namespace system_monitor {

// 物理磁盘枚举与每盘指标：每 tick 现开现关句柄，不长期占用设备；30 tick 重枚举热插拔。
class DiskSampler {
public:
    DiskSampler();
    ~DiskSampler();

    DiskSampler(const DiskSampler&) = delete;
    DiskSampler& operator=(const DiskSampler&) = delete;

    void reset();
    std::vector<DiskDeviceSample> sample();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace system_monitor
