#pragma once
#include <cstddef>
namespace settings_ui {
inline constexpr float kModeGridMinH = 196.0f;
inline constexpr float kModeGridGap = 8.0f;
inline constexpr float kModeGridCardH = 56.0f;
inline constexpr float kSpectrumStyleCardH = 96.0f;
inline constexpr float kSpectrumStyleCardGap = 8.0f;
inline constexpr float kInterludeStyleCardH = 90.0f;
inline constexpr float kInterludeStyleCardGap = 8.0f;
inline constexpr float kInterludeStyleRowH = 186.0f;
inline constexpr float kCoverEffectCardGap = 8.0f;
inline constexpr float kCoverEffectRowH = 284.0f;
inline constexpr float kSongToastPositionCardGap = 8.0f;
inline constexpr float kSongToastPositionRowH = 244.0f;
inline constexpr float kHoverControlStyleRowH = 292.0f;
inline constexpr float kSliderValueW = 62.0f;
inline constexpr float kSliderValueGap = 10.0f;
inline constexpr float kSliderSuffixW = 16.0f;
inline constexpr float kIdleAppItemH = 52.0f;
inline constexpr float kIdleAppsBaseH = 128.0f;
inline constexpr float kIdleAppsListTop = 76.0f;
inline constexpr float kCacheProtectedGap = 14.0f;
inline constexpr float kIdleAppInfoRightInset = 144.0f;
inline constexpr float kIdleAppNamesToggleW = 40.0f;
inline constexpr float kIdleAppNamesToggleLabelW = 112.0f;
inline constexpr float kIdleAppNamesToggleGap = 8.0f;
inline constexpr float kIdleQuoteBackgroundCardH = 112.0f;
inline constexpr float kIdleQuoteBackgroundCardGap = 8.0f;
inline constexpr float kIdleQuoteBackgroundRowH = 324.0f;
inline constexpr float kInfoPanelTopGap = 10.0f;
inline constexpr float kInfoPanelPadY = 8.0f;
inline constexpr float kInfoPanelPadX = 12.0f;
inline constexpr float kInfoPanelLineH = 28.0f;
inline constexpr float kInfoPanelBottomPad = 14.0f;
inline constexpr float kInfoPanelLabelW = 136.0f;

inline float infoPanelHeight(size_t lineCount) {
    if (lineCount == 0)
        return 0.0f;
    return kInfoPanelPadY * 2.0f + static_cast<float>(lineCount) * kInfoPanelLineH;
}
} // namespace settings_ui
