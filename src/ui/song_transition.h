#pragma once
#include "model/display_types.h"

// 任务栏与媒体卡片共用的切歌转场参数；样式只决定动画编排，不改变内容排版。
namespace song_transition {
inline constexpr float kZoomFromScale = 0.94f;

constexpr float durationMs(SongTransitionStyle style) {
    switch (style) {
    case SongTransitionStyle::Zoom:
        return 240.0f;
    case SongTransitionStyle::Crossfade:
        return 260.0f;
    case SongTransitionStyle::Wipe:
        return 320.0f;
    case SongTransitionStyle::CoverFlip:
        return 420.0f;
    case SongTransitionStyle::Slide:
        break;
    }
    return 220.0f;
}

// 这些样式需要在绘制新内容前保存上一帧画面，作为覆盖层过渡到新内容。
constexpr bool usesOutgoingFrame(SongTransitionStyle style) {
    return style == SongTransitionStyle::Crossfade || style == SongTransitionStyle::Wipe ||
           style == SongTransitionStyle::CoverFlip;
}
} // namespace song_transition
