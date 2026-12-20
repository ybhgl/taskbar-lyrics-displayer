#pragma once

#include "monitor/battery/hid_types.h"

#include <string>
#include <vector>

namespace system_monitor::battery_hid {

// 设备表数据与查询（纯标准库逻辑，供采样线程与单元测试共用）。
const std::vector<TableEntry>& tableEntries();

// 按 vendorId + productId (+ 产品名正则) 查找设备表条目。
const TableEntry* findTableEntry(const LogicalDevice& device);

// 设备表条目声明的通道，按规则顺序去重返回；未声明时取全部厂商集合（usagePage >= 0xFF00）。
std::vector<const HidChannel*> tableChannelsFor(const LogicalDevice& device,
                                                const TableEntry& entry);

// 通道规则与集合是否匹配（usage=-2 匹配 Windows 未给出 usage 的集合；pathPattern 正则忽略大小写）。
bool channelRuleMatches(const ChannelRule& rule, const HidChannel& channel);

// 条目 kind（mouse/keyboard/headset/controller 等）是否用于设备类型展示。
std::wstring tableKindOf(const LogicalDevice& device);

// 设备类型推断（mouse/keyboard/headset/controller 等）：优先设备自身声明、设备表 kind，
// 其次产品名关键词、驱动提示与 HID 集合 usage。无法判断时返回空串。
std::wstring batteryDeviceType(const LogicalDevice& device, const TableEntry* entry,
                               const std::wstring& driverId = {});

// 品牌推断：优先产品名关键词（HID 厂商串可能是 Compx 等芯片商），其次设备表条目名前缀，
// 最后退回 HID 厂商串。
std::wstring batteryDeviceBrand(const LogicalDevice& device, const TableEntry* entry);

} // namespace system_monitor::battery_hid
