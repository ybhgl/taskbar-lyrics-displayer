#pragma once

#include "monitor/resource_types.h"
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace system_monitor {

// 电池设备采样：Windows 电池类设备（电脑本体电池与连接的电池外设）+ 系统电源状态降级。
// 进程内只保留一个共享实例，由 ResourceMonitor 与低电量提醒共同消费，避免多套 HID/BLE 轮询。
class BatterySampler {
public:
    BatterySampler();
    ~BatterySampler();

    BatterySampler(const BatterySampler&) = delete;
    BatterySampler& operator=(const BatterySampler&) = delete;

    std::vector<BatteryDeviceSample> sample();
    // 按设备选项 ID 设置外设电量轮询间隔（秒）：0=不轮询（输入活动驱动），其余按该间隔轮询。
    void setBatteryPollSeconds(const std::map<std::wstring, int>& pollSeconds);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// 获取共享电池采样器；所有持有者释放后后台 HID/BLE 服务随之停止。
std::shared_ptr<BatterySampler> acquireBatterySampler();

} // namespace system_monitor
