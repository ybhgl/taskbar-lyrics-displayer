#pragma once
#include "model/display_types.h"
struct AppSettings;

namespace display_rules {
constexpr TaskbarViewMode effectiveTaskbarViewMode(TaskbarViewMode configured, bool vertical) {
    if (configured == TaskbarViewMode::Immersive && vertical)
        return TaskbarViewMode::Embedded;
    return configured;
}

// 内嵌与沉浸挂在系统任务栏上；Dock 和悬浮模式脱离任务栏，显示器没有任务栏时仍可承载。
constexpr bool viewModeNeedsTaskbar(TaskbarViewMode mode) {
    return mode == TaskbarViewMode::Embedded || mode == TaskbarViewMode::Immersive;
}

// 内嵌与悬浮模式共用横向的封面、歌曲信息、歌词和悬浮控件排版。
constexpr bool viewModeUsesInlineLayout(TaskbarViewMode mode) {
    return mode == TaskbarViewMode::Embedded || mode == TaskbarViewMode::Floating;
}

// 显示器能否承载内嵌控件与悬浮卡片；沉浸与 Dock 模式使用固定的播放控件，不展开卡片。
// verticalTaskbar 包含显示器没有系统任务栏的情况。
constexpr bool hostUsesInlineLayout(TaskbarViewMode mode, bool verticalTaskbar) {
    return viewModeUsesInlineLayout(effectiveTaskbarViewMode(mode, verticalTaskbar));
}

// 横向内嵌或横向悬浮（竖向胶囊除外）的显示器才能调整内嵌控件的显示方式。
constexpr bool hostUsesHorizontalInlineLayout(TaskbarViewMode mode, FloatingStyle floatingStyle,
                                              bool capsuleVertical, bool verticalTaskbar) {
    if (mode == TaskbarViewMode::Floating)
        return !(floatingStyle == FloatingStyle::Capsule && capsuleVertical);
    return !verticalTaskbar && effectiveTaskbarViewMode(mode, false) == TaskbarViewMode::Embedded;
}

// 仅横向内嵌、横向悬浮胶囊和歌词面板按用户设置对齐；沉浸、Dock、透明歌词条、
// 竖向胶囊与竖向任务栏固定居中。verticalTaskbar 包含显示器没有系统任务栏的情况。
constexpr bool lyricAlignmentEditable(TaskbarViewMode mode, FloatingStyle floatingStyle,
                                      bool capsuleVertical, bool verticalTaskbar) {
    if (mode == TaskbarViewMode::Floating)
        return (floatingStyle == FloatingStyle::Capsule && !capsuleVertical) ||
               floatingStyle == FloatingStyle::LyricPanel;
    return !verticalTaskbar && effectiveTaskbarViewMode(mode, false) == TaskbarViewMode::Embedded;
}

constexpr bool canEditInlineControlDisplayMode(TaskbarViewMode effectiveMode, bool vertical,
                                               bool controlsEnabled, HoverControlStyle style) {
    return viewModeUsesInlineLayout(effectiveMode) && !vertical && controlsEnabled &&
           style == HoverControlStyle::Inline;
}

// 运行环境只产生显示限制，不能据此改写持久化配置。
struct DisplayConstraints {
    bool vertical;
    bool minimal;
    bool spectrumAllowed;
};
DisplayConstraints resolveConstraints(const AppSettings& settings, RenderMode mode, bool vertical,
                                      TaskbarViewMode viewMode);
// 悬浮窗口只承载歌词与歌曲信息，不显示频谱；频谱偏好保留，切回其他模式后恢复。
bool spectrumRequested(const AppSettings& settings, RenderMode mode, bool vertical,
                       TaskbarViewMode viewMode);
// 长间奏指示器选用音量律动时，仅在正常渲染模式下按需复用音频采集；不改变频谱可见性规则。
bool interludeAudioRequested(const AppSettings& settings, RenderMode mode);

// 后一次用户操作决定冲突双方的优先级；这里只修改配置，不发布界面或保存。
enum class LyricPriority { Secondary, Effects };
bool resolveLyricConflict(AppSettings& settings, LyricPriority priority);
} // namespace display_rules
