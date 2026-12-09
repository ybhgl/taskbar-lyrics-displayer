#pragma once

#include "idle/idle_types.h"
#include "lyric/lyric_easter_egg_types.h"

#include <string>
#include <vector>

namespace holiday_festival {

// 按法定节假日数据判断 date（YYYY-MM-DD）所在的节日；非法定假日或数据缺失时返回 None。
// 当天名称无法识别时，沿同一连续假期查找可识别的名称。
LyricEggFestival festivalOn(const std::vector<HolidayDayInfo>& days, const std::string& date);

} // namespace holiday_festival
