#pragma once

#include "monitor/resource_types.h"
#include <memory>
#include <vector>

namespace system_monitor {

// 电池设备采样：Windows 电池类设备（电脑本体电池与连接的电池外设）+ 系统电源状态降级。
class BatterySampler {
public:
    BatterySampler();
    ~BatterySampler();

    BatterySampler(const BatterySampler&) = delete;
    BatterySampler& operator=(const BatterySampler&) = delete;

    void reset();
    std::vector<BatteryDeviceSample> sample();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace system_monitor
