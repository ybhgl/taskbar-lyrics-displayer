#include "settings/display_rules.h"
#include "settings/app_settings.h"
#include "ui/lyric_effects.h"

namespace display_rules {
DisplayConstraints resolveConstraints(const AppSettings&, RenderMode mode, bool vertical,
                                      TaskbarViewMode viewMode) {
    vertical = vertical && viewMode != TaskbarViewMode::AppBar;
    return {vertical, mode == RenderMode::Minimal, !vertical && mode == RenderMode::Normal};
}

bool spectrumRequested(const AppSettings& settings, RenderMode mode, bool vertical,
                       TaskbarViewMode viewMode) {
    return settings.spectrumOn_ && viewMode != TaskbarViewMode::Floating &&
           resolveConstraints(settings, mode, vertical, viewMode).spectrumAllowed;
}

bool interludeAudioRequested(const AppSettings& settings, RenderMode mode) {
    return settings.interludeIndicator_ &&
           settings.interludeIndicatorStyle_ == InterludeIndicatorStyle::AudioPulse &&
           mode == RenderMode::Normal;
}

bool resolveLyricConflict(AppSettings& settings, LyricPriority priority) {
    const uint32_t star = lyricEffectBit(LyricEffect::Stardust);
    if (!settings.secondaryLyricEnabled_ || (settings.lyricEffects_ & star) == 0)
        return false;
    if (priority == LyricPriority::Secondary)
        settings.lyricEffects_ &= ~star;
    else
        settings.secondaryLyricEnabled_ = false;
    return true;
}

} // namespace display_rules
