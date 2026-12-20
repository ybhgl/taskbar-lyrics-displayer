#include "ui/card_timing.h"

#include <dwmapi.h>

#include <algorithm>
#include <cmath>

namespace card_timing {

UINT displayRefreshHz(HWND hwnd) {
    DWM_TIMING_INFO info{};
    info.cbSize = sizeof(info);
    if (SUCCEEDED(DwmGetCompositionTimingInfo(hwnd, &info)) &&
        info.rateRefresh.uiDenominator != 0) {
        const double hz = static_cast<double>(info.rateRefresh.uiNumerator) /
                          static_cast<double>(info.rateRefresh.uiDenominator);
        if (hz >= 24.0 && hz <= 360.0)
            return static_cast<UINT>(std::lround(hz));
    }
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode) &&
        mode.dmDisplayFrequency >= 24 && mode.dmDisplayFrequency <= 360)
        return mode.dmDisplayFrequency;
    return 60;
}

UINT maxFrameRateHz(int renderMode, UINT displayHz) {
    const UINT hz = displayHz ? displayHz : 60;
    switch (static_cast<RenderMode>(renderMode)) {
    case RenderMode::Low:
        return std::min<UINT>(hz, 30);
    case RenderMode::Stopped:
        return std::min<UINT>(hz, 30);
    case RenderMode::Minimal:
        return std::min<UINT>(hz, 60);
    case RenderMode::Normal:
    default:
        return hz;
    }
}

UINT frameIntervalMs(HWND hwnd, int renderMode) {
    const UINT hz = maxFrameRateHz(renderMode, displayRefreshHz(hwnd));
    const UINT interval = static_cast<UINT>(std::lround(1000.0 / static_cast<double>(std::max<UINT>(1, hz))));
    return std::clamp<UINT>(interval, 4, 33);
}

} // namespace card_timing
