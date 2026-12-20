#pragma once

#include "monitor/battery/hid_types.h"

#include <vector>

namespace system_monitor::battery_hid {

// 把罗技 Lightspeed 接收器展开为每个配对设备一个逻辑设备（对应 battery-hub lightspeed.js）。
// fresh=true 时强制重新扫描接收器配对信息；否则使用进程内缓存。
void lightspeedExpandReceivers(std::vector<LogicalDevice>& devices, bool fresh = false);

// 供测试重置接收器缓存。
void lightspeedResetCache();

// 是否为支持配对的罗技接收器 / 是否为单接收器（hidpp identify 用）。
bool lightspeedIsTarget(const LogicalDevice& device);
bool lightspeedIsSingleReceiver(const LogicalDevice& device);

} // namespace system_monitor::battery_hid
