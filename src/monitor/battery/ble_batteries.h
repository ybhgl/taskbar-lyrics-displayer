#pragma once

#include "monitor/resource_types.h"

#include <memory>
#include <vector>

namespace system_monitor {

// 蓝牙 LE 设备电池后台服务（对应 battery-hub batteries/BleBatteries.cs）：
// 读 GATT 电池服务(0x180F)、XP-Pen FFE0 通知帧与 Apple 制造广播数据，
// 每 5 分钟扫描一轮并在缓存中保留结果（超过约 11 分钟未读到视为断开）。
class BleBatteryService {
public:
    BleBatteryService();
    ~BleBatteryService();
    BleBatteryService(const BleBatteryService&) = delete;
    BleBatteryService& operator=(const BleBatteryService&) = delete;

    void start();
    void stop();
    std::vector<BatteryDeviceSample> snapshot() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace system_monitor
