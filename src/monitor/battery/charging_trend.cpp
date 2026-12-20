#include "monitor/battery/charging_trend.h"

#include <algorithm>
#include <cstdlib>

namespace system_monitor::battery_hid {

bool ChargingTrend::infer(const std::wstring& id, int capacity, long long nowMs) {
    std::vector<Reading>& history = trend_[id];
    const Reading* prev = history.empty() ? nullptr : &history.back();
    const int step = prev ? std::abs(capacity - prev->capacity) : 0;
    const bool coarse = prev && capacity % 5 == 0 && prev->capacity % 5 == 0;
    if (prev && (nowMs - prev->at > kGapMs || (step > kMaxStep && !coarse)))
        history.clear();
    history.erase(std::remove_if(history.begin(), history.end(),
                                 [&](const Reading& reading) {
                                     return nowMs - reading.at > kWindowMs;
                                 }),
                  history.end());
    history.push_back(Reading{capacity, nowMs});
    if (history.size() < 2)
        return false;
    const int last = history.back().capacity;
    return last - history.front().capacity >= kMinRise &&
           last >= history[history.size() - 2].capacity;
}

void ChargingTrend::clear(const std::wstring& id) { trend_.erase(id); }

void ChargingTrend::clearAll() { trend_.clear(); }

} // namespace system_monitor::battery_hid
