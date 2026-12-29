#include "ui/settings/sections.h"
#include "ui/settings/lyric_section.h"
#include "settings/display_rules.h"
#include "ui/lyric_effects.h"
#include "ui/spectrum_effects.h"
#include <algorithm>

namespace settings_ui {
namespace {

constexpr const wchar_t* kCompactTaskbar = L"小任务栏下暂时停用，任务栏恢复正常大小后自动恢复";
constexpr const wchar_t* kVerticalTaskbar = L"竖向任务栏下停用，任务栏改回横向后恢复";
constexpr const wchar_t* kAiNotConfigured = L"需要先配置接口地址、API Key 和模型";
constexpr const wchar_t* kNoSystemTaskbar = L"当前显示器未开启系统任务栏，仅可使用 Dock 模式或悬浮模式";
constexpr const wchar_t* kBlurUnsupported = L"背景模糊层初始化失败，请查看运行日志中的 dock-backdrop 信息";

NoticeParts say(const wchar_t* text) {
    return {{text}};
}

NoticeParts requireOn(int id) {
    return {{L"需要先开启"}, {{}, id}};
}

NoticeParts requireOff(int id) {
    return {{L"需要先关闭"}, {{}, id}};
}

NoticeParts requireOption(int id, const wchar_t* option) {
    return {{L"需要将"}, {{}, id}, {std::wstring(L"设为「") + option + L"」"}};
}

NoticeParts minimalMode() {
    return {{L"极简模式下停用，将"}, {{}, kIdRenderMode}, {L"切换为其他模式后恢复"}};
}

NoticeParts chooseResourceMetric() {
    return {{L"需要先在"}, {{}, kIdDockResourceMetrics}, {L"中至少勾选一项"}};
}

NoticeParts albumGlowBackdrop() {
    return {{L"动态凝光会覆盖背景模糊层，需要将"}, {{}, kIdTaskbarBackground},
            {L"改为其他选项"}};
}

NoticeParts songInfoAboveLyrics() {
    return {{L"歌曲信息在歌词区域显示时暂停，将"}, {{}, kIdSongInfoPosition},
            {L"改为「独立区域显示」后恢复"}};
}

} // namespace

bool SettingsSections::rowOnPage(int page, int id) const {
    return std::any_of(rows[page].begin(), rows[page].end(),
                       [id](const Row& row) { return row.id == id; });
}

// 判断顺序与各行 enabled 的计算条件一致：先看全局限制，再看所依赖的上级设置。
NoticeParts SettingsSections::disabledReason(int id, int option) const {
    const Row* row = findRow(id);
    if (!row)
        return {};
    if (row->enabled) {
        if (id == kIdTaskbarViewMode && option >= 0) {
            if (!state.editingMonitorHasTaskbar && option <= 1)
                return say(kNoSystemTaskbar);
            if (option == 1 && state.editingMonitorVertical)
                return say(L"沉浸模式只支持横向任务栏");
        }
        if (id == kIdAlignment && option == 1 && settings_ui::fanPanelAlignmentRestricted(state))
            return say(state.multiMonitorConnected
                           ? L"当前配置的显示器为扇形歌词面板，扇形以一侧为圆心转动，只支持左对齐和右对齐"
                           : L"扇形歌词面板以一侧为圆心转动，只支持左对齐和右对齐；切换到平行排列后可选居中");
        if (id == kIdTaskbarBackground && option >= 0 && !state.editingMonitorInlineLayout)
            return say(state.multiMonitorConnected
                           ? L"当前配置的显示器为沉浸或 Dock 模式，只显示动态凝光背景；如需调整其他显示器，可在页面标题右侧切换当前配置显示器"
                           : L"沉浸模式和 Dock 模式只显示动态凝光背景，切换到内嵌或悬浮模式后可选封面模糊和纯色");
        return {};
    }
    const bool minimal = minimalModeActive();
    const bool monitorActive = !state.multiMonitorConnected || state.monitorEnabled;
    auto checked = [this](int rowId) {
        const Row* value = findRow(rowId);
        return value && value->checked;
    };
    auto selected = [this](int rowId) {
        const Row* value = findRow(rowId);
        return value ? value->selected : -1;
    };

    if (rowOnPage(kAiPage, id)) {
        if (id != kIdAiServiceEnabled && !state.aiServiceEnabled)
            return requireOn(kIdAiServiceEnabled);
        switch (id) {
        case kIdAiModel:
            if (state.aiModelsLoading)
                return say(L"正在获取模型列表，请稍候");
            return {{L"需要先填写"}, {{}, kIdAiBaseUrl}, {L"和"}, {{}, kIdAiApiKey}};
        case kIdAiSecondaryModel:
            if (!state.aiSecondaryEnabled)
                return requireOn(kIdAiSecondaryEnabled);
            if (state.aiModelsLoading)
                return say(L"正在获取模型列表，请稍候");
            return {{L"需要先填写"}, {{}, kIdAiBaseUrl}, {L"和"}, {{}, kIdAiApiKey}};
        case kIdAiSyllableTimingModel:
            if (!state.aiSyllableTimingEnabled)
                return requireOn(kIdAiSyllableTimingEnabled);
            if (state.aiModelsLoading)
                return say(L"正在获取模型列表，请稍候");
            return {{L"需要先填写"}, {{}, kIdAiBaseUrl}, {L"和"}, {{}, kIdAiApiKey}};
        case kIdAiEasterEggsModel:
            if (minimal)
                return minimalMode();
            if (!monitorActive)
                return requireOn(kIdMonitorEnabled);
            if (state.taskbarViewMode == 3 && state.floatingStyle == 1)
                return say(state.multiMonitorConnected
                               ? L"当前配置的显示器为悬浮胶囊模式，暂时停用；如需调整其他显示器，可在页面标题右侧切换当前配置显示器"
                               : L"悬浮胶囊中停用，切换到透明歌词条或其他展示模式后恢复");
            if (state.taskbarViewMode == 3 && state.floatingStyle == 2)
                return say(state.multiMonitorConnected
                               ? L"当前配置的显示器为悬浮歌词面板，暂时停用；如需调整其他显示器，可在页面标题右侧切换当前配置显示器"
                               : L"悬浮歌词面板中停用，切换到透明歌词条或其他展示模式后恢复");
            if (state.editingMonitorLayoutVertical)
                return say(kVerticalTaskbar);
            if (state.compactTaskbar)
                return say(kCompactTaskbar);
            if (!state.aiEasterEggsEnabled)
                return requireOn(kIdAiEasterEggsEnabled);
            if (state.aiModelsLoading)
                return say(L"正在获取模型列表，请稍候");
            return {{L"需要先填写"}, {{}, kIdAiBaseUrl}, {L"和"}, {{}, kIdAiApiKey}};
        case kIdAiPetChoreographyModel:
            if (!state.petVisible)
                return requireOn(kIdPetVisible);
            if (!state.aiPetChoreographyEnabled)
                return requireOn(kIdAiPetChoreographyEnabled);
            if (state.aiModelsLoading)
                return say(L"正在获取模型列表，请稍候");
            return {{L"需要先填写"}, {{}, kIdAiBaseUrl}, {L"和"}, {{}, kIdAiApiKey}};
        case kIdAiPetRemarksModel:
            if (!state.petVisible)
                return requireOn(kIdPetVisible);
            if (!state.aiPetRemarksEnabled)
                return requireOn(kIdAiPetRemarksEnabled);
            if (state.aiModelsLoading)
                return say(L"正在获取模型列表，请稍候");
            return {{L"需要先填写"}, {{}, kIdAiBaseUrl}, {L"和"}, {{}, kIdAiApiKey}};
        case kIdAiTrackMatchModel:
            if (!state.aiTrackMatchEnabled)
                return requireOn(kIdAiTrackMatchEnabled);
            if (state.aiModelsLoading)
                return say(L"正在获取模型列表，请稍候");
            return {{L"需要先填写"}, {{}, kIdAiBaseUrl}, {L"和"}, {{}, kIdAiApiKey}};
        case kIdAiTestConnection:
            return say(state.aiConnectionTesting ? L"正在测试连接，请稍候" : kAiNotConfigured);
        case kIdAiAlwaysTranslate:
        case kIdAiTranslationStyle:
            return requireOn(kIdAiSecondaryEnabled);
        case kIdAiTrackMatchEnabled:
        case kIdAiSyllableTimingEnabled:
            return say(kAiNotConfigured);
        case kIdAiEasterEggsEnabled:
            if (minimal)
                return minimalMode();
            if (!monitorActive)
                return requireOn(kIdMonitorEnabled);
            if (state.taskbarViewMode == 3 && state.floatingStyle == 1)
                return say(state.multiMonitorConnected
                               ? L"当前配置的显示器为悬浮胶囊模式，暂时停用；如需调整其他显示器，可在页面标题右侧切换当前配置显示器"
                               : L"悬浮胶囊中停用，切换到透明歌词条或其他展示模式后恢复");
            if (state.taskbarViewMode == 3 && state.floatingStyle == 2)
                return say(state.multiMonitorConnected
                               ? L"当前配置的显示器为悬浮歌词面板，暂时停用；如需调整其他显示器，可在页面标题右侧切换当前配置显示器"
                               : L"悬浮歌词面板中停用，切换到透明歌词条或其他展示模式后恢复");
            if (state.editingMonitorLayoutVertical)
                return say(kVerticalTaskbar);
            if (state.compactTaskbar)
                return say(kCompactTaskbar);
            return say(kAiNotConfigured);
        case kIdAiPetChoreographyEnabled:
        case kIdAiPetRemarksEnabled:
            if (!state.petVisible)
                return requireOn(kIdPetVisible);
            return say(kAiNotConfigured);
        case kIdPetRemarkTone:
        case kIdPetRemarkFrequency:
            if (!state.petVisible)
                return requireOn(kIdPetVisible);
            return requireOn(kIdAiPetRemarksEnabled);
        case kIdAiTrackMatchFirstPlayers:
            return requireOn(kIdAiTrackMatchEnabled);
        default:
            return {};
        }
    }

    if (rowOnPage(kSpectrumPage, id)) {
        if (minimal)
            return minimalMode();
        if (state.renderMode == static_cast<int>(RenderMode::Low))
            return {{L"低渲染模式下不显示频谱，将"}, {{}, kIdRenderMode}, {L"切换为正常后恢复"}};
        if (!monitorActive)
            return requireOn(kIdMonitorEnabled);
        const bool editingVerticalNonAppBar =
            state.editingMonitorVertical &&
            state.taskbarViewMode != static_cast<int>(TaskbarViewMode::AppBar);
        if (editingVerticalNonAppBar && state.spectrumHostAvailable)
            return say(kVerticalTaskbar);
        if (!state.spectrumHostAvailable)
            return say(state.multiMonitorConnected
                           ? L"当前配置的显示器为悬浮模式，不显示频谱；如需调整其他显示器的频谱，可在页面标题右侧切换当前配置显示器"
                           : L"当前配置的显示器为悬浮模式，不显示频谱；切换到其他展示模式后恢复");
        if (id == kIdSpectrum)
            return {};
        if (!state.spectrumOn)
            return requireOn(kIdSpectrum);
        if (id == kIdSpectrumColor)
            return requireOption(kIdSpectrumColorMode, L"自定义颜色");
        if (id == kIdSpectrumBackground || (id == kIdSpectrumOpacity && state.spectrumStyle != 2))
            return requireOption(kIdSpectrumStyle, L"梦幻波浪");
        if (id == kIdSpectrumOpacity)
            return requireOn(kIdSpectrumBackground);
        return {};
    }

    if (id >= kIdLyricEffectFirst && id < kIdLyricEffectFirst + kLyricEffectCount) {
        if (minimal)
            return minimalMode();
        const auto effect = static_cast<LyricEffect>(id - kIdLyricEffectFirst);
        const bool stardust = effect == LyricEffect::Stardust;
        if (stardust && state.taskbarViewMode == 3 && state.floatingStyle == 1)
            return say(L"悬浮胶囊中停用，切换到透明歌词条或其他展示模式后恢复");
        if (stardust && state.compactTaskbar)
            return say(kCompactTaskbar);
        if (stardust && state.editingMonitorSongInfoAbove)
            return songInfoAboveLyrics();
        if (stardust && state.doubleLineLyrics && !settings_ui::panelDoubleLineRestricted(state))
            return requireOff(kIdDoubleLine);
        return {};
    }

    const int viewMode = std::clamp(selected(kIdTaskbarViewMode), 0, 3);
    const bool hasTaskbar = state.editingMonitorHasTaskbar;
    const bool multi = state.multiMonitorConnected;
    // 当前配置显示器的竖排布局包括竖向任务栏与竖向胶囊。
    auto verticalLayout = [this] {
        return state.taskbarViewMode == 3 ? say(L"竖向胶囊中停用，切换为横向胶囊后恢复")
                                          : say(kVerticalTaskbar);
    };
    auto floatingBarCover = [multi] {
        return say(multi ? L"当前配置的显示器为透明歌词条，不显示封面与歌曲信息；如需调整其他显示器，可在页面标题右侧切换当前配置显示器"
                         : L"透明歌词条不显示封面与歌曲信息，切换到其他悬浮样式或展示模式后可调整");
    };
    auto expandedBackground = [multi] {
        return say(multi ? L"当前配置的显示器为沉浸或 Dock 模式，不显示该背景；如需调整其他显示器，可在页面标题右侧切换当前配置显示器"
                         : L"沉浸模式和 Dock 模式不显示该背景，切换到内嵌或悬浮模式后可调整");
    };
    auto expandedCard = [multi] {
        return say(multi ? L"当前配置的显示器为沉浸或 Dock 模式，不展开悬浮卡片；如需调整其他显示器，可在页面标题右侧切换当前配置显示器"
                         : L"沉浸模式和 Dock 模式不展开悬浮卡片，切换到内嵌或悬浮模式后可调整");
    };
    auto quickStartHidden = [multi] {
        return say(multi ? L"当前配置的显示器为沉浸模式，不显示快捷启动入口；如需调整其他显示器，可在页面标题右侧切换当前配置显示器"
                         : L"沉浸模式不显示快捷启动入口，切换到内嵌、悬浮或 Dock 模式后可调整");
    };
    // 歌词面板只承载内嵌控件，由展示模式页的面板开关单独控制。
    const bool editingLyricPanel = state.taskbarViewMode == 3 && state.floatingStyle == 2;
    auto lyricPanelControls = [] {
        return NoticeParts{{L"歌词面板不使用此设置，播放控件改由展示模式页的"},
                           {{}, kIdFloatingPanelControls},
                           {L"单独开启"}};
    };
    const bool anyMetric = state.dockResourceCpuUsage || state.dockResourceMemoryUsage ||
                           state.dockResourceDownload || state.dockResourceUpload ||
                           state.dockResourceGpuUsage || state.dockResourceCpuFrequency ||
                           state.dockResourceDiskUsage || state.dockResourceBatteryUsage;
    // 低电量提醒是全局功能，不受当前编辑显示器是否启用限制，只受极简模式与总开关约束。
    const bool batteryAlertRow = id == kIdBatteryAlert || id == kIdBatteryAlertDevices ||
                                 id == kIdBatteryAlertDuration ||
                                 id == kIdBatteryAlertSkipFullscreen ||
                                 id == kIdBatteryAlertPosition || id == kIdBatteryAlertMonitor ||
                                 id == kIdBatteryAlertPreview;
    if (batteryAlertRow) {
        if (minimal)
            return minimalMode();
        return id == kIdBatteryAlert ? NoticeParts{} : requireOn(kIdBatteryAlert);
    }
    if ((rowOnPage(kTaskbarModePage, id) || rowOnPage(kResourceMonitorPage, id)) &&
        !monitorActive)
        return requireOn(kIdMonitorEnabled);

    switch (id) {
    case kIdPickUiFont:
        return requireOption(kIdUiFontSource, L"独立选择");
    case kIdPetEmbeddedVisible:
        return requireOn(kIdPetVisible);
    case kIdSongInfo:
    case kIdAlbumCover:
        return !monitorActive ? requireOn(kIdMonitorEnabled) : floatingBarCover();
    case kIdSongInfoContent:
    case kIdSongInfoPosition:
    case kIdSongInfoAlignment:
        if (!monitorActive)
            return requireOn(kIdMonitorEnabled);
        if (!state.editingMonitorSongInfoEditable)
            return floatingBarCover();
        if (!checked(kIdSongInfo))
            return requireOn(kIdSongInfo);
        if (id == kIdSongInfoPosition)
            return say(multi ? L"当前配置的显示器为悬浮模式，歌曲信息固定按分栏显示；如需调整其他显示器，可在页面标题右侧切换当前配置显示器"
                             : L"悬浮模式的歌曲信息固定按分栏显示，切换到内嵌、沉浸或 Dock 模式后可调整");
        if (id == kIdSongInfoAlignment)
            return verticalLayout();
        return {};
    case kIdPlatformIcon:
        if (!monitorActive)
            return requireOn(kIdMonitorEnabled);
        if (!state.editingMonitorSongInfoEditable)
            return floatingBarCover();
        return requireOn(kIdAlbumCover);
    case kIdCoverEffect:
        if (!monitorActive)
            return requireOn(kIdMonitorEnabled);
        if (!state.editingMonitorSongInfoEditable)
            return floatingBarCover();
        if (!state.albumCoverVisible)
            return requireOn(kIdAlbumCover);
        return minimal ? minimalMode() : NoticeParts{};
    case kIdPauseHideLyrics:
    case kIdPauseHideCover:
    case kIdPauseHideSongInfo:
        if (!monitorActive)
            return requireOn(kIdMonitorEnabled);
        if (!state.editingMonitorPauseContentEditable)
            return say(multi ? L"当前配置的显示器不是内嵌模式，暂停时保持完整内容；如需调整其他显示器，可在页面标题右侧切换当前配置显示器"
                             : L"仅内嵌模式支持暂停时隐藏内容，切换到内嵌模式后可调整");
        if (id == kIdPauseHideCover)
            return requireOn(kIdAlbumCover);
        return id == kIdPauseHideSongInfo ? requireOn(kIdSongInfo) : NoticeParts{};
    case kIdTaskbarBackground:
    case kIdIdleQuoteBackground:
        if (minimal)
            return minimalMode();
        return !monitorActive ? requireOn(kIdMonitorEnabled) : NoticeParts{};
    case kIdQuickStartEnabled:
        if (minimal)
            return minimalMode();
        if (!monitorActive)
            return requireOn(kIdMonitorEnabled);
        return quickStartHidden();
    case kIdSongToast:
    case kIdSimulateWordByWord:
    case kIdInterludeIndicator:
        return minimal ? minimalMode() : NoticeParts{};
    case kIdInterludeIndicatorStyle:
        if (minimal)
            return minimalMode();
        return requireOn(kIdInterludeIndicator);
    case kIdCoverBackgroundOpacity:
        if (minimal)
            return minimalMode();
        if (!monitorActive)
            return requireOn(kIdMonitorEnabled);
        if (!state.editingMonitorInlineLayout)
            return expandedBackground();
        return requireOption(kIdTaskbarBackground, L"封面模糊");
    case kIdProgressBackground:
    case kIdProgressBackgroundOpacity:
        if (minimal)
            return minimalMode();
        if (!monitorActive)
            return requireOn(kIdMonitorEnabled);
        if (!state.editingMonitorInlineLayout)
            return expandedBackground();
        if (backgroundWaveActive())
            return {{L"与"}, {{}, kIdSpectrumBackground}, {L"共用同一层背景，需要先关闭背景波浪"}};
        return id == kIdProgressBackgroundOpacity ? requireOn(kIdProgressBackground)
                                                  : NoticeParts{};

    case kIdTaskbarMonitor:
    case kIdApplyMonitorToAll:
        return say(L"当前只连接了一台显示器，连接多台显示器后可用");
    case kIdMonitorEnabled:
        return say(state.multiMonitorConnected
                       ? L"至少要保留一台显示器显示；如需全部关闭，请使用右键菜单中的「关闭任务栏歌词」"
                       : L"单显示器下不能在这里关闭；如需关闭，请使用右键菜单中的「关闭任务栏歌词」");
    case kIdAppBarEdge:
    case kIdDockBackgroundAdjustment:
    case kIdDockBackgroundBlur:
        if (viewMode != 2)
            return requireOption(kIdTaskbarViewMode, L"Dock 模式");
        if (albumGlowCoversBackdrop())
            return albumGlowBackdrop();
        return say(kBlurUnsupported);
    case kIdEmbeddedLength:
        if (!hasTaskbar)
            return say(kNoSystemTaskbar);
        return requireOption(kIdTaskbarViewMode, L"内嵌");
    case kIdImmersiveBackgroundAdjustment:
    case kIdImmersiveBackgroundBlur:
        if (!hasTaskbar)
            return say(kNoSystemTaskbar);
        if (state.editingMonitorVertical)
            return say(L"沉浸模式只支持横向任务栏");
        if (viewMode != 1)
            return requireOption(kIdTaskbarViewMode, L"沉浸");
        if (albumGlowCoversBackdrop())
            return albumGlowBackdrop();
        return say(kBlurUnsupported);
    case kIdFloatingStyle:
    case kIdFloatingBackgroundOpacity:
    case kIdFloatingInvertBackground:
    case kIdFloatingTopmost:
    case kIdFloatingIgnoreFullscreen:
    case kIdFloatingLocked:
    case kIdFloatingBarScale:
    case kIdFloatingBarSecondaryScale:
    case kIdFloatingBarSecondaryEffects:
    case kIdFloatingCapsuleAutoHide:
    case kIdFloatingCapsuleOrientation:
    case kIdFloatingPanelScale:
    case kIdFloatingPanelLines:
    case kIdFloatingPanelControls:
    case kIdFloatingPanelArrangement:
    case kIdFloatingPanelFanCurvature:
    case kIdFloatingPanelDepthBlur:
    case kIdFloatingPanelDepthBlurStrength:
    case kIdFloatingPanelTiltPreset:
    case kIdFloatingPanelYaw:
    case kIdFloatingPanelPitch:
        if (viewMode != 3)
            return requireOption(kIdTaskbarViewMode, L"悬浮");
        if (id == kIdFloatingBarScale || id == kIdFloatingBarSecondaryScale ||
            id == kIdFloatingBarSecondaryEffects)
            return requireOption(kIdFloatingStyle, L"透明歌词条");
        if (id == kIdFloatingCapsuleAutoHide || id == kIdFloatingCapsuleOrientation)
            return requireOption(kIdFloatingStyle, L"胶囊");
        if (id == kIdFloatingPanelScale || id == kIdFloatingPanelLines ||
            id == kIdFloatingPanelControls || id == kIdFloatingPanelArrangement ||
            id == kIdFloatingPanelFanCurvature || id == kIdFloatingPanelDepthBlur ||
            id == kIdFloatingPanelDepthBlurStrength || id == kIdFloatingPanelTiltPreset ||
            id == kIdFloatingPanelYaw || id == kIdFloatingPanelPitch) {
            if (state.floatingStyle != 2)
                return requireOption(kIdFloatingStyle, L"歌词面板");
            if (id == kIdFloatingPanelFanCurvature && state.floatingPanelArrangement != 1)
                return requireOption(kIdFloatingPanelArrangement, L"扇形");
            if ((id == kIdFloatingPanelDepthBlur || id == kIdFloatingPanelDepthBlurStrength) &&
                minimal)
                return minimalMode();
            if (id == kIdFloatingPanelDepthBlurStrength && !state.floatingPanelDepthBlur)
                return requireOn(kIdFloatingPanelDepthBlur);
        }
        return {};
    case kIdEmbeddedResourceMonitor:
    case kIdDockResourcePlacement:
        if (!hasTaskbar)
            return say(kNoSystemTaskbar);
        if (viewMode != 0)
            return requireOption(kIdTaskbarViewMode, L"内嵌");
        if (id == kIdDockResourcePlacement && !state.embeddedResourceMonitor)
            return requireOn(kIdEmbeddedResourceMonitor);
        return id == kIdDockResourcePlacement && !anyMetric ? chooseResourceMetric()
                                                           : NoticeParts{};
    case kIdResourceHardwareGpu:
    case kIdResourceHardwareNetwork:
    case kIdResourceHardwareDisk:
    case kIdResourceHardwareBattery:
    case kIdResourceBatteryPoll: {
        const bool resourceVisible =
            viewMode == 2 || (hasTaskbar && viewMode == 0 && state.embeddedResourceMonitor);
        if (!resourceVisible) {
            if (hasTaskbar && viewMode == 0)
                return requireOn(kIdEmbeddedResourceMonitor);
            return say(L"仅 Dock 模式，或内嵌模式开启资源监视时可用");
        }
        const bool metricOn =
            id == kIdResourceHardwareGpu
                ? state.dockResourceGpuUsage
                : id == kIdResourceHardwareNetwork
                      ? (state.dockResourceDownload || state.dockResourceUpload)
                      : id == kIdResourceHardwareDisk ? state.dockResourceDiskUsage
                                                      : state.dockResourceBatteryUsage;
        return metricOn ? NoticeParts{} : say(L"需要先在「显示监控项」中勾选对应监控项");
    }
    case kIdDockResourceMetrics:
    case kIdDockResourceSmallFont:
    case kIdDockResourceLabelStyle: {
        const bool resourceVisible =
            viewMode == 2 || (hasTaskbar && viewMode == 0 && state.embeddedResourceMonitor);
        if (!resourceVisible) {
            if (hasTaskbar && viewMode == 0)
                return requireOn(kIdEmbeddedResourceMonitor);
            return say(L"仅 Dock 模式，或内嵌模式开启资源监视时可用");
        }
        return id != kIdDockResourceMetrics && !anyMetric ? chooseResourceMetric()
                                                          : NoticeParts{};
    }
    case kIdResourcePublicNetworkProbe: {
        const bool resourceVisible =
            viewMode == 2 || (hasTaskbar && viewMode == 0 && state.embeddedResourceMonitor);
        if (!resourceVisible) {
            if (hasTaskbar && viewMode == 0)
                return requireOn(kIdEmbeddedResourceMonitor);
            return say(L"仅 Dock 模式，或内嵌模式开启资源监视时可用");
        }
        return !anyMetric ? chooseResourceMetric() : NoticeParts{};
    }

    case kIdFrameRate:
        return {{state.renderMode == static_cast<int>(RenderMode::Low)
                     ? L"低渲染模式固定约 30 FPS，将"
                     : L"完全停止模式下不绘制动画，将"},
                {{}, kIdRenderMode},
                {L"切换为正常或极简后可调整"}};
    case kIdFullscreenRenderMode:
    case kIdFullscreenRenderModeMonitor:
        return requireOn(kIdFullscreenRenderModeEnabled);
    case kIdMediaCacheLimit:
    case kIdAiCacheLimit:
        return say(L"正在清除缓存，完成后可调整上限");
    case kIdCacheCleanup:
        if (state.cacheCleanupRunning)
            return say(L"正在清除缓存，完成后可再次操作");
        if (state.cacheUsageLoading)
            return say(L"正在统计各类缓存占用，请稍候");
        return say(L"当前没有可清理的缓存内容");

    case kIdHoverControls:
        if (!monitorActive)
            return requireOn(kIdMonitorEnabled);
        if (editingLyricPanel)
            return lyricPanelControls();
        return say(state.multiMonitorConnected
                       ? L"当前配置的显示器为沉浸或 Dock 模式，使用固定的播放控件；如需调整其他显示器，可在页面标题右侧切换当前配置显示器"
                       : L"沉浸模式和 Dock 模式使用固定的播放控件，切换到内嵌或悬浮模式后可调整");
    case kIdHoverControlStyle:
        if (!monitorActive)
            return requireOn(kIdMonitorEnabled);
        if (editingLyricPanel)
            return lyricPanelControls();
        if (!state.editingMonitorInlineLayout)
            return say(state.multiMonitorConnected
                           ? L"当前配置的显示器为沉浸或 Dock 模式，不支持内嵌控件和媒体卡片；如需调整其他显示器，可在页面标题右侧切换当前配置显示器"
                           : L"沉浸模式和 Dock 模式不支持内嵌控件和媒体卡片，切换到内嵌或悬浮模式后可调整");
        if (!checked(kIdHoverControls))
            return requireOn(kIdHoverControls);
        return minimal ? minimalMode() : NoticeParts{};
    case kIdInlineControlDisplayMode:
        if (!monitorActive)
            return requireOn(kIdMonitorEnabled);
        if (editingLyricPanel)
            return lyricPanelControls();
        if (!state.editingMonitorHorizontalInline)
            return say(state.multiMonitorConnected
                           ? L"仅横向内嵌模式和横向悬浮模式可调整，当前配置的显示器不支持；如需调整其他显示器，可在页面标题右侧切换当前配置显示器"
                           : L"仅横向内嵌模式和横向悬浮模式可调整");
        if (!checked(kIdHoverControls))
            return requireOn(kIdHoverControls);
        if (minimal && state.hoverControlStyle == 1)
            return minimalMode();
        return requireOption(kIdHoverControlStyle, L"内嵌控件");
    case kIdFloatingCardLyricPanel:
        // 与可用态一致：只在当前配置显示器展开媒体卡片时可调整。
        if (!monitorActive)
            return requireOn(kIdMonitorEnabled);
        if (editingLyricPanel)
            return lyricPanelControls();
        if (!state.editingMonitorInlineLayout)
            return say(state.multiMonitorConnected
                           ? L"当前配置的显示器为沉浸或 Dock 模式，不支持内嵌控件和媒体卡片；如需调整其他显示器，可在页面标题右侧切换当前配置显示器"
                           : L"沉浸模式和 Dock 模式不支持内嵌控件和媒体卡片，切换到内嵌或悬浮模式后可调整");
        if (minimal)
            return minimalMode();
        if (!checked(kIdHoverControls))
            return requireOn(kIdHoverControls);
        return requireOption(kIdHoverControlStyle, L"媒体卡片");

    case kIdGenericSmtcFilterMode:
        return requireOn(kIdGenericSmtcEnabled);
    case kIdGenericSmtcApps:
        if (!state.genericSmtcEnabled)
            return requireOn(kIdGenericSmtcEnabled);
        return {{L"需要将"}, {{}, kIdGenericSmtcFilterMode}, {L"设为「仅白名单」或「排除黑名单」"}};

    case kIdFloatingCardTrigger:
    case kIdFloatingCardBackground:
    case kIdFloatingCardBackgroundColor:
    case kIdFloatingCardFollowAlbum:
    case kIdFloatingCardAutoTextContrast: {
        if (minimal)
            return minimalMode();
        if (!monitorActive)
            return requireOn(kIdMonitorEnabled);
        if (!state.editingMonitorInlineLayout)
            return say(state.multiMonitorConnected
                           ? L"当前配置的显示器为沉浸或 Dock 模式，不展开悬浮卡片；如需调整其他显示器，可在页面标题右侧切换当前配置显示器"
                           : L"沉浸模式和 Dock 模式不展开悬浮卡片，切换到内嵌或悬浮模式后可调整");
        // 与可用态一致：歌词面板不展开媒体卡片，只有空闲内容卡片。
        const bool mediaCard = state.editingMonitorHoverControlsEditable &&
                               checked(kIdHoverControls) && selected(kIdHoverControlStyle) == 1;
        if (!state.idleTextEnabled && !state.quickStartEnabled && !state.tickTickEnabled &&
            !mediaCard) {
            if (editingLyricPanel)
                return {{L"歌词面板不展开媒体卡片，需要开启"}, {{}, kIdIdleTextEnabled},
                        {{}, kIdQuickStartEnabled}, {{}, kIdTickTickEnabled}, {L"之一"}};
            return {{L"没有可展开的卡片，需要将"}, {{}, kIdHoverControlStyle},
                    {L"设为「媒体卡片」，或开启"}, {{}, kIdIdleTextEnabled},
                    {{}, kIdQuickStartEnabled}, {{}, kIdTickTickEnabled}, {L"之一"}};
        }
        if (id == kIdFloatingCardTrigger || id == kIdFloatingCardBackground ||
            id == kIdFloatingCardAutoTextContrast)
            return {};
        return requireOption(kIdFloatingCardBackground, L"纯色");
    }

    case kIdSongTransitionEnabled:
    case kIdSongTransitionStyle:
        if (minimal)
            return minimalMode();
        if (!monitorActive)
            return requireOn(kIdMonitorEnabled);
        if (!state.editingMonitorSongTransitionAvailable) {
            if (editingLyricPanel)
                return say(multi
                               ? L"当前配置的显示器为悬浮歌词面板，不播放切歌动画，也不展开媒体卡片；如需调整其他显示器，可在页面标题右侧切换当前配置显示器"
                               : L"悬浮歌词面板不播放切歌动画，也不展开媒体卡片；切换到其他悬浮样式或展示模式后可调整");
            if (!state.hoverControls)
                return {{L"悬浮窗口不播放切歌动画，仅媒体卡片播放；需要先开启"},
                        {{}, kIdHoverControls}};
            return {{L"悬浮窗口不播放切歌动画，仅媒体卡片播放；需要将"}, {{}, kIdHoverControlStyle},
                    {L"设为「媒体卡片」"}};
        }
        return id == kIdSongTransitionStyle ? requireOn(kIdSongTransitionEnabled) : NoticeParts{};

    case kIdSongToastDuration:
    case kIdSongToastSkipFullscreen:
    case kIdSongToastInteractive:
    case kIdSongToastPosition:
    case kIdSongToastMonitor:
    case kIdSongToastPreview:
        if (minimal)
            return minimalMode();
        if (!state.songToastEnabled)
            return requireOn(kIdSongToast);
        return id == kIdSongToastPreview ? say(L"需要有正在播放的歌曲才能预览") : NoticeParts{};

    case kIdIdleQuote:
        return requireOn(kIdIdleTextEnabled);
    case kIdIdleQuoteSource:
    case kIdIdleQuoteRefreshInterval:
    case kIdIdleQuoteAlignment:
        if (!state.idleTextEnabled)
            return requireOn(kIdIdleTextEnabled);
        if (idleTextMode() != 0)
            return requireOption(kIdIdleQuote, L"每日一言");
        if (id != kIdIdleQuoteAlignment)
            return {};
        if (!monitorActive)
            return requireOn(kIdMonitorEnabled);
        if (state.editingMonitorLayoutVertical)
            return say(state.taskbarViewMode == 3 ? L"竖向胶囊中每日一言固定对齐方式"
                                                  : L"竖向任务栏下每日一言固定对齐方式");
        if (state.taskbarViewMode == 3 && state.floatingStyle == 0)
            return say(L"透明歌词条中每日一言固定居中");
        if (state.taskbarViewMode == 3 && state.floatingStyle == 2)
            return {{L"悬浮歌词面板中每日一言跟随"}, {{}, kIdAlignment}};
        return {};
    case kIdIdleCustomWelcome:
        if (!state.idleTextEnabled)
            return requireOn(kIdIdleTextEnabled);
        return requireOption(kIdIdleQuote, L"欢迎语");
    case kIdIdleQuoteBackgroundScope:
        if (minimal)
            return minimalMode();
        if (!monitorActive)
            return requireOn(kIdMonitorEnabled);
        return {{L"需要先在"}, {{}, kIdIdleQuoteBackground}, {L"中选择一种效果"}};
    case kIdIdleApps:
        if (minimal)
            return minimalMode();
        if (!monitorActive)
            return requireOn(kIdMonitorEnabled);
        if (!state.editingMonitorQuickStartEditable)
            return quickStartHidden();
        return requireOn(kIdQuickStartEnabled);
    case kIdTickTickApiToken:
        return requireOn(kIdTickTickEnabled);
    case kIdTickTickConnect:
    case kIdTickTickRefresh:
    case kIdTickTickDisconnect:
        if (state.tickTickConnecting || state.tickTickSyncing)
            return say(L"正在连接或同步，请稍候");
        if (!state.tickTickApiTokenConfigured)
            return {{L"需要先填写"}, {{}, kIdTickTickApiToken}};
        if (!state.tickTickEnabled)
            return requireOn(kIdTickTickEnabled);
        return id == kIdTickTickRefresh ? say(L"需要先连接滴答清单") : NoticeParts{};

    case kIdDoubleLine:
        if (!monitorActive)
            return requireOn(kIdMonitorEnabled);
        if (state.editingMonitorLayoutVertical)
            return verticalLayout();
        if (settings_ui::panelDoubleLineRestricted(state))
            return say(state.multiMonitorConnected
                           ? L"当前配置的显示器为悬浮歌词面板，面板已显示多行歌词，暂时停用；如需调整其他显示器，可在页面标题右侧切换当前配置显示器"
                           : L"悬浮歌词面板已显示多行歌词，暂时停用，切换到其他展示模式后恢复");
        if (state.editingMonitorSongInfoAbove)
            return songInfoAboveLyrics();
        return say(kCompactTaskbar);
    case kIdAlignment:
        if (!monitorActive)
            return requireOn(kIdMonitorEnabled);
        if (state.editingMonitorLayoutVertical)
            return verticalLayout();
        return say(state.multiMonitorConnected
                       ? L"当前配置的显示器所用模式固定居中，仅横向内嵌模式、悬浮胶囊和歌词面板可调整对齐；如需调整其他显示器，可在页面标题右侧切换当前配置显示器"
                       : L"仅横向内嵌模式、悬浮胶囊和歌词面板可调整对齐，其他模式固定居中");
    case kIdSecondaryOn:
        return state.editingMonitorSongInfoAbove ? songInfoAboveLyrics() : NoticeParts{};
    case kIdSecondaryType:
        if (state.editingMonitorSongInfoAbove)
            return songInfoAboveLyrics();
        return state.secondaryEnabled ? NoticeParts{} : requireOn(kIdSecondaryOn);
    case kIdCustomLocalLyricsPath:
    case kIdCustomLocalLyricsScope:
        return requireOn(kIdCustomLocalLyricsEnabled);
    case kIdCustomLocalLyricsPlayers:
        if (!state.customLocalLyricsEnabled)
            return requireOn(kIdCustomLocalLyricsEnabled);
        return requireOption(kIdCustomLocalLyricsScope, L"仅指定播放器");
    case kIdQqLocalLyricsPath:
        return requireOn(kIdQqLocalLyricsEnabled);
    case kIdQqLocalLyricsPersistOrder:
        return {{L"需要先开启"}, {{}, kIdCustomLocalLyricsEnabled}, {L"或"},
                {{}, kIdQqLocalLyricsEnabled}};
    default:
        return {};
    }
}

} // namespace settings_ui
