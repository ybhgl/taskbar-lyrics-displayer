#pragma once

#include "monitor/resource_types.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace system_monitor {

// HID 电池后台服务：独立线程周期枚举 HID 设备、按协议表识别并读取电量，
// 缓存最近一次有效读数供采样线程读取（不阻塞任务栏资源轮询）。
class HidBatteryService {
public:
    HidBatteryService();
    ~HidBatteryService();
    HidBatteryService(const HidBatteryService&) = delete;
    HidBatteryService& operator=(const HidBatteryService&) = delete;

    void start();
    void stop();
    // 按设备选项 ID（如 hid:...）设置外设电量轮询间隔（秒）：
    // 0=不轮询（仅设备输入活动触发查询）；未单独设置的设备默认 60 秒。
    void setBatteryPollSeconds(const std::map<std::wstring, int>& pollSeconds);
    std::vector<BatteryDeviceSample> snapshot() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace system_monitor
