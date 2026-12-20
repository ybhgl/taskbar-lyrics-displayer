#pragma once

#include "monitor/battery/driver.h"

namespace system_monitor::battery_hid {

// kysona 驱动内部的鼠标读取（跳过 compx 判定）；compx 在接收器实际上带着鼠标时回退调用。
BatteryReadResult kysonaReadMouse(const LogicalDevice& device, HidSession& session);

} // namespace system_monitor::battery_hid
