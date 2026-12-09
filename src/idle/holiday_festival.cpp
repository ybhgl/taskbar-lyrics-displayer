#include "idle/holiday_festival.h"

#include <algorithm>
#include <iterator>

namespace holiday_festival {
namespace {

LyricEggFestival festivalNamed(const std::wstring& name) {
    struct Entry {
        const wchar_t* keyword;
        LyricEggFestival festival;
    };
    constexpr Entry entries[] = {
        {L"元旦", LyricEggFestival::NewYear},     {L"春节", LyricEggFestival::SpringFestival},
        {L"除夕", LyricEggFestival::SpringFestival}, {L"清明", LyricEggFestival::Qingming},
        {L"劳动", LyricEggFestival::LabourDay},   {L"端午", LyricEggFestival::DragonBoat},
        {L"中秋", LyricEggFestival::MidAutumn},   {L"国庆", LyricEggFestival::NationalDay},
    };
    for (const auto& entry : entries)
        if (name.find(entry.keyword) != std::wstring::npos)
            return entry.festival;
    return LyricEggFestival::None;
}

bool isHoliday(const HolidayDayInfo& day) {
    return day.type == static_cast<int>(IdleDayType::Holiday);
}

} // namespace

LyricEggFestival festivalOn(const std::vector<HolidayDayInfo>& days, const std::string& date) {
    const auto found = std::lower_bound(
        days.begin(), days.end(), date,
        [](const HolidayDayInfo& day, const std::string& value) { return day.date < value; });
    if (found == days.end() || found->date != date || !isHoliday(*found))
        return LyricEggFestival::None;
    if (const auto festival = festivalNamed(found->name); festival != LyricEggFestival::None)
        return festival;
    for (auto it = found; it != days.begin() && isHoliday(*std::prev(it));) {
        --it;
        if (const auto festival = festivalNamed(it->name); festival != LyricEggFestival::None)
            return festival;
    }
    for (auto it = std::next(found); it != days.end() && isHoliday(*it); ++it)
        if (const auto festival = festivalNamed(it->name); festival != LyricEggFestival::None)
            return festival;
    return LyricEggFestival::None;
}

} // namespace holiday_festival
