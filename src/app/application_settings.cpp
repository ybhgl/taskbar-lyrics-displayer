#include "app/application_internal.h"
#include "diagnostics/self_healing.h"
#include "graphics/composition_renderer.h"
#include "plugins/kugou/kugou_timeline_protocol.h"
#include "idle/holiday_festival.h"
#include "media/player_source.h"
#include "settings/display_rules.h"
#include "ui/font_style.h"
#include "ui/resource_format.h"
#include <algorithm>
#include <cwchar>
#include <ctime>

namespace lyrics_app {
void App::enforceSecondaryLyricConstraint() {
    if (display_rules::resolveLyricConflict(settings_, display_rules::LyricPriority::Secondary))
        logSettingInt(L"lyric-effects", static_cast<int>(settings_.lyricEffects_));
}

void App::commitAppearanceSettings() {
    publishTaskbarAppearance();
    refreshSettingsDialog(true);
    saveSettings();
}

void App::logSettingBool(const wchar_t* name, bool value) {
    runtime_log::writef(L"[action][setting] %s=%s", name, value ? L"on" : L"off");
}

void App::logSettingInt(const wchar_t* name, int value) {
    runtime_log::writef(L"[action][setting] %s=%d", name, value);
}

void App::applySongInfoVisible(bool on) {
    if (!editingMonitorScope().songInfoEditable)
        return;
    settings_.songInfoVisible_ = on;
    logSettingBool(L"song-info-visible", on);
    commitAppearanceSettings();
}

void App::applySongInfoContent(int content) {
    if (!editingMonitorScope().songInfoEditable)
        return;
    const int normalized = std::clamp(content, 0, 2);
    settings_.songInfoContent_ = static_cast<SongInfoContent>(normalized);
    logSettingInt(L"song-info-content", normalized);
    commitAppearanceSettings();
}

void App::applySongInfoPosition(int position) {
    if (!editingMonitorScope().songInfoPositionEditable)
        return;
    const int normalized = std::clamp(position, 0, 1);
    settings_.songInfoPosition_ = static_cast<SongInfoPosition>(normalized);
    logSettingInt(L"song-info-position", normalized);
    commitAppearanceSettings();
}

void App::applySongInfoAlignment(int alignment) {
    if (!editingMonitorScope().songInfoAlignmentEditable)
        return;
    const int normalized = std::clamp(alignment, 0, 3);
    settings_.songInfoAlignment_ = static_cast<SongInfoAlignment>(normalized);
    logSettingInt(L"song-info-alignment", normalized);
    commitAppearanceSettings();
}

void App::applyAlbumCoverVisible(bool on) {
    if (!editingMonitorScope().songInfoEditable)
        return;
    settings_.albumCoverVisible_ = on;
    logSettingBool(L"album-cover-visible", on);
    commitAppearanceSettings();
}

void App::applyPlatformIconVisible(bool on) {
    if (!editingMonitorScope().songInfoEditable)
        return;
    settings_.platformIconVisible_ = on;
    logSettingBool(L"platform-icon-visible", on);
    commitAppearanceSettings();
}

void App::applyPauseHideLyrics(bool on) {
    if (!editingMonitorScope().pauseContentEditable)
        return;
    settings_.pauseHideLyrics_ = on;
    logSettingBool(L"pause-hide-lyrics", on);
    commitAppearanceSettings();
}

void App::applyPauseHideCover(bool on) {
    if (!editingMonitorScope().pauseContentEditable)
        return;
    settings_.pauseHideCover_ = on;
    logSettingBool(L"pause-hide-cover", on);
    commitAppearanceSettings();
}

void App::applyPauseHideSongInfo(bool on) {
    if (!editingMonitorScope().pauseContentEditable)
        return;
    settings_.pauseHideSongInfo_ = on;
    logSettingBool(L"pause-hide-song-info", on);
    commitAppearanceSettings();
}

void App::applyCoverEffect(AlbumCoverEffect effect) {
    if (!editingMonitorScope().songInfoEditable)
        return;
    settings_.albumCoverEffect_ = effect;
    logSettingInt(L"album-cover-effect", static_cast<int>(effect));
    commitAppearanceSettings();
}

App::EditingMonitorScope App::editingMonitorScope() const {
    EditingMonitorScope scope;
    const auto displays = enumerateTaskbarDisplays();
    const std::wstring editingId = resolveEditingMonitorDeviceName(displays);
    const auto editingDisplayIt =
        std::find_if(displays.begin(), displays.end(),
                     [&](const auto& item) { return item.deviceName == editingId; });
    const bool editingPrimary =
        editingDisplayIt != displays.end() ? editingDisplayIt->primary : true;
    scope.profile = editingDisplayIt != displays.end() ? monitorSettingsForDisplay(*editingDisplayIt)
                                                       : monitorSettingsForDevice(editingId);
    scope.host = findHostForMonitor(editingId);
    scope.hasTaskbar =
        editingDisplayIt != displays.end() ? (editingDisplayIt->taskbarWindow != nullptr) : true;
    scope.vertical =
        scope.host ? scope.host->isVerticalSystemTaskbar()
                   : (editingDisplayIt != displays.end()
                          ? (editingDisplayIt->taskbarWindow && !editingDisplayIt->horizontalTaskbar)
                          : taskbarVertical_);
    if (displays.size() > 1) {
        for (const auto& display : displays) {
            if (display.deviceName == editingId)
                continue;
            const auto profile = monitorSettingsForDisplay(display);
            if (profile.enabled &&
                (!display_rules::viewModeNeedsTaskbar(profile.viewMode) ||
                 display.taskbarWindow != nullptr))
                ++scope.otherEnabledCount;
        }
    }
    scope.multiMonitor = displays.size() > 1;
    scope.enabled = !scope.multiMonitor || scope.profile.enabled ||
                    (scope.otherEnabledCount == 0 && editingPrimary);
    const bool verticalOrNoTaskbar = scope.vertical || !scope.hasTaskbar;
    const auto& floating = scope.profile.floating;
    const TaskbarViewMode mode = scope.profile.viewMode;
    const bool floatingMode = mode == TaskbarViewMode::Floating;
    const bool floatingBar = floatingMode && floating.style == FloatingStyle::LyricBar;
    const bool floatingPanel = floatingMode && floating.style == FloatingStyle::LyricPanel;
    scope.floatingCapsule = floatingMode && floating.style == FloatingStyle::Capsule;
    // 与有效外观一致：悬浮窗口只有竖向胶囊竖排，其余模式按系统任务栏方向，Dock 始终横排。
    scope.layoutVertical = floatingMode ? scope.floatingCapsule && floating.capsuleVertical
                                        : scope.vertical && mode != TaskbarViewMode::AppBar;
    scope.compact = scope.host && scope.host->isCompactTaskbar();
    scope.inlineLayout =
        scope.enabled &&
        display_rules::hostUsesInlineLayout(mode, verticalOrNoTaskbar);
    // 快捷启动的应用列表同时供悬浮卡片与 Dock 的快捷应用按钮使用；沉浸模式两者都不显示。
    scope.quickStartEditable =
        scope.inlineLayout || (scope.enabled && mode == TaskbarViewMode::AppBar);
    scope.horizontalInline =
        scope.enabled && display_rules::hostUsesHorizontalInlineLayout(
                             mode, floating.style, floating.capsuleVertical,
                             verticalOrNoTaskbar) &&
        !floatingPanel;
    // 歌词面板只承载内嵌控件且由面板自身开关控制，不使用媒体控件页的播放控件设置。
    scope.hoverControlsEditable = scope.inlineLayout && !floatingPanel;
    scope.alignmentEditable =
        scope.enabled && display_rules::lyricAlignmentEditable(mode, floating.style,
                                                               floating.capsuleVertical,
                                                               verticalOrNoTaskbar);
    scope.songInfoEditable = scope.enabled && !floatingBar;
    // 悬浮窗口固定按分栏显示；竖排布局（竖向任务栏、竖向胶囊）的歌曲信息不使用对齐设置。
    scope.songInfoPositionEditable = scope.songInfoEditable && !floatingMode;
    scope.songInfoAlignmentEditable = scope.songInfoEditable && !scope.layoutVertical;
    scope.pauseContentEditable =
        scope.enabled && mode == TaskbarViewMode::Embedded && scope.hasTaskbar;
    // 与宿主一致：小任务栏退回分栏，不算歌词上方。竖向任务栏宽度不足的退回由宿主运行期判定。
    scope.songInfoAbove = scope.songInfoPositionEditable && settings_.songInfoVisible_ &&
                          settings_.songInfoPosition_ == SongInfoPosition::AboveLyrics &&
                          !scope.compact;
    scope.doubleLineEditable =
        scope.enabled && !scope.layoutVertical && !floatingPanel && !scope.compact &&
        !scope.songInfoAbove;
    scope.idleQuoteAlignmentEditable =
        scope.enabled && !scope.layoutVertical && !floatingBar && !floatingPanel;
    scope.easterEggsAvailable = scope.enabled && !scope.layoutVertical && !scope.compact &&
                                !scope.floatingCapsule && !floatingPanel;
    // 悬浮窗口本身不做切歌动画，只有展开的媒体卡片播放；歌词面板不展开媒体卡片。
    scope.songTransitionAvailable =
        scope.enabled && (!floatingMode || (!floatingPanel && settings_.hoverPlaybackControls_ &&
                                            settings_.hoverControlStyle_ == HoverControlStyle::Popup));
    scope.spectrumAvailable = scope.enabled && !floatingMode &&
                              !(scope.vertical && mode != TaskbarViewMode::AppBar);
    return scope;
}

bool App::editingMonitorAllowsSpectrum() const {
    return editingMonitorScope().spectrumAvailable;
}

void App::applySpectrumOn(bool on) {
    if (!editingMonitorAllowsSpectrum())
        return;
    settings_.spectrumOn_ = on;
    if (settings_.spectrumOn_)
        taskbarSpectrumSuppressedForNoSpace_ = false;
    syncSpectrumWithMode();
    logSettingBool(L"spectrum", settings_.spectrumOn_);
    saveSettings();
}

void App::applySpectrumStyle(int style) {
    if (!editingMonitorAllowsSpectrum())
        return;
    settings_.spectrumStyle_ = static_cast<SpectrumStyle>(std::clamp(style, 0, 4));
    publishTaskbarAppearance();
    tryRestoreSpectrumAfterNoSpace();
    logSettingInt(L"spectrum-style", spectrumStyleIndex(settings_.spectrumStyle_));
    saveSettings();
}

void App::applySpectrumColorMode(int mode) {
    if (!editingMonitorAllowsSpectrum())
        return;
    const int normalizedMode = std::clamp(mode, 0, 2);
    settings_.spectrumCustomColor_ = normalizedMode == 2;
    settings_.spectrumFollowAlbum_ = normalizedMode == 1;
    logSettingInt(L"spectrum-color-mode", normalizedMode);
    commitAppearanceSettings();
}

void App::applySpectrumColor(COLORREF color) {
    if (!editingMonitorAllowsSpectrum())
        return;
    settings_.spectrumColor_ = color;
    settings_.spectrumCustomColor_ = true;
    settings_.spectrumFollowAlbum_ = false;
    runtime_log::writef(L"[action][setting] spectrum-color=#%02X%02X%02X", GetRValue(color),
                        GetGValue(color), GetBValue(color));
    commitAppearanceSettings();
}

void App::applySpectrumGradient(bool on) {
    if (!editingMonitorAllowsSpectrum())
        return;
    settings_.spectrumGradient_ = on;
    logSettingBool(L"spectrum-gradient", settings_.spectrumGradient_);
    commitAppearanceSettings();
}

void App::applySpectrumEffect(int effect, bool on) {
    if (effect < 0 || effect >= kSpectrumEffectCount)
        return;
    if (!editingMonitorAllowsSpectrum())
        return;
    const uint32_t bit = spectrumEffectBit(kSpectrumEffects[effect]);
    if (on)
        settings_.spectrumEffects_ |= bit;
    else
        settings_.spectrumEffects_ &= ~bit;
    logSettingInt(L"spectrum-effects", static_cast<int>(settings_.spectrumEffects_));
    commitAppearanceSettings();
}

void App::applyLyricEffect(int effect, bool on) {
    if (effect < 0 || effect >= kLyricEffectCount || lyricEffectRetired(effect))
        return;
    // 星尘跟唱需要歌词下方的空间：当前配置的显示器为胶囊或小任务栏时不调整。
    if (effect == static_cast<int>(LyricEffect::Stardust)) {
        const EditingMonitorScope scope = editingMonitorScope();
        if (scope.floatingCapsule || scope.compact || scope.songInfoAbove)
            return;
    }
    settings_.lyricEffects_ = withLyricEffect(settings_.lyricEffects_,
                                             static_cast<LyricEffect>(effect), on);
    const bool secondaryClosed =
        on && effect == static_cast<int>(LyricEffect::Stardust) &&
        display_rules::resolveLyricConflict(settings_, display_rules::LyricPriority::Effects);
    if (secondaryClosed)
        logSettingBool(L"secondary-lyrics", false);
    logSettingInt(L"lyric-effects", static_cast<int>(settings_.lyricEffects_));
    commitAppearanceSettings();
    // 冲突规则连带关闭了辅助歌词：取消不再需要的在途 AI 辅助歌词请求。
    if (secondaryClosed)
        syncAiSecondary();
}

void App::applySpectrumBackground(bool on) {
    if (!editingMonitorAllowsSpectrum())
        return;
    settings_.spectrumBackground_ = on;
    logSettingBool(L"spectrum-background", settings_.spectrumBackground_);
    commitAppearanceSettings();
}

void App::applySpectrumOpacity(int percent) {
    settings_.spectrumOpacity_ = std::clamp(percent, 0, 100);
    publishTaskbarAppearance();
    scheduleSliderSettingsSave(spectrumOpacityLogPending_);
}

void App::applyProgressBackground(bool on) {
    if (!editingMonitorScope().inlineLayout)
        return;
    settings_.progressBackground_ = on;
    logSettingBool(L"progress-background", on);
    commitAppearanceSettings();
}

void App::applyProgressBackgroundOpacity(int percent) {
    settings_.progressBackgroundOpacity_ = std::clamp(percent, 0, 100);
    publishTaskbarAppearance();
    scheduleSliderSettingsSave(progressBackgroundOpacityLogPending_);
}

void App::applyTaskbarBackground(int mode) {
    const int clamped = std::clamp(mode, 0, static_cast<int>(TaskbarBackground::AlbumGlow));
    // 沉浸与 Dock 模式只绘制动态凝光，封面模糊与纯色需要内嵌或悬浮模式的显示器。
    const EditingMonitorScope scope = editingMonitorScope();
    const bool contentOnly = clamped == static_cast<int>(TaskbarBackground::CoverBlur) ||
                             clamped == static_cast<int>(TaskbarBackground::Solid);
    if (!scope.enabled || (contentOnly && !scope.inlineLayout))
        return;
    settings_.taskbarBackground_ = clamped;
    logSettingInt(L"taskbar-background", settings_.taskbarBackground_);
    commitAppearanceSettings();
}

void App::applyCoverBackgroundOpacity(int percent) {
    settings_.coverBackgroundOpacity_ = std::clamp(percent, 0, 100);
    publishTaskbarAppearance();
    scheduleSliderSettingsSave(coverBackgroundOpacityLogPending_);
}

void App::applyTaskbarViewModeForMonitor(const std::wstring& deviceName, int mode) {
    mode = std::clamp(mode, 0, 3);
    const auto displays = enumerateTaskbarDisplays();
    const std::wstring targetId =
        deviceName.empty() ? resolveEditingMonitorDeviceName(displays) : deviceName;
    // 内嵌与沉浸依附系统任务栏，目标显示器未开启任务栏时拒绝写入（菜单与设置页共用此入口）。
    const auto target = std::find_if(displays.begin(), displays.end(),
                                     [&](const TaskbarDisplayInfo& display) {
                                         return display.deviceName == targetId;
                                     });
    if (display_rules::viewModeNeedsTaskbar(static_cast<TaskbarViewMode>(mode)) &&
        target != displays.end() && !target->taskbarWindow) {
        refreshSettingsDialog(true);
        return;
    }
    if (!updateMonitorSettings(targetId, [mode](MonitorTaskbarSettings& profile) {
            profile.viewMode = static_cast<TaskbarViewMode>(mode);
        })) {
        settings_.taskbarViewMode_ = static_cast<TaskbarViewMode>(mode);
    }
    if (taskbarHost || taskbarPendingDisplayRebuild_) {
        cancelMissingMonitorCheck();
        publishTaskbarAppearance();
        syncTaskbarView(monitor.snapshot());
        if (taskbarHost) {
            syncTaskbarOrientation();
            applyEffectiveTaskbarSettings();
            // 悬浮模式不显示频谱，且可能不受全屏自动切换影响；模式变化后重新推导。
            syncSpectrumWithMode();
            if (fullscreenRenderModeActive_)
                syncFullscreenRenderMode(true);
            publishPresentationFrame(monitor.snapshot(), {.lyricsChanged = true});
        }
    }
    logSettingInt(L"taskbar-view-mode", mode);
    saveSettings();
    refreshSettingsDialog(true);
}

void App::applyTaskbarViewMode(int mode) {
    const auto displays = enumerateTaskbarDisplays();
    applyTaskbarViewModeForMonitor(resolveEditingMonitorDeviceName(displays), mode);
}

void App::applySongTransitionEnabled(bool on) {
    if (!editingMonitorScope().songTransitionAvailable)
        return;
    settings_.songTransitionEnabled_ = on;
    logSettingBool(L"song-transition", on);
    commitAppearanceSettings();
}

void App::applySongTransitionStyle(int style) {
    if (!editingMonitorScope().songTransitionAvailable)
        return;
    const int clamped =
        std::clamp(style, 0, static_cast<int>(SongTransitionStyle::CoverFlip));
    settings_.songTransitionStyle_ = static_cast<SongTransitionStyle>(clamped);
    logSettingInt(L"song-transition-style", clamped);
    commitAppearanceSettings();
}

void App::applyAppBarEdgeForMonitor(const std::wstring& deviceName, int edge) {
    const AppBarEdge targetEdge = edge == 1 ? AppBarEdge::Bottom : AppBarEdge::Top;
    const auto displays = enumerateTaskbarDisplays();
    const std::wstring targetId =
        deviceName.empty() ? resolveEditingMonitorDeviceName(displays) : deviceName;
    if (!updateMonitorSettings(targetId, [targetEdge](MonitorTaskbarSettings& profile) {
            profile.appBarEdge = targetEdge;
        })) {
        settings_.appBarEdge_ = targetEdge;
    }
    if (TaskbarHost* host = findHostForMonitor(targetId))
        host->setAppBarEdge(targetEdge);
    logSettingInt(L"appbar-edge", targetEdge == AppBarEdge::Bottom ? 1 : 0);
    saveSettings();
    refreshSettingsDialog(true);
}

void App::applyAppBarEdge(int edge) {
    const auto displays = enumerateTaskbarDisplays();
    applyAppBarEdgeForMonitor(resolveEditingMonitorDeviceName(displays), edge);
}

void App::updateFloatingLayoutForMonitor(const std::wstring& deviceName,
                                         const std::function<void(FloatingLayout&)>& mutator,
                                         const wchar_t* logName, int logValue, bool continuous) {
    const auto displays = enumerateTaskbarDisplays();
    const std::wstring targetId =
        deviceName.empty() ? resolveEditingMonitorDeviceName(displays) : deviceName;
    const MonitorTaskbarSettings before = monitorSettingsForDevice(targetId);
    FloatingLayout next = before.floating;
    mutator(next);
    if (next == before.floating)
        return;
    if (!updateMonitorSettings(targetId,
                               [&next](MonitorTaskbarSettings& profile) { profile.floating = next; }))
        return;
    if (TaskbarHost* host = findHostForMonitor(targetId))
        host->applyAppearance(appearanceForHost(host));
    if (next.style != before.floating.style ||
        next.capsuleVertical != before.floating.capsuleVertical)
        syncTaskbarOrientation();
    if (next.style != before.floating.style)
        syncAiSongAnalysis();
    if (next.ignoreFullscreenRenderMode != before.floating.ignoreFullscreenRenderMode)
        syncFullscreenRenderMode(true);
    if (continuous) {
        // 滑块拖动期间连续触发：只更新宿主，日志与保存合并到防抖定时器。
        floatingSliderLogPending_ = true;
        backgroundBlurSettingsSavePending_ = true;
        if (!trayHwnd || SetTimer(trayHwnd, kTimerBackgroundSettingsSave,
                                  kBackgroundSettingsSaveDebounceMs, nullptr) == 0)
            flushBackgroundBlurSettingsSave();
        return;
    }
    logSettingInt(logName, logValue);
    saveSettings();
    refreshSettingsDialog(true);
}

void App::applyFloatingStyle(const std::wstring& deviceName, int style) {
    const FloatingStyle target = style == 1   ? FloatingStyle::Capsule
                                 : style == 2 ? FloatingStyle::LyricPanel
                                              : FloatingStyle::LyricBar;
    updateFloatingLayoutForMonitor(
        deviceName, [target](FloatingLayout& layout) { layout.style = target; }, L"floating-style",
        static_cast<int>(target));
}

void App::applyFloatingCapsuleAutoHide(const std::wstring& deviceName, bool on) {
    updateFloatingLayoutForMonitor(
        deviceName, [on](FloatingLayout& layout) { layout.capsuleAutoHide = on; },
        L"floating-capsule-auto-collapse", on ? 1 : 0);
}

void App::applyFloatingCapsuleVertical(const std::wstring& deviceName, bool vertical) {
    updateFloatingLayoutForMonitor(
        deviceName, [vertical](FloatingLayout& layout) { layout.capsuleVertical = vertical; },
        L"floating-capsule-vertical", vertical ? 1 : 0);
}

void App::applyFloatingInvertBackground(const std::wstring& deviceName, bool on) {
    updateFloatingLayoutForMonitor(
        deviceName, [on](FloatingLayout& layout) { layout.invertBackground = on; },
        L"floating-invert-background", on ? 1 : 0);
}

void App::applyFloatingTopmost(const std::wstring& deviceName, bool on) {
    updateFloatingLayoutForMonitor(
        deviceName, [on](FloatingLayout& layout) { layout.topmost = on; }, L"floating-topmost",
        on ? 1 : 0);
}

void App::applyFloatingIgnoreFullscreen(const std::wstring& deviceName, bool on) {
    updateFloatingLayoutForMonitor(
        deviceName, [on](FloatingLayout& layout) { layout.ignoreFullscreenRenderMode = on; },
        L"floating-ignore-fullscreen", on ? 1 : 0);
}

void App::applyFloatingBarScale(int percent) {
    const int value = std::clamp(percent, kFloatingBarScaleMin, kFloatingBarScaleMax);
    updateFloatingLayoutForMonitor(
        {}, [value](FloatingLayout& layout) { layout.barScalePercent = value; },
        L"floating-bar-scale", value, true);
}

void App::applyFloatingBarSecondaryScale(int percent) {
    const int value =
        std::clamp(percent, kFloatingBarSecondaryScaleMin, kFloatingBarSecondaryScaleMax);
    updateFloatingLayoutForMonitor(
        {}, [value](FloatingLayout& layout) { layout.barSecondaryScalePercent = value; },
        L"floating-bar-secondary-scale", value, true);
}

void App::applyFloatingBarSecondaryEffects(bool on) {
    updateFloatingLayoutForMonitor(
        {}, [on](FloatingLayout& layout) { layout.barSecondaryEffects = on; },
        L"floating-bar-secondary-effects", on ? 1 : 0);
}

void App::applyFloatingPanelScale(int percent) {
    const int value = std::clamp(percent, kFloatingPanelScaleMin, kFloatingPanelScaleMax);
    updateFloatingLayoutForMonitor(
        {}, [value](FloatingLayout& layout) { layout.panelScalePercent = value; },
        L"floating-panel-scale", value, true);
}

void App::applyFloatingPanelLines(int lines) {
    const int value = std::clamp(lines, kFloatingPanelLinesMin, kFloatingPanelLinesMax);
    updateFloatingLayoutForMonitor(
        {}, [value](FloatingLayout& layout) { layout.panelVisibleLines = value; },
        L"floating-panel-lines", value, true);
}

void App::applyFloatingPanelPitch(int degrees) {
    const int value = std::clamp(degrees, -kFloatingPanelTiltMax, kFloatingPanelTiltMax);
    updateFloatingLayoutForMonitor(
        {}, [value](FloatingLayout& layout) { layout.panelPitch = value; },
        L"floating-panel-pitch", value, true);
}

void App::applyFloatingPanelYaw(int degrees) {
    const int value = std::clamp(degrees, -kFloatingPanelTiltMax, kFloatingPanelTiltMax);
    updateFloatingLayoutForMonitor(
        {}, [value](FloatingLayout& layout) { layout.panelYaw = value; }, L"floating-panel-yaw",
        value, true);
}

void App::applyFloatingPanelTiltPreset(int preset) {
    if (preset < 0 || static_cast<size_t>(preset) >= kFloatingPanelTiltPresets.size())
        return;
    const FloatingPanelTiltPreset tilt = kFloatingPanelTiltPresets[static_cast<size_t>(preset)];
    updateFloatingLayoutForMonitor(
        {},
        [tilt](FloatingLayout& layout) {
            layout.panelPitch = tilt.pitch;
            layout.panelYaw = tilt.yaw;
        },
        L"floating-panel-tilt-preset", preset);
}

void App::applyFloatingPanelArrangement(int arrangement) {
    const FloatingPanelArrangement target =
        arrangement == 1 ? FloatingPanelArrangement::Fan : FloatingPanelArrangement::Parallel;
    updateFloatingLayoutForMonitor(
        {}, [target](FloatingLayout& layout) { layout.panelArrangement = target; },
        L"floating-panel-arrangement", static_cast<int>(target));
}

void App::applyFloatingPanelControls(bool on) {
    updateFloatingLayoutForMonitor(
        {}, [on](FloatingLayout& layout) { layout.panelControls = on; },
        L"floating-panel-controls", on ? 1 : 0);
}

void App::applyFloatingPanelFanCurvature(int percent) {
    const int value =
        std::clamp(percent, kFloatingPanelFanCurvatureMin, kFloatingPanelFanCurvatureMax);
    updateFloatingLayoutForMonitor(
        {}, [value](FloatingLayout& layout) { layout.panelFanCurvature = value; },
        L"floating-panel-fan-curvature", value, true);
}

void App::applyFloatingPanelDepthBlur(bool on) {
    updateFloatingLayoutForMonitor(
        {}, [on](FloatingLayout& layout) { layout.panelDepthBlur = on; },
        L"floating-panel-depth-blur", on ? 1 : 0);
}

void App::applyFloatingPanelDepthBlurStrength(int percent) {
    const int value =
        std::clamp(percent, kFloatingPanelDepthBlurMin, kFloatingPanelDepthBlurMax);
    updateFloatingLayoutForMonitor(
        {}, [value](FloatingLayout& layout) { layout.panelDepthBlurStrength = value; },
        L"floating-panel-depth-blur-strength", value, true);
}

void App::applyEmbeddedLength(int percent) {
    const auto displays = enumerateTaskbarDisplays();
    const std::wstring targetId = resolveEditingMonitorDeviceName(displays);
    const TaskbarHost* host = findHostForMonitor(targetId);
    const auto display =
        std::find_if(displays.begin(), displays.end(),
                     [&](const auto& item) { return item.deviceName == targetId; });
    // 与设置页显示的滑块一致：以该显示器系统任务栏的方向决定写入宽度还是高度。
    const bool vertical =
        host ? host->isVerticalSystemTaskbar()
             : (display != displays.end() ? display->taskbarWindow && !display->horizontalTaskbar
                                          : taskbarVertical_);
    const int value =
        vertical ? std::clamp(percent, kEmbeddedVerticalLengthPercentMin,
                              kEmbeddedVerticalLengthPercentMax)
                 : std::clamp(percent, kEmbeddedWidthPercentMin, kEmbeddedWidthPercentMax);
    if (!updateMonitorSettings(targetId, [vertical, value](MonitorTaskbarSettings& profile) {
            (vertical ? profile.embeddedVerticalLengthPercent : profile.embeddedWidthPercent) =
                value;
        }))
        return;
    if (TaskbarHost* target = findHostForMonitor(targetId))
        target->applyAppearance(appearanceForHost(target));
    embeddedLengthLogPending_ = true;
    backgroundBlurSettingsSavePending_ = true;
    if (!trayHwnd || SetTimer(trayHwnd, kTimerBackgroundSettingsSave,
                              kBackgroundSettingsSaveDebounceMs, nullptr) == 0)
        flushBackgroundBlurSettingsSave();
}

// 各样式的默认背景不同，滑块只调整当前所选样式的值。
void App::applyFloatingBackgroundOpacity(int percent) {
    const int value = std::clamp(percent, 0, 100);
    updateFloatingLayoutForMonitor(
        {},
        [value](FloatingLayout& layout) {
            if (layout.style == FloatingStyle::Capsule)
                layout.capsuleBackgroundOpacity = value;
            else if (layout.style == FloatingStyle::LyricPanel)
                layout.panelBackgroundOpacity = value;
            else
                layout.barBackgroundOpacity = value;
        },
        L"floating-background-opacity", value, true);
}

void App::applyFloatingLocked(const std::wstring& deviceName, bool on) {
    updateFloatingLayoutForMonitor(
        deviceName, [on](FloatingLayout& layout) { layout.locked = on; }, L"floating-locked",
        on ? 1 : 0);
}

void App::onFloatingLayoutDragged(TaskbarHost* host, const FloatingLayout& layout) {
    const std::wstring deviceName = host->monitorDeviceName();
    if (!updateMonitorSettings(deviceName, [&layout](MonitorTaskbarSettings& profile) {
            profile.floating.barCenterX = layout.barCenterX;
            profile.floating.barCenterY = layout.barCenterY;
            profile.floating.capsuleCenterX = layout.capsuleCenterX;
            profile.floating.capsuleCenterY = layout.capsuleCenterY;
            profile.floating.panelCenterX = layout.panelCenterX;
            profile.floating.panelCenterY = layout.panelCenterY;
        }))
        return;
    // 拖动期间可能有其他外观更新带着旧位置到达宿主；回写一次合并后的完整偏好。
    host->applyAppearance(appearanceForHost(host));
    const wchar_t* styleName = L"bar";
    double centerX = layout.barCenterX;
    double centerY = layout.barCenterY;
    if (layout.style == FloatingStyle::Capsule) {
        styleName = L"capsule";
        centerX = layout.capsuleCenterX;
        centerY = layout.capsuleCenterY;
    } else if (layout.style == FloatingStyle::LyricPanel) {
        styleName = L"panel";
        centerX = layout.panelCenterX;
        centerY = layout.panelCenterY;
    }
    runtime_log::writef(L"[action][floating] moved monitor=%s style=%s x=%.4f y=%.4f",
                        deviceName.c_str(), styleName, centerX, centerY);
    saveSettings();
    refreshSettingsDialog(true);
}

void App::applyImmersiveBackgroundBlur(int percent) {
    const int nextBlur = std::clamp(percent, 0, 100);
    const auto displays = enumerateTaskbarDisplays();
    const std::wstring targetId = resolveEditingMonitorDeviceName(displays);
    if (monitorSettingsForDevice(targetId).immersiveBackgroundBlur == nextBlur)
        return;
    updateMonitorSettings(targetId, [nextBlur](MonitorTaskbarSettings& profile) {
        profile.immersiveBackgroundBlur = nextBlur;
    });
    publishTaskbarAppearance();
    scheduleBackgroundBlurSettingsSave(true);
    TaskbarHost* host = findHostForMonitor(targetId);
    if (host && !host->backgroundBlurAvailable())
        refreshSettingsDialog(true);
}

void App::applyDockBackgroundBlur(int percent) {
    const int nextBlur = std::clamp(percent, 0, 100);
    const auto displays = enumerateTaskbarDisplays();
    const std::wstring targetId = resolveEditingMonitorDeviceName(displays);
    if (monitorSettingsForDevice(targetId).dockBackgroundBlur == nextBlur)
        return;
    updateMonitorSettings(targetId, [nextBlur](MonitorTaskbarSettings& profile) {
        profile.dockBackgroundBlur = nextBlur;
    });
    publishTaskbarAppearance();
    scheduleBackgroundBlurSettingsSave(false);
    TaskbarHost* host = findHostForMonitor(targetId);
    if (host && !host->backgroundBlurAvailable())
        refreshSettingsDialog(true);
}

void App::scheduleBackgroundBlurSettingsSave(bool immersive) {
    if (immersive)
        immersiveBackgroundBlurLogPending_ = true;
    else
        dockBackgroundBlurLogPending_ = true;
    backgroundBlurSettingsSavePending_ = true;
    if (trayHwnd && SetTimer(trayHwnd, kTimerBackgroundSettingsSave,
                             kBackgroundSettingsSaveDebounceMs, nullptr) != 0)
        return;
    flushBackgroundBlurSettingsSave();
}

// 普通滑块拖动期间只更新内存配置与宿主，日志和保存合并到防抖定时器。
void App::scheduleSliderSettingsSave(bool& logPending) {
    logPending = true;
    backgroundBlurSettingsSavePending_ = true;
    if (trayHwnd && SetTimer(trayHwnd, kTimerBackgroundSettingsSave,
                             kBackgroundSettingsSaveDebounceMs, nullptr) != 0)
        return;
    flushBackgroundBlurSettingsSave();
}

void App::flushBackgroundBlurSettingsSave() {
    if (!backgroundBlurSettingsSavePending_)
        return;
    backgroundBlurSettingsSavePending_ = false;
    if (trayHwnd)
        KillTimer(trayHwnd, kTimerBackgroundSettingsSave);
    const auto displays = enumerateTaskbarDisplays();
    const auto profile = monitorSettingsForDevice(resolveEditingMonitorDeviceName(displays));
    if (immersiveBackgroundBlurLogPending_) {
        immersiveBackgroundBlurLogPending_ = false;
        logSettingInt(L"immersive-background-blur", profile.immersiveBackgroundBlur);
    }
    if (dockBackgroundBlurLogPending_) {
        dockBackgroundBlurLogPending_ = false;
        logSettingInt(L"dock-background-blur", profile.dockBackgroundBlur);
    }
    if (floatingSliderLogPending_) {
        floatingSliderLogPending_ = false;
        logSettingInt(L"floating-bar-scale", profile.floating.barScalePercent);
        logSettingInt(L"floating-bar-secondary-scale", profile.floating.barSecondaryScalePercent);
        logSettingInt(L"floating-bar-opacity", profile.floating.barBackgroundOpacity);
        logSettingInt(L"floating-capsule-opacity", profile.floating.capsuleBackgroundOpacity);
        logSettingInt(L"floating-panel-scale", profile.floating.panelScalePercent);
        logSettingInt(L"floating-panel-lines", profile.floating.panelVisibleLines);
        logSettingInt(L"floating-panel-pitch", profile.floating.panelPitch);
        logSettingInt(L"floating-panel-yaw", profile.floating.panelYaw);
        logSettingInt(L"floating-panel-opacity", profile.floating.panelBackgroundOpacity);
        logSettingInt(L"floating-panel-fan-curvature", profile.floating.panelFanCurvature);
        logSettingInt(L"floating-panel-depth-blur-strength", profile.floating.panelDepthBlurStrength);
    }
    if (embeddedLengthLogPending_) {
        embeddedLengthLogPending_ = false;
        logSettingInt(L"embedded-width-percent", profile.embeddedWidthPercent);
        logSettingInt(L"embedded-vertical-length-percent", profile.embeddedVerticalLengthPercent);
    }
    if (std::exchange(spectrumOpacityLogPending_, false))
        logSettingInt(L"spectrum-opacity", settings_.spectrumOpacity_);
    if (std::exchange(progressBackgroundOpacityLogPending_, false))
        logSettingInt(L"progress-background-opacity", settings_.progressBackgroundOpacity_);
    if (std::exchange(coverBackgroundOpacityLogPending_, false))
        logSettingInt(L"cover-background-opacity", settings_.coverBackgroundOpacity_);
    if (std::exchange(songToastDurationLogPending_, false))
        logSettingInt(L"song-toast-duration", settings_.songToastDurationSec_);
    if (std::exchange(batteryAlertDurationLogPending_, false))
        logSettingInt(L"battery-alert-duration", settings_.batteryAlertDurationSec_);
    saveSettings();
}

void App::applyImmersiveBackgroundAdjustment(int mode) {
    const int nextMode = std::clamp(mode, 0, 1);
    const auto displays = enumerateTaskbarDisplays();
    const std::wstring targetId = resolveEditingMonitorDeviceName(displays);
    updateMonitorSettings(targetId, [nextMode](MonitorTaskbarSettings& profile) {
        profile.immersiveBackgroundAdjustment = nextMode;
    });
    publishTaskbarAppearance();
    logSettingInt(L"immersive-background-adjustment", nextMode);
    saveSettings();
    TaskbarHost* host = findHostForMonitor(targetId);
    if (host && !host->backgroundBlurAvailable())
        refreshSettingsDialog(true);
}

void App::applyDockBackgroundAdjustment(int mode) {
    const int nextMode = std::clamp(mode, 0, 1);
    const auto displays = enumerateTaskbarDisplays();
    const std::wstring targetId = resolveEditingMonitorDeviceName(displays);
    updateMonitorSettings(targetId, [nextMode](MonitorTaskbarSettings& profile) {
        profile.dockBackgroundAdjustment = nextMode;
    });
    publishTaskbarAppearance();
    logSettingInt(L"dock-background-adjustment", nextMode);
    saveSettings();
    TaskbarHost* host = findHostForMonitor(targetId);
    if (host && !host->backgroundBlurAvailable())
        refreshSettingsDialog(true);
}

void App::applyDockResourceVisibility() {
    if (!taskbarHost)
        return;
    publishTaskbarAppearance();
}

void App::applyEmbeddedResourceMonitor(bool on) {
    const auto displays = enumerateTaskbarDisplays();
    const std::wstring targetId = resolveEditingMonitorDeviceName(displays);
    updateMonitorSettings(targetId, [on](MonitorTaskbarSettings& profile) {
        profile.embeddedResourceMonitor = on;
    });
    applyDockResourceVisibility();
    publishPresentationFrame(monitor.snapshot(), {.lyricsChanged = true});
    refreshSettingsDialog(true);
    logSettingBool(L"embedded-resource-monitor", on);
    saveSettings();
}

void App::applyEmbeddedWidthPolicy(bool autoWidth, int maxWidthDip) {
    settings_.embeddedAutoWidth_ = autoWidth;
    settings_.embeddedMaxWidth_ = clampEmbeddedMaxWidth(maxWidthDip);
    forEachHost([&](TaskbarHost* host) {
        host->setEmbeddedWidthPolicy(settings_.embeddedAutoWidth_, settings_.embeddedMaxWidth_);
    });
    logSettingBool(L"embedded-auto-width", settings_.embeddedAutoWidth_);
    logSettingInt(L"embedded-max-width", settings_.embeddedMaxWidth_);
    refreshSettingsDialog(true);
    saveSettings();
}

void App::pushResourceLaunchTarget() {
    const bool enabled =
        settings_.resourceDoubleClickLaunch_ && !settings_.resourceLaunchApp_.empty();
    forEachHost([&](TaskbarHost* host) {
        host->setResourceLaunchTarget(enabled, settings_.resourceLaunchApp_);
    });
}

void App::applyResourceDoubleClickLaunch(bool on) {
    settings_.resourceDoubleClickLaunch_ = on;
    pushResourceLaunchTarget();
    logSettingBool(L"resource-double-click-launch", on);
    refreshSettingsDialog(true);
    saveSettings();
}

void App::onResourceLaunchAppPicked(const std::wstring& path) {
    if (path.empty())
        return;
    settings_.resourceLaunchApp_ = path;
    pushResourceLaunchTarget();
    runtime_log::writef(L"[action][resource-launch] app=%s", path.c_str());
    refreshSettingsDialog(true);
    saveSettings();
}

void App::applyDockResourceCpuUsage(bool on) {
    const auto displays = enumerateTaskbarDisplays();
    const std::wstring targetId = resolveEditingMonitorDeviceName(displays);
    const bool hadAny = monitorSettingsForDevice(targetId).hasAnyResourceMetric();
    updateMonitorSettings(targetId, [on](MonitorTaskbarSettings& profile) {
        profile.dockResourceCpuUsage = on;
    });
    const bool hasAny = monitorSettingsForDevice(targetId).hasAnyResourceMetric();
    applyDockResourceVisibility();
    if (hadAny != hasAny)
        publishPresentationFrame(monitor.snapshot(), {.lyricsChanged = true});
    logSettingBool(L"dock-resource-cpu", on);
    saveSettings();
}

void App::applyDockResourceMemoryUsage(bool on) {
    const auto displays = enumerateTaskbarDisplays();
    const std::wstring targetId = resolveEditingMonitorDeviceName(displays);
    const bool hadAny = monitorSettingsForDevice(targetId).hasAnyResourceMetric();
    updateMonitorSettings(targetId, [on](MonitorTaskbarSettings& profile) {
        profile.dockResourceMemoryUsage = on;
    });
    const bool hasAny = monitorSettingsForDevice(targetId).hasAnyResourceMetric();
    applyDockResourceVisibility();
    if (hadAny != hasAny)
        publishPresentationFrame(monitor.snapshot(), {.lyricsChanged = true});
    logSettingBool(L"dock-resource-memory", on);
    saveSettings();
}

void App::applyDockResourceGpuUsage(bool on) {
    const auto displays = enumerateTaskbarDisplays();
    const std::wstring targetId = resolveEditingMonitorDeviceName(displays);
    const bool hadAny = monitorSettingsForDevice(targetId).hasAnyResourceMetric();
    updateMonitorSettings(targetId, [on](MonitorTaskbarSettings& profile) {
        profile.dockResourceGpuUsage = on;
    });
    const bool hasAny = monitorSettingsForDevice(targetId).hasAnyResourceMetric();
    applyDockResourceVisibility();
    if (hadAny != hasAny)
        publishPresentationFrame(monitor.snapshot(), {.lyricsChanged = true});
    logSettingBool(L"dock-resource-gpu", on);
    saveSettings();
}

void App::applyDockResourceNetwork(bool download, bool on) {
    const auto displays = enumerateTaskbarDisplays();
    const std::wstring targetId = resolveEditingMonitorDeviceName(displays);
    const bool hadAny = monitorSettingsForDevice(targetId).hasAnyResourceMetric();
    updateMonitorSettings(targetId, [download, on](MonitorTaskbarSettings& profile) {
        (download ? profile.dockResourceDownload : profile.dockResourceUpload) = on;
    });
    const bool hasAny = monitorSettingsForDevice(targetId).hasAnyResourceMetric();
    applyDockResourceVisibility();
    if (hadAny != hasAny)
        publishPresentationFrame(monitor.snapshot(), {.lyricsChanged = true});
    logSettingBool(download ? L"dock-resource-download" : L"dock-resource-upload", on);
    saveSettings();
}

void App::applyDockResourceCpuFrequency(bool on) {
    const auto displays = enumerateTaskbarDisplays();
    const std::wstring targetId = resolveEditingMonitorDeviceName(displays);
    const bool hadAny = monitorSettingsForDevice(targetId).hasAnyResourceMetric();
    updateMonitorSettings(targetId, [on](MonitorTaskbarSettings& profile) {
        profile.dockResourceCpuFrequency = on;
    });
    const bool hasAny = monitorSettingsForDevice(targetId).hasAnyResourceMetric();
    applyDockResourceVisibility();
    if (hadAny != hasAny)
        publishPresentationFrame(monitor.snapshot(), {.lyricsChanged = true});
    logSettingBool(L"dock-resource-cpu-frequency", on);
    saveSettings();
}

void App::applyDockResourceDiskUsage(bool on) {
    const auto displays = enumerateTaskbarDisplays();
    const std::wstring targetId = resolveEditingMonitorDeviceName(displays);
    const bool hadAny = monitorSettingsForDevice(targetId).hasAnyResourceMetric();
    updateMonitorSettings(targetId, [on](MonitorTaskbarSettings& profile) {
        profile.dockResourceDiskUsage = on;
    });
    const bool hasAny = monitorSettingsForDevice(targetId).hasAnyResourceMetric();
    applyDockResourceVisibility();
    if (hadAny != hasAny)
        publishPresentationFrame(monitor.snapshot(), {.lyricsChanged = true});
    logSettingBool(L"dock-resource-disk", on);
    saveSettings();
}

void App::applyDockResourceBatteryUsage(bool on) {
    const auto displays = enumerateTaskbarDisplays();
    const std::wstring targetId = resolveEditingMonitorDeviceName(displays);
    const bool hadAny = monitorSettingsForDevice(targetId).hasAnyResourceMetric();
    updateMonitorSettings(targetId, [on](MonitorTaskbarSettings& profile) {
        profile.dockResourceBatteryUsage = on;
    });
    const bool hasAny = monitorSettingsForDevice(targetId).hasAnyResourceMetric();
    applyDockResourceVisibility();
    if (hadAny != hasAny)
        publishPresentationFrame(monitor.snapshot(), {.lyricsChanged = true});
    logSettingBool(L"dock-resource-battery", on);
    saveSettings();
}

void App::applyDockResourceSmallFont(bool on) {
    const auto displays = enumerateTaskbarDisplays();
    const std::wstring targetId = resolveEditingMonitorDeviceName(displays);
    updateMonitorSettings(targetId, [on](MonitorTaskbarSettings& profile) {
        profile.dockResourceSmallFont = on;
    });
    applyDockResourceVisibility();
    logSettingBool(L"dock-resource-small-font", on);
    saveSettings();
}

void App::applyDockResourceLabelStyle(int style) {
    const int clamped = std::clamp(style, 0, 2);
    const ResourceLabelStyle value = static_cast<ResourceLabelStyle>(clamped);
    const auto displays = enumerateTaskbarDisplays();
    const std::wstring targetId = resolveEditingMonitorDeviceName(displays);
    updateMonitorSettings(targetId, [value](MonitorTaskbarSettings& profile) {
        profile.dockResourceLabelStyle = value;
    });
    applyDockResourceVisibility();
    logSettingInt(L"dock-resource-label-style", clamped);
    saveSettings();
}

void App::applyDockResourcePlacement(int placement) {
    const ResourcePlacement value =
        placement == 0 ? ResourcePlacement::Start : ResourcePlacement::End;
    const auto displays = enumerateTaskbarDisplays();
    const std::wstring targetId = resolveEditingMonitorDeviceName(displays);
    updateMonitorSettings(targetId, [value](MonitorTaskbarSettings& profile) {
        profile.dockResourcePlacement = value;
    });
    applyDockResourceVisibility();
    logSettingInt(L"dock-resource-placement", placement == 0 ? 0 : 1);
    saveSettings();
}

void App::applyDockResourceReorder(int metric, int targetIndex) {
    if (metric < 0 || metric >= static_cast<int>(kDockResourceMetricCount) || targetIndex < 0 ||
        targetIndex >= static_cast<int>(kDockResourceMetricCount))
        return;
    const auto displays = enumerateTaskbarDisplays();
    const std::wstring targetId = resolveEditingMonitorDeviceName(displays);
    const auto current = monitorSettingsForDevice(targetId);
    const DockResourceOrder next =
        movedDockResourceOrder(current.dockResourceOrder, metric, targetIndex);
    updateMonitorSettings(targetId,
                          [next](MonitorTaskbarSettings& profile) { profile.dockResourceOrder = next; });
    applyDockResourceVisibility();
    logSettingInt(L"dock-resource-reorder", metric * static_cast<int>(kDockResourceMetricCount) +
                                                targetIndex);
    saveSettings();
}

void App::applyResourceHardwareSelection(ResourceHardwareKind kind,
                                         const std::wstring& hardwareId) {
    auto& selection = settings_.resourceHardwareSelection_;
    switch (kind) {
    case ResourceHardwareKind::Gpu:
        selection.gpu = hardwareId;
        break;
    case ResourceHardwareKind::Network:
        selection.network = hardwareId;
        break;
    case ResourceHardwareKind::Disk:
        selection.disk = hardwareId;
        break;
    case ResourceHardwareKind::Battery:
        selection.batteries = hardwareId.empty() ? defaultResourceBatteries()
                                                 : std::vector<std::wstring>{hardwareId};
        selection.batteryOrder = selection.batteries;
        break;
    }
    publishTaskbarAppearance();
    runtime_log::writef(L"[setting] resource-hardware kind=%d manual=%d", static_cast<int>(kind),
                        hardwareId.empty() ? 0 : 1);
    refreshSettingsDialog(true);
    saveSettings();
}

void App::applyResourceBatterySelection(const std::vector<std::wstring>& batteries,
                                        const std::vector<std::wstring>& order) {
    auto& selection = settings_.resourceHardwareSelection_;
    selection.batteries = batteries;
    selection.batteryOrder = order;
    if (selection.batteryOrder.empty())
        selection.batteryOrder = selection.batteries;
    publishTaskbarAppearance();
    runtime_log::writef(L"[setting] resource-battery count=%zu order=%zu", batteries.size(),
                        selection.batteryOrder.size());
    refreshSettingsDialog(true);
    saveSettings();
}

void App::applyBatteryPollValues(const std::vector<BatteryPollDialogDevice>& devices) {
    auto& pollSeconds = settings_.resourceHardwareSelection_.batteryPollSeconds;
    bool changed = false;
    for (const auto& device : devices) {
        if (device.deviceId.empty())
            continue;
        const int clamped = clampBatteryPollSeconds(device.pollSeconds);
        const auto found = pollSeconds.find(device.deviceId);
        if (found != pollSeconds.end() && found->second == clamped)
            continue;
        pollSeconds[device.deviceId] = clamped;
        runtime_log::writef(L"[setting] resource-battery-poll device=%s seconds=%d",
                            device.deviceId.c_str(), clamped);
        changed = true;
    }
    if (!changed)
        return;
    if (batteryStatusMonitor_)
        batteryStatusMonitor_->setBatteryPollSeconds(pollSeconds);
    publishTaskbarAppearance();
    refreshSettingsDialog(true);
    saveSettings();
}

void App::applyResourcePublicNetworkProbe(bool on) {
    settings_.resourcePublicNetworkProbe_ = on;
    publishTaskbarAppearance();
    runtime_log::writef(L"[setting] resource-public-probe=%d", on ? 1 : 0);
    refreshSettingsDialog(true);
    saveSettings();
}

bool App::isRenderMode(RenderMode mode) const { return renderMode_ == static_cast<int>(mode); }

bool App::isMinimalRenderMode() const { return isRenderMode(RenderMode::Minimal); }

bool App::isNormalRenderMode() const { return isRenderMode(RenderMode::Normal); }

TaskbarAppearance App::appearanceForHost(bool vertical, RenderMode mode,
                                         const MonitorTaskbarSettings* monitorSettings) const {
    AppearanceContext context;
    context.renderMode = mode;
    context.vertical = vertical;
    context.monitorSettings = monitorSettings;
    // 悬浮窗口反转背景后，歌词颜色与效果改用相反深浅色下的配置，保证在新背景上可读。
    const bool invert = monitorSettings && monitorSettings->viewMode == TaskbarViewMode::Floating &&
                        monitorSettings->floating.invertBackground;
    const bool dark = fluent::isDarkMode(fluent::ThemeTarget::Taskbar) != invert;
    context.lyricAppearance = lyricAppearanceForTheme(dark);
    context.playedColor = effectivePlayedColor(context.lyricAppearance);
    context.albumColor = playback_.state().albumColor_;
    context.albumColorAvailable = playback_.state().hasAlbumColor_;
    context.lyricAlbumColorAvailable =
        playback_.state().hasAlbumColor_ || playback_.state().hasRetainedAlbumColor_;
    context.floatingCardBackground = effectiveFloatingCardBackgroundColor();
    context.festival = lyricEggFestival_;
    return resolveTaskbarAppearance(settings_, context);
}

TaskbarAppearance App::appearanceForHost(bool vertical) const {
    return appearanceForHost(vertical, static_cast<RenderMode>(renderMode_), nullptr);
}

TaskbarAppearance App::appearanceForHost(const TaskbarHost* host) const {
    if (!host)
        return appearanceForHost(taskbarVertical_, static_cast<RenderMode>(renderMode_), nullptr);
    const MonitorTaskbarSettings profile = monitorSettingsForHost(host);
    return appearanceForHost(host->isVerticalTaskbar(), effectiveRenderModeForHost(host), &profile);
}

void App::publishTaskbarAppearance() {
    forEachHost([&](TaskbarHost* host) { host->applyAppearance(appearanceForHost(host)); });
}

void App::syncLyricEggFestival() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_s(&local, &now);
    char date[11] = {};
    std::strftime(date, sizeof(date), "%Y-%m-%d", &local);
    const LyricEggFestival festival =
        holiday_festival::festivalOn(settings_.holidayCalendar_, date);
    if (festival == lyricEggFestival_)
        return;
    lyricEggFestival_ = festival;
    runtime_log::writef(L"[lyric][easter-eggs] festival=%d", static_cast<int>(festival));
    publishTaskbarAppearance();
}

void App::applyEffectiveTaskbarSettings() {
    publishTaskbarAppearance();
    syncTaskbarView(monitor.snapshot());
    syncAiSongAnalysis();
}

bool App::hostIgnoresFullscreenRenderMode(const TaskbarHost* host) const {
    if (!host)
        return false;
    // 全屏检测按 500ms 轮询；这里只读已保存的偏好，不枚举显示器。
    const MonitorTaskbarSettings profile =
        settings_.monitorTaskbarSettingsFor(host->monitorDeviceName(), false);
    return profile.viewMode == TaskbarViewMode::Floating &&
           profile.floating.ignoreFullscreenRenderMode;
}

RenderMode App::effectiveRenderModeForHost(const TaskbarHost* host) const {
    if (fullscreenRenderModeActive_ && !hostIgnoresFullscreenRenderMode(host)) {
        if (fullscreenTargetAllMonitors() ||
            (host && host->monitorDeviceName() == settings_.fullscreenRenderModeMonitorId_)) {
            return settings_.fullscreenRenderMode_;
        }
    }
    return static_cast<RenderMode>(userRenderMode_);
}

int App::desiredRenderMode() const {
    if (!fullscreenRenderModeActive_)
        return userRenderMode_;
    if (!taskbarHost)
        return fullscreenTargetAllMonitors() || isRenderMode(RenderMode::Stopped)
                   ? static_cast<int>(settings_.fullscreenRenderMode_)
                   : userRenderMode_;
    // 不受全屏控制的悬浮宿主与未被选中的显示器一样，按用户选择的模式运行。
    const auto targeted = [this](const TaskbarHost* host) {
        return !hostIgnoresFullscreenRenderMode(host) &&
               (fullscreenTargetAllMonitors() ||
                host->monitorDeviceName() == settings_.fullscreenRenderModeMonitorId_);
    };
    bool anyTargetHost = false;
    bool anyOtherHost = false;
    if (targeted(taskbarHost.get()))
        anyTargetHost = true;
    else
        anyOtherHost = true;
    for (const auto& host : additionalTaskbarHosts_) {
        if (!host)
            continue;
        if (targeted(host.get()))
            anyTargetHost = true;
        else
            anyOtherHost = true;
    }
    return (anyTargetHost && !anyOtherHost)
               ? static_cast<int>(settings_.fullscreenRenderMode_)
               : userRenderMode_;
}

bool App::applyEffectiveRenderMode(int mode) {
    const int nextMode = std::clamp(mode, 0, 3);
    if (renderMode_ == nextMode)
        return false;
    const bool enteringStopped =
        !isRenderMode(RenderMode::Stopped) && nextMode == static_cast<int>(RenderMode::Stopped);
    const bool leavingStopped =
        isRenderMode(RenderMode::Stopped) && nextMode != static_cast<int>(RenderMode::Stopped);
    if (enteringStopped) {
        taskbarEnabledBeforeStopped_ = taskbarEnabledForUserAction();
        cancelTaskbarDisplayRebuildRetry();
        cancelMissingMonitorCheck();
    }

    renderMode_ = nextMode;
    if (taskbarHost) {
        forEachHost(
            [&](TaskbarHost* host) { host->setRenderMode(effectiveRenderModeForHost(host)); });
        applyEffectiveTaskbarSettings();
    }
    if (leavingStopped && taskbarEnabledBeforeStopped_) {
        if (taskbarHost) {
            // 切换期间可能没有新的 SMTC 帧，补交当前帧以保留进入停止模式
            // 前的会话可见性；实际显示仍等待宿主完成最新空间探测。
            const SmtcSnapshot resumeSnap = monitor.snapshot();
            forEachHost([&](TaskbarHost* host) { applyPresentationFrameToHost(host, resumeSnap); });
        } else {
            // 宿主可能在完全停止期间因任务栏重建或菜单操作被销毁，退出时
            // 按原先的开启状态静默重建，不走“手动开启”的提示流程。
            createTaskbar(GetModuleHandleW(nullptr));
        }
    }
    syncSpectrumWithMode();
    if (isMinimalRenderMode()) {
        cancelSongToastCoverWait();
        // 切歌弹窗是懒创建的；极简模式下直接销毁已创建的窗口和渲染资源，
        // 退出极简后下一次真正切歌时再按原配置懒创建。
        songToast_.reset();
    } else if (songToast_) {
        songToast_->setEnabled(settings_.songToastEnabled_);
    }
    updateBatteryStatusMonitor();
    if (isRenderMode(RenderMode::Stopped))
        cancelTaskbarAutoRestore();
    else if (taskbarAutoClosedForNoSpace_ && !taskbarHost)
        armTaskbarAutoRestore();
    refreshSettingsDialog(true);
    updateRuntimeLogState(monitor.snapshot());
    syncToastCardThemes();
    return true;
}

void App::syncHostRenderModes() {
    if (taskbarHost) {
        const SmtcSnapshot currentSnap = monitor.snapshot();
        forEachHost([&](TaskbarHost* host) {
            const RenderMode hostMode = effectiveRenderModeForHost(host);
            host->setRenderMode(hostMode);
            if (hostMode != RenderMode::Stopped)
                applyPresentationFrameToHost(host, currentSnap);
        });
        applyEffectiveTaskbarSettings();
    }
    syncSpectrumWithMode();
    refreshSettingsDialog(true);
    updateRuntimeLogState(monitor.snapshot());
}

void App::applyRenderMode(int mode) {
    userRenderMode_ = std::clamp(mode, 0, 3);
    std::wstring fullscreenMonitor;
    const bool hasFullscreen =
        settings_.fullscreenRenderModeEnabled_ && foregroundFullscreen(&fullscreenMonitor);
    fullscreenRenderModeActive_ =
        hasFullscreen && (fullscreenTargetAllMonitors() ||
                          fullscreenMonitor == settings_.fullscreenRenderModeMonitorId_);
    if (!applyEffectiveRenderMode(desiredRenderMode()))
        syncHostRenderModes();
    logSettingInt(L"render-mode", userRenderMode_);
    saveSettings();
}

void App::updateFullscreenCheckTimer() {
    if (!trayHwnd)
        return;
    if (settings_.fullscreenRenderModeEnabled_ && !shutdownRequested_ && !displaySuspended_)
        SetTimer(trayHwnd, kTimerFullscreenCheck, kFullscreenCheckMs, nullptr);
    else
        KillTimer(trayHwnd, kTimerFullscreenCheck);
}

void App::syncFullscreenRenderMode(bool forceSync) {
    if (shutdownRequested_)
        return;
    std::wstring fullscreenMonitor;
    const bool hasFullscreen =
        settings_.fullscreenRenderModeEnabled_ && foregroundFullscreen(&fullscreenMonitor);
    const bool nextActive =
        hasFullscreen && (fullscreenTargetAllMonitors() ||
                          fullscreenMonitor == settings_.fullscreenRenderModeMonitorId_);
    const bool activeChanged = fullscreenRenderModeActive_ != nextActive;
    fullscreenRenderModeActive_ = nextActive;
    const int targetMode = desiredRenderMode();
    if (!forceSync && !activeChanged && renderMode_ == targetMode)
        return;
    if (activeChanged || forceSync) {
        runtime_log::writef(L"[render-mode] fullscreen=%s monitor=%s target=%d",
                            fullscreenRenderModeActive_ ? L"on" : L"off",
                            fullscreenMonitor.empty() ? L"none" : fullscreenMonitor.c_str(),
                            targetMode);
    }
    if (!applyEffectiveRenderMode(targetMode))
        syncHostRenderModes();
}

void App::applyFullscreenRenderModeEnabled(bool on) {
    settings_.fullscreenRenderModeEnabled_ = on;
    updateFullscreenCheckTimer();
    syncFullscreenRenderMode(true);
    logSettingBool(L"fullscreen-render-mode-enabled", on);
    saveSettings();
    refreshSettingsDialog(true);
}

void App::applySoftwareRender(bool on) {
    settings_.softwareRenderEnabled_ = on;
    render_backend::setPreferred(on ? RenderBackend::Software : RenderBackend::Hardware);
    logSettingBool(L"software-render", on);
    // 任务栏宿主（含其中的媒体卡片）与切歌弹窗主动换代；设置窗口在下一次绘制时重建。
    forEachHost([](TaskbarHost* host) { host->resetRenderDevice(); });
    if (songToast_)
        songToast_->resetRenderDevice();
    saveSettings();
    refreshSettingsDialog(true);
}

void App::applyFullscreenRenderMode(int index) {
    settings_.fullscreenRenderMode_ = index == 0   ? RenderMode::Low
                                      : index == 2 ? RenderMode::Minimal
                                                   : RenderMode::Stopped;
    syncFullscreenRenderMode(true);
    logSettingInt(L"fullscreen-render-mode", static_cast<int>(settings_.fullscreenRenderMode_));
    saveSettings();
    refreshSettingsDialog(true);
}

void App::applyHoverControls(bool on) {
    if (!editingMonitorScope().hoverControlsEditable)
        return;
    settings_.hoverPlaybackControls_ = on;
    logSettingBool(L"hover-playback-controls", on);
    commitAppearanceSettings();
}

void App::applyTaskbarContextMenu(bool on) {
    settings_.taskbarContextMenuEnabled_ = on;
    logSettingBool(L"taskbar-context-menu", on);
    commitAppearanceSettings();
}

void App::applyPetVisible(bool on) {
    settings_.petVisible_ = on;
    logSettingBool(L"pet-visible", on);
    commitAppearanceSettings();
    syncAiSongAnalysis();
}

void App::applyPetEmbeddedVisible(bool on) {
    if (!settings_.petVisible_)
        return;
    settings_.petEmbeddedVisible_ = on;
    logSettingBool(L"pet-embedded-visible", on);
    commitAppearanceSettings();
    syncAiSongAnalysis();
}

void App::applyHoverControlStyle(int style) {
    if (!editingMonitorScope().hoverControlsEditable)
        return;
    settings_.hoverControlStyle_ =
        style == 1 ? HoverControlStyle::Popup : HoverControlStyle::Inline;
    logSettingInt(L"hover-control-style", style == 1 ? 1 : 0);
    commitAppearanceSettings();
}

void App::applyInlineControlDisplayMode(int mode) {
    const bool editable = editingMonitorScope().horizontalInline &&
                          settings_.hoverPlaybackControls_ &&
                          settings_.hoverControlStyle_ == HoverControlStyle::Inline;
    if (!editable) {
        refreshSettingsDialog(true);
        return;
    }
    settings_.inlineControlDisplayMode_ =
        mode == 1 ? InlineControlDisplayMode::Always : InlineControlDisplayMode::Hover;
    logSettingInt(L"inline-control-display-mode", mode == 1 ? 1 : 0);
    commitAppearanceSettings();
}

void App::applyFloatingCardTrigger(int mode) {
    if (!editingMonitorScope().inlineLayout)
        return;
    settings_.floatingCardTrigger_ =
        mode == 1 ? MediaPopupTrigger::Click : MediaPopupTrigger::Hover;
    logSettingInt(L"floating-card-trigger", mode == 1 ? 1 : 0);
    commitAppearanceSettings();
}

void App::applyFloatingCardBackground(int mode) {
    if (!editingMonitorScope().inlineLayout)
        return;
    const int clamped = std::clamp(mode, 0, static_cast<int>(MediaPopupBackground::AlbumGlow));
    settings_.floatingCardBackground_ = static_cast<MediaPopupBackground>(clamped);
    logSettingInt(L"floating-card-background", clamped);
    commitAppearanceSettings();
    syncToastCardThemes();
}

void App::applyFloatingCardFollowAlbum(bool on) {
    if (!editingMonitorScope().inlineLayout)
        return;
    settings_.floatingCardFollowAlbum_ = on;
    logSettingBool(L"floating-card-follow-album", on);
    commitAppearanceSettings();
    syncToastCardThemes();
}

void App::applyFloatingCardAutoTextContrast(bool on) {
    if (!editingMonitorScope().inlineLayout)
        return;
    settings_.floatingCardAutoTextContrast_ = on;
    logSettingBool(L"floating-card-auto-text-contrast", on);
    commitAppearanceSettings();
    syncToastCardThemes();
}

void App::applyFloatingCardLyricPanel(bool on) {
    const auto scope = editingMonitorScope();
    if (!scope.inlineLayout || !scope.hoverControlsEditable)
        return;
    settings_.floatingCardLyricPanel_ = on;
    logSettingBool(L"floating-card-lyric-panel", on);
    commitAppearanceSettings();
}

void App::applySongToastEnabled(bool on) {
    settings_.songToastEnabled_ = on;
    if (!on)
        cancelSongToastCoverWait();
    if (isMinimalRenderMode()) {
        cancelSongToastCoverWait();
        songToast_.reset();
    } else if (songToast_) {
        songToast_->setEnabled(on);
    }
    logSettingBool(L"song-toast", on);
    saveSettings();
}

void App::applySongToastDuration(int seconds) {
    settings_.songToastDurationSec_ = std::clamp(seconds, 1, 10);
    if (songToast_)
        songToast_->setDurationSec(settings_.songToastDurationSec_);
    scheduleSliderSettingsSave(songToastDurationLogPending_);
}

void App::applySongToastSkipFullscreen(bool on) {
    settings_.songToastSkipFullscreen_ = on;
    logSettingBool(L"song-toast-skip-fullscreen", on);
    saveSettings();
}

void App::applyShowOtherAppVolumes(bool on) {
    settings_.showOtherAppVolumes_ = on;
    logSettingBool(L"show-other-app-volumes", on);
    saveSettings();
    appVolume_.setTrackOthers(on);
    pushAppVolume();
}

void App::applySongToastFollowMouseMonitor(bool follow) {
    settings_.songToastFollowMouseMonitor_ = follow;
    if (songToast_)
        songToast_->setFollowMouseMonitor(follow);
    logSettingBool(L"song-toast-follow-mouse-monitor", follow);
    saveSettings();
}

void App::applySongToastPosition(int position) {
    const int clamped = std::clamp(position, 0, static_cast<int>(ToastPosition::BottomRight));
    settings_.songToastPosition_ = static_cast<ToastPosition>(clamped);
    if (songToast_)
        songToast_->setPosition(settings_.songToastPosition_);
    logSettingInt(L"song-toast-position", clamped);
    saveSettings();
}

void App::applySongToastInteractive(bool interactive) {
    settings_.songToastInteractive_ = interactive;
    if (songToast_)
        songToast_->setInteractive(interactive);
    logSettingBool(L"song-toast-interactive", interactive);
    saveSettings();
}

namespace {
void logFullscreenCandidate(HWND window, const wchar_t* className, const RECT& bounds,
                            const MONITORINFOEXW& monitor) {
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    DWORD shellPid = 0;
    GetWindowThreadProcessId(GetShellWindow(), &shellPid);
    const wchar_t* imageName = L"unknown";
    wchar_t imagePath[MAX_PATH]{};
    if (HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        DWORD length = static_cast<DWORD>(std::size(imagePath));
        if (QueryFullProcessImageNameW(process, 0, imagePath, &length)) {
            const wchar_t* separator = std::wcsrchr(imagePath, L'\\');
            imageName = separator ? separator + 1 : imagePath;
        }
        CloseHandle(process);
    }

    RECT visibleBounds{};
    const bool hasVisibleBounds = SUCCEEDED(DwmGetWindowAttribute(
        window, DWMWA_EXTENDED_FRAME_BOUNDS, &visibleBounds, sizeof(visibleBounds)));
    DWORD cloaked = 0;
    const bool hasCloaked = SUCCEEDED(
        DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)));
    const RECT& screen = monitor.rcMonitor;
    const RECT& work = monitor.rcWork;
    runtime_log::writef(
        L"[fullscreen-check] matched hwnd=%p pid=%lu exe=%ls class=%ls shellPid=%lu "
        L"owner=%p rootOwner=%p style=0x%08lX exStyle=0x%08lX visible=%d minimized=%d "
        L"maximized=%d cloaked=%ld monitor=%ls rect=(%ld,%ld,%ld,%ld) "
        L"dwmAvailable=%d dwmRect=(%ld,%ld,%ld,%ld) "
        L"monitorRect=(%ld,%ld,%ld,%ld) workRect=(%ld,%ld,%ld,%ld)",
        static_cast<void*>(window), pid, imageName, className, shellPid,
        static_cast<void*>(GetWindow(window, GW_OWNER)),
        static_cast<void*>(GetAncestor(window, GA_ROOTOWNER)),
        static_cast<DWORD>(GetWindowLongPtrW(window, GWL_STYLE)),
        static_cast<DWORD>(GetWindowLongPtrW(window, GWL_EXSTYLE)),
        IsWindowVisible(window) != FALSE, IsIconic(window) != FALSE, IsZoomed(window) != FALSE,
        hasCloaked ? static_cast<LONG>(cloaked) : -1L, monitor.szDevice, bounds.left, bounds.top,
        bounds.right, bounds.bottom, hasVisibleBounds, visibleBounds.left, visibleBounds.top,
        visibleBounds.right, visibleBounds.bottom, screen.left, screen.top, screen.right,
        screen.bottom, work.left, work.top, work.right, work.bottom);
}
} // namespace

bool App::foregroundFullscreen(std::wstring* monitorDeviceName) {
    if (monitorDeviceName)
        monitorDeviceName->clear();
    const auto previousCandidate =
        std::exchange(lastFullscreenDiagnosticCandidate_, std::pair<HWND, HMONITOR>{});
    HWND foreground = GetForegroundWindow();
    if (!foreground || foreground == GetShellWindow())
        return false;
    wchar_t className[64]{};
    if (!GetClassNameW(foreground, className, static_cast<int>(std::size(className))))
        return false;
    static const wchar_t* shellClasses[] = {
        L"Progman",
        L"WorkerW",
        L"Shell_TrayWnd",
        L"Shell_SecondaryTrayWnd",
    };
    for (const wchar_t* shell : shellClasses) {
        if (wcscmp(className, shell) == 0)
            return false;
    }

    // 任务栏预览和搜索等工具窗口可能使用覆盖整屏的宿主。
    const LONG_PTR exStyle = GetWindowLongPtrW(foreground, GWL_EXSTYLE);
    if ((exStyle & WS_EX_TOOLWINDOW) != 0 && (exStyle & WS_EX_APPWINDOW) == 0)
        return false;

    RECT rc{};
    if (!GetWindowRect(foreground, &rc))
        return false;
    HMONITOR monitor = MonitorFromWindow(foreground, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info))
        return false;
    const RECT& mon = info.rcMonitor;
    if (rc.left > mon.left || rc.top > mon.top || rc.right < mon.right ||
        rc.bottom < mon.bottom)
        return false;
    if (monitorDeviceName)
        *monitorDeviceName = info.szDevice;
    lastFullscreenDiagnosticCandidate_ = {foreground, monitor};
    // 连续命中同一窗口和显示器时只记录一次。判定失败时清除记录，以便下次命中重新采集。
    if (lastFullscreenDiagnosticCandidate_ != previousCandidate)
        logFullscreenCandidate(foreground, className, rc, info);
    return true;
}

void App::cancelSongToastCoverWait() {
    if (songToastCoverWaitArmed_ && trayHwnd)
        KillTimer(trayHwnd, kTimerSongToastCover);
    songToastCoverWaitArmed_ = false;
}

PopupCardTheme App::toastCardTheme() const {
    PopupCardTheme theme;
    theme.enabled = true;
    theme.mode = settings_.floatingCardBackground_;
    theme.color = effectiveFloatingCardBackgroundColor();
    theme.colorCustomized = settings_.floatingCardBackgroundColorCustomized_;
    theme.followAlbum = settings_.floatingCardFollowAlbum_;
    theme.autoTextContrast = settings_.floatingCardAutoTextContrast_;
    const auto& media = presentation_.frame().media;
    theme.albumColorAvailable = media.hasDominantColor;
    theme.albumColor = media.hasDominantColor ? media.dominantColor : fluent::accentColor();
    theme.albumPaletteAvailable = media.hasDominantColor;
    theme.albumPalette = media.albumPalette;
    theme.flowEnabled = !isMinimalRenderMode() && !isRenderMode(RenderMode::Low) &&
                        !isRenderMode(RenderMode::Stopped);
    theme.renderMode = renderMode_;
    theme.focused = true;
    return theme;
}

void App::syncToastCardThemes() {
    const PopupCardTheme theme = toastCardTheme();
    if (songToast_)
        songToast_->setCardTheme(theme);
    if (batteryAlertToast_)
        batteryAlertToast_->setCardTheme(theme);
}

void App::notifySongToast() {
    if (displaySuspended_ || isMinimalRenderMode() || !settings_.songToastEnabled_ ||
        presentation_.frame().media.title.empty())
        return;
    if (settings_.songToastSkipFullscreen_ && foregroundFullscreen())
        return;
    if (!songToast_) {
        auto toast = std::make_unique<SongToast>();
        if (!toast->create(GetModuleHandleW(nullptr)))
            return;
        toast->setEnabled(true);
        toast->setDurationSec(settings_.songToastDurationSec_);
        toast->setPosition(settings_.songToastPosition_);
        toast->setFollowMouseMonitor(settings_.songToastFollowMouseMonitor_);
        toast->setInteractive(settings_.songToastInteractive_);
        toast->setControlCallback([this](MediaControl c, uint64_t sessionGeneration) {
            onControl(c, sessionGeneration, 0);
        });
        songToast_ = std::move(toast);
    }
    songToast_->setCardTheme(toastCardTheme());
    songToast_->showSong(presentation_.frame().media);
    runtime_log::writef(L"[action][song-toast] shown title=%s artist=%s",
                        presentation_.frame().media.title.c_str(),
                        presentation_.frame().media.artist.c_str());
}

void App::applyBatteryAlertEnabled(bool on) {
    settings_.batteryAlertEnabled_ = on;
    if (!on && batteryAlertDialog_)
        batteryAlertDialog_.reset();
    logSettingBool(L"battery-alert", on);
    saveSettings();
    updateBatteryStatusMonitor();
    if (on)
        checkBatteryAlerts();
}

void App::applyBatteryAlertDuration(int seconds) {
    settings_.batteryAlertDurationSec_ = std::clamp(seconds, 1, 10);
    if (batteryAlertToast_)
        batteryAlertToast_->setDurationSec(settings_.batteryAlertDurationSec_);
    scheduleSliderSettingsSave(batteryAlertDurationLogPending_);
}

void App::applyBatteryAlertSkipFullscreen(bool on) {
    settings_.batteryAlertSkipFullscreen_ = on;
    logSettingBool(L"battery-alert-skip-fullscreen", on);
    saveSettings();
    if (!on)
        checkBatteryAlerts();
}

void App::previewBatteryAlert() {
    if (!settings_.batteryAlertEnabled_ || isMinimalRenderMode() || shutdownRequested_)
        return;
    BatteryAlertToastInfo info;
    info.subtitle = L"示例设备";
    info.deviceType = L"mouse";
    info.system = false;
    info.percent = 20;
    for (const auto& sample : batteryStatusSamples_) {
        const std::wstring id = battery_alert::optionIdForBattery(sample);
        if (id.empty() || sample.percent < 0)
            continue;
        const auto* rule = battery_alert::findRule(settings_.batteryAlertDevices_, id);
        if (rule && !rule->enabled)
            continue;
        const std::wstring label = resource_ui::batteryOptionLabel(sample);
        if (label.empty())
            continue;
        info.subtitle = label;
        info.deviceType = sample.deviceType;
        info.system = sample.kind == system_monitor::BatteryDeviceKind::System;
        info.percent = std::clamp(sample.percent, 0, 100);
        break;
    }
    if (!batteryAlertToast_) {
        auto toast = std::make_unique<BatteryAlertToast>();
        if (!toast->create(GetModuleHandleW(nullptr)))
            return;
        toast->setEnabled(true);
        toast->setDurationSec(settings_.batteryAlertDurationSec_);
        toast->setPosition(settings_.batteryAlertPosition_);
        toast->setFollowMouseMonitor(settings_.batteryAlertFollowMouseMonitor_);
        batteryAlertToast_ = std::move(toast);
    }
    batteryAlertToast_->setCardTheme(toastCardTheme());
    batteryAlertToast_->showAlert(info);
    runtime_log::writef(L"[action][battery-alert] preview device=%s percent=%d", info.subtitle.c_str(),
                        info.percent);
}

void App::applyBatteryAlertPosition(int position) {
    const int clamped = std::clamp(position, 0, static_cast<int>(ToastPosition::BottomRight));
    settings_.batteryAlertPosition_ = static_cast<ToastPosition>(clamped);
    if (batteryAlertToast_)
        batteryAlertToast_->setPosition(settings_.batteryAlertPosition_);
    logSettingInt(L"battery-alert-position", clamped);
    saveSettings();
}

void App::applyBatteryAlertFollowMouseMonitor(bool follow) {
    settings_.batteryAlertFollowMouseMonitor_ = follow;
    if (batteryAlertToast_)
        batteryAlertToast_->setFollowMouseMonitor(follow);
    logSettingBool(L"battery-alert-follow-mouse-monitor", follow);
    saveSettings();
}

void App::applyBatteryAlertRule(const std::wstring& deviceId, bool enabled, int thresholdPercent) {
    if (deviceId.empty())
        return;
    const int threshold = std::clamp(thresholdPercent, battery_alert::kMinThresholdPercent,
                                     battery_alert::kMaxThresholdPercent);
    auto found = std::find_if(settings_.batteryAlertDevices_.begin(),
                              settings_.batteryAlertDevices_.end(),
                              [&deviceId](const battery_alert::DeviceRule& rule) {
                                  return rule.deviceId == deviceId;
                              });
    if (found != settings_.batteryAlertDevices_.end()) {
        if (found->enabled == enabled && found->thresholdPercent == threshold)
            return;
        found->enabled = enabled;
        found->thresholdPercent = threshold;
    } else {
        const battery_alert::DeviceRule defaults{deviceId, true,
                                                 battery_alert::kDefaultThresholdPercent};
        if (defaults.enabled == enabled && defaults.thresholdPercent == threshold)
            return;
        settings_.batteryAlertDevices_.push_back({deviceId, enabled, threshold});
    }
    runtime_log::writef(L"[action][battery-alert] rule device=%s enabled=%d threshold=%d",
                        deviceId.c_str(), enabled ? 1 : 0, threshold);
    saveSettings();
    batteryAlertTracker_.resetDevice(deviceId);
    checkBatteryAlerts();
}

std::wstring App::batteryAlertSummary() const {
    if (batteryStatusSamples_.empty())
        return {};
    int enabled = 0;
    int total = 0;
    std::vector<std::wstring> seen;
    for (const auto& sample : batteryStatusSamples_) {
        const std::wstring id = battery_alert::optionIdForBattery(sample);
        if (id.empty() || std::find(seen.begin(), seen.end(), id) != seen.end())
            continue;
        seen.push_back(id);
        ++total;
        const auto* rule = battery_alert::findRule(settings_.batteryAlertDevices_, id);
        if (!rule || rule->enabled)
            ++enabled;
    }
    if (total == 0)
        return {};
    if (enabled == 0)
        return L"未启用任何设备";
    return L"已启用 " + std::to_wstring(enabled) + L"/" + std::to_wstring(total) + L" 台";
}

std::vector<BatteryAlertDialogDevice> App::batteryAlertDialogDevices() const {
    std::vector<BatteryAlertDialogDevice> rows;
    for (const auto& sample : batteryStatusSamples_) {
        const std::wstring id = battery_alert::optionIdForBattery(sample);
        if (id.empty())
            continue;
        const bool duplicate = std::any_of(rows.begin(), rows.end(), [&id](const auto& row) {
            return row.deviceId == id;
        });
        if (duplicate)
            continue;
        BatteryAlertDialogDevice row;
        row.deviceId = id;
        row.title = resource_ui::batteryOptionLabel(sample);
        if (row.title.empty())
            row.title = id;
        if (sample.charging)
            row.status = L"充电中";
        else if (sample.percent >= 0)
            row.status = L"当前 " + std::to_wstring(sample.percent) + L"%";
        const auto* rule = battery_alert::findRule(settings_.batteryAlertDevices_, id);
        row.enabled = rule ? rule->enabled : true;
        row.thresholdPercent =
            rule ? rule->thresholdPercent : battery_alert::kDefaultThresholdPercent;
        rows.push_back(std::move(row));
    }
    return rows;
}

void App::showBatteryAlertDialog() {
    if (batteryAlertDialog_ && batteryAlertDialog_->isOpen()) {
        SetForegroundWindow(batteryAlertDialog_->hwnd());
        return;
    }
    batteryAlertDialog_.reset();
    auto dialog = std::make_unique<BatteryAlertDialog>();
    HWND parent = settingsDialog ? settingsDialog->hwnd() : trayHwnd;
    if (!dialog->create(GetModuleHandleW(nullptr), parent, batteryAlertDialogDevices()))
        return;
    dialog->setChangeCallback([this](const std::wstring& deviceId, bool enabled, int threshold) {
        applyBatteryAlertRule(deviceId, enabled, threshold);
    });
    batteryAlertDialog_ = std::move(dialog);
    batteryAlertDialog_->show();
}

void App::refreshBatteryAlertDialog() {
    if (batteryAlertDialog_ && batteryAlertDialog_->isOpen())
        batteryAlertDialog_->setDevices(batteryAlertDialogDevices());
}

std::vector<BatteryPollDialogDevice> App::batteryPollDialogDevices() const {
    std::vector<BatteryPollDialogDevice> rows;
    for (const auto& option : resourceHardwareCatalog_.batteries) {
        if (option.id.empty() || option.id == kSystemBatteryOptionId)
            continue;
        if (std::any_of(rows.begin(), rows.end(), [&option](const auto& row) {
                return row.deviceId == option.id;
            }))
            continue;
        BatteryPollDialogDevice row;
        row.deviceId = option.id;
        row.title = option.name.empty() ? option.id : option.name;
        row.pollSeconds = batteryPollSecondsFor(
            settings_.resourceHardwareSelection_.batteryPollSeconds, option.id);
        rows.push_back(std::move(row));
    }
    return rows;
}

void App::showBatteryPollDialog() {
    if (batteryPollDialog_ && batteryPollDialog_->isOpen()) {
        refreshBatteryPollDialog();
        SetForegroundWindow(batteryPollDialog_->hwnd());
        return;
    }
    batteryPollDialog_.reset();
    auto dialog = std::make_unique<BatteryPollDialog>();
    HWND parent = settingsDialog ? settingsDialog->hwnd() : trayHwnd;
    if (!dialog->create(GetModuleHandleW(nullptr), parent, batteryPollDialogDevices()))
        return;
    dialog->setSaveCallback([this](const std::vector<BatteryPollDialogDevice>& devices) {
        applyBatteryPollValues(devices);
    });
    batteryPollDialog_ = std::move(dialog);
    batteryPollDialog_->show();
}

void App::refreshBatteryPollDialog() {
    if (batteryPollDialog_ && batteryPollDialog_->isOpen())
        batteryPollDialog_->setDevices(batteryPollDialogDevices());
}

void App::updateBatteryStatusMonitor() {
    const bool shouldRun =
        settings_.batteryAlertEnabled_ && !isMinimalRenderMode() && !shutdownRequested_;
    if (shouldRun) {
        if (!batteryStatusMonitor_) {
            HWND window = appMessageHwnd_;
            auto monitor = std::make_unique<system_monitor::BatteryStatusMonitor>(3);
            monitor->setBatteryPollSeconds(
                settings_.resourceHardwareSelection_.batteryPollSeconds);
            monitor->start([window](std::vector<system_monitor::BatteryDeviceSample> samples) {
                if (!window)
                    return;
                auto* payload = new BatteryStatusPayload();
                payload->batteries = std::move(samples);
                if (!PostMessageW(window, kMsgBatteryStatusUpdated, 0,
                                  reinterpret_cast<LPARAM>(payload)))
                    delete payload;
            });
            batteryStatusMonitor_ = std::move(monitor);
        }
    } else if (batteryStatusMonitor_) {
        batteryStatusMonitor_.reset();
        batteryStatusSamples_.clear();
        refreshBatteryAlertDialog();
    }
    if (!shouldRun) {
        if (batteryAlertToast_)
            batteryAlertToast_->setEnabled(false);
    } else if (batteryAlertToast_) {
        batteryAlertToast_->setEnabled(true);
    }
}

void App::onBatteryStatusUpdated(std::vector<system_monitor::BatteryDeviceSample> batteries) {
    if (shutdownRequested_)
        return;
    bool devicesChanged = batteries.size() != batteryStatusSamples_.size();
    if (!devicesChanged) {
        for (size_t i = 0; i < batteries.size(); ++i) {
            const auto& old = batteryStatusSamples_[i];
            const auto& fresh = batteries[i];
            if (battery_alert::optionIdForBattery(old) !=
                    battery_alert::optionIdForBattery(fresh) ||
                old.kind != fresh.kind || old.deviceType != fresh.deviceType ||
                old.name != fresh.name || old.brand != fresh.brand) {
                devicesChanged = true;
                break;
            }
        }
    }
    batteryStatusSamples_ = std::move(batteries);
    refreshBatteryAlertDialog();
    checkBatteryAlerts();
    if (devicesChanged)
        refreshSettingsDialog(false);
}

void App::checkBatteryAlerts() {
    if (!settings_.batteryAlertEnabled_ || isMinimalRenderMode() || shutdownRequested_)
        return;
    // 全屏期间跳过判定、不消耗每设备一次提醒机会；退出全屏后仍低于阈值时补提醒。
    if (settings_.batteryAlertSkipFullscreen_ && foregroundFullscreen())
        return;
    std::vector<battery_alert::DeviceStatus> devices;
    devices.reserve(batteryStatusSamples_.size());
    for (const auto& sample : batteryStatusSamples_) {
        const std::wstring id = battery_alert::optionIdForBattery(sample);
        if (id.empty())
            continue;
        system_monitor::BatteryDeviceSample normalized = sample;
        normalized.id = id;
        devices.push_back({id, std::move(normalized)});
    }
    const auto events = batteryAlertTracker_.update(settings_.batteryAlertDevices_, devices);
    for (const auto& event : events) {
        const auto found = std::find_if(devices.begin(), devices.end(),
                                        [&event](const battery_alert::DeviceStatus& status) {
                                            return status.optionId == event.deviceId;
                                        });
        if (found != devices.end())
            notifyBatteryAlert(event, found->sample);
    }
}

void App::notifyBatteryAlert(const battery_alert::AlertEvent& event,
                             const system_monitor::BatteryDeviceSample& sample) {
    const std::wstring subtitle = resource_ui::batteryOptionLabel(sample);
    if (subtitle.empty())
        return;
    if (!batteryAlertToast_) {
        auto toast = std::make_unique<BatteryAlertToast>();
        if (!toast->create(GetModuleHandleW(nullptr)))
            return;
        toast->setEnabled(true);
        toast->setDurationSec(settings_.batteryAlertDurationSec_);
        toast->setPosition(settings_.batteryAlertPosition_);
        toast->setFollowMouseMonitor(settings_.batteryAlertFollowMouseMonitor_);
        batteryAlertToast_ = std::move(toast);
    }
    BatteryAlertToastInfo info;
    info.subtitle = subtitle;
    info.deviceType = sample.deviceType;
    info.system = sample.kind == system_monitor::BatteryDeviceKind::System;
    info.percent = event.percent;
    batteryAlertToast_->setCardTheme(toastCardTheme());
    batteryAlertToast_->showAlert(info);
    runtime_log::writef(L"[action][battery-alert] shown device=%s title=%s percent=%d threshold=%d",
                        event.deviceId.c_str(), subtitle.c_str(), event.percent,
                        event.thresholdPercent);
}

void App::refreshThemeWindows() {
    auto refresh = [](HWND hwnd) {
        if (hwnd) {
            SendMessageW(hwnd, WM_THEMECHANGED, 0, 0);
            app_icon::applyWindowIcon(hwnd);
        }
    };
    refresh(settingsDialog ? settingsDialog->hwnd() : nullptr);
    refresh(aboutDialog ? aboutDialog->hwnd() : nullptr);
    refresh(onboardingDialog ? onboardingDialog->hwnd() : nullptr);
    refresh(manualSearchDialog ? manualSearchDialog->hwnd() : nullptr);
    refresh(fontPickerDialog ? fontPickerDialog->hwnd() : nullptr);
    refresh(uiFontPickerDialog ? uiFontPickerDialog->hwnd() : nullptr);
    if (fontColorDialog) {
        fontColorDialog->refreshTheme();
    }
    refresh(runtimeLogDialog ? runtimeLogDialog->hwnd() : nullptr);
    refresh(idleAppNameDialog ? idleAppNameDialog->hwnd() : nullptr);
    refresh(idleWelcomeDialog ? idleWelcomeDialog->hwnd() : nullptr);
    refresh(tickTickApiTokenDialog ? tickTickApiTokenDialog->hwnd() : nullptr);
    refresh(aiServiceFieldDialog_ ? aiServiceFieldDialog_->hwnd() : nullptr);
    refresh(batteryAlertDialog_ ? batteryAlertDialog_->hwnd() : nullptr);
    refresh(batteryPollDialog_ ? batteryPollDialog_->hwnd() : nullptr);
    refresh(updatePromptHwnd_);
    if (songToast_)
        songToast_->refreshTheme();
    if (batteryAlertToast_)
        batteryAlertToast_->refreshTheme();
    syncToastCardThemes();
}

void App::refreshTheme() {
    fluent::setThemeModes(settings_.taskbarThemeMode_, settings_.windowThemeMode_);
    updateTrayIcon();
    if (taskbarHost) {
        forEachHost([](TaskbarHost* host) { host->refreshTheme(); });
        applyFontAppearance();
        publishTaskbarAppearance();
    }
    refreshThemeWindows();
    refreshSettingsDialog(true);
}

void App::applyTaskbarTheme(fluent::ThemeMode mode) {
    settings_.taskbarThemeMode_ = mode;
    refreshTheme();
    logSettingInt(L"taskbar-theme", static_cast<int>(mode));
    saveSettings();
}

void App::applyWindowTheme(fluent::ThemeMode mode) {
    settings_.windowThemeMode_ = mode;
    refreshTheme();
    logSettingInt(L"window-theme", static_cast<int>(mode));
    saveSettings();
}

void App::applyFollowAlbum(bool on) {
    settings_.lyricFollowAlbum_ = on;
    if (on) {
        tryExtractAlbumColor(); // 立即用当前封面取色
        applyFontColors();      // 当前曲目已有缓存主色时也要立即刷新歌词
    } else {
        applyFontColors(); // 恢复配置色
    }
    logSettingBool(L"follow-album-color", on);
    saveSettings();
}

void App::applyDoubleLineLyrics(bool on) {
    if (!editingMonitorScope().doubleLineEditable)
        return;
    settings_.doubleLineLyricsEnabled_ = on;
    logSettingBool(L"double-line-lyrics", on);
    commitAppearanceSettings();
}

void App::applyLyricAlignment(int alignment) {
    if (!editingMonitorScope().alignmentEditable)
        return;
    settings_.lyricAlignment_ = alignment == 1   ? LyricAlignment::Center
                                : alignment == 2 ? LyricAlignment::Right
                                                 : LyricAlignment::Left;
    logSettingInt(L"lyric-alignment", alignment == 1 ? 1 : alignment == 2 ? 2 : 0);
    commitAppearanceSettings();
}

void App::applyIdleQuoteAlignment(int alignment) {
    if (!editingMonitorScope().idleQuoteAlignmentEditable)
        return;
    settings_.idleQuoteAlignment_ = alignment == 1   ? LyricAlignment::Center
                                    : alignment == 2 ? LyricAlignment::Right
                                                     : LyricAlignment::Left;
    logSettingInt(L"daily-quote-alignment", alignment == 1 ? 1 : alignment == 2 ? 2 : 0);
    commitAppearanceSettings();
}

void App::applyIdleQuoteBackground(int background) {
    if (!editingMonitorScope().enabled)
        return;
    const int normalized = std::clamp(background, 0, 4);
    settings_.idleQuoteBackground_ = static_cast<IdleQuoteBackground>(normalized);
    logSettingInt(L"daily-quote-background", normalized);
    commitAppearanceSettings();
}

void App::applyIdleQuoteBackgroundScope(int scope) {
    if (!editingMonitorScope().enabled)
        return;
    const int normalized = std::clamp(scope, 0, 3);
    settings_.idleQuoteBackgroundScope_ = static_cast<IdleQuoteBackgroundScope>(normalized);
    logSettingInt(L"taskbar-dynamic-background-scope", normalized);
    commitAppearanceSettings();
}

void App::applySecondaryEnabled(bool on) {
    settings_.secondaryLyricEnabled_ = on;
    enforceSecondaryLyricConstraint();
    logSettingBool(L"secondary-lyrics", on);
    commitAppearanceSettings();
    syncAiSecondary();
}

void App::applyPreferRomanization(bool on) {
    settings_.preferRomanization_ = on;
    enforceSecondaryLyricConstraint();
    logSettingBool(L"prefer-romanization", on);
    commitAppearanceSettings();
    syncAiSecondary();
}

void App::applySecondaryChoice(bool romanization, bool userInitiated) {
    // 从右键菜单选择具体类型同时代表开启辅助歌词，避免关闭后菜单只能停留在关闭状态。
    settings_.secondaryLyricEnabled_ = true;
    settings_.preferRomanization_ = romanization;
    enforceSecondaryLyricConstraint();
    logSettingBool(L"secondary-lyrics", true);
    logSettingBool(L"prefer-romanization", romanization);
    commitAppearanceSettings();
    syncAiSecondary(userInitiated);
}

void App::applyAiSecondaryEnabled(bool on) {
    settings_.aiSecondaryEnabled_ = on;
    logSettingBool(L"ai-secondary", on);
    saveSettings();
    syncAiSecondary();
    syncManualSearchAi();
    refreshSettingsDialog(true);
}

void App::applyAiServiceEnabled(bool on) {
    settings_.aiServiceEnabled_ = on;
    logSettingBool(L"ai-service", on);
    saveSettings();
    // 作废在途的模型列表与连接测试结果，关闭后不再弹出模型菜单。
    if (!on)
        resetAiServiceStatus();
    // 关闭时立即更新有效外观撤下正在播放的彩蛋动画，并撤下 AI 辅助歌词与在途识别；
    // 开启时按保留的各项开关恢复。
    publishTaskbarAppearance();
    syncAiSecondary();
    syncAiSyllables();
    syncAiSongAnalysis();
    if (on)
        playback_.startAiTrackMatch();
    else
        playback_.discardAiTrackMatch();
    syncManualSearchAi();
    refreshSettingsDialog(true);
}

void App::applyAiTranslationStyle(int style) {
    const auto value =
        static_cast<AiTranslationStyle>(std::clamp(style, 0, kAiTranslationStyleCount - 1));
    if (value == settings_.aiTranslationStyle_)
        return;
    settings_.aiTranslationStyle_ = value;
    runtime_log::writef(L"[settings] ai-translation-style=%S", aiTranslationStyleCode(value));
    saveSettings();
    syncAiSecondary();
    syncManualSearchAi();
    refreshSettingsDialog(true);
}

void App::applyAiAlwaysTranslate(bool on) {
    settings_.aiAlwaysTranslate_ = on;
    logSettingBool(L"ai-always-translate", on);
    saveSettings();
    syncAiSecondary();
    refreshSettingsDialog(true);
}

void App::applyAiTrackMatchEnabled(bool on) {
    settings_.aiTrackMatchEnabled_ = on;
    logSettingBool(L"ai-track-match", on);
    saveSettings();
    if (!on) {
        playback_.discardAiTrackMatch();
    } else {
        playback_.startAiTrackMatch();
    }
    syncManualSearchAi();
    refreshSettingsDialog(true);
}

void App::applyAiSyllableTimingEnabled(bool on) {
    settings_.aiSyllableTimingEnabled_ = on;
    logSettingBool(L"ai-syllable-timing", on);
    saveSettings();
    syncAiSyllables();
    refreshSettingsDialog(true);
}

bool App::resolveAiServiceConfig(AiFeature feature, AiServiceConfig& out) {
    out = {};
    if (!aiServiceActive())
        return false;
    out.baseUrl = settings_.aiBaseUrl_;
    out.model = settings_.effectiveAiModel(feature);
    if (out.model.empty())
        return false;
    if (!ai_secondary::loadApiKey(out.apiKey)) {
        aiApiKeyConfigured_ = false;
        refreshSettingsDialog(true);
        return false;
    }
    return true;
}

void App::syncAiSyllables() {
    if (!settings_.simulateWordByWordLyrics_ || !settings_.aiSyllableTimingEnabled_ ||
        !aiServiceActive()) {
        playback_.clearAiSyllables();
        return;
    }
    if (!playback_.aiSyllablesRequestable())
        return;
    AiServiceConfig service;
    if (!resolveAiServiceConfig(AiFeature::SyllableTiming, service))
        return;
    playback_.requestAiSyllables(service, aiSyllableTimingCacheDir());
}

void App::applyAiEasterEggsEnabled(bool on) {
    if (!editingMonitorScope().easterEggsAvailable)
        return;
    settings_.aiEasterEggsEnabled_ = on;
    logSettingBool(L"ai-easter-eggs", on);
    commitAppearanceSettings();
    syncAiSongAnalysis();
}

bool App::anyHostDisplaysLyricEasterEggs() const {
    bool supported = false;
    forEachHost([&](const TaskbarHost* host) {
        if (supported)
            return;
        const RenderMode mode = effectiveRenderModeForHost(host);
        if (mode == RenderMode::Minimal || mode == RenderMode::Stopped)
            return;
        if (host->isVerticalTaskbar() || host->isCompactTaskbar())
            return;
        if (appearanceForHost(host).lyricEasterEggs)
            supported = true;
    });
    return supported;
}

void App::applyAiPetChoreographyEnabled(bool on) {
    settings_.aiPetChoreographyEnabled_ = on;
    logSettingBool(L"ai-pet-choreography", on);
    saveSettings();
    syncAiSongAnalysis();
    refreshSettingsDialog(true);
}

bool App::anyHostShowsPet() const {
    if (!settings_.petVisible_)
        return false;
    bool shown = false;
    forEachHost([&](const TaskbarHost* host) {
        if (shown)
            return;
        const RenderMode mode = effectiveRenderModeForHost(host);
        if (mode == RenderMode::Minimal || mode == RenderMode::Stopped)
            return;
        const bool vertical = host->isVerticalTaskbar();
        if (vertical)
            return;
        // 宠物出现在横向的沉浸与 Dock 模式，以及开启内嵌宠物的标准高度内嵌任务栏。
        const TaskbarViewMode view = display_rules::effectiveTaskbarViewMode(
            monitorSettingsForHost(host).viewMode, vertical);
        if (view == TaskbarViewMode::Immersive || view == TaskbarViewMode::AppBar)
            shown = true;
        else if (view == TaskbarViewMode::Embedded && settings_.petEmbeddedVisible_ &&
                 !host->isCompactTaskbar())
            shown = true;
    });
    return shown;
}

void App::applyAiPetRemarksEnabled(bool on) {
    settings_.aiPetRemarksEnabled_ = on;
    logSettingBool(L"ai-pet-remarks", on);
    saveSettings();
    syncAiSongAnalysis();
    refreshSettingsDialog(true);
}

void App::applyPetRemarkTone(int tone) {
    tone = std::clamp(tone, 0, kPetRemarkToneCount);
    if (tone == settings_.petRemarkTone_)
        return;
    settings_.petRemarkTone_ = tone;
    logSettingInt(L"pet-remark-tone", tone);
    saveSettings();
    // 已收到的评论属于旧语气，撤下后按新语气重新请求。
    playback_.clearAiPetRemarks();
    syncAiSongAnalysis();
    refreshSettingsDialog(true);
}

void App::applyPetRemarkFrequency(int frequency) {
    frequency = std::clamp(frequency, 0, 2);
    if (frequency == settings_.petRemarkFrequency_)
        return;
    settings_.petRemarkFrequency_ = frequency;
    logSettingInt(L"pet-remark-frequency", frequency);
    commitAppearanceSettings();
}

PetRemarkContext App::petRemarkContext() const {
    static constexpr const wchar_t* kWeekdays[] = {L"周日", L"周一", L"周二", L"周三",
                                                   L"周四", L"周五", L"周六"};
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_s(&local, &now);
    PetRemarkContext context;
    const int hour = local.tm_hour;
    context.daypart = hour < 5    ? L"深夜"
                      : hour < 8  ? L"清晨"
                      : hour < 11 ? L"上午"
                      : hour < 13 ? L"中午"
                      : hour < 17 ? L"下午"
                      : hour < 19 ? L"傍晚"
                      : hour < 23 ? L"晚上"
                                  : L"深夜";
    context.weekday = kWeekdays[std::clamp(local.tm_wday, 0, 6)];
    switch (lyricEggFestival_) {
    case LyricEggFestival::NewYear:
        context.festival = L"元旦";
        break;
    case LyricEggFestival::SpringFestival:
        context.festival = L"春节";
        break;
    case LyricEggFestival::Qingming:
        context.festival = L"清明节";
        break;
    case LyricEggFestival::LabourDay:
        context.festival = L"劳动节";
        break;
    case LyricEggFestival::DragonBoat:
        context.festival = L"端午节";
        break;
    case LyricEggFestival::MidAutumn:
        context.festival = L"中秋节";
        break;
    case LyricEggFestival::NationalDay:
        context.festival = L"国庆节";
        break;
    case LyricEggFestival::None:
    default:
        break;
    }
    return context;
}

void App::syncAiSongAnalysis() {
    const bool serviceOn = aiServiceActive();

    const bool eggsEnabled = settings_.aiEasterEggsEnabled_ && serviceOn;
    if (!eggsEnabled)
        playback_.clearAiEasterEggs();
    const bool choreoEnabled =
        settings_.aiPetChoreographyEnabled_ && settings_.petVisible_ && serviceOn;
    if (!choreoEnabled)
        playback_.clearAiPetChoreography();
    const bool remarksEnabled =
        settings_.aiPetRemarksEnabled_ && settings_.petVisible_ && serviceOn;
    if (!remarksEnabled)
        playback_.clearAiPetRemarks();

    bool wantEggs = false;
    if (eggsEnabled && anyHostDisplaysLyricEasterEggs() && playback_.aiEasterEggsRequestable()) {
        const auto& lines = playback_.state().currentLyrics_;
        wantEggs = settings_.simulateWordByWordLyrics_ ||
                   std::any_of(lines.begin(), lines.end(),
                               [](const LyricLine& line) { return !line.chars.empty(); });
    }
    const bool hostShowsPet = (choreoEnabled || remarksEnabled) && anyHostShowsPet();
    const bool wantChoreo = choreoEnabled && hostShowsPet && playback_.aiPetChoreographyRequestable();
    const bool wantRemarks = remarksEnabled && hostShowsPet && playback_.aiPetRemarksRequestable();

    if (!wantEggs && !wantChoreo && !wantRemarks)
        return;

    std::wstring apiKey;
    if (!ai_secondary::loadApiKey(apiKey)) {
        aiApiKeyConfigured_ = false;
        refreshSettingsDialog(true);
        return;
    }

    // 按实际生效的模型归组：使用同一模型的彩蛋、宠物编排与评论自动合并为单次请求。
    std::vector<AiSongAnalysisBatchOptions> batches;
    auto bucketFor = [&](AiFeature feature) -> AiSongAnalysisBatchOptions& {
        const std::wstring& model = settings_.effectiveAiModel(feature);
        for (auto& batch : batches) {
            if (batch.service.model == model)
                return batch;
        }
        AiSongAnalysisBatchOptions batch;
        batch.service = AiServiceConfig{settings_.aiBaseUrl_, model, apiKey};
        batches.push_back(std::move(batch));
        return batches.back();
    };

    if (wantEggs) {
        auto& batch = bucketFor(AiFeature::EasterEggs);
        batch.wantEasterEggs = true;
        batch.easterEggsCacheDir = aiEasterEggsCacheDir();
    }
    if (wantChoreo) {
        auto& batch = bucketFor(AiFeature::PetChoreography);
        batch.wantPetChoreography = true;
        batch.petChoreographyCacheDir = aiPetChoreographyCacheDir();
    }
    if (wantRemarks) {
        auto& batch = bucketFor(AiFeature::PetRemarks);
        batch.wantPetRemarks = true;
        if (settings_.petRemarkTone_ > 0) {
            batch.petRemarkTone = static_cast<PetRemarkTone>(
                std::clamp(settings_.petRemarkTone_ - 1, 0, kPetRemarkToneCount - 1));
        }
        batch.petRemarkContext = petRemarkContext();
        batch.petRemarksCacheDir = aiPetRemarksCacheDir();
    }

    for (const auto& batch : batches)
        playback_.requestAiSongAnalysis(batch);
}

void App::applyOnboardingPreset(int preset) {
    struct Preset {
        bool spectrum;
        uint32_t lyricEffects;
        uint32_t spectrumEffects;
        bool songToast;
        bool mediaCard;
        int frameRate; // 0 为 30 Hz，1 为 60 Hz
    };
    const uint32_t followLight = lyricEffectBit(LyricEffect::FollowLight);
    const std::array<Preset, 4> presets{{
        {false, 0, 0, false, false, 1},
        {true, followLight, 0, true, true, 1},
        {true,
         followLight | lyricEffectBit(LyricEffect::LongNoteGlow) |
             lyricEffectBit(LyricEffect::Spotlight) | lyricEffectBit(LyricEffect::PopIn),
         spectrumEffectBit(SpectrumEffect::Glow), true, true, 1},
        {false, 0, 0, false, false, 0},
    }};
    if (preset < 0 || preset >= static_cast<int>(presets.size()))
        return;
    const Preset& value = presets[static_cast<size_t>(preset)];
    // 预设不包含星尘跟唱，不会与辅助歌词或逐字浮波产生互斥。
    settings_.lyricEffects_ = value.lyricEffects;
    settings_.spectrumEffects_ = value.spectrumEffects;
    settings_.frameRate_ = value.frameRate;
    settings_.hoverPlaybackControls_ = true;
    settings_.hoverControlStyle_ =
        value.mediaCard ? HoverControlStyle::Popup : HoverControlStyle::Inline;
    settings_.songToastEnabled_ = value.songToast;
    settings_.spectrumOn_ = value.spectrum;
    if (settings_.spectrumOn_)
        taskbarSpectrumSuppressedForNoSpace_ = false;
    syncSpectrumWithMode();
    logSettingInt(L"onboarding-preset", preset);
    commitAppearanceSettings();
}

std::optional<AiTrackMatchOptions> App::aiTrackMatchOptions(const SmtcSnapshot& snap,
                                                            bool identifyFirst) {
    if (!settings_.aiTrackMatchEnabled_ || !aiServiceActive() ||
        (identifyFirst && !aiTrackMatchIdentifiesFirst(snap)))
        return std::nullopt;
    AiTrackMatchOptions options;
    if (!resolveAiServiceConfig(AiFeature::TrackMatch, options.service))
        return std::nullopt;
    options.cacheDir = aiTrackMatchCacheDir();
    return options;
}

std::wstring App::onlineLyricsCacheDir() const {
    const std::wstring dir = configDir();
    return dir.empty() ? std::wstring() : dir + L"\\online_lyrics";
}

std::wstring App::coverCacheDir() const {
    const std::wstring dir = configDir();
    return dir.empty() ? std::wstring() : dir + L"\\cover_cache";
}

std::wstring App::aiSecondaryCacheDir() const {
    const std::wstring dir = configDir();
    return dir.empty() ? std::wstring() : dir + L"\\ai_secondary_lyrics";
}

std::wstring App::aiTrackMatchCacheDir() const {
    const std::wstring dir = configDir();
    return dir.empty() ? std::wstring() : dir + L"\\ai_track_match";
}

std::wstring App::aiSyllableTimingCacheDir() const {
    const std::wstring dir = configDir();
    return dir.empty() ? std::wstring() : dir + L"\\ai_syllable_timing";
}

std::wstring App::aiEasterEggsCacheDir() const {
    const std::wstring dir = configDir();
    return dir.empty() ? std::wstring() : dir + L"\\ai_easter_eggs";
}

std::wstring App::aiPetChoreographyCacheDir() const {
    const std::wstring dir = configDir();
    return dir.empty() ? std::wstring() : dir + L"\\ai_pet_choreography";
}

std::wstring App::aiPetRemarksCacheDir() const {
    const std::wstring dir = configDir();
    return dir.empty() ? std::wstring() : dir + L"\\ai_pet_remarks";
}

std::vector<fluent::FluentMenuItem> App::aiTranslationStyleMenuItems(int idBase) const {
    std::vector<fluent::FluentMenuItem> items;
    for (int i = 0; i < kAiTranslationStyleCount; ++i) {
        fluent::FluentMenuItem item;
        item.id = idBase + i;
        item.text = aiTranslationStyleLabel(static_cast<AiTranslationStyle>(i));
        item.checked = static_cast<int>(settings_.aiTranslationStyle_) == i;
        items.push_back(std::move(item));
    }
    return items;
}

void App::showAiTranslationStyleMenu() {
    if (!settingsDialog || !settingsDialog->isOpen())
        return;
    POINT pt{};
    GetCursorPos(&pt);
    fluent::FluentMenu::show(settingsDialog->hwnd(), pt, aiTranslationStyleMenuItems(1),
                             [this](int cmd) { applyAiTranslationStyle(cmd - 1); });
}

bool App::aiServiceConfigured() const {
    return !settings_.aiBaseUrl_.empty() && !settings_.aiModel_.empty() && aiApiKeyConfigured_;
}

bool App::aiServiceActive() const {
    return settings_.aiServiceEnabled_ && aiServiceConfigured();
}

ManualSearchAiSettings App::manualSearchAiSettings() const {
    ManualSearchAiSettings value;
    value.serviceConfigured = aiServiceActive();
    value.secondaryEnabled = settings_.aiSecondaryEnabled_ && value.serviceConfigured;
    value.trackMatchEnabled = settings_.aiServiceEnabled_ && settings_.aiTrackMatchEnabled_;
    value.style = settings_.aiTranslationStyle_;
    return value;
}

void App::syncManualSearchAi() {
    if (manualSearchDialog && manualSearchDialog->isOpen())
        manualSearchDialog->syncAiSettings();
}

std::optional<ManualSearchAiService> App::manualSearchAiService() {
    if (!aiServiceActive())
        return std::nullopt;
    ManualSearchAiService value;
    if (!resolveAiServiceConfig(AiFeature::Secondary, value.service))
        return std::nullopt;
    value.trackMatchService = value.service;
    value.trackMatchService.model = settings_.effectiveAiModel(AiFeature::TrackMatch);
    value.secondaryCacheDir = aiSecondaryCacheDir();
    value.trackMatchCacheDir = aiTrackMatchCacheDir();
    return value;
}

bool App::aiSecondaryAvailable() const {
    return settings_.aiSecondaryEnabled_ && aiServiceActive();
}

SecondaryVersion App::aiSecondaryVersion(AiSecondaryKind kind, AiTranslationStyle style) const {
    if (kind == AiSecondaryKind::Romanization)
        return {.ai = true};
    return {true, style};
}

bool App::aiSecondaryOffered(AiSecondaryKind kind) const {
    return aiSecondaryAvailable() && playback_.aiSecondaryApplicable(kind);
}

bool App::alwaysAiTranslationApplies() const {
    return aiSecondaryAvailable() && settings_.aiAlwaysTranslate_ &&
           !playback_.state().currentLyricsFromManual_;
}

SecondaryVersion App::effectiveSecondaryVersion(AiSecondaryKind kind) const {
    // 服务配置失效（如清空接口地址或 API Key）同样退回原歌词。
    if (!aiSecondaryAvailable())
        return {};
    if (const auto& choice = playback_.secondaryChoice(kind))
        return *choice;
    if (kind == AiSecondaryKind::Translation && alwaysAiTranslationApplies())
        return aiSecondaryVersion(kind, settings_.aiTranslationStyle_);
    return {};
}

void App::syncAiSecondary(bool userInitiated) {
    // 取消在途请求后设置页的“正在生成”提示需要同步收起。
    const auto anyPending = [this] {
        return playback_.aiSecondaryTask(AiSecondaryKind::Translation).pending ||
               playback_.aiSecondaryTask(AiSecondaryKind::Romanization).pending;
    };
    const bool wasPending = anyPending();
    bool started = false;
    std::optional<AiServiceConfig> service;
    for (const auto kind : {AiSecondaryKind::Translation, AiSecondaryKind::Romanization}) {
        const SecondaryVersion target = effectiveSecondaryVersion(kind);
        if (!target.ai || !playback_.aiSecondaryApplicable(kind)) {
            playback_.showSourceSecondary(kind);
            continue;
        }
        if (playback_.shownSecondary(kind) == target) {
            playback_.cancelAiSecondary(kind);
            continue;
        }
        // 只为正在显示的一类发起请求；另一类在切换显示时再同步，避免无用请求。
        // 不再显示的一类（关闭辅助歌词、切换类型）取消其在途请求。
        const bool displayed = settings_.secondaryLyricEnabled_ &&
                               settings_.preferRomanization_ ==
                                   (kind == AiSecondaryKind::Romanization);
        if (!displayed) {
            playback_.cancelAiSecondary(kind);
            continue;
        }
        if (!service) {
            AiServiceConfig resolved;
            if (!resolveAiServiceConfig(AiFeature::Secondary, resolved))
                continue;
            service = std::move(resolved);
        }
        started = playback_.requestAiSecondary(kind, *service, target, aiSecondaryCacheDir(),
                                               userInitiated) ||
                  started;
    }
    if (started || wasPending != anyPending())
        refreshSettingsDialog(true);
}

void App::chooseSecondaryVersion(AiSecondaryKind kind, const SecondaryVersion& version) {
    const bool translation = kind == AiSecondaryKind::Translation;
    runtime_log::writef(L"[action][menu] secondary-version kind=%ls ai=%d style=%S",
                        translation ? L"translation" : L"romanization", version.ai ? 1 : 0,
                        aiTranslationStyleCode(version.style));
    if (translation && version.ai && alwaysAiTranslationApplies()) {
        // 「始终使用 AI 翻译」生效时，菜单中的 AI 版本与设置同步。
        playback_.setSecondaryChoice(kind, std::nullopt);
        if (settings_.aiTranslationStyle_ != version.style) {
            settings_.aiTranslationStyle_ = version.style;
            runtime_log::writef(L"[settings] ai-translation-style=%S",
                                aiTranslationStyleCode(version.style));
            saveSettings();
        }
    } else {
        playback_.setSecondaryChoice(kind, version);
    }
    applySecondaryChoice(!translation, true);
    refreshSettingsDialog(true);
}

std::wstring App::aiSecondaryStatusText() const {
    if (!settings_.aiServiceEnabled_ || !settings_.aiSecondaryEnabled_)
        return {};
    const auto& translation = playback_.aiSecondaryTask(AiSecondaryKind::Translation);
    const auto& romanization = playback_.aiSecondaryTask(AiSecondaryKind::Romanization);
    if (translation.pending)
        return std::wstring(L"正在生成 AI 翻译（") +
               aiTranslationStyleLabel(translation.version.style) + L"）…";
    if (romanization.pending)
        return L"正在生成 AI 罗马音…";
    const auto kind = settings_.preferRomanization_ ? AiSecondaryKind::Romanization
                                                    : AiSecondaryKind::Translation;
    const auto& selected = settings_.preferRomanization_ ? romanization : translation;
    if (selected.failed && selected.version == effectiveSecondaryVersion(kind))
        return L"AI 补全失败：" + selected.error;
    return {};
}

void App::editAiServiceField(int field) {
    aiServiceFieldDialog_.reset();
    auto dialog = std::make_unique<IdleAppNameDialog>();
    HWND parent = settingsDialog ? settingsDialog->hwnd() : trayHwnd;
    bool created = false;
    if (field == 0) {
        created = dialog->create(GetModuleHandleW(nullptr), parent, settings_.aiBaseUrl_,
                                 L"设置 AI 接口地址",
                                 L"填写服务商提供的 OpenAI 兼容接口 Base URL",
                                 L"输入接口地址", 512);
    } else {
        created = dialog->create(GetModuleHandleW(nullptr), parent, std::wstring(),
                                 L"设置 AI API Key", L"保存在 Windows 凭据管理器；留空可清除",
                                 L"输入 API Key", 512);
    }
    if (!created)
        return;
    dialog->setApplyCallback([this, field](const std::wstring& text) {
        const size_t begin = text.find_first_not_of(L" \t\r\n");
        const std::wstring value =
            begin == std::wstring::npos
                ? std::wstring()
                : text.substr(begin, text.find_last_not_of(L" \t\r\n") - begin + 1);
        if (field == 0) {
            settings_.aiBaseUrl_ = value;
            runtime_log::writef(L"[settings] ai-base-url=%s", value.c_str());
            saveSettings();
        } else {
            ai_secondary::saveApiKey(value);
            std::wstring stored;
            aiApiKeyConfigured_ = ai_secondary::loadApiKey(stored);
            runtime_log::writef(L"[settings] ai-api-key configured=%d", aiApiKeyConfigured_ ? 1 : 0);
        }
        resetAiServiceStatus();
        aiModelListCache_.clear();
        aiModelListCachedBaseUrl_.clear();
        playback_.clearAiSyllables();
        playback_.clearAiEasterEggs();
        playback_.clearAiPetChoreography();
        playback_.clearAiPetRemarks();
        syncAiSecondary(true);
        syncAiSyllables();
        syncAiSongAnalysis();
        syncManualSearchAi();
        refreshSettingsDialog(true);
    });
    aiServiceFieldDialog_ = std::move(dialog);
    aiServiceFieldDialog_->show();
}

void App::resetAiServiceStatus() {
    ++aiConnectionTestRevision_;
    aiConnectionTesting_ = false;
    aiConnectionStatus_.clear();
    ++aiModelListRevision_;
    aiModelsLoading_ = false;
    aiModelStatus_.clear();
}

void App::pickAiModel(AiFeature target) {
    if (!settings_.aiServiceEnabled_ || aiModelsLoading_ || settings_.aiBaseUrl_.empty() ||
        !aiApiKeyConfigured_)
        return;
    GetCursorPos(&aiModelMenuPoint_);
    aiModelPickerTarget_ = target;
    if (!aiModelListCache_.empty() && aiModelListCachedBaseUrl_ == settings_.aiBaseUrl_) {
        showAiModelMenu(target);
        return;
    }
    fetchAiModels(target, false);
}

void App::fetchAiModels(AiFeature target, bool forceRefresh) {
    if (!settings_.aiServiceEnabled_ || aiModelsLoading_ || settings_.aiBaseUrl_.empty() ||
        !aiApiKeyConfigured_)
        return;
    if (forceRefresh) {
        aiModelListCache_.clear();
        aiModelListCachedBaseUrl_.clear();
    }
    AiServiceConfig service{settings_.aiBaseUrl_, {}, {}};
    if (!ai_secondary::loadApiKey(service.apiKey)) {
        aiApiKeyConfigured_ = false;
        refreshSettingsDialog(true);
        return;
    }
    aiModelPickerTarget_ = target;
    aiModelListRequestBaseUrl_ = settings_.aiBaseUrl_;
    aiModelsLoading_ = true;
    aiModelStatus_ = L"正在获取模型列表…";
    const uint64_t revision = ++aiModelListRevision_;
    playback_.listAiModelsAsync(
        std::move(service), [window = appMessageHwnd_, revision](AiModelListResult result) {
            auto* payload = new AiModelListPayload{revision, std::move(result)};
            if (!PostMessageW(window, kMsgAiModelListReady, 0, reinterpret_cast<LPARAM>(payload)))
                delete payload;
        });
    refreshSettingsDialog(true);
}

void App::onAiModelListReady(std::unique_ptr<AiModelListPayload> payload) {
    if (!payload || payload->revision != aiModelListRevision_)
        return;
    aiModelsLoading_ = false;
    if (!payload->result.ok) {
        aiModelStatus_ = L"获取模型列表失败：" + payload->result.error;
        refreshSettingsDialog(true);
        return;
    }
    aiModelStatus_.clear();
    aiModelListCache_ = std::move(payload->result.models);
    aiModelListCachedBaseUrl_ = aiModelListRequestBaseUrl_;
    refreshSettingsDialog(true);
    if (!settingsDialog || !settingsDialog->isOpen())
        return;
    showAiModelMenu(aiModelPickerTarget_);
}

void App::showAiModelMenu(AiFeature target) {
    if (!settingsDialog || !settingsDialog->isOpen() || aiModelListCache_.empty())
        return;

    // 保留接口返回顺序。菜单没有滚动能力：总数超过 kMaxItems 时按服务商分组为子菜单，
    // 单个服务商仍超过上限时再按顺序拆成若干段。
    constexpr size_t kMaxItems = 20;
    const auto models = std::make_shared<const std::vector<AiModelInfo>>(aiModelListCache_);
    const int kCmdFollowDefault = static_cast<int>(models->size()) + 1;
    const int kCmdRefreshModels = static_cast<int>(models->size()) + 2;
    const std::wstring currentValue =
        target == AiFeature::Default ? settings_.aiModel_ : settings_.aiModelOverride(target);

    auto modelItems = [&](const std::vector<size_t>& indices) {
        std::vector<fluent::FluentMenuItem> items;
        for (const size_t i : indices) {
            const AiModelInfo& model = (*models)[i];
            // 显示名在本级重复时（如多个服务商的同名模型）改用 id 区分。
            const bool nameUnique =
                !model.name.empty() &&
                std::count_if(indices.begin(), indices.end(), [&](size_t other) {
                    return (*models)[other].name == model.name;
                }) == 1;
            fluent::FluentMenuItem item;
            item.id = static_cast<int>(i) + 1;
            item.text = nameUnique ? model.name : model.id;
            item.checked = !currentValue.empty() && model.id == currentValue;
            items.push_back(std::move(item));
        }
        return items;
    };
    auto anySelected = [&](const std::vector<size_t>& indices) {
        return !currentValue.empty() &&
               std::any_of(indices.begin(), indices.end(),
                           [&](size_t i) { return (*models)[i].id == currentValue; });
    };
    std::vector<std::pair<std::wstring, std::vector<size_t>>> groups;
    for (size_t i = 0; i < models->size(); ++i) {
        const std::wstring& key = (*models)[i].group;
        auto it = std::find_if(groups.begin(), groups.end(),
                               [&](const auto& group) { return group.first == key; });
        if (it == groups.end()) {
            groups.push_back({key, {}});
            it = groups.end() - 1;
        }
        it->second.push_back(i);
    }
    std::vector<fluent::FluentMenuItem> menu;
    if (target != AiFeature::Default) {
        fluent::FluentMenuItem follow;
        follow.id = kCmdFollowDefault;
        follow.text = settings_.aiModel_.empty()
                          ? std::wstring(L"跟随默认模型")
                          : L"跟随默认模型（" + settings_.aiModel_ + L"）";
        follow.checked = currentValue.empty();
        menu.push_back(std::move(follow));
        fluent::FluentMenuItem sep;
        sep.separator = true;
        menu.push_back(std::move(sep));
    }
    if (models->size() <= kMaxItems || groups.size() <= 1) {
        std::vector<size_t> all;
        for (const auto& group : groups)
            all.insert(all.end(), group.second.begin(), group.second.end());
        if (all.size() <= kMaxItems) {
            auto flat = modelItems(all);
            menu.insert(menu.end(), std::make_move_iterator(flat.begin()),
                        std::make_move_iterator(flat.end()));
            groups.clear();
        }
    }
    for (const auto& [key, indices] : groups) {
        const std::wstring title = key.empty() ? std::wstring(L"其他") : key;
        const size_t parts = (indices.size() + kMaxItems - 1) / kMaxItems;
        for (size_t part = 0; part < parts; ++part) {
            const std::vector<size_t> slice(
                indices.begin() + static_cast<ptrdiff_t>(part * kMaxItems),
                indices.begin() +
                    static_cast<ptrdiff_t>(std::min(indices.size(), (part + 1) * kMaxItems)));
            fluent::FluentMenuItem group;
            group.text = parts > 1 ? title + L"（" + std::to_wstring(part + 1) + L"）" : title;
            group.rightText = std::to_wstring(slice.size());
            group.checked = anySelected(slice);
            group.submenu = modelItems(slice);
            menu.push_back(std::move(group));
        }
    }
    {
        fluent::FluentMenuItem sep;
        sep.separator = true;
        menu.push_back(std::move(sep));
        fluent::FluentMenuItem refresh;
        refresh.id = kCmdRefreshModels;
        refresh.text = L"刷新模型列表";
        menu.push_back(std::move(refresh));
    }

    fluent::FluentMenu::show(settingsDialog->hwnd(), aiModelMenuPoint_, std::move(menu),
                             [this, models, target, kCmdFollowDefault, kCmdRefreshModels](int cmd) {
                                 if (cmd == kCmdRefreshModels) {
                                     fetchAiModels(target, true);
                                     return;
                                 }
                                 if (cmd == kCmdFollowDefault && target != AiFeature::Default) {
                                     applyAiModel(target, L"");
                                     return;
                                 }
                                 if (cmd <= 0 || static_cast<size_t>(cmd) > models->size())
                                     return;
                                 applyAiModel(target, (*models)[static_cast<size_t>(cmd) - 1].id);
                             });
}

void App::applyAiModel(AiFeature target, const std::wstring& model) {
    auto refreshSecondary = [this] {
        // 已展示的旧模型 AI 辅助歌词先撤回接口内容，再按新模型重新同步。
        playback_.showSourceSecondary(AiSecondaryKind::Translation);
        playback_.showSourceSecondary(AiSecondaryKind::Romanization);
        syncAiSecondary(true);
    };

    if (target == AiFeature::Default) {
        if (model == settings_.aiModel_)
            return;
        settings_.aiModel_ = model;
        runtime_log::writef(L"[settings] ai-model=%s", model.c_str());
        saveSettings();
        ++aiConnectionTestRevision_;
        aiConnectionTesting_ = false;
        aiConnectionStatus_.clear();
        // 只刷新跟随默认模型的功能，已单独指定覆盖模型的功能不受影响。
        if (settings_.aiSecondaryModel_.empty())
            refreshSecondary();
        if (settings_.aiSyllableTimingModel_.empty()) {
            playback_.clearAiSyllables();
            syncAiSyllables();
        }
        bool refreshAnalysis = false;
        if (settings_.aiEasterEggsModel_.empty()) {
            playback_.clearAiEasterEggs();
            refreshAnalysis = true;
        }
        if (settings_.aiPetChoreographyModel_.empty()) {
            playback_.clearAiPetChoreography();
            refreshAnalysis = true;
        }
        if (settings_.aiPetRemarksModel_.empty()) {
            playback_.clearAiPetRemarks();
            refreshAnalysis = true;
        }
        if (refreshAnalysis)
            syncAiSongAnalysis();
        if (settings_.aiTrackMatchModel_.empty() && settings_.aiTrackMatchEnabled_) {
            playback_.invalidateAiTrackMatchCacheState();
            playback_.startAiTrackMatch();
        }
        syncManualSearchAi();
        refreshSettingsDialog(true);
        return;
    }

    std::wstring& slot = settings_.aiModelOverrideMutable(target);
    if (slot == model)
        return;
    slot = model;
    runtime_log::writef(L"[settings] ai-feature-model feature=%d model=%s",
                        static_cast<int>(target), model.empty() ? L"<default>" : model.c_str());
    saveSettings();
    switch (target) {
    case AiFeature::Secondary:
        refreshSecondary();
        break;
    case AiFeature::SyllableTiming:
        playback_.clearAiSyllables();
        syncAiSyllables();
        break;
    case AiFeature::EasterEggs:
        playback_.clearAiEasterEggs();
        syncAiSongAnalysis();
        break;
    case AiFeature::PetChoreography:
        playback_.clearAiPetChoreography();
        syncAiSongAnalysis();
        break;
    case AiFeature::PetRemarks:
        playback_.clearAiPetRemarks();
        syncAiSongAnalysis();
        break;
    case AiFeature::TrackMatch:
        playback_.invalidateAiTrackMatchCacheState();
        if (settings_.aiTrackMatchEnabled_)
            playback_.startAiTrackMatch();
        break;
    case AiFeature::Default:
    default:
        break;
    }
    syncManualSearchAi();
    refreshSettingsDialog(true);
}

void App::testAiConnection() {
    if (aiConnectionTesting_ || !aiServiceActive())
        return;
    AiServiceConfig service{settings_.aiBaseUrl_, settings_.aiModel_, {}};
    if (!ai_secondary::loadApiKey(service.apiKey)) {
        aiApiKeyConfigured_ = false;
        refreshSettingsDialog(true);
        return;
    }
    aiConnectionTesting_ = true;
    aiConnectionStatus_ = L"正在测试连接…";
    const uint64_t revision = ++aiConnectionTestRevision_;
    playback_.testAiConnectionAsync(
        std::move(service), [window = appMessageHwnd_, revision](AiConnectionResult result) {
            auto* payload = new AiConnectionTestPayload{revision, std::move(result)};
            if (!PostMessageW(window, kMsgAiConnectionTestReady, 0,
                              reinterpret_cast<LPARAM>(payload)))
                delete payload;
        });
    refreshSettingsDialog(true);
}

void App::onAiConnectionTestReady(std::unique_ptr<AiConnectionTestPayload> payload) {
    if (!payload || payload->revision != aiConnectionTestRevision_)
        return;
    aiConnectionTesting_ = false;
    aiConnectionStatus_ = payload->result.ok ? payload->result.message
                                             : L"连接失败：" + payload->result.message;
    refreshSettingsDialog(true);
}

void App::applyQqLocalLyricsEnabled(bool on) {
    settings_.qqLocalLyricsEnabled_ = on;
    playback_.lyricProvider().setQqLocalLyricsConfig(settings_.qqLocalLyricsEnabled_,
                                                     settings_.qqLocalLyricsPath_);
    logSettingBool(L"qq-local-lyrics", on);
    saveSettings();
    playback_.reloadCurrentLyrics();
}

void App::applyQqLocalLyricsPersistOrder(bool on) {
    settings_.qqLocalLyricsPersistOrder_ = on;
    logSettingBool(L"qq-local-lyrics-persist-order", on);
    saveSettings();
}

void App::applyCustomLocalLyricsEnabled(bool on) {
    settings_.customLocalLyricsEnabled_ = on;
    playback_.lyricProvider().setCustomLocalLyricsConfig(settings_.customLocalLyricsEnabled_,
                                                         settings_.customLocalLyricsPath_);
    syncCustomLocalLyricsScopeToProvider();
    logSettingBool(L"custom-local-lyrics", on);
    saveSettings();
    playback_.reloadCurrentLyrics();
}

void App::syncCustomLocalLyricsScopeToProvider() {
    playback_.lyricProvider().setCustomLocalLyricsScope(settings_.customLocalLyricsScope_,
                                                        settings_.customLocalLyricsPlayers_);
}

void App::applyCustomLocalLyricsScope(int scope) {
    const auto next = scope == 1 ? CustomLocalLyricsScope::SelectedPlayers
                                 : CustomLocalLyricsScope::All;
    if (settings_.customLocalLyricsScope_ == next)
        return;
    settings_.customLocalLyricsScope_ = next;
    syncCustomLocalLyricsScopeToProvider();
    logSettingInt(L"custom-local-lyrics-scope", static_cast<int>(next));
    saveSettings();
    playback_.reloadCurrentLyrics();
}

void App::syncSmtcSelectionConfigToMonitor() {
    SmtcSelectionConfig config;
    config.genericFilter.enabled = settings_.genericSmtcEnabled_;
    config.genericFilter.mode = settings_.genericSmtcFilterMode_;
    config.genericFilter.allowList = settings_.genericSmtcAllowList_;
    config.genericFilter.blockList = settings_.genericSmtcBlockList_;
    if (settings_.usesCustomPlaybackOrder())
        config.highPrioritySources = settings_.highPriorityPlaybackSources_;
    monitor.setSelectionConfig(std::move(config));
}

void App::selectAutomaticPlaybackSource(bool latestFirst) {
    const bool hasCustomOrder = !settings_.highPriorityPlaybackSources_.empty();
    if (!latestFirst && !hasCustomOrder)
        return;

    const bool preferenceChanged = hasCustomOrder && settings_.playbackLatestFirstOverride_ != latestFirst;
    if (preferenceChanged) {
        settings_.playbackLatestFirstOverride_ = latestFirst;
        syncSmtcSelectionConfigToMonitor();
    }
    // 先应用自动选择规则，再解除手动选择。
    monitor.selectSource({});
    if (preferenceChanged)
        saveSettings();
}

void App::setHighPriorityPlaybackSource(const std::wstring& sourceId, bool highPriority) {
    const auto key = player_source::playbackPriorityKey(sourceId);
    if (key.empty())
        return;
    auto& sources = settings_.highPriorityPlaybackSources_;
    const auto index = player_source::playbackPriorityIndex(sources, key);
    if (highPriority == index.has_value())
        return;
    if (highPriority)
        sources.push_back(key);
    else
        sources.erase(sources.begin() + *index);
    runtime_log::writef(L"[action][setting] playback-source-priority source=%s high=%d",
                        key.c_str(), highPriority ? 1 : 0);
    commitPlaybackPriorities();
}

void App::moveHighPriorityPlaybackSource(const std::wstring& sourceId, int direction) {
    auto& sources = settings_.highPriorityPlaybackSources_;
    const auto index = player_source::playbackPriorityIndex(sources, sourceId);
    if (!index)
        return;
    if (direction == -1 && *index > 0)
        std::swap(sources[*index - 1], sources[*index]);
    else if (direction == 1 && *index + 1 < sources.size())
        std::swap(sources[*index], sources[*index + 1]);
    else
        return;
    commitPlaybackPriorities();
}

void App::commitPlaybackPriorities() {
    syncSmtcSelectionConfigToMonitor();
    saveSettings();
    refreshMainMenu();
}

void App::applyGenericSmtcEnabled(bool on) {
    if (settings_.genericSmtcEnabled_ == on)
        return;
    settings_.genericSmtcEnabled_ = on;
    syncSmtcSelectionConfigToMonitor();
    logSettingBool(L"generic-smtc", on);
    refreshSettingsDialog();
    saveSettings();
}

void App::applyGenericSmtcFilterMode(int mode) {
    const auto next = mode == 1   ? GenericSmtcFilterMode::AllowList
                      : mode == 2 ? GenericSmtcFilterMode::BlockList
                                  : GenericSmtcFilterMode::All;
    if (settings_.genericSmtcFilterMode_ == next)
        return;
    settings_.genericSmtcFilterMode_ = next;
    syncSmtcSelectionConfigToMonitor();
    logSettingInt(L"generic-smtc-filter-mode", static_cast<int>(next));
    refreshSettingsDialog();
    saveSettings();
}

void App::setIdleAppNamesVisible(bool show) {
    if (settings_.idleAppNamesVisible_ == show)
        return;
    settings_.idleAppNamesVisible_ = show;
    runtime_log::writef(L"[action][idle-entry] app-names-visibility show=%d", show ? 1 : 0);
    saveSettings();
    refreshSettingsDialog();
    publishPresentationFrame(monitor.snapshot(), {.lyricsChanged = true});
}

void App::applyTickTickEnabled(bool enabled) {
    if (enabled && !idle_.hasTickTickToken()) {
        editTickTickApiToken(true);
        return;
    }
    if (!enabled)
        tickTickEnableAfterTokenSave_ = false;
    idle_.applyTickTickEnabled(enabled);
}

void App::loadSettings() {
    std::wstring dir = configDir();
    if (dir.empty())
        return;
    settingsPath_ = dir + L"\\settings.json";
    idle_.initializeCredentials();
    {
        std::wstring apiKey;
        aiApiKeyConfigured_ = ai_secondary::loadApiKey(apiKey);
    }
    settings_.logDirectory_ = runtime_log::RuntimeLogger::defaultDirectory();
    bool migrateLegacyLogDirectory = false;
    playback_.lyricProvider().setManualOverrideDir(dir + L"\\manual_lyrics");
    playback_.lyricProvider().setOnlineCacheDir(dir + L"\\online_lyrics");
    playback_.cover().setCacheDir(dir + L"\\cover_cache");
    playback_.lyricProvider().setQqLyricOrderDir(dir + L"\\manual_lyrics_settings");
    playback_.lyricProvider().setCustomLocalLyricOrderDir(dir + L"\\local_lyrics_order");
    fluent::setThemeModes(settings_.taskbarThemeMode_, settings_.windowThemeMode_);
    try {
        auto loaded = settings_store::load(std::filesystem::path(settingsPath_));
        if (loaded.status == settings_store::LoadStatus::Missing) {
            onboardingPending_ = true;
            return;
        }
        if (loaded.status == settings_store::LoadStatus::OpenError) {
            diagnostics::self_healing::record(diagnostics::HealingCategory::SettingsFallback,
                                              diagnostics::HealingOutcome::Degraded,
                                              "load_settings_open_error", "fallback_to_defaults");
            showSettingsError(L"load-open",
                              L"无法打开设置文件，可能是权限不足或文件正被其他程序占用。\n\n"
                              L"程序将继续使用当前可用设置。\n\n"
                              L"请检查 settings.json 的访问权限。\n\n"
                              L"设置文件路径：\n" +
                                  settingsPath_);
            return;
        }
        if (loaded.status == settings_store::LoadStatus::ReadError) {
            diagnostics::self_healing::record(diagnostics::HealingCategory::SettingsFallback,
                                              diagnostics::HealingOutcome::Degraded,
                                              "load_settings_read_error", "fallback_to_defaults");
            showSettingsError(L"load-read", L"读取设置文件时发生磁盘或文件系统错误。\n\n"
                                            L"程序将继续使用当前可用设置。\n\n"
                                            L"设置文件路径：\n" +
                                                settingsPath_);
            return;
        }
        if (loaded.status == settings_store::LoadStatus::ParseError) {
            diagnostics::self_healing::record(diagnostics::HealingCategory::SettingsFallback,
                                              diagnostics::HealingOutcome::Degraded,
                                              "load_settings_parse_error", "fallback_to_defaults");
            showSettingsError(L"load-parse", L"设置文件内容无法解析，文件可能已经损坏。\n\n"
                                             L"程序将继续使用当前默认设置。\n\n"
                                             L"请修复或删除 settings.json 后重新启动。\n\n"
                                             L"设置文件路径：\n" +
                                                 settingsPath_);
            return;
        }
        settings_.readJson(loaded.document, idle_.hasTickTickToken(), migrateLegacyLogDirectory);
        playback_.lyricProvider().setQqLocalLyricsConfig(settings_.qqLocalLyricsEnabled_,
                                                         settings_.qqLocalLyricsPath_);
        playback_.lyricProvider().setCustomLocalLyricsConfig(settings_.customLocalLyricsEnabled_,
                                                             settings_.customLocalLyricsPath_);
        syncCustomLocalLyricsScopeToProvider();
        syncSmtcSelectionConfigToMonitor();
    } catch (const std::exception&) {
        showSettingsError(L"load-exception",
                          L"读取设置文件时发生异常，文件可能损坏或当前账户没有访问权限。\n\n"
                          L"程序将继续使用当前可用设置。\n\n"
                          L"设置文件路径：\n" +
                              settingsPath_);
    } catch (...) {
        showSettingsError(L"load-unknown-exception", L"读取设置文件时发生未知错误。\n\n"
                                                     L"程序将继续使用当前可用设置。\n\n"
                                                     L"设置文件路径：\n" +
                                                         settingsPath_);
    }
    // 后端偏好须在创建任何窗口前就位。
    render_backend::setPreferred(settings_.softwareRenderEnabled_ ? RenderBackend::Software
                                                                 : RenderBackend::Hardware);
    idle_.finishSettingsLoad();
    if (migrateLegacyLogDirectory)
        saveSettings();
}

void App::saveSettings() {
    if (settingsPath_.empty())
        return;
    try {
        settings_store::save(std::filesystem::path(settingsPath_), settings_.toJson());
    } catch (const std::exception&) {
        showSettingsError(L"save-exception",
                          L"设置未能保存到磁盘。\n\n"
                          L"请检查磁盘空间、文件权限，或确认 settings.json 未被其他程序占用。\n\n"
                          L"设置文件路径：\n" +
                              settingsPath_);
    } catch (...) {
        showSettingsError(L"save-unknown-exception",
                          L"设置未能保存到磁盘，原因未知。\n\n"
                          L"请检查磁盘空间、文件权限，或确认 settings.json 未被其他程序占用。\n\n"
                          L"设置文件路径：\n" +
                              settingsPath_);
    }
    refreshSettingsDialog();
}

void App::initializeRuntimeLogger() {
    if (settings_.logDirectory_.empty())
        settings_.logDirectory_ = runtime_log::RuntimeLogger::defaultDirectory();
    runtimeLogger_.start(settings_.logDirectory_, settings_.logRetentionDays_);
    settings_.logDirectory_ = runtimeLogger_.directory();
    settings_.logRetentionDays_ = runtimeLogger_.retentionDays();
    updateRuntimeLogState(monitor.snapshot());
}

void App::setLogDirectory(const std::wstring& path) {
    if (path.empty())
        return;
    runtimeLogger_.setDirectory(path);
    settings_.logDirectory_ = runtimeLogger_.directory();
    saveSettings();
}

void App::setLogRetentionDays(int days) {
    settings_.logRetentionDays_ = std::clamp(days, 0, 3650);
    runtimeLogger_.setRetentionDays(settings_.logRetentionDays_);
    saveSettings();
}

void App::applyQqLocalLyricsPath(const std::wstring& selectedPath) {
    if (selectedPath.empty() || selectedPath == settings_.qqLocalLyricsPath_)
        return;
    runtime_log::writef(L"[action][qq-local-lyrics] directory-changed path=%s",
                        selectedPath.c_str());
    settings_.qqLocalLyricsPath_ = selectedPath;
    saveSettings();
    refreshSettingsDialog();
    if (settings_.qqLocalLyricsEnabled_) {
        playback_.lyricProvider().setQqLocalLyricsConfig(true, settings_.qqLocalLyricsPath_);
        playback_.reloadCurrentLyrics();
    }
}

void App::applyCustomLocalLyricsPath(const std::wstring& selectedPath) {
    if (selectedPath.empty() || selectedPath == settings_.customLocalLyricsPath_)
        return;
    runtime_log::writef(L"[action][custom-local-lyrics] directory-changed path=%s",
                        selectedPath.c_str());
    settings_.customLocalLyricsPath_ = selectedPath;
    saveSettings();
    refreshSettingsDialog();
    if (settings_.customLocalLyricsEnabled_) {
        playback_.lyricProvider().setCustomLocalLyricsConfig(true,
                                                             settings_.customLocalLyricsPath_);
        playback_.reloadCurrentLyrics();
    }
}

LRESULT CALLBACK App::updatePromptWndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        auto* app = reinterpret_cast<App*>(cs->lpCreateParams);
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        if (app)
            app->updatePromptHwnd_ = h;
    }

    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (!app)
        return DefWindowProcW(h, msg, wp, lp);
    if (LRESULT result = 0;
        h == app->updatePromptHwnd_ && app->updatePromptCaption_.handle(msg, wp, lp, result))
        return result;

    switch (msg) {
    case WM_CREATE:
        app->updatePromptBackdrop_ = fluent::styleDialogWindow(h);
        app->updatePromptSurface_.initialize(h, app->updatePromptBackdrop_);
        app->updatePromptCaption_.attach(h, app->updatePromptSurface_, WS_CAPTION | WS_SYSMENU,
                                         WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE, {});
        app->updatePromptCaption_.setTitle(settings_icon::Kind::Download,
                                           app->updatePromptPreview_ ? L"发现新版本（预览）"
                                                                     : L"发现新版本");
        app->layoutUpdatePrompt();
        app->updatePromptCaption_.update(app->updatePromptBackdrop_);
        return 0;
    case WM_SIZE:
        app->layoutUpdatePrompt();
        app->updatePromptSurface_.invalidate();
        return 0;
    case WM_DPICHANGED: {
        fluent::applyDialogDpiChange(h, wp, reinterpret_cast<RECT*>(lp), WS_CAPTION | WS_SYSMENU,
                                     WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE, 500.0f, 280.0f);
        app->layoutUpdatePrompt();
        app->updatePromptSurface_.invalidate();
        return 0;
    }
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
        app->updatePromptBackdrop_ = fluent::restyleDialogWindow(h, app->updatePromptBackdrop_);
        app->updatePromptSurface_.setBackdrop(app->updatePromptBackdrop_);
        app->updatePromptCaption_.update(app->updatePromptBackdrop_);
        app->layoutUpdatePrompt();
        app->updatePromptSurface_.invalidate();
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(h, &ps);
        app->updatePromptSurface_.paint(
            hdc, app->updatePromptBackdrop_,
            [app](fluent::FluentDialogSurface::Painter& painter, float width, float height) {
                app->paintUpdatePrompt(painter, width, height);
            });
        EndPaint(h, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        app->updatePromptSurface_.eraseBackground(reinterpret_cast<HDC>(wp),
                                                  app->updatePromptBackdrop_);
        return 1;
    case WM_MOUSEMOVE: {
        if (!GetCapture()) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, h, 0};
            TrackMouseEvent(&tme);
        }
        const float s = app->updatePromptSurface_.dipScale();
        const int id = app->hitTestUpdatePrompt(GET_X_LPARAM(lp) / s, GET_Y_LPARAM(lp) / s);
        if (id != app->updatePromptHoverId_) {
            app->updatePromptHoverId_ = id;
            app->updatePromptSurface_.invalidate();
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        app->updatePromptHoverId_ = 0;
        app->updatePromptSurface_.invalidate();
        return 0;
    case WM_LBUTTONDOWN: {
        SetFocus(h);
        app->updatePromptFocusVisible_ = false;
        const float s = app->updatePromptSurface_.dipScale();
        app->updatePromptPressedId_ =
            app->hitTestUpdatePrompt(GET_X_LPARAM(lp) / s, GET_Y_LPARAM(lp) / s);
        if (app->updatePromptPressedId_ != 0) {
            app->updatePromptFocusedId_ = app->updatePromptPressedId_;
            SetCapture(h);
        }
        app->updatePromptSurface_.invalidate();
        return 0;
    }
    case WM_LBUTTONUP: {
        const float s = app->updatePromptSurface_.dipScale();
        const int hit = app->hitTestUpdatePrompt(GET_X_LPARAM(lp) / s, GET_Y_LPARAM(lp) / s);
        const int pressed = app->updatePromptPressedId_;
        app->updatePromptPressedId_ = 0;
        if (GetCapture() == h)
            ReleaseCapture();
        if (pressed != 0 && pressed == hit)
            app->onUpdatePromptCommand(pressed);
        if (app->updatePromptHwnd_ == h)
            app->updatePromptSurface_.invalidate();
        return 0;
    }
    case WM_CAPTURECHANGED:
        app->updatePromptPressedId_ = 0;
        app->updatePromptSurface_.invalidate();
        return 0;
    case WM_GETDLGCODE:
        return DLGC_WANTALLKEYS | DLGC_WANTTAB;
    case WM_KEYDOWN:
        if (wp == VK_TAB) {
            app->focusStepUpdatePrompt((GetKeyState(VK_SHIFT) & 0x8000) ? -1 : 1);
            return 0;
        }
        if (wp == VK_ESCAPE) {
            app->closeUpdatePrompt();
            return 0;
        }
        if (wp == VK_SPACE || wp == VK_RETURN) {
            app->onUpdatePromptCommand(app->updatePromptFocusedId_);
            return 0;
        }
        break;
    case WM_SETFOCUS:
        app->updatePromptSurface_.invalidate();
        return 0;
    case WM_KILLFOCUS:
        app->updatePromptFocusVisible_ = false;
        app->updatePromptSurface_.invalidate();
        return 0;
    case WM_CLOSE:
        app->closeUpdatePrompt();
        return 0;
    case WM_DESTROY:
        app->updatePromptSurface_.discard();
        app->updatePromptHwnd_ = nullptr;
        app->updatePromptHoverId_ = 0;
        app->updatePromptPressedId_ = 0;
        app->updatePromptPreview_ = false;
        app->updatePromptLatestVersion_.clear();
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

const LyricAppearance& App::currentLyricAppearance() const {
    return lyricAppearanceForTheme(fluent::isDarkMode(fluent::ThemeTarget::Taskbar));
}

const LyricAppearance& App::lyricAppearanceForTheme(bool dark) const {
    if (settings_.lyricAppearanceGlobal_)
        return settings_.globalLyricAppearance_;
    return dark ? settings_.darkLyricAppearance_ : settings_.lightLyricAppearance_;
}

COLORREF App::effectivePlayedColor() const {
    return effectivePlayedColor(currentLyricAppearance());
}

COLORREF App::effectivePlayedColor(const LyricAppearance& appearance) const {
    return (settings_.lyricFollowAlbum_ &&
            (playback_.state().hasAlbumColor_ || playback_.state().hasRetainedAlbumColor_))
               ? playback_.state().albumColor_
               : appearance.played;
}

COLORREF App::effectiveFloatingCardBackgroundColor() const {
    return settings_.floatingCardBackgroundColorCustomized_ ? settings_.floatingCardBackgroundColor_
                                                            : defaultFloatingCardBackgroundColor();
}

void App::applyFloatingCardBackgroundColor(COLORREF color) {
    if (!editingMonitorScope().inlineLayout)
        return;
    settings_.floatingCardBackgroundColor_ = color;
    settings_.floatingCardBackgroundColorCustomized_ = true;
    runtime_log::writef(L"[action][floating-card] background-color=#%02X%02X%02X", GetRValue(color),
                        GetGValue(color), GetBValue(color));
    commitAppearanceSettings();
    syncToastCardThemes();
}

void App::applyFontColors() { publishTaskbarAppearance(); }

void App::applyFontAppearance() { publishTaskbarAppearance(); }

void App::applyUiFont() {
    const auto revision = fluent::uiFontRevision();
    const bool useDefault = settings_.uiFontSource_ == UiFontSource::Default;
    const AppSettings defaults;
    const auto& family = useDefault ? defaults.uiFontFamily_
        : settings_.uiFontSource_ == UiFontSource::FollowGeneral ? settings_.fontFamily_
                                                                : settings_.uiFontFamily_;
    fluent::setUiFont(family, useDefault ? defaults.uiFontStyle_ : settings_.uiFontStyle_);
    if (revision == fluent::uiFontRevision())
        return;
    refreshThemeWindows();
    // 各显示线程自行重建其拥有的字体与布局资源。
    forEachHost([](TaskbarHost* host) { host->refreshTheme(); });
}

void App::setAutoCheckOnStartup(bool enabled) {
    if (settings_.autoCheckOnStartup_ == enabled)
        return;
    settings_.autoCheckOnStartup_ = enabled;
    runtime_log::writef(L"[action][update] auto-check=%s", enabled ? L"on" : L"off");
    if (startupUpdateCheck_)
        startupUpdateCheck_->setEnabled(enabled);
    saveSettings();
}

void App::setUseSystemUpdateNotification(bool useSystem) {
    if (settings_.useSystemUpdateNotification_ == useSystem)
        return;
    settings_.useSystemUpdateNotification_ = useSystem;
    runtime_log::writef(L"[action][update] notify-style=%s", useSystem ? L"system" : L"dialog");
    saveSettings();
}

void App::applyUpdateCheckPersistedState(const StartupUpdateCheck::PersistedState& state) {
    if (settings_.updateLastCheckUnixSec_ == state.lastCheckUnixSec &&
        settings_.updateGithubEtag_ == state.githubEtag &&
        settings_.updateGithubEtagVersion_ == state.githubEtagVersion &&
        settings_.updateGiteeEtag_ == state.giteeEtag &&
        settings_.updateGiteeEtagVersion_ == state.giteeEtagVersion &&
        settings_.skippedUpdateVersion_ == state.skippedVersion)
        return;
    settings_.updateLastCheckUnixSec_ = state.lastCheckUnixSec;
    settings_.updateGithubEtag_ = state.githubEtag;
    settings_.updateGithubEtagVersion_ = state.githubEtagVersion;
    settings_.updateGiteeEtag_ = state.giteeEtag;
    settings_.updateGiteeEtagVersion_ = state.giteeEtagVersion;
    settings_.skippedUpdateVersion_ = state.skippedVersion;
    saveSettings();
}

SettingsState App::currentSettingsState() const {
    SettingsState st;
    const bool vertical = taskbarVertical_;
    const TaskbarAppearance view = appearanceForHost(vertical);
    st.idleTextEnabled = settings_.idleTextEnabled_;
    st.idleTextMode = static_cast<int>(settings_.idleTextMode_);
    st.quickStartEnabled = settings_.quickStartEnabled_;
    st.idleQuoteSource = settings_.idleQuoteSource_ == IdleQuoteSource::Jinrishici ? 1
                         : settings_.idleQuoteSource_ == IdleQuoteSource::Netease  ? 2
                                                                                   : 0;
    st.idleQuoteRefreshInterval =
        settings_.idleQuoteRefreshInterval_ == IdleQuoteRefreshInterval::Hourly    ? 2
        : settings_.idleQuoteRefreshInterval_ == IdleQuoteRefreshInterval::HalfDay ? 1
                                                                                   : 0;
    st.idleQuoteBackground = idleQuoteBackgroundIndex(settings_.idleQuoteBackground_);
    st.idleQuoteBackgroundScope =
        idleQuoteBackgroundScopeIndex(settings_.idleQuoteBackgroundScope_);
    st.idleAppNamesVisible = settings_.idleAppNamesVisible_;
    st.idleApps = settings_.idleApps_;
    st.tickTickEnabled = idle_.tickTickEffectiveEnabled();
    st.tickTickApiTokenConfigured = idle_.hasTickTickToken();
    st.tickTickConnected = idle_.state().tickTickConnected_;
    st.tickTickConnecting = idle_.state().tickTickConnecting_;
    st.tickTickSyncing =
        idle_.state().tickTickTasksLoading_ || !idle_.state().tickTickCompletingTaskId_.empty();
    st.tickTickStatus = idle_.state().tickTickStatus_;
    const EditingMonitorScope scope = editingMonitorScope();
    const MonitorTaskbarSettings& editingProfile = scope.profile;
    const TaskbarHost* editingHost = scope.host;
    st.verticalTaskbar = vertical;
    st.multiMonitorConnected = scope.multiMonitor;
    st.monitorEnabled = scope.enabled;
    st.monitorDisableAllowed = scope.multiMonitor && scope.otherEnabledCount > 0;
    st.editingMonitorHasTaskbar = scope.hasTaskbar;
    st.editingMonitorVertical = scope.vertical;
    st.editingMonitorInlineLayout = scope.inlineLayout;
    st.editingMonitorQuickStartEditable = scope.quickStartEditable;
    st.editingMonitorHoverControlsEditable = scope.hoverControlsEditable;
    st.editingMonitorHorizontalInline = scope.horizontalInline;
    st.editingMonitorAlignmentEditable = scope.alignmentEditable;
    st.editingMonitorLayoutVertical = scope.layoutVertical;
    st.editingMonitorSongInfoEditable = scope.songInfoEditable;
    st.editingMonitorSongInfoPositionEditable = scope.songInfoPositionEditable;
    st.editingMonitorSongInfoAlignmentEditable = scope.songInfoAlignmentEditable;
    st.editingMonitorPauseContentEditable = scope.pauseContentEditable;
    st.editingMonitorSongInfoAbove = scope.songInfoAbove;
    st.editingMonitorDoubleLineEditable = scope.doubleLineEditable;
    st.editingMonitorIdleQuoteAlignmentEditable = scope.idleQuoteAlignmentEditable;
    st.editingMonitorEasterEggsAvailable = scope.easterEggsAvailable;
    st.editingMonitorSongTransitionAvailable = scope.songTransitionAvailable;
    st.editingMonitorSpectrumAvailable = scope.spectrumAvailable;
    st.spectrumHostAvailable = editingProfile.viewMode != TaskbarViewMode::Floating;
    st.taskbarViewMode = static_cast<int>(editingProfile.viewMode);
    st.songTransitionEnabled = settings_.songTransitionEnabled_;
    st.songTransitionStyle = static_cast<int>(settings_.songTransitionStyle_);
    st.taskbarMonitorLabel = taskbarMonitorLabel();
    st.mediaSessionAlive = monitor.snapshot().sessionAlive;
    st.appBarEdge = editingProfile.appBarEdge == AppBarEdge::Bottom ? 1 : 0;
    st.floatingStyle = static_cast<int>(editingProfile.floating.style);
    st.floatingCapsuleAutoHide = editingProfile.floating.capsuleAutoHide;
    st.floatingCapsuleVertical = editingProfile.floating.capsuleVertical;
    st.floatingInvertBackground = editingProfile.floating.invertBackground;
    st.floatingBarScale = editingProfile.floating.barScalePercent;
    st.floatingBarSecondaryScale = editingProfile.floating.barSecondaryScalePercent;
    st.floatingBarSecondaryEffects = editingProfile.floating.barSecondaryEffects;
    st.floatingPanelScale = editingProfile.floating.panelScalePercent;
    st.floatingPanelLines = editingProfile.floating.panelVisibleLines;
    st.floatingPanelPitch = editingProfile.floating.panelPitch;
    st.floatingPanelYaw = editingProfile.floating.panelYaw;
    st.floatingPanelArrangement = static_cast<int>(editingProfile.floating.panelArrangement);
    st.floatingPanelControls = editingProfile.floating.panelControls;
    st.floatingPanelFanCurvature = editingProfile.floating.panelFanCurvature;
    st.floatingPanelDepthBlur = editingProfile.floating.panelDepthBlur;
    st.floatingPanelDepthBlurStrength = editingProfile.floating.panelDepthBlurStrength;
    st.embeddedWidthPercent = editingProfile.embeddedWidthPercent;
    st.embeddedVerticalLengthPercent = editingProfile.embeddedVerticalLengthPercent;
    st.floatingBackgroundOpacity =
        editingProfile.floating.style == FloatingStyle::Capsule
            ? editingProfile.floating.capsuleBackgroundOpacity
        : editingProfile.floating.style == FloatingStyle::LyricPanel
            ? editingProfile.floating.panelBackgroundOpacity
            : editingProfile.floating.barBackgroundOpacity;
    st.floatingTopmost = editingProfile.floating.topmost;
    st.floatingIgnoreFullscreen = editingProfile.floating.ignoreFullscreenRenderMode;
    st.floatingLocked = editingProfile.floating.locked;
    st.immersiveBackgroundBlur = editingProfile.immersiveBackgroundBlur;
    st.dockBackgroundBlur = editingProfile.dockBackgroundBlur;
    st.immersiveBackgroundAdjustment = editingProfile.immersiveBackgroundAdjustment;
    st.dockBackgroundAdjustment = editingProfile.dockBackgroundAdjustment;
    st.backgroundBlurSupported = editingHost ? editingHost->backgroundBlurAvailable()
                                             : (!taskbarHost || taskbarHost->backgroundBlurAvailable());
    st.embeddedResourceMonitor = editingProfile.embeddedResourceMonitor;
    st.embeddedAutoWidth = settings_.embeddedAutoWidth_;
    st.embeddedMaxWidth = settings_.embeddedMaxWidth_;
    st.resourceDoubleClickLaunch = settings_.resourceDoubleClickLaunch_;
    if (!settings_.resourceLaunchApp_.empty()) {
        const size_t slash = settings_.resourceLaunchApp_.find_last_of(L"\\/");
        st.resourceLaunchAppName = slash == std::wstring::npos
                                       ? settings_.resourceLaunchApp_
                                       : settings_.resourceLaunchApp_.substr(slash + 1);
    }
    st.resourceMonitorActive =
        std::any_of(settings_.monitorTaskbarSettings_.begin(),
                    settings_.monitorTaskbarSettings_.end(),
                    [](const MonitorTaskbarSettings& profile) {
                        return profile.embeddedResourceMonitor && profile.hasAnyResourceMetric();
                    });
    st.dockResourceCpuUsage = editingProfile.dockResourceCpuUsage;
    st.dockResourceMemoryUsage = editingProfile.dockResourceMemoryUsage;
    st.dockResourceGpuUsage = editingProfile.dockResourceGpuUsage;
    st.dockResourceDownload = editingProfile.dockResourceDownload;
    st.dockResourceUpload = editingProfile.dockResourceUpload;
    st.dockResourceCpuFrequency = editingProfile.dockResourceCpuFrequency;
    st.dockResourceDiskUsage = editingProfile.dockResourceDiskUsage;
    st.dockResourceBatteryUsage = editingProfile.dockResourceBatteryUsage;
    st.dockResourceSmallFont = editingProfile.dockResourceSmallFont;
    st.dockResourceLabelStyle = static_cast<int>(editingProfile.dockResourceLabelStyle);
    st.dockResourcePlacement =
        editingProfile.dockResourcePlacement == ResourcePlacement::Start ? 0 : 1;
    st.dockResourceOrder = editingProfile.dockResourceOrder;
    st.resourceHardwareSelection = settings_.resourceHardwareSelection_;
    st.resourcePublicNetworkProbe = settings_.resourcePublicNetworkProbe_;
    st.autoStartMode = static_cast<int>(autoStartMode());
    st.resourceHardwareCatalog = resourceHardwareCatalog_;
    st.songInfoVisible = view.songInfoVisible;
    st.songInfoContent = static_cast<int>(settings_.songInfoContent_);
    st.songInfoPosition = static_cast<int>(settings_.songInfoPosition_);
    st.songInfoAlignment = static_cast<int>(settings_.songInfoAlignment_);
    st.albumCoverVisible = settings_.albumCoverVisible_;
    st.platformIconVisible = settings_.platformIconVisible_;
    st.pauseHideLyrics = settings_.pauseHideLyrics_;
    st.pauseHideCover = settings_.pauseHideCover_;
    st.pauseHideSongInfo = settings_.pauseHideSongInfo_;
    st.coverEffect = settings_.albumCoverEffect_;
    st.spectrumOn = settings_.spectrumOn_;
    st.spectrumStyle = spectrumStyleIndex(settings_.spectrumStyle_);
    st.spectrumColor = settings_.spectrumColor_;
    st.spectrumCustomColor = settings_.spectrumCustomColor_;
    st.spectrumFollowAlbum = settings_.spectrumFollowAlbum_;
    st.spectrumGradient = settings_.spectrumGradient_;
    st.spectrumEffects = settings_.spectrumEffects_;
    st.spectrumBackground = settings_.spectrumBackground_;
    st.spectrumOpacity = settings_.spectrumOpacity_;
    st.progressBackground = settings_.progressBackground_;
    st.progressBackgroundOpacity = settings_.progressBackgroundOpacity_;
    st.taskbarBackground = settings_.taskbarBackground_;
    st.coverBackgroundOpacity = settings_.coverBackgroundOpacity_;
    st.renderMode = renderMode_;
    st.frameRate = settings_.frameRate_;
    st.softwareRenderEnabled = settings_.softwareRenderEnabled_;
    st.fullscreenRenderModeEnabled = settings_.fullscreenRenderModeEnabled_;
    st.fullscreenRenderMode = settings_.fullscreenRenderMode_ == RenderMode::Low       ? 0
                              : settings_.fullscreenRenderMode_ == RenderMode::Minimal ? 2
                                                                                       : 1;
    st.fullscreenRenderModeMonitorLabel = fullscreenRenderModeMonitorLabel();
    st.taskbarContextMenu = settings_.taskbarContextMenuEnabled_;
    st.petVisible = settings_.petVisible_;
    st.petEmbeddedVisible = settings_.petEmbeddedVisible_;
    st.hoverControls = settings_.hoverPlaybackControls_;
    st.hoverControlStyle = settings_.hoverControlStyle_ == HoverControlStyle::Popup ? 1 : 0;
    st.inlineControlDisplayMode =
        settings_.inlineControlDisplayMode_ == InlineControlDisplayMode::Always ? 1 : 0;
    st.showOtherAppVolumes = settings_.showOtherAppVolumes_;
    st.floatingCardTrigger = settings_.floatingCardTrigger_ == MediaPopupTrigger::Click ? 1 : 0;
    st.floatingCardBackground = static_cast<int>(settings_.floatingCardBackground_);
    st.floatingCardBackgroundColor = effectiveFloatingCardBackgroundColor();
    st.floatingCardFollowAlbum = settings_.floatingCardFollowAlbum_;
    st.floatingCardAutoTextContrast = settings_.floatingCardAutoTextContrast_;
    st.floatingCardLyricPanel = settings_.floatingCardLyricPanel_;
    st.songToastEnabled = settings_.songToastEnabled_;
    st.songToastDurationSec = settings_.songToastDurationSec_;
    st.songToastSkipFullscreen = settings_.songToastSkipFullscreen_;
    st.songToastPosition = static_cast<int>(settings_.songToastPosition_);
    st.songToastFollowMouseMonitor = settings_.songToastFollowMouseMonitor_;
    st.songToastInteractive = settings_.songToastInteractive_;
    st.songToastPreviewAvailable =
        st.mediaSessionAlive && !presentation_.frame().media.title.empty();
    st.batteryAlertEnabled = settings_.batteryAlertEnabled_;
    st.batteryAlertDurationSec = settings_.batteryAlertDurationSec_;
    st.batteryAlertSkipFullscreen = settings_.batteryAlertSkipFullscreen_;
    st.batteryAlertPosition = static_cast<int>(settings_.batteryAlertPosition_);
    st.batteryAlertFollowMouseMonitor = settings_.batteryAlertFollowMouseMonitor_;
    st.batteryAlertSummary = batteryAlertSummary();
    st.taskbarThemeMode = settings_.taskbarThemeMode_;
    st.windowThemeMode = settings_.windowThemeMode_;
    st.followAlbum = settings_.lyricFollowAlbum_;
    st.lyricPlayedGradient = settings_.lyricPlayedGradient_;
    st.simulateWordByWordLyrics = settings_.simulateWordByWordLyrics_;
    st.interludeIndicator = settings_.interludeIndicator_;
    st.interludeIndicatorStyle = static_cast<int>(settings_.interludeIndicatorStyle_);
    st.convertTraditionalChinese = settings_.convertTraditionalChinese_;
    // 双行与对齐展示保存的偏好，临时限制由设置页按当前配置显示器推导。
    st.doubleLineLyrics = settings_.doubleLineLyricsEnabled_;
    st.compactTaskbar = scope.compact;
    st.lyricEffects = settings_.lyricEffects_;
    st.lyricAlignment = static_cast<int>(settings_.lyricAlignment_);
    st.idleQuoteAlignment = static_cast<int>(settings_.idleQuoteAlignment_);
    st.secondaryEnabled =
        view.secondaryLyricMode.translation || view.secondaryLyricMode.romanization;
    st.preferRomanization = settings_.preferRomanization_;
    const bool aiSecondaryPossible = aiSecondaryOffered(AiSecondaryKind::Translation) ||
                                     aiSecondaryOffered(AiSecondaryKind::Romanization);
    st.secondaryAvailability =
        playback_.state().lyricLoading_ ? SecondaryLyricAvailability::Loading
        : (!playback_.state().currentHasTranslation_ &&
           !playback_.state().currentHasRomanization_ && !aiSecondaryPossible)
            ? SecondaryLyricAvailability::Unavailable
            : SecondaryLyricAvailability::Available;
    st.secondaryAiStatus = aiSecondaryStatusText();
    st.aiServiceEnabled = settings_.aiServiceEnabled_;
    st.aiSecondaryEnabled = settings_.aiSecondaryEnabled_;
    st.aiTranslationStyle = static_cast<int>(settings_.aiTranslationStyle_);
    st.aiAlwaysTranslate = settings_.aiAlwaysTranslate_;
    st.aiTrackMatchEnabled = settings_.aiTrackMatchEnabled_;
    st.aiSyllableTimingEnabled = settings_.aiSyllableTimingEnabled_;
    st.aiEasterEggsEnabled = settings_.aiEasterEggsEnabled_;
    st.aiPetChoreographyEnabled = settings_.aiPetChoreographyEnabled_;
    st.aiPetRemarksEnabled = settings_.aiPetRemarksEnabled_;
    st.petRemarkTone = settings_.petRemarkTone_;
    st.petRemarkFrequency = settings_.petRemarkFrequency_;
    st.aiTrackMatchFirstPlayers = settings_.aiTrackMatchFirstPlayers_;
    prepareGenericSmtcRuleIcons(st.aiTrackMatchFirstPlayers);
    st.aiBaseUrl = settings_.aiBaseUrl_;
    st.aiModel = settings_.aiModel_;
    st.aiSecondaryModel = settings_.aiSecondaryModel_;
    st.aiSyllableTimingModel = settings_.aiSyllableTimingModel_;
    st.aiEasterEggsModel = settings_.aiEasterEggsModel_;
    st.aiPetChoreographyModel = settings_.aiPetChoreographyModel_;
    st.aiPetRemarksModel = settings_.aiPetRemarksModel_;
    st.aiTrackMatchModel = settings_.aiTrackMatchModel_;
    st.aiModelsLoading = aiModelsLoading_;
    st.aiModelStatus = aiModelStatus_;
    st.aiApiKeyConfigured = aiApiKeyConfigured_;
    st.aiConnectionTesting = aiConnectionTesting_;
    st.aiConnectionStatus = aiConnectionStatus_;
    st.mediaCacheLimitMb = settings_.mediaCacheLimitMb_;
    st.aiCacheLimitMb = settings_.aiCacheLimitMb_;
    st.cacheUsageLoading = cacheUsageLoading_ && !cacheUsageReady_;
    st.cacheHasRenewableData = hasAnyRenewableCacheData();
    st.cacheCleanupRunning = cacheCleanupRunning_;
    st.cacheCleanupStatus = cacheCleanupStatus_;
    st.cacheOverviewSummary = cacheOverviewSummary();
    st.cacheItems = buildSettingsCacheItems();
    st.qqLocalLyricsEnabled = settings_.qqLocalLyricsEnabled_;
    st.qqLocalLyricsPersistOrder = settings_.qqLocalLyricsPersistOrder_;
    st.qqLocalLyricsPath = settings_.qqLocalLyricsPath_;
    st.customLocalLyricsEnabled = settings_.customLocalLyricsEnabled_;
    st.customLocalLyricsPath = settings_.customLocalLyricsPath_;
    st.customLocalLyricsScope = static_cast<int>(settings_.customLocalLyricsScope_);
    if (settings_.customLocalLyricsScope_ == CustomLocalLyricsScope::SelectedPlayers) {
        st.customLocalLyricsPlayers = settings_.customLocalLyricsPlayers_;
        prepareGenericSmtcRuleIcons(st.customLocalLyricsPlayers);
    }
    st.genericSmtcEnabled = settings_.genericSmtcEnabled_;
    st.genericSmtcFilterMode = static_cast<int>(settings_.genericSmtcFilterMode_);
    if (settings_.genericSmtcFilterMode_ == GenericSmtcFilterMode::AllowList)
        st.genericSmtcRules = settings_.genericSmtcAllowList_;
    else if (settings_.genericSmtcFilterMode_ == GenericSmtcFilterMode::BlockList)
        st.genericSmtcRules = settings_.genericSmtcBlockList_;
    prepareGenericSmtcRuleIcons(st.genericSmtcRules);
    const auto prioritySources = settings_.highPriorityPlaybackSources_;
    for (const auto& id : prioritySources)
        st.playbackPriorities.push_back({id, playbackSourceDisplayName(id)});
    st.playerOpenRules = settings_.playerOpenRules_;
    for (auto& rule : st.playerOpenRules)
        prepareGenericSmtcRuleIcon(rule.player);
    st.plugins.push_back(kugouTimelinePluginInfo());
    st.fontDesc = settings_.fontFamily_ + L", " +
                  std::to_wstring(static_cast<int>(std::lround(settings_.fontSize_))) + L"px, " +
                  fontWeightName(settings_.fontWeight_);
    if (isItalicFontStyle(settings_.fontStyle_))
        st.fontDesc += L", 斜体";
    st.uiFontSource = settings_.uiFontSource_;
    const bool useDefault = settings_.uiFontSource_ == UiFontSource::Default;
    const AppSettings defaults;
    const auto& uiFamily = useDefault ? defaults.uiFontFamily_
        : settings_.uiFontSource_ == UiFontSource::FollowGeneral ? settings_.fontFamily_
                                                                : settings_.uiFontFamily_;
    const auto uiStyle = useDefault ? defaults.uiFontStyle_ : settings_.uiFontStyle_;
    st.uiFontDesc = uiFamily + L", " + fontStyleLabel(uiStyle);
    return st;
}

SettingsActions App::buildSettingsActions() {
    SettingsActions act;
    act.onOpenDocs = [this] { openDocsPage(); };
    act.onOpenOnboarding = [this] { showOnboarding(); };
    act.onOpenFeedback = [] {
        ShellExecuteW(nullptr, L"open", app_info::kFeedbackPageUrl, nullptr, nullptr,
                      SW_SHOWNORMAL);
    };
    act.onOpenAbout = [this] { showAbout(); };
    act.onIdleTextEnabled = [this](bool on) { idle_.applyIdleTextEnabled(on); };
    // 快捷启动出现在悬浮卡片与 Dock 快捷应用按钮中，与设置页可用态共用同一判定。
    act.onQuickStartEnabled = [this](bool on) {
        if (editingMonitorScope().quickStartEditable)
            idle_.applyQuickStartEnabled(on);
    };
    act.onIdleTextMode = [this](int mode) { idle_.applyIdleTextMode(mode); };
    act.onIdleQuoteSource = [this](int source) { idle_.applyIdleQuoteSource(source); };
    act.onIdleQuoteRefreshInterval = [this](int interval) {
        idle_.applyIdleQuoteRefreshInterval(interval);
    };
    act.onIdleQuoteBackground = [this](int background) { applyIdleQuoteBackground(background); };
    act.onIdleQuoteBackgroundScope = [this](int scope) { applyIdleQuoteBackgroundScope(scope); };
    act.onEditIdleWelcome = [this] { editIdleWelcome(); };
    act.onAddIdleApp = [this] {
        if (editingMonitorScope().quickStartEditable)
            pickIdleApp();
    };
    act.onEditIdleApp = [this](int index) {
        if (editingMonitorScope().quickStartEditable)
            editIdleApp(index);
    };
    act.onIdleAppNamesVisible = [this](bool show) {
        if (editingMonitorScope().quickStartEditable)
            setIdleAppNamesVisible(show);
    };
    act.onRemoveIdleApp = [this](int index) {
        if (editingMonitorScope().quickStartEditable)
            removeIdleApp(index);
    };
    act.onReorderIdleApps = [this](int fromIndex, int toIndex) {
        if (editingMonitorScope().quickStartEditable)
            reorderIdleApps(fromIndex, toIndex);
    };
    act.onSongInfoVisible = [this](bool on) { applySongInfoVisible(on); };
    act.onSongInfoContent = [this](int content) { applySongInfoContent(content); };
    act.onSongInfoPosition = [this](int position) { applySongInfoPosition(position); };
    act.onSongInfoAlignment = [this](int alignment) { applySongInfoAlignment(alignment); };
    act.onAlbumCoverVisible = [this](bool on) { applyAlbumCoverVisible(on); };
    act.onPlatformIconVisible = [this](bool on) { applyPlatformIconVisible(on); };
    act.onPauseHideLyrics = [this](bool on) { applyPauseHideLyrics(on); };
    act.onPauseHideCover = [this](bool on) { applyPauseHideCover(on); };
    act.onPauseHideSongInfo = [this](bool on) { applyPauseHideSongInfo(on); };
    act.onCoverEffect = [this](AlbumCoverEffect effect) { applyCoverEffect(effect); };
    act.onTaskbarViewMode = [this](int mode) { applyTaskbarViewMode(mode); };
    act.onSongTransitionEnabled = [this](bool on) { applySongTransitionEnabled(on); };
    act.onSongTransitionStyle = [this](int style) { applySongTransitionStyle(style); };
    act.onChooseTaskbarMonitor = [this] { showTaskbarMonitorMenu(); };
    act.onMonitorEnabled = [this](bool on) { applyMonitorEnabled(on); };
    act.onApplyMonitorSettingsToAll = [this] { applyMonitorSettingsToAll(); };
    act.onAppBarEdge = [this](int edge) { applyAppBarEdge(edge); };
    act.onFloatingStyle = [this](int style) { applyFloatingStyle({}, style); };
    act.onFloatingCapsuleAutoHide = [this](bool on) { applyFloatingCapsuleAutoHide({}, on); };
    act.onFloatingCapsuleVertical = [this](int orientation) {
        applyFloatingCapsuleVertical({}, orientation == 1);
    };
    act.onFloatingInvertBackground = [this](bool on) { applyFloatingInvertBackground({}, on); };
    act.onFloatingTopmost = [this](bool on) { applyFloatingTopmost({}, on); };
    act.onFloatingIgnoreFullscreen = [this](bool on) { applyFloatingIgnoreFullscreen({}, on); };
    act.onFloatingBarScale = [this](int percent) { applyFloatingBarScale(percent); };
    act.onFloatingBarSecondaryScale = [this](int percent) {
        applyFloatingBarSecondaryScale(percent);
    };
    act.onFloatingBarSecondaryEffects = [this](bool on) { applyFloatingBarSecondaryEffects(on); };
    act.onFloatingPanelScale = [this](int percent) { applyFloatingPanelScale(percent); };
    act.onFloatingPanelLines = [this](int lines) { applyFloatingPanelLines(lines); };
    act.onFloatingPanelPitch = [this](int degrees) { applyFloatingPanelPitch(degrees); };
    act.onFloatingPanelYaw = [this](int degrees) { applyFloatingPanelYaw(degrees); };
    act.onFloatingPanelTiltPreset = [this](int preset) { applyFloatingPanelTiltPreset(preset); };
    act.onFloatingPanelArrangement = [this](int arrangement) {
        applyFloatingPanelArrangement(arrangement);
    };
    act.onFloatingPanelControls = [this](bool on) { applyFloatingPanelControls(on); };
    act.onFloatingPanelFanCurvature = [this](int percent) {
        applyFloatingPanelFanCurvature(percent);
    };
    act.onFloatingPanelDepthBlur = [this](bool on) { applyFloatingPanelDepthBlur(on); };
    act.onFloatingPanelDepthBlurStrength = [this](int percent) {
        applyFloatingPanelDepthBlurStrength(percent);
    };
    act.onEmbeddedLength = [this](int percent) { applyEmbeddedLength(percent); };
    act.onFloatingBackgroundOpacity = [this](int percent) {
        applyFloatingBackgroundOpacity(percent);
    };
    act.onFloatingLocked = [this](bool on) { applyFloatingLocked({}, on); };
    act.onImmersiveBackgroundBlur = [this](int percent) { applyImmersiveBackgroundBlur(percent); };
    act.onDockBackgroundBlur = [this](int percent) { applyDockBackgroundBlur(percent); };
    act.onImmersiveBackgroundAdjustment = [this](int mode) {
        applyImmersiveBackgroundAdjustment(mode);
    };
    act.onDockBackgroundAdjustment = [this](int mode) { applyDockBackgroundAdjustment(mode); };
    act.onEmbeddedResourceMonitor = [this](bool on) { applyEmbeddedResourceMonitor(on); };
    act.onEmbeddedAutoWidth = [this](bool on) {
        applyEmbeddedWidthPolicy(on, settings_.embeddedMaxWidth_);
    };
    act.onEmbeddedMaxWidth = [this](int value) {
        applyEmbeddedWidthPolicy(settings_.embeddedAutoWidth_, value);
    };
    act.onResourceDoubleClickLaunch = [this](bool on) { applyResourceDoubleClickLaunch(on); };
    act.onPickResourceLaunchApp = [this] { pickResourceLaunchApp(); };
    act.onDockResourceCpuUsage = [this](bool on) { applyDockResourceCpuUsage(on); };
    act.onDockResourceMemoryUsage = [this](bool on) { applyDockResourceMemoryUsage(on); };
    act.onDockResourceGpuUsage = [this](bool on) { applyDockResourceGpuUsage(on); };
    act.onDockResourceDownload = [this](bool on) { applyDockResourceNetwork(true, on); };
    act.onDockResourceUpload = [this](bool on) { applyDockResourceNetwork(false, on); };
    act.onDockResourceCpuFrequency = [this](bool on) { applyDockResourceCpuFrequency(on); };
    act.onDockResourceDiskUsage = [this](bool on) { applyDockResourceDiskUsage(on); };
    act.onDockResourceBatteryUsage = [this](bool on) { applyDockResourceBatteryUsage(on); };
    act.onResourceHardwareChanged = [this](ResourceHardwareKind kind, const std::wstring& id) {
        applyResourceHardwareSelection(kind, id);
    };
    act.onResourceBatterySelectionChanged =
        [this](const std::vector<std::wstring>& batteries,
               const std::vector<std::wstring>& order) {
            applyResourceBatterySelection(batteries, order);
        };
    act.onResourcePublicNetworkProbe = [this](bool on) { applyResourcePublicNetworkProbe(on); };
    act.onAutoStartMode = [this](int mode) {
        applyAutoStartModeSetting(static_cast<AutoStartMode>(mode));
    };
    act.onDockResourceSmallFont = [this](bool on) { applyDockResourceSmallFont(on); };
    act.onDockResourceLabelStyle = [this](int style) { applyDockResourceLabelStyle(style); };
    act.onDockResourcePlacement = [this](int placement) { applyDockResourcePlacement(placement); };
    act.onDockResourceReorder = [this](int metric, int targetIndex) {
        applyDockResourceReorder(metric, targetIndex);
    };
    act.onSpectrum = [this](bool on) { applySpectrumOn(on); };
    act.onSpectrumStyle = [this](int style) { applySpectrumStyle(style); };
    act.onSpectrumColorMode = [this](int mode) { applySpectrumColorMode(mode); };
    act.onSpectrumColor = [this](COLORREF color) { applySpectrumColor(color); };
    act.onSpectrumGradient = [this](bool on) { applySpectrumGradient(on); };
    act.onLyricPlayedGradient = [this](bool on) {
        settings_.lyricPlayedGradient_ = on;
        logSettingBool(L"lyric-played-gradient", on);
        commitAppearanceSettings();
    };
    act.onSimulateWordByWordLyrics = [this](bool on) {
        settings_.simulateWordByWordLyrics_ = on;
        logSettingBool(L"simulate-word-by-word-lyrics", on);
        commitAppearanceSettings();
        syncAiSyllables();
        syncAiSongAnalysis();
    };
    act.onInterludeIndicator = [this](bool on) {
        settings_.interludeIndicator_ = on;
        logSettingBool(L"interlude-indicator", on);
        commitAppearanceSettings();
        syncSpectrumWithMode();
    };
    act.onInterludeIndicatorStyle = [this](int style) {
        const int normalized = std::clamp(style, 0, 3);
        settings_.interludeIndicatorStyle_ = static_cast<InterludeIndicatorStyle>(normalized);
        logSettingInt(L"interlude-indicator-style", normalized);
        commitAppearanceSettings();
        syncSpectrumWithMode();
    };
    act.onConvertTraditionalChinese = [this](bool on) {
        settings_.convertTraditionalChinese_ = on;
        logSettingBool(L"convert-traditional-chinese", on);
        publishPresentationFrame(monitor.snapshot(), {.lyricsChanged = true});
        saveSettings();
    };
    act.onSpectrumEffect = [this](int effect, bool on) { applySpectrumEffect(effect, on); };
    act.onSpectrumBackground = [this](bool on) { applySpectrumBackground(on); };
    act.onSpectrumOpacity = [this](int percent) { applySpectrumOpacity(percent); };
    act.onProgressBackground = [this](bool on) { applyProgressBackground(on); };
    act.onProgressBackgroundOpacity = [this](int percent) {
        applyProgressBackgroundOpacity(percent);
    };
    act.onTaskbarBackground = [this](int mode) { applyTaskbarBackground(mode); };
    act.onCoverBackgroundOpacity = [this](int percent) { applyCoverBackgroundOpacity(percent); };
    act.onRenderMode = [this](int mode) { applyRenderMode(mode); };
    act.onFrameRate = [this](int value) {
        settings_.frameRate_ = std::clamp(value, 0, 2);
        publishTaskbarAppearance();
        logSettingInt(L"frame-rate", settings_.frameRate_);
        saveSettings();
    };
    act.onFullscreenRenderModeEnabled = [this](bool on) { applyFullscreenRenderModeEnabled(on); };
    act.onSoftwareRender = [this](bool on) { applySoftwareRender(on); };
    act.onFullscreenRenderMode = [this](int index) { applyFullscreenRenderMode(index); };
    act.onChooseFullscreenRenderModeMonitor = [this] { showFullscreenRenderModeMonitorMenu(); };
    act.onTaskbarContextMenu = [this](bool on) { applyTaskbarContextMenu(on); };
    act.onPetVisible = [this](bool on) { applyPetVisible(on); };
    act.onPetEmbeddedVisible = [this](bool on) { applyPetEmbeddedVisible(on); };
    act.onHoverControls = [this](bool on) { applyHoverControls(on); };
    act.onHoverControlStyle = [this](int style) { applyHoverControlStyle(style); };
    act.onInlineControlDisplayMode = [this](int mode) { applyInlineControlDisplayMode(mode); };
    act.onShowOtherAppVolumes = [this](bool on) { applyShowOtherAppVolumes(on); };
    act.onFloatingCardTrigger = [this](int mode) { applyFloatingCardTrigger(mode); };
    act.onFloatingCardBackground = [this](int mode) { applyFloatingCardBackground(mode); };
    act.onFloatingCardBackgroundColor = [this](COLORREF color) {
        applyFloatingCardBackgroundColor(color);
    };
    act.onFloatingCardFollowAlbum = [this](bool on) { applyFloatingCardFollowAlbum(on); };
    act.onFloatingCardAutoTextContrast = [this](bool on) { applyFloatingCardAutoTextContrast(on); };
    act.onFloatingCardLyricPanel = [this](bool on) { applyFloatingCardLyricPanel(on); };
    act.onSongToastEnabled = [this](bool on) { applySongToastEnabled(on); };
    act.onSongToastDuration = [this](int seconds) { applySongToastDuration(seconds); };
    act.onSongToastSkipFullscreen = [this](bool on) { applySongToastSkipFullscreen(on); };
    act.onSongToastPosition = [this](int position) { applySongToastPosition(position); };
    act.onSongToastFollowMouseMonitor = [this](bool follow) {
        applySongToastFollowMouseMonitor(follow);
    };
    act.onSongToastInteractive = [this](bool on) { applySongToastInteractive(on); };
    act.onPreviewSongToast = [this] { notifySongToast(); };
    act.onBatteryAlertEnabled = [this](bool on) { applyBatteryAlertEnabled(on); };
    act.onBatteryAlertDuration = [this](int seconds) { applyBatteryAlertDuration(seconds); };
    act.onBatteryAlertSkipFullscreen = [this](bool on) { applyBatteryAlertSkipFullscreen(on); };
    act.onBatteryAlertPosition = [this](int position) { applyBatteryAlertPosition(position); };
    act.onBatteryAlertFollowMouseMonitor = [this](bool follow) {
        applyBatteryAlertFollowMouseMonitor(follow);
    };
    act.onEditBatteryAlertDevices = [this] { showBatteryAlertDialog(); };
    act.onEditBatteryPoll = [this] { showBatteryPollDialog(); };
    act.onPreviewBatteryAlert = [this] { previewBatteryAlert(); };
    act.onTaskbarTheme = [this](fluent::ThemeMode mode) { applyTaskbarTheme(mode); };
    act.onWindowTheme = [this](fluent::ThemeMode mode) { applyWindowTheme(mode); };
    act.onPickFont = [this] { pickFont(); };
    act.onUiFontSource = [this](UiFontSource source) {
        settings_.uiFontSource_ = source;
        if (source != UiFontSource::Independent && uiFontPickerDialog && uiFontPickerDialog->isOpen())
            uiFontPickerDialog->destroy();
        applyUiFont();
        logSettingInt(L"ui-font-source", static_cast<int>(source));
        saveSettings();
    };
    act.onPickUiFont = [this] { pickUiFont(); };
    act.onFontColorEffect = [this] { showFontColorDialog(); };
    act.onFollowAlbum = [this](bool on) { applyFollowAlbum(on); };
    act.onDoubleLineLyrics = [this](bool on) { applyDoubleLineLyrics(on); };
    act.onLyricEffect = [this](int effect, bool on) { applyLyricEffect(effect, on); };
    act.onLyricAlignment = [this](int a) { applyLyricAlignment(a); };
    act.onIdleQuoteAlignment = [this](int a) { applyIdleQuoteAlignment(a); };
    // 设置页的翻译与罗马音行在歌词上方模式下置灰，保存入口按同一条件拒绝。
    act.onSecondaryEnabled = [this](bool on) {
        if (!editingMonitorScope().songInfoAbove)
            applySecondaryEnabled(on);
    };
    act.onPreferRomanization = [this](bool on) {
        if (!editingMonitorScope().songInfoAbove)
            applyPreferRomanization(on);
    };
    act.onAiServiceEnabled = [this](bool on) { applyAiServiceEnabled(on); };
    act.onAiSecondaryEnabled = [this](bool on) { applyAiSecondaryEnabled(on); };
    act.onPickAiTranslationStyle = [this] { showAiTranslationStyleMenu(); };
    act.onAiAlwaysTranslate = [this](bool on) { applyAiAlwaysTranslate(on); };
    act.onAiTrackMatchEnabled = [this](bool on) { applyAiTrackMatchEnabled(on); };
    act.onAiSyllableTimingEnabled = [this](bool on) { applyAiSyllableTimingEnabled(on); };
    act.onAiEasterEggsEnabled = [this](bool on) { applyAiEasterEggsEnabled(on); };
    act.onAiPetChoreographyEnabled = [this](bool on) { applyAiPetChoreographyEnabled(on); };
    act.onAiPetRemarksEnabled = [this](bool on) { applyAiPetRemarksEnabled(on); };
    act.onPetRemarkTone = [this](int tone) { applyPetRemarkTone(tone); };
    act.onPetRemarkFrequency = [this](int frequency) { applyPetRemarkFrequency(frequency); };
    act.onEditAiBaseUrl = [this] { editAiServiceField(0); };
    act.onPickAiModel = [this] { pickAiModel(AiFeature::Default); };
    act.onPickAiFeatureModel = [this](int feature) {
        pickAiModel(static_cast<AiFeature>(feature));
    };
    act.onEditAiApiKey = [this] { editAiServiceField(1); };
    act.onTestAiConnection = [this] { testAiConnection(); };
    act.onClearCache = [this] { clearAllRenewableCaches(); };
    act.onClearCacheCategory = [this](CacheCategory category) { clearCacheCategory(category); };
    act.onMediaCacheLimit = [this](int option) { applyMediaCacheLimit(option); };
    act.onAiCacheLimit = [this](int option) { applyAiCacheLimit(option); };
    act.onRefreshCacheUsage = [this] { requestCacheUsage(); };
    act.onTickTickEnabled = [this](bool on) { applyTickTickEnabled(on); };
    act.onEditTickTickApiToken = [this] { editTickTickApiToken(); };
    act.onTickTickConnect = [this] { idle_.connectTickTick(); };
    act.onTickTickRefresh = [this] { idle_.refreshTickTickTasks(); };
    act.onTickTickDisconnect = [this] { disconnectTickTick(); };
    act.onQqLocalLyricsEnabled = [this](bool on) { applyQqLocalLyricsEnabled(on); };
    act.onQqLocalLyricsPersistOrder = [this](bool on) { applyQqLocalLyricsPersistOrder(on); };
    act.onPickQqLocalLyricsPath = [this] { pickQqLocalLyricsPath(); };
    act.onCustomLocalLyricsEnabled = [this](bool on) { applyCustomLocalLyricsEnabled(on); };
    act.onPickCustomLocalLyricsPath = [this] { pickCustomLocalLyricsPath(); };
    act.onCustomLocalLyricsScope = [this](int scope) { applyCustomLocalLyricsScope(scope); };
    act.onAddCustomLocalLyricsPlayer = [this] {
        showAddPlayerRuleMenu(PlayerRuleList::CustomLocalLyrics);
    };
    act.onRemoveCustomLocalLyricsPlayer = [this](int index) {
        removePlayerRule(PlayerRuleList::CustomLocalLyrics, index);
    };
    act.onAddAiTrackMatchFirstPlayer = [this] {
        showAddPlayerRuleMenu(PlayerRuleList::AiTrackMatchFirst);
    };
    act.onRemoveAiTrackMatchFirstPlayer = [this](int index) {
        removePlayerRule(PlayerRuleList::AiTrackMatchFirst, index);
    };
    act.onGenericSmtcEnabled = [this](bool on) { applyGenericSmtcEnabled(on); };
    act.onGenericSmtcFilterMode = [this](int mode) { applyGenericSmtcFilterMode(mode); };
    act.onAddGenericSmtcApp = [this] { showAddGenericSmtcAppMenu(); };
    act.onRemoveGenericSmtcApp = [this](int index) { removeGenericSmtcRule(index); };
    act.onAddPlaybackPriority = [this] { showAddPlaybackPriorityMenu(); };
    act.onRemovePlaybackPriority = [this](const std::wstring& id) {
        setHighPriorityPlaybackSource(id, false);
    };
    act.onMovePlaybackPriority = [this](const std::wstring& id, int direction) {
        moveHighPriorityPlaybackSource(id, direction);
    };
    act.onAddPlayerOpenRule = [this] { showAddPlayerRuleMenu(PlayerRuleList::OpenProgram); };
    act.onRemovePlayerOpenRule = [this](int index) { removePlayerOpenRule(index); };
    act.onPluginEnabled = [this](const std::wstring& id, bool on) {
        if (id == kugou_timeline::kPluginId)
            applyKugouTimelinePluginEnabled(on);
    };
    act.onInstallPlugin = [this](const std::wstring& id) {
        if (id == kugou_timeline::kPluginId)
            installKugouTimelinePlugin();
    };
    act.onUninstallPlugin = [window = appMessageHwnd_](const std::wstring& id) {
        if (id == kugou_timeline::kPluginId)
            PostMessageW(window, kMsgKugouPluginUninstallRequested, 0, 0);
    };
    return act;
}
} // namespace lyrics_app
