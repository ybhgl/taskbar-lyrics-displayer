#pragma once

#include "monitor/resource_types.h"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace system_monitor {

// 按进程聚合 GPU 利用率：读取 PDH “\GPU Engine(*)\Utilization Percentage”，
// 每个 PID 取所有引擎实例的最大值并记录主引擎名称。需要引擎计数器集；不可用时返回空列表。
class ProcessGpuSampler {
public:
    ProcessGpuSampler();
    ~ProcessGpuSampler();

    ProcessGpuSampler(const ProcessGpuSampler&) = delete;
    ProcessGpuSampler& operator=(const ProcessGpuSampler&) = delete;

    void reset();
    // 返回值是全部适配器合并后的进程 Top8；processesByAdapter 非空时另按适配器 LUID
    // 输出各自的进程 Top8（key 与 GpuAdapterSample::id 相同），供详情页切换显卡页签使用。
    std::vector<ProcessUsageSample> sample(
        const std::unordered_map<uint32_t, std::wstring>& pidNames,
        std::unordered_map<std::wstring, std::vector<ProcessUsageSample>>* processesByAdapter = nullptr);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace system_monitor
