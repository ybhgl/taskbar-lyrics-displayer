#pragma once
#include "lyric/lyric_types.h"
#include "ui/taskbar/marquee.h"
#include <windows.h>
#include <utility>
#include <vector>

struct TextScrollInput {
    ULONGLONG now{};
    bool animations{}, wasTransitioning{}, hold{}, vertical{}, showControls{};
    bool playing{}, idle{}, karaoke{}, songInfoVisible{}, showInlineControls{}, areaValid{};
    float area{}, infoWidth{}, titleWidth{}, artistWidth{}, lyricWidth{}, secondaryWidth{};
    float verticalExtent{}, verticalSecondaryExtent{}, karaokeProgress{};
};

// 保留各文本独立的惯性跑马灯状态与一次性文案计数；几何只从本帧输入读取。
class TextScroll {
public:
    void advance(const TextScrollInput& input);
    void setLineTiming(const std::vector<LyricLine>& lines, int line, float extent, float gap);
    void resetClock() { lastTickMs_ = 0; }
    void resetTitle() { titleMarquee_.reset(); }
    void resetArtist() { artistMarquee_.reset(); }
    void resetLyric() {
        lyricMarquee_.reset();
        karaokeOffset_ = 0.0f;
    }
    void resetSecondary() { secondaryMarquee_.reset(); }
    float title() const { return titleMarquee_.offset(); }
    float artist() const { return artistMarquee_.offset(); }
    float lyric() const { return lyricUsingKaraoke_ ? karaokeOffset_ : lyricMarquee_.offset(); }
    float secondary() const { return secondaryMarquee_.offset(); }
    bool titleDualCopy() const { return titleMarquee_.dualCopy(); }
    bool artistDualCopy() const { return artistMarquee_.dualCopy(); }
    bool lyricDualCopy() const { return !lyricUsingKaraoke_ && lyricMarquee_.dualCopy(); }
    bool secondaryDualCopy() const { return secondaryMarquee_.dualCopy(); }
    bool animating() const { return scrollAnimating_; }
    bool oneShot() const { return statusTextOneShot_; }
    void setOneShot(bool enabled, ULONGLONG now) {
        statusTextOneShot_ = enabled;
        statusTextOneShotStartMs_ = enabled ? now : 0;
        statusTextOneShotRounds_ = 0;
    }
    bool consumeCompleted() { return std::exchange(statusTextCycleCallbackPending_, false); }

private:
    taskbar_detail::MarqueeState titleMarquee_;
    taskbar_detail::MarqueeState artistMarquee_;
    taskbar_detail::MarqueeState lyricMarquee_;
    taskbar_detail::MarqueeState secondaryMarquee_;
    float karaokeOffset_ = 0.0f;
    bool lyricUsingKaraoke_ = false;
    float lyricLineDurationSec_ = 0.0f;
    ULONGLONG lastTickMs_ = 0;
    bool scrollAnimating_ = false;
    bool statusTextOneShot_ = false;
    ULONGLONG statusTextOneShotStartMs_ = 0;
    int statusTextOneShotRounds_ = 0;
    bool statusTextCycleCallbackPending_ = false;
};
