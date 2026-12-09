#include "ui/settings/sections.h"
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
        return {};
    }
    const bool minimal = minimalModeActive();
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
        case kIdAiTestConnection:
            return say(state.aiConnectionTesting ? L"正在测试连接，请稍候" : kAiNotConfigured);
        case kIdAiAlwaysTranslate:
        case kIdAiTranslationStyle:
            return requireOn(kIdAiSecondaryEnabled);
        case kIdAiTrackMatchEnabled:
        case kIdAiSyllableTimingEnabled:
            return say(kAiNotConfigured);
        case kIdAiEasterEggsEnabled:
            if (state.taskbarViewMode == 3 && state.floatingStyle == 1)
                return say(state.multiMonitorConnected
                               ? L"当前配置的显示器为悬浮胶囊模式，暂时停用；如需调整其他显示器，可在页面标题右侧切换当前配置显示器"
                               : L"悬浮胶囊中停用，切换到透明歌词条或其他展示模式后恢复");
            return say(kAiNotConfigured);
        case kIdAiTrackMatchFirstPlayers:
            return requireOn(kIdAiTrackMatchEnabled);
        default:
            return {};
        }
    }

    if (rowOnPage(kSpectrumPage, id)) {
        if (minimal)
            return minimalMode();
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
        if (state.compactTaskbar && (stardust || effect == LyricEffect::WordWave))
            return say(kCompactTaskbar);
        if (state.verticalTaskbar &&
            (effect == LyricEffect::WordWave || effect == LyricEffect::PopIn))
            return say(kVerticalTaskbar);
        if (stardust && state.doubleLineLyrics)
            return requireOff(kIdDoubleLine);
        return {};
    }

    const bool monitorActive = !state.multiMonitorConnected || state.monitorEnabled;
    const int viewMode = std::clamp(selected(kIdTaskbarViewMode), 0, 3);
    const bool hasTaskbar = state.editingMonitorHasTaskbar;
    const bool anyMetric = state.dockResourceCpuUsage || state.dockResourceMemoryUsage ||
                           state.dockResourceDownload || state.dockResourceUpload ||
                           state.dockResourceGpuUsage || state.dockResourceCpuFrequency;
    if (rowOnPage(kTaskbarModePage, id) && !monitorActive)
        return requireOn(kIdMonitorEnabled);

    switch (id) {
    case kIdPickUiFont:
        return requireOption(kIdUiFontSource, L"独立选择");
    case kIdPlatformIcon:
        return requireOn(kIdAlbumCover);
    case kIdCoverEffect:
        if (!state.albumCoverVisible)
            return requireOn(kIdAlbumCover);
        return minimal ? minimalMode() : NoticeParts{};
    case kIdTaskbarBackground:
    case kIdIdleQuoteBackground:
    case kIdQuickStartEnabled:
    case kIdSongToast:
    case kIdSimulateWordByWord:
        return minimal ? minimalMode() : NoticeParts{};
    case kIdCoverBackgroundOpacity:
        return minimal ? minimalMode() : requireOption(kIdTaskbarBackground, L"封面模糊");
    case kIdProgressBackground:
    case kIdProgressBackgroundOpacity:
        if (minimal)
            return minimalMode();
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
        return say(kBlurUnsupported);
    case kIdFloatingStyle:
    case kIdFloatingBackgroundOpacity:
    case kIdFloatingInvertBackground:
    case kIdFloatingTopmost:
    case kIdFloatingIgnoreFullscreen:
    case kIdFloatingLocked:
    case kIdFloatingBarScale:
    case kIdFloatingCapsuleAutoHide:
    case kIdFloatingCapsuleOrientation:
        if (viewMode != 3)
            return requireOption(kIdTaskbarViewMode, L"悬浮");
        if (id == kIdFloatingBarScale)
            return requireOption(kIdFloatingStyle, L"透明歌词条");
        if (id == kIdFloatingCapsuleAutoHide || id == kIdFloatingCapsuleOrientation)
            return requireOption(kIdFloatingStyle, L"胶囊");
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
    case kIdDockResourceMetrics:
    case kIdDockResourceSmallFont:
    case kIdDockResourceHideLabels: {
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

    case kIdFrameRate:
        return {{state.renderMode == static_cast<int>(RenderMode::Low)
                     ? L"低渲染模式固定约 30 FPS，将"
                     : L"完全停止模式下不绘制动画，将"},
                {{}, kIdRenderMode},
                {L"切换为正常或极简后可调整"}};
    case kIdFullscreenRenderMode:
    case kIdFullscreenRenderModeMonitor:
        return requireOn(kIdFullscreenRenderModeEnabled);
    case kIdCacheCleanup:
        return say(L"正在清除缓存，完成后可再次操作");

    case kIdHoverControls:
        return say(L"需要在「展示模式」中至少保留一台内嵌或悬浮模式的显示器");
    case kIdHoverControlStyle:
        if (!state.anyEmbeddedHostActive)
            return say(L"需要在「展示模式」中至少保留一台内嵌或悬浮模式的显示器");
        if (!checked(kIdHoverControls))
            return requireOn(kIdHoverControls);
        return minimal ? minimalMode() : NoticeParts{};
    case kIdInlineControlDisplayMode:
        if (!state.anyHorizontalEmbeddedHostActive)
            return say(L"需要至少一台横向内嵌或横向悬浮模式的显示器");
        if (!checked(kIdHoverControls))
            return requireOn(kIdHoverControls);
        if (minimal && state.hoverControlStyle == 1)
            return minimalMode();
        return requireOption(kIdHoverControlStyle, L"内嵌控件");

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
        const bool mediaCard = checked(kIdHoverControls) && selected(kIdHoverControlStyle) == 1;
        if (!state.idleTextEnabled && !state.quickStartEnabled && !state.tickTickEnabled &&
            !mediaCard)
            return {{L"没有可展开的卡片，需要将"}, {{}, kIdHoverControlStyle},
                    {L"设为「媒体卡片」，或开启"}, {{}, kIdIdleTextEnabled},
                    {{}, kIdQuickStartEnabled}, {{}, kIdTickTickEnabled}, {L"之一"}};
        if (id == kIdFloatingCardTrigger || id == kIdFloatingCardBackground)
            return {};
        return requireOption(kIdFloatingCardBackground, L"磨砂玻璃");
    }

    case kIdSongToastDuration:
    case kIdSongToastSkipFullscreen:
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
        return id == kIdIdleQuoteAlignment && state.verticalTaskbar
                   ? say(L"竖向任务栏下每日一言固定对齐方式")
                   : NoticeParts{};
    case kIdIdleCustomWelcome:
        if (!state.idleTextEnabled)
            return requireOn(kIdIdleTextEnabled);
        return requireOption(kIdIdleQuote, L"欢迎语");
    case kIdIdleQuoteBackgroundScope:
        if (minimal)
            return minimalMode();
        return {{L"需要先在"}, {{}, kIdIdleQuoteBackground}, {L"中选择一种效果"}};
    case kIdIdleApps:
        return minimal ? minimalMode() : requireOn(kIdQuickStartEnabled);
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
        return say(state.verticalTaskbar ? kVerticalTaskbar : kCompactTaskbar);
    case kIdAlignment:
        if (state.verticalTaskbar)
            return say(kVerticalTaskbar);
        return say(L"仅横向内嵌模式和悬浮胶囊可调整对齐，其他模式固定居中");
    case kIdSecondaryOn:
        return state.compactTaskbar ? say(kCompactTaskbar) : NoticeParts{};
    case kIdSecondaryType:
        if (state.compactTaskbar)
            return say(kCompactTaskbar);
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
