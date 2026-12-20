#pragma once

#include "monitor/resource_types.h"
#include <memory>
#include <vector>

namespace system_monitor {

// 多 GPU 适配器枚举（DXGI 硬件适配器）与按 LUID 聚合的引擎利用率、显存占用（PDH）。
class GpuSampler {
public:
    GpuSampler();
    ~GpuSampler();

    GpuSampler(const GpuSampler&) = delete;
    GpuSampler& operator=(const GpuSampler&) = delete;

    void reset();
    // 返回全部硬件适配器；利用率/显存在驱动或计数器不可用时保持 0/不可用标志。
    std::vector<GpuAdapterSample> sample();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace system_monitor
