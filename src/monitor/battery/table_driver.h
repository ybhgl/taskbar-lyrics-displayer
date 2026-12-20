#pragma once

#include "monitor/battery/hid_io.h"
#include "monitor/battery/hid_types.h"

namespace system_monitor::battery_hid {

// 设备表驱动（对应 battery-hub hid/drivers/tabled.js）：按条目步骤序列向设备发送请求并解析电量。
bool tableDriverMatches(const LogicalDevice& device);

BatteryReadResult readTableBattery(HidSession& session, const LogicalDevice& device);

} // namespace system_monitor::battery_hid
