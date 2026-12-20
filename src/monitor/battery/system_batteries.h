#pragma once

#include "monitor/resource_types.h"

#include <string>
#include <vector>

namespace system_monitor::battery_system {

// ---- PnP 设备枚举/属性共享辅助（供 BLE 后端复用） ----
std::vector<std::wstring> pnpDeviceIds(const wchar_t* filter, unsigned long flags);
bool pnpLocate(const std::wstring& id, unsigned& node);
std::vector<unsigned char> pnpReadProperty(unsigned node, const wchar_t* fmtid, unsigned pid);
std::wstring pnpText(const std::vector<unsigned char>& bytes);

// 系统级电池设备：蓝牙经典 PnP（BTHENUM 电池属性）、XInput 手柄、Misiom 音频 IOCTL。
// 移植自 battery-hub batteries/SystemBatteries.cs。
std::vector<BatteryDeviceSample> sampleSystemBatteries();

} // namespace system_monitor::battery_system
