#pragma once

#include "monitor/resource_types.h"
#include <memory>
#include <vector>

namespace system_monitor {

// 每块物理网卡独立计数与速率；自动/手动选择由 resource_selection.h 统一裁决。
class NetworkSampler {
public:
    NetworkSampler();
    ~NetworkSampler();

    NetworkSampler(const NetworkSampler&) = delete;
    NetworkSampler& operator=(const NetworkSampler&) = delete;

    void reset();
    bool baselineReady() const;
    std::vector<NetworkAdapterSample> sample();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace system_monitor
