#pragma once

#include "monitor/battery/hid_types.h"

#include <string>
#include <vector>

namespace system_monitor::battery_hid {

// 无产品名的设备回退名（Razer 查找其已知型号表，其他为 Unknown device）。
std::wstring batteryFallbackProductName(unsigned vendorId, unsigned productId);

// Windows 有时只给同一设备的部分集合读到序列号；当同厂商/同产品的有序列号分组恰好一个时，
// 把无序列号分组的集合并入它（参考 battery-hub catalog.shareSerialless）。
void shareSerialless(std::vector<LogicalDevice>& devices);

// 在逻辑设备中查找指定 usagePage/usage 的通道；usage<0 时取该页首个集合。
const HidChannel* findChannel(const LogicalDevice& device, unsigned usagePage, int usage);

} // namespace system_monitor::battery_hid
