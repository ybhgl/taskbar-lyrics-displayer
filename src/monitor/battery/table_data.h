#pragma once

#include "monitor/battery/hid_types.h"

#include <vector>

namespace system_monitor::battery_hid {

// 汇总设备表各分段（table_data_a/b/c.cpp）的全部条目。
void appendTableEntries(std::vector<TableEntry>& out);

} // namespace system_monitor::battery_hid
