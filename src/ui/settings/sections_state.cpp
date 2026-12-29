#include "ui/settings/sections.h"
#include "settings/display_rules.h"
#include "ui/settings/section_labels.h"
#include "ui/settings/section_metrics.h"
#include "ui/settings/ai_section.h"
#include "ui/settings/lyric_section.h"
#include "ui/settings/spectrum_section.h"
#include <algorithm>

namespace settings_ui {
Row* SettingsSections::findRow(int id) {
    for (auto& page : rows) {
        for (auto& row : page) {
            if (row.id == id)
                return &row;
        }
    }
    for (auto& row : scopeRows) {
        if (row.id == id)
            return &row;
    }
    return nullptr;
}

bool SettingsSections::isScopeRow(int id) const {
    return std::any_of(scopeRows.begin(), scopeRows.end(),
                       [id](const Row& row) { return row.id == id; });
}

// 只在受当前配置显示器影响的页面显示；单显示器时没有可切换的对象，整条隐藏。
// 展示模式页按显示器分别保存，其余页面为全局配置，按当前配置显示器判断能否调整。
bool SettingsSections::monitorScopeVisible(int page) const {
    return state.multiMonitorConnected &&
           (page == kTaskbarModePage || page == kSpectrumPage || page == kLyricsPage ||
            page == kAiPage || page == kMediaPopupPage || page == kFloatingCardPage ||
            page == kCoverBackgroundPage || page == kIdlePage || page == kSongToastPage ||
            page == kResourceMonitorPage);
}

// 「在此显示器显示」和同步只属于展示模式；其余页面仅切换要按哪台显示器的模式配置。
bool SettingsSections::scopeRowOnPage(int page, int id) const {
    if (!monitorScopeVisible(page) || !isScopeRow(id))
        return false;
    return id == kIdTaskbarMonitor || page == kTaskbarModePage;
}

bool SettingsSections::minimalModeActive() const {
    return state.renderMode == kRenderModeMinimal;
}

bool SettingsSections::albumGlowCoversBackdrop() const {
    return !minimalModeActive() &&
           state.taskbarBackground == static_cast<int>(TaskbarBackground::AlbumGlow);
}

void SettingsSections::updateFloatingCardRowsEnabled() {
    const auto* controls = findRow(kIdHoverControls);
    const auto* style = findRow(kIdHoverControlStyle);
    const auto* background = findRow(kIdFloatingCardBackground);
    // 歌词面板不展开媒体卡片，只有空闲内容卡片。
    const bool mediaCardEnabled = state.editingMonitorHoverControlsEditable && controls &&
                                  controls->checked && style && style->selected == 1;
    // 沉浸与 Dock 模式不展开任何卡片，按当前配置显示器的模式判断。
    const bool cardEnabled =
        !minimalModeActive() && state.editingMonitorInlineLayout &&
        (state.idleTextEnabled || state.quickStartEnabled || state.tickTickEnabled ||
         mediaCardEnabled);
    // 自定义颜色与专辑色跟随只作用于纯色；字体颜色动态变化对所有背景生效。
    const bool solid = cardEnabled && background &&
                       background->selected == static_cast<int>(MediaPopupBackground::Solid);
    if (auto* row = findRow(kIdFloatingCardTrigger))
        row->enabled = cardEnabled;
    if (auto* row = findRow(kIdFloatingCardBackground))
        row->enabled = cardEnabled;
    if (auto* row = findRow(kIdFloatingCardBackgroundColor))
        row->enabled = solid;
    if (auto* row = findRow(kIdFloatingCardFollowAlbum))
        row->enabled = solid;
    if (auto* row = findRow(kIdFloatingCardAutoTextContrast))
        row->enabled = cardEnabled;
}

bool SettingsSections::backgroundWaveActive() const {
    const auto* spectrum = findRow(kIdSpectrum);
    const auto* style = findRow(kIdSpectrumStyle);
    const auto* background = findRow(kIdSpectrumBackground);
    // 频谱行的可用态即当前配置显示器能否显示频谱（悬浮、低渲染等置灰但保留勾选），
    // 不显示频谱时背景波浪不占用背景层。
    return spectrum && spectrum->enabled && spectrum->checked && style &&
           style->selected == 2 && background && background->checked;
}

bool SettingsSections::spectrumBackgroundAvailable() const {
    const auto* spectrum = findRow(kIdSpectrum);
    const auto* style = findRow(kIdSpectrumStyle);
    return spectrum && spectrum->checked && style && style->selected == 2;
}

void SettingsSections::updateCoverBackgroundRowsEnabled() {
    const bool minimal = minimalModeActive();
    const bool monitorActive = !state.multiMonitorConnected || state.monitorEnabled;
    // 透明歌词条不显示封面与歌曲信息；歌词面板沿用用户的显示开关。
    const bool songInfo = state.editingMonitorSongInfoEditable;
    const auto* albumCover = findRow(kIdAlbumCover);
    const bool coverOn = albumCover && albumCover->checked;
    if (auto* row = findRow(kIdSongInfo))
        row->enabled = songInfo;
    const auto* songInfoRow = findRow(kIdSongInfo);
    const bool songInfoOn = songInfoRow && songInfoRow->checked;
    if (auto* row = findRow(kIdSongInfoContent))
        row->enabled = songInfo && songInfoOn;
    if (auto* row = findRow(kIdSongInfoPosition))
        row->enabled = songInfo && songInfoOn && state.editingMonitorSongInfoPositionEditable;
    if (auto* row = findRow(kIdSongInfoAlignment))
        row->enabled = songInfo && songInfoOn && state.editingMonitorSongInfoAlignmentEditable;
    if (auto* row = findRow(kIdAlbumCover))
        row->enabled = songInfo;
    if (auto* row = findRow(kIdPlatformIcon))
        row->enabled = songInfo && coverOn;
    if (auto* row = findRow(kIdCoverEffect))
        row->enabled = songInfo && coverOn && !minimal;
    const bool pauseContent = state.editingMonitorPauseContentEditable;
    if (auto* row = findRow(kIdPauseHideLyrics))
        row->enabled = pauseContent;
    if (auto* row = findRow(kIdPauseHideCover))
        row->enabled = pauseContent && coverOn;
    if (auto* row = findRow(kIdPauseHideSongInfo))
        row->enabled = pauseContent && songInfoOn;
    // 沉浸与 Dock 模式只绘制动态凝光与动态背景，封面模糊、纯色和进度背景需要内嵌或悬浮模式。
    const bool contentBackground = !minimal && state.editingMonitorInlineLayout;
    const bool progressAvailable = contentBackground && !backgroundWaveActive();
    const auto* progress = findRow(kIdProgressBackground);
    if (auto* row = findRow(kIdProgressBackground))
        row->enabled = progressAvailable;
    if (auto* row = findRow(kIdProgressBackgroundOpacity))
        row->enabled = progressAvailable && progress && progress->checked;
    const auto* background = findRow(kIdTaskbarBackground);
    if (auto* row = findRow(kIdTaskbarBackground)) {
        row->enabled = !minimal && monitorActive;
        row->optionEnabled.assign(row->options.size(), true);
        for (const auto option : {TaskbarBackground::CoverBlur, TaskbarBackground::Solid}) {
            const auto index = static_cast<size_t>(option);
            if (index < row->optionEnabled.size())
                row->optionEnabled[index] = state.editingMonitorInlineLayout;
        }
    }
    if (auto* row = findRow(kIdCoverBackgroundOpacity))
        row->enabled = contentBackground && background &&
                       background->selected == static_cast<int>(TaskbarBackground::CoverBlur);
    const auto* idleBackground = findRow(kIdIdleQuoteBackground);
    if (auto* row = findRow(kIdIdleQuoteBackground))
        row->enabled = !minimal && monitorActive;
    if (auto* row = findRow(kIdIdleQuoteBackgroundScope))
        row->enabled = !minimal && monitorActive && idleBackground && idleBackground->selected != 0;
}

void SettingsSections::updateBackgroundAdjustmentPresentation() {
    auto update = [this](int modeId, int sliderId, bool immersive) {
        const auto* modeRow = findRow(modeId);
        const int selected = modeRow ? std::clamp(modeRow->selected, 0, 1) : 0;
        if (auto* slider = findRow(sliderId)) {
            slider->text = backgroundAdjustmentLabel(immersive, selected);
            slider->hint = backgroundAdjustmentHint(state.backgroundBlurSupported);
            slider->showHint = !slider->hint.empty();
            slider->minHeight = kRowTallH;
            slider->height = slider->minHeight;
        }
    };
    update(kIdImmersiveBackgroundAdjustment, kIdImmersiveBackgroundBlur, true);
    update(kIdDockBackgroundAdjustment, kIdDockBackgroundBlur, false);
}

void SettingsSections::updateImmersiveRowsEnabled() {
    auto* mode = findRow(kIdTaskbarViewMode);
    const int selectedMode = mode ? std::clamp(mode->selected, 0, 3) : 0;
    const bool monitorActive = !state.multiMonitorConnected || state.monitorEnabled;
    const bool hasTaskbar = state.editingMonitorHasTaskbar;
    const bool vertical = state.editingMonitorVertical;
    const bool immersiveEnabled = hasTaskbar && !vertical;
    const bool appBarEnabled = monitorActive && selectedMode == 2;
    const bool floatingEnabled = monitorActive && selectedMode == 3;
    const bool backdropAdjustable = state.backgroundBlurSupported && !albumGlowCoversBackdrop();
    if (auto* row = findRow(kIdTaskbarMonitor)) {
        row->enabled = state.multiMonitorConnected;
        row->controlText = monitorScopeText(state, monitorActive);
    }
    if (auto* row = findRow(kIdMonitorEnabled)) {
        row->checked = monitorActive;
        row->enabled = state.multiMonitorConnected && (!monitorActive || state.monitorDisableAllowed);
    }
    if (auto* row = findRow(kIdApplyMonitorToAll))
        row->enabled = state.multiMonitorConnected;
    if (mode) {
        mode->enabled = monitorActive;
        mode->optionEnabled.assign(mode->options.size(), monitorActive);
        if (mode->optionEnabled.size() > 0)
            mode->optionEnabled[0] = monitorActive && hasTaskbar;
        if (mode->optionEnabled.size() > 1)
            mode->optionEnabled[1] = monitorActive && immersiveEnabled;
        if (mode->optionEnabled.size() > 2)
            mode->optionEnabled[2] = monitorActive;
        if (mode->optionEnabled.size() > 3)
            mode->optionEnabled[3] = monitorActive;
        mode->hint =
            hasTaskbar ? L"" : L"当前显示器未开启系统任务栏，仅可使用 Dock 模式或悬浮模式。";
        mode->showHint = !mode->hint.empty();
    }
    if (auto* row = findRow(kIdAppBarEdge))
        row->enabled = appBarEnabled;
    if (auto* row = findRow(kIdEmbeddedLength))
        row->enabled = monitorActive && hasTaskbar && selectedMode == 0;
    updateEmbeddedLengthRow();
    if (auto* row = findRow(kIdFloatingStyle))
        row->enabled = floatingEnabled;
    {
        const auto* style = findRow(kIdFloatingStyle);
        const int selectedStyle = style ? style->selected : 0;
        const bool bar = selectedStyle == 0;
        const bool capsule = selectedStyle == 1;
        const bool panel = selectedStyle == 2;
        if (auto* row = findRow(kIdFloatingBarScale))
            row->enabled = floatingEnabled && bar;
        for (const int id : {kIdFloatingBarSecondaryScale, kIdFloatingBarSecondaryEffects}) {
            if (auto* row = findRow(id))
                row->enabled = floatingEnabled && bar;
        }
        if (auto* row = findRow(kIdFloatingCapsuleAutoHide))
            row->enabled = floatingEnabled && capsule;
        if (auto* row = findRow(kIdFloatingCapsuleOrientation))
            row->enabled = floatingEnabled && capsule;
        for (const int id : {kIdFloatingPanelScale, kIdFloatingPanelLines,
                             kIdFloatingPanelControls, kIdFloatingPanelArrangement,
                             kIdFloatingPanelTiltPreset,
                             kIdFloatingPanelYaw, kIdFloatingPanelPitch}) {
            if (auto* row = findRow(id))
                row->enabled = floatingEnabled && panel;
        }
        const auto* arrangement = findRow(kIdFloatingPanelArrangement);
        if (auto* row = findRow(kIdFloatingPanelFanCurvature))
            row->enabled = floatingEnabled && panel && arrangement && arrangement->selected == 1;
        const bool panelBlurAllowed = floatingEnabled && panel && !minimalModeActive();
        const auto* depthBlur = findRow(kIdFloatingPanelDepthBlur);
        if (auto* row = findRow(kIdFloatingPanelDepthBlur))
            row->enabled = panelBlurAllowed;
        if (auto* row = findRow(kIdFloatingPanelDepthBlurStrength))
            row->enabled = panelBlurAllowed && depthBlur && depthBlur->checked;
    }
    for (const int id : {kIdFloatingBackgroundOpacity, kIdFloatingInvertBackground,
                         kIdFloatingTopmost, kIdFloatingIgnoreFullscreen, kIdFloatingLocked}) {
        if (auto* row = findRow(id))
            row->enabled = floatingEnabled;
    }
    if (auto* row = findRow(kIdImmersiveBackgroundAdjustment)) {
        row->selected = std::clamp(state.immersiveBackgroundAdjustment, 0, 1);
        row->enabled =
            monitorActive && selectedMode == 1 && immersiveEnabled && backdropAdjustable;
    }
    if (auto* row = findRow(kIdDockBackgroundAdjustment)) {
        row->selected = std::clamp(state.dockBackgroundAdjustment, 0, 1);
        row->enabled = appBarEnabled && backdropAdjustable;
    }
    if (auto* row = findRow(kIdImmersiveBackgroundBlur)) {
        row->enabled =
            monitorActive && selectedMode == 1 && immersiveEnabled && backdropAdjustable;
        row->hint = backgroundAdjustmentHint(state.backgroundBlurSupported);
        row->showHint = !row->hint.empty();
        row->minHeight = kRowTallH;
        row->height = row->minHeight;
    }
    if (auto* row = findRow(kIdDockBackgroundBlur)) {
        row->enabled = appBarEnabled && backdropAdjustable;
        row->hint = backgroundAdjustmentHint(state.backgroundBlurSupported);
        row->showHint = !row->hint.empty();
        row->minHeight = kRowTallH;
        row->height = row->minHeight;
    }
    updateBackgroundAdjustmentPresentation();
    const bool embeddedResources = monitorActive && hasTaskbar && selectedMode == 0;
    const bool resourceExtrasEnabled =
        appBarEnabled || (embeddedResources && state.embeddedResourceMonitor);
    const bool anyResourceMetric = state.dockResourceCpuUsage || state.dockResourceMemoryUsage ||
                                   state.dockResourceDownload || state.dockResourceUpload ||
                                   state.dockResourceGpuUsage || state.dockResourceCpuFrequency ||
                                   state.dockResourceDiskUsage ||
                                   state.dockResourceBatteryUsage;
    if (auto* row = findRow(kIdEmbeddedResourceMonitor)) {
        row->enabled = embeddedResources;
        row->hint =
            (resourceExtrasEnabled && !anyResourceMetric)
                ? (appBarEnabled
                       ? L"Dock 模式下未勾选任何监控项，暂不显示也不采样；请在下方「显示监控项」中勾选。"
                       : L"未勾选任何监控项，暂不显示也不采样；请在下方「显示监控项」中勾选。")
                : L"按勾选顺序显示，多页时可用滚轮切换。";
        row->showHint = true;
    }
    if (auto* row = findRow(kIdEmbeddedAutoWidth)) {
        row->checked = state.embeddedAutoWidth;
        row->enabled = embeddedResources;
    }
    if (auto* row = findRow(kIdEmbeddedMaxWidth)) {
        row->minValue = kEmbeddedMaxWidthMinimum;
        row->maxValue = kEmbeddedMaxWidthMaximum;
        row->value = clampEmbeddedMaxWidth(state.embeddedMaxWidth);
        row->enabled = embeddedResources && !state.embeddedAutoWidth;
    }
    if (auto* row = findRow(kIdDockResourcePlacement))
        row->enabled = embeddedResources && state.embeddedResourceMonitor && anyResourceMetric;
    syncResourceMetricsRow(resourceExtrasEnabled, appBarEnabled);
    syncResourceHardwareRows(resourceExtrasEnabled);
    if (auto* row = findRow(kIdDockResourceSmallFont))
        row->enabled = resourceExtrasEnabled && anyResourceMetric;
    if (auto* row = findRow(kIdDockResourceLabelStyle))
        row->enabled = resourceExtrasEnabled && anyResourceMetric;
    if (auto* row = findRow(kIdResourcePublicNetworkProbe)) {
        row->checked = state.resourcePublicNetworkProbe;
        row->enabled = resourceExtrasEnabled && anyResourceMetric;
    }
    updateMediaControlRowsEnabled();
}

void SettingsSections::syncResourceMetricsRow(bool enabled, bool appBarEnabled) {
    auto* row = findRow(kIdDockResourceMetrics);
    if (!row)
        return;
    row->enabled = enabled;
    const bool checked[kDockResourceMetricCount] = {
        state.dockResourceCpuUsage,      state.dockResourceMemoryUsage,
        state.dockResourceUpload,        state.dockResourceDownload,
        state.dockResourceGpuUsage,      state.dockResourceCpuFrequency,
        state.dockResourceDiskUsage,     state.dockResourceBatteryUsage,
    };
    static constexpr const wchar_t* kShortNames[kDockResourceMetricCount] = {
        L"CPU", L"内存", L"上行", L"下行", L"GPU", L"频率", L"磁盘", L"电池",
    };
    std::wstring summary;
    int selectedCount = 0;
    const DockResourceOrder order = isValidDockResourceOrder(state.dockResourceOrder)
                                         ? state.dockResourceOrder
                                         : defaultDockResourceOrder();
    for (int metric : order) {
        if (!checked[metric])
            continue;
        if (!summary.empty())
            summary += L"、";
        summary += kShortNames[metric];
        ++selectedCount;
    }
    row->controlText =
        selectedCount > 0
            ? (L"已选 " + std::to_wstring(selectedCount) + L"/" +
               std::to_wstring(kDockResourceMetricCount) + L" 项")
            : L"选择监控项…";
    if (selectedCount > 0) {
        row->hint = L"已选 " + std::to_wstring(selectedCount) + L" 项：" + summary +
                    L"；点击按钮可勾选并调整顺序";
    } else if (enabled) {
        row->hint = L"未选择任何监控项，暂不显示也不采样。";
    } else {
        row->hint = L"未选择任何监控项";
    }
    row->showHint = true;
}

void SettingsSections::syncResourceHardwareRows(bool resourceExtrasEnabled) {
    const auto optionsFor = [&](ResourceHardwareKind kind) -> const std::vector<ResourceHardwareOption>* {
        switch (kind) {
        case ResourceHardwareKind::Gpu:
            return &state.resourceHardwareCatalog.gpus;
        case ResourceHardwareKind::Network:
            return &state.resourceHardwareCatalog.networks;
        case ResourceHardwareKind::Disk:
            return &state.resourceHardwareCatalog.disks;
        case ResourceHardwareKind::Battery:
            return &state.resourceHardwareCatalog.batteries;
        }
        return nullptr;
    };
    const auto update = [&](int rowId, ResourceHardwareKind kind, const std::wstring& selected,
                            bool metricEnabled) {
        auto* row = findRow(rowId);
        if (!row)
            return;
        row->enabled = resourceExtrasEnabled && metricEnabled;
        std::wstring label = L"自动";
        bool found = false;
        if (!selected.empty()) {
            const auto* options = optionsFor(kind);
            if (options) {
                for (const auto& option : *options) {
                    if (option.id == selected) {
                        label = option.name;
                        found = true;
                        break;
                    }
                }
            }
            if (!found)
                label = L"未检测到设备（自动回退）";
        }
        row->controlText = label;
        row->hint = L"当前选择：" + label;
        row->showHint = true;
    };
    const auto& selection = state.resourceHardwareSelection;
    update(kIdResourceHardwareGpu, ResourceHardwareKind::Gpu, selection.gpu,
           state.dockResourceGpuUsage);
    update(kIdResourceHardwareNetwork, ResourceHardwareKind::Network, selection.network,
           state.dockResourceDownload || state.dockResourceUpload);
    update(kIdResourceHardwareDisk, ResourceHardwareKind::Disk, selection.disk,
           state.dockResourceDiskUsage);

    // 电池：固定“电脑电池”选项 + 当前连接外设，多选并支持排序；摘要只显示数量与操作提示。
    if (auto* row = findRow(kIdResourceHardwareBattery)) {
        row->enabled = resourceExtrasEnabled && state.dockResourceBatteryUsage;
        const int count = static_cast<int>(selection.batteries.size());
        row->controlText =
            count > 0 ? L"已选 " + std::to_wstring(count) + L" 项" : L"选择电池…";
        if (count > 0)
            row->hint = L"已选 " + std::to_wstring(count) + L" 项；点击按钮可勾选并调整顺序";
        else
            row->hint = row->enabled ? L"未选择任何电池，暂不显示电池监控项。" : L"未选择任何电池";
        row->showHint = true;
    }
    if (auto* row = findRow(kIdResourceBatteryPoll)) {
        row->enabled = resourceExtrasEnabled && state.dockResourceBatteryUsage;
        row->controlText = L"点击设置";
        row->hint =
            L"按设备设置外设电量轮询间隔（0 秒表示不轮询，默认为 1 分钟）；轮询时连续两次无结果或明确离线即隐藏，断联复查最快 15 秒；不轮询时仅在检测到设备输入后查询显示，无数据 60 秒后隐藏。";
        row->showHint = true;
    }
}

void SettingsSections::updateMediaControlRowsEnabled() {
    // 按当前配置显示器的模式判断；沉浸与 Dock 模式使用固定播放控件，歌词面板使用面板自身的开关。
    const bool inlineLayout = state.editingMonitorHoverControlsEditable;
    const bool horizontalInline = state.editingMonitorHorizontalInline;
    const bool minimal = minimalModeActive();
    auto* controls = findRow(kIdHoverControls);
    if (controls)
        controls->enabled = inlineLayout;
    auto* style = findRow(kIdHoverControlStyle);
    if (style)
        style->enabled = inlineLayout && controls && controls->checked && !minimal;
    if (auto* inlineMode = findRow(kIdInlineControlDisplayMode)) {
        const bool forcedHoverByMinimal = minimal && state.hoverControlStyle == 1;
        inlineMode->selected = (!horizontalInline || forcedHoverByMinimal)
                                   ? 0
                                   : std::clamp(state.inlineControlDisplayMode, 0, 1);
        inlineMode->enabled = horizontalInline && controls && controls->checked &&
                              state.hoverControlStyle == 0;
    }
    // 歌词面板只属于媒体卡片：需要开启播放控件并选择「媒体卡片」。
    if (auto* lyricPanel = findRow(kIdFloatingCardLyricPanel))
        lyricPanel->enabled = inlineLayout && !minimal && controls && controls->checked &&
                              state.hoverControlStyle == 1;
}

void SettingsSections::updateIdleAppsRowHeight() {
    if (auto* row = findRow(kIdIdleApps)) {
        const size_t count = std::max<size_t>(1, state.idleApps.size());
        row->minHeight = kIdleAppsBaseH + static_cast<float>(count) * kIdleAppItemH;
        row->height = row->minHeight;
    }
}

void SettingsSections::updateTickTickRows() {
    const bool hasToken = state.tickTickApiTokenConfigured;
    const bool enabled = state.tickTickEnabled && hasToken;
    if (auto* row = findRow(kIdTickTickEnabled)) {
        row->checked = enabled;
        row->enabled = true;
        row->hint = hasToken ? (enabled ? L"自动同步，并在空闲卡片中显示今日任务。"
                                        : L"已关闭，API 口令仍保留在本机。")
                             : L"未配置 API 口令，开启时会先要求填写。";
        row->showHint = true;
        row->minHeight = kRowTallH;
        row->height = row->minHeight;
    }
    if (auto* row = findRow(kIdTickTickApiToken)) {
        row->hint = L"在滴答清单网页版「设置 → 账号与安全 → API 口令」中创建，"
                    L"只保存在 Windows 凭据管理器。";
        row->controlText = state.tickTickApiTokenConfigured ? L"已配置" : L"未配置";
        row->showHint = true;
        row->minHeight = kRowTallH;
        row->height = row->minHeight;
        row->enabled = !hasToken || enabled;
    }
    if (auto* row = findRow(kIdTickTickConnect)) {
        row->controlText = state.tickTickConnecting  ? L"连接中…"
                           : state.tickTickConnected ? L"重新连接"
                                                     : L"连接…";
        row->hint = state.tickTickStatus.empty() ? (state.tickTickApiTokenConfigured
                                                        ? L"连接后，卡片会显示今天的未完成任务。"
                                                        : L"请先填写 API 口令。")
                                                 : state.tickTickStatus;
        row->showHint = true;
        row->minHeight = kRowTallH;
        row->height = row->minHeight;
        row->enabled = enabled && !state.tickTickConnecting && !state.tickTickSyncing;
    }
    if (auto* row = findRow(kIdTickTickRefresh)) {
        row->enabled = enabled && state.tickTickConnected && !state.tickTickSyncing;
        row->controlText = state.tickTickSyncing ? L"同步中…" : L"立即同步";
    }
    if (auto* row = findRow(kIdTickTickDisconnect)) {
        row->enabled = hasToken && !state.tickTickConnecting && !state.tickTickSyncing;
    }
}

void SettingsSections::updateIdleQuoteSourceRow() {
    if (auto* row = findRow(kIdIdleQuoteSource)) {
        row->hint = idleQuoteSourceHint(state.idleQuoteSource);
        row->showHint = !row->hint.empty();
        row->minHeight = row->showHint ? kRowTallH : kRowH;
        row->height = row->minHeight;
    }
}

// 列表行本身始终可用，各项的按钮与开关按插件状态单独启用。
void SettingsSections::updatePluginRows() {
    auto* row = findRow(kIdPlugins);
    if (!row)
        return;
    const size_t slots = std::max<size_t>(1, state.plugins.size());
    row->minHeight = kIdleAppsListTop + static_cast<float>(slots) * kIdleAppItemH;
    row->height = row->minHeight;
    row->enabled = true;
    // 插件名称只用于设置搜索匹配，列表项由绘制器按状态绘制。
    row->options.clear();
    for (const auto& plugin : state.plugins)
        row->options.push_back(plugin.name);
}

void SettingsSections::updateCacheCleanupRow() {
    if (auto* row = findRow(kIdMediaCacheLimit)) {
        row->selected = mediaCacheLimitOptionIndex(state.mediaCacheLimitMb);
        row->enabled = !state.cacheCleanupRunning;
    }
    if (auto* row = findRow(kIdAiCacheLimit)) {
        row->selected = aiCacheLimitOptionIndex(state.aiCacheLimitMb);
        row->enabled = !state.cacheCleanupRunning;
    }
    if (auto* row = findRow(kIdCacheCleanup)) {
        if (!state.cacheOverviewSummary.empty()) {
            row->hint = state.cacheOverviewSummary;
        } else if (!state.cacheCleanupStatus.empty()) {
            row->hint = state.cacheCleanupStatus;
        } else {
            row->hint = L"清除在线歌词、封面、AI 结果与历史日志，不删除手动选择的歌词。";
        }
        row->showHint = true;
        row->minHeight = kRowTallH;
        row->height = row->minHeight;
        row->controlText = state.cacheCleanupRunning ? L"清理中…" : L"一键清理";
        row->enabled =
            !state.cacheCleanupRunning && !state.cacheUsageLoading && state.cacheHasRenewableData;
    }
    if (auto* row = findRow(kIdCacheList)) {
        const size_t slots = std::max<size_t>(1, state.cacheItems.size());
        float extraGap = 0.0f;
        for (size_t i = 1; i < state.cacheItems.size(); ++i) {
            if (state.cacheItems[i].protectedAsset && !state.cacheItems[i - 1].protectedAsset) {
                extraGap += kCacheProtectedGap;
                break;
            }
        }
        row->minHeight = kIdleAppsListTop + static_cast<float>(slots) * kIdleAppItemH + extraGap;
        row->height = row->minHeight;
        row->enabled = true;
        row->options.clear();
        for (const auto& item : state.cacheItems)
            row->options.push_back(item.name);
    }
}

// 同一行按当前配置显示器的任务栏方向显示宽度或高度；另一方向的值保持不变。
void SettingsSections::updateEmbeddedLengthRow() {
    auto* row = findRow(kIdEmbeddedLength);
    if (!row)
        return;
    const bool vertical = state.editingMonitorVertical;
    row->text = vertical ? L"竖向歌词高度" : L"歌词宽度";
    row->minValue = vertical ? kEmbeddedVerticalLengthPercentMin : kEmbeddedWidthPercentMin;
    row->maxValue = vertical ? kEmbeddedVerticalLengthPercentMax : kEmbeddedWidthPercentMax;
    row->value = std::clamp(vertical ? state.embeddedVerticalLengthPercent
                                     : state.embeddedWidthPercent,
                            row->minValue, row->maxValue);
    row->hint = vertical ? L"空间不足时仍会自动压缩、换位或隐藏，不会遮挡应用图标。"
                         : L"不含频谱与常驻控件；空间不足时仍会自动压缩、换位或隐藏。";
    row->showHint = true;
    row->minHeight = kRowTallH;
    row->height = row->minHeight;
}

int SettingsSections::idleTextMode() const {
    return std::clamp(state.idleTextMode, 0, 1);
}

void SettingsSections::updateIdleRowsEnabled() {
    const bool quoteEnabled = state.idleTextEnabled && idleTextMode() == 0;
    // 快捷启动出现在悬浮卡片与 Dock 快捷应用按钮中，沉浸模式不显示。
    const bool quickStartAvailable =
        !minimalModeActive() && state.editingMonitorQuickStartEditable;
    if (auto* row = findRow(kIdIdleQuote)) {
        row->selected = idleTextMode();
        row->enabled = state.idleTextEnabled;
    }
    if (auto* row = findRow(kIdIdleQuoteSource))
        row->enabled = quoteEnabled;
    if (auto* row = findRow(kIdIdleQuoteRefreshInterval))
        row->enabled = quoteEnabled;
    if (auto* row = findRow(kIdIdleQuoteAlignment))
        row->enabled = quoteEnabled && state.editingMonitorIdleQuoteAlignmentEditable;
    if (auto* row = findRow(kIdIdleCustomWelcome))
        row->enabled = state.idleTextEnabled && idleTextMode() == 1;
    if (auto* row = findRow(kIdIdleApps))
        row->enabled = quickStartAvailable && state.quickStartEnabled;
    if (auto* row = findRow(kIdQuickStartEnabled))
        row->enabled = quickStartAvailable;
    if (auto* row = findRow(kIdResourceDoubleClickLaunch))
        row->enabled = state.resourceMonitorActive;
    if (auto* row = findRow(kIdResourceLaunchApp))
        row->enabled = state.resourceMonitorActive && state.resourceDoubleClickLaunch;
}

void SettingsSections::updateCompactLyricRows() {
    settings_ui::updateCompactLyricRows(rows[kLyricsPage], state);
}

void SettingsSections::syncIdleRows(const SettingsState& s) {
    const bool vertical = s.editingMonitorLayoutVertical;
    if (auto* row = findRow(kIdIdleTextEnabled))
        row->checked = s.idleTextEnabled;
    if (auto* row = findRow(kIdQuickStartEnabled))
        row->checked = s.quickStartEnabled;
    if (auto* row = findRow(kIdIdleQuote))
        row->selected = idleTextMode();
    if (auto* row = findRow(kIdIdleQuoteSource))
        row->selected = std::clamp(s.idleQuoteSource, 0, 2);
    if (auto* row = findRow(kIdIdleQuoteRefreshInterval))
        row->selected = std::clamp(s.idleQuoteRefreshInterval, 0, 2);
    if (auto* row = findRow(kIdIdleQuoteAlignment))
        row->selected = vertical ? 0 : std::clamp(s.idleQuoteAlignment, 0, 2);
    if (auto* row = findRow(kIdIdleQuoteBackground))
        row->selected = std::clamp(s.idleQuoteBackground, 0, 4);
    if (auto* row = findRow(kIdIdleQuoteBackgroundScope))
        row->selected = std::clamp(s.idleQuoteBackgroundScope, 0, 3);
    if (auto* row = findRow(kIdIdleApps))
        row->checked = s.idleAppNamesVisible;
    if (auto* row = findRow(kIdResourceDoubleClickLaunch))
        row->checked = s.resourceDoubleClickLaunch;
    if (auto* row = findRow(kIdResourceLaunchApp))
        row->controlText = s.resourceLaunchAppName.empty() ? L"选择…" : s.resourceLaunchAppName;
    if (auto* row = findRow(kIdTickTickEnabled))
        row->checked = s.tickTickEnabled;
    updateIdleQuoteSourceRow();
    updateIdleAppsRowHeight();
    updateTickTickRows();
}

void SettingsSections::syncDisplayRows(const SettingsState& s) {
    const bool minimal = s.renderMode == kRenderModeMinimal;
    if (auto* row = findRow(kIdSongInfo))
        row->checked = s.songInfoVisible;
    if (auto* row = findRow(kIdSongInfoContent))
        row->selected = std::clamp(s.songInfoContent, 0, 2);
    if (auto* row = findRow(kIdSongInfoPosition))
        row->selected = std::clamp(s.songInfoPosition, 0, 1);
    if (auto* row = findRow(kIdSongInfoAlignment))
        row->selected = std::clamp(s.songInfoAlignment, 0, 3);
    if (auto* row = findRow(kIdAlbumCover))
        row->checked = s.albumCoverVisible;
    if (auto* row = findRow(kIdPlatformIcon))
        row->checked = s.platformIconVisible;
    if (auto* row = findRow(kIdPauseHideLyrics))
        row->checked = s.pauseHideLyrics;
    if (auto* row = findRow(kIdPauseHideCover))
        row->checked = s.pauseHideCover;
    if (auto* row = findRow(kIdPauseHideSongInfo))
        row->checked = s.pauseHideSongInfo;
    if (auto* row = findRow(kIdCoverEffect))
        row->selected = minimal ? 0 : static_cast<int>(s.coverEffect);
    if (auto* row = findRow(kIdTaskbarContextMenu))
        row->checked = s.taskbarContextMenu;
    if (auto* row = findRow(kIdPetVisible))
        row->checked = s.petVisible;
    if (auto* row = findRow(kIdAutoStartMode))
        row->selected = std::clamp(s.autoStartMode, 0, 2);
    if (auto* row = findRow(kIdPetEmbeddedVisible))
        row->checked = s.petEmbeddedVisible;
    updatePetRowsEnabled();
}

void SettingsSections::updatePetRowsEnabled() {
    if (auto* row = findRow(kIdPetEmbeddedVisible))
        row->enabled = state.petVisible;
}

void SettingsSections::syncTaskbarModeRows(const SettingsState& s) {
    const bool vertical = s.editingMonitorVertical;
    const bool monitorActive = !s.multiMonitorConnected || s.monitorEnabled;
    if (auto* row = findRow(kIdTaskbarViewMode))
        row->selected = std::clamp(s.taskbarViewMode, 0, 3);
    if (auto* row = findRow(kIdTaskbarMonitor)) {
        row->controlText = monitorScopeText(s, monitorActive);
        row->enabled = s.multiMonitorConnected;
    }
    if (auto* row = findRow(kIdMonitorEnabled))
        row->checked = monitorActive;
    if (auto* row = findRow(kIdAppBarEdge))
        row->selected = std::clamp(s.appBarEdge, 0, 1);
    if (auto* row = findRow(kIdFloatingStyle))
        row->selected = std::clamp(s.floatingStyle, 0, 2);
    if (auto* row = findRow(kIdFloatingBarScale))
        row->value = std::clamp(s.floatingBarScale, kFloatingBarScaleMin, kFloatingBarScaleMax);
    if (auto* row = findRow(kIdFloatingBarSecondaryScale))
        row->value = std::clamp(s.floatingBarSecondaryScale, kFloatingBarSecondaryScaleMin,
                                kFloatingBarSecondaryScaleMax);
    if (auto* row = findRow(kIdFloatingBarSecondaryEffects))
        row->checked = s.floatingBarSecondaryEffects;
    if (auto* row = findRow(kIdFloatingPanelScale))
        row->value =
            std::clamp(s.floatingPanelScale, kFloatingPanelScaleMin, kFloatingPanelScaleMax);
    if (auto* row = findRow(kIdFloatingPanelLines))
        row->value =
            std::clamp(s.floatingPanelLines, kFloatingPanelLinesMin, kFloatingPanelLinesMax);
    if (auto* row = findRow(kIdFloatingPanelArrangement))
        row->selected = std::clamp(s.floatingPanelArrangement, 0, 1);
    if (auto* row = findRow(kIdFloatingPanelControls))
        row->checked = s.floatingPanelControls;
    if (auto* row = findRow(kIdFloatingPanelFanCurvature))
        row->value = std::clamp(s.floatingPanelFanCurvature, kFloatingPanelFanCurvatureMin,
                                kFloatingPanelFanCurvatureMax);
    if (auto* row = findRow(kIdFloatingPanelDepthBlur))
        row->checked = s.floatingPanelDepthBlur;
    if (auto* row = findRow(kIdFloatingPanelDepthBlurStrength))
        row->value = std::clamp(s.floatingPanelDepthBlurStrength, kFloatingPanelDepthBlurMin,
                                kFloatingPanelDepthBlurMax);
    if (auto* row = findRow(kIdFloatingPanelTiltPreset))
        row->selected = -1;
    if (auto* row = findRow(kIdFloatingPanelYaw))
        row->value =
            std::clamp(s.floatingPanelYaw, -kFloatingPanelTiltMax, kFloatingPanelTiltMax);
    if (auto* row = findRow(kIdFloatingPanelPitch))
        row->value =
            std::clamp(s.floatingPanelPitch, -kFloatingPanelTiltMax, kFloatingPanelTiltMax);
    if (auto* row = findRow(kIdFloatingBackgroundOpacity))
        row->value = std::clamp(s.floatingBackgroundOpacity, 0, 100);
    if (auto* row = findRow(kIdFloatingCapsuleAutoHide))
        row->checked = s.floatingCapsuleAutoHide;
    if (auto* row = findRow(kIdFloatingCapsuleOrientation))
        row->selected = s.floatingCapsuleVertical ? 1 : 0;
    if (auto* row = findRow(kIdFloatingTopmost))
        row->checked = s.floatingTopmost;
    if (auto* row = findRow(kIdFloatingInvertBackground))
        row->checked = s.floatingInvertBackground;
    if (auto* row = findRow(kIdFloatingIgnoreFullscreen))
        row->checked = s.floatingIgnoreFullscreen;
    if (auto* row = findRow(kIdFloatingLocked))
        row->checked = s.floatingLocked;
    if (auto* row = findRow(kIdImmersiveBackgroundAdjustment))
        row->selected = std::clamp(s.immersiveBackgroundAdjustment, 0, 1);
    if (auto* row = findRow(kIdEmbeddedAutoWidth))
        row->checked = s.embeddedAutoWidth;
    if (auto* row = findRow(kIdEmbeddedMaxWidth))
        row->value = clampEmbeddedMaxWidth(s.embeddedMaxWidth);
    if (auto* row = findRow(kIdDockBackgroundAdjustment))
        row->selected = std::clamp(s.dockBackgroundAdjustment, 0, 1);
    if (auto* row = findRow(kIdImmersiveBackgroundBlur))
        row->value = std::clamp(s.immersiveBackgroundBlur, 0, 100);
    if (auto* row = findRow(kIdDockBackgroundBlur))
        row->value = std::clamp(s.dockBackgroundBlur, 0, 100);
    if (auto* row = findRow(kIdEmbeddedResourceMonitor))
        row->checked = s.embeddedResourceMonitor;
    if (auto* row = findRow(kIdDockResourcePlacement)) {
        row->options = vertical ? std::vector<std::wstring>{L"顶部", L"底部"}
                                : std::vector<std::wstring>{L"左侧", L"右侧"};
        row->selected = std::clamp(s.dockResourcePlacement, 0, 1);
    }
    if (auto* row = findRow(kIdDockResourceSmallFont))
        row->checked = s.dockResourceSmallFont;
    if (auto* row = findRow(kIdDockResourceLabelStyle))
        row->selected = std::clamp(s.dockResourceLabelStyle, 0, 2);
    updateImmersiveRowsEnabled();
    settings_ui::updateSpectrumRows(rows[kSpectrumPage], s);
}

void SettingsSections::syncBackgroundRows(const SettingsState& s) {
    const bool minimal = s.renderMode == kRenderModeMinimal;
    if (auto* row = findRow(kIdTaskbarBackground))
        row->selected = minimal ? 0 : std::clamp(s.taskbarBackground, 0, 3);
    if (auto* row = findRow(kIdCoverBackgroundOpacity))
        row->value = std::clamp(s.coverBackgroundOpacity, 0, 100);
    if (auto* row = findRow(kIdProgressBackground))
        row->checked = minimal ? false : s.progressBackground;
    if (auto* row = findRow(kIdProgressBackgroundOpacity))
        row->value = std::clamp(s.progressBackgroundOpacity, 0, 100);
    updateCoverBackgroundRowsEnabled();
}

void SettingsSections::syncMediaControlRows(const SettingsState& s) {
    const bool minimal = s.renderMode == kRenderModeMinimal;
    if (auto* row = findRow(kIdHoverControls))
        row->checked = s.hoverControls;
    if (auto* row = findRow(kIdHoverControlStyle))
        row->selected = minimal ? 0 : s.hoverControlStyle;
    if (auto* row = findRow(kIdInlineControlDisplayMode))
        row->selected = std::clamp(s.inlineControlDisplayMode, 0, 1);
    if (auto* row = findRow(kIdShowOtherAppVolumes))
        row->checked = s.showOtherAppVolumes;
    if (auto* row = findRow(kIdFloatingCardLyricPanel))
        row->checked = s.floatingCardLyricPanel;
    updateMediaControlRowsEnabled();
}

void SettingsSections::syncFloatingCardRows(const SettingsState& s) {
    if (auto* row = findRow(kIdFloatingCardTrigger))
        row->selected = std::clamp(s.floatingCardTrigger, 0, 1);
    if (auto* row = findRow(kIdFloatingCardBackground))
        row->selected =
            std::clamp(s.floatingCardBackground, 0,
                       static_cast<int>(MediaPopupBackground::AlbumGlow));
    if (auto* row = findRow(kIdFloatingCardBackgroundColor))
        row->controlText = colorText(s.floatingCardBackgroundColor);
    if (auto* row = findRow(kIdFloatingCardFollowAlbum))
        row->checked = s.floatingCardFollowAlbum;
    if (auto* row = findRow(kIdFloatingCardAutoTextContrast))
        row->checked = s.floatingCardAutoTextContrast;
    updateFloatingCardRowsEnabled();
    updateIdleRowsEnabled();
}

void SettingsSections::syncSongToastRows(const SettingsState& s) {
    const bool minimal = s.renderMode == kRenderModeMinimal;
    const bool transitionAvailable = !minimal && s.editingMonitorSongTransitionAvailable;
    if (auto* row = findRow(kIdSongTransitionEnabled)) {
        row->checked = s.songTransitionEnabled;
        row->enabled = transitionAvailable;
    }
    if (auto* row = findRow(kIdSongTransitionStyle)) {
        row->selected = std::clamp(s.songTransitionStyle, 0, 4);
        row->enabled = transitionAvailable && s.songTransitionEnabled;
    }
    if (auto* row = findRow(kIdSongToast)) {
        row->checked = minimal ? false : s.songToastEnabled;
        row->enabled = !minimal;
    }
    if (auto* row = findRow(kIdSongToastDuration)) {
        row->value = std::clamp(s.songToastDurationSec, 1, 10);
        row->enabled = !minimal && s.songToastEnabled;
    }
    if (auto* row = findRow(kIdSongToastSkipFullscreen)) {
        row->checked = s.songToastSkipFullscreen;
        row->enabled = !minimal && s.songToastEnabled;
    }
    if (auto* row = findRow(kIdSongToastInteractive)) {
        row->checked = s.songToastInteractive;
        row->enabled = !minimal && s.songToastEnabled;
    }
    if (auto* row = findRow(kIdSongToastPosition)) {
        row->selected = std::clamp(s.songToastPosition, 0, 5);
        row->enabled = !minimal && s.songToastEnabled;
    }
    if (auto* row = findRow(kIdSongToastMonitor)) {
        row->selected = s.songToastFollowMouseMonitor ? 1 : 0;
        row->enabled = !minimal && s.songToastEnabled;
    }
    if (auto* row = findRow(kIdSongToastPreview))
        row->enabled = !minimal && s.songToastEnabled && s.songToastPreviewAvailable;
}

void SettingsSections::updateBatteryAlertRowsEnabled() {
    const bool minimal = state.renderMode == kRenderModeMinimal;
    if (auto* row = findRow(kIdBatteryAlert))
        row->enabled = !minimal;
    const bool enabled = !minimal && state.batteryAlertEnabled;
    const int dependent[] = {kIdBatteryAlertDevices, kIdBatteryAlertDuration,
                             kIdBatteryAlertSkipFullscreen, kIdBatteryAlertPosition,
                             kIdBatteryAlertMonitor, kIdBatteryAlertPreview};
    for (int id : dependent) {
        if (auto* row = findRow(id))
            row->enabled = enabled;
    }
    if (auto* row = findRow(kIdBatteryAlertDevices)) {
        row->controlText =
            state.batteryAlertSummary.empty() ? L"设置…" : state.batteryAlertSummary;
    }
}

void SettingsSections::syncBatteryAlertRows(const SettingsState& s) {
    const bool minimal = s.renderMode == kRenderModeMinimal;
    if (auto* row = findRow(kIdBatteryAlert))
        row->checked = minimal ? false : s.batteryAlertEnabled;
    if (auto* row = findRow(kIdBatteryAlertDuration))
        row->value = std::clamp(s.batteryAlertDurationSec, 1, 10);
    if (auto* row = findRow(kIdBatteryAlertSkipFullscreen))
        row->checked = s.batteryAlertSkipFullscreen;
    if (auto* row = findRow(kIdBatteryAlertPosition))
        row->selected = std::clamp(s.batteryAlertPosition, 0, 1);
    if (auto* row = findRow(kIdBatteryAlertMonitor))
        row->selected = s.batteryAlertFollowMouseMonitor ? 1 : 0;
    if (auto* row = findRow(kIdBatteryAlertDevices))
        row->controlText = s.batteryAlertSummary.empty() ? L"设置…" : s.batteryAlertSummary;
    updateBatteryAlertRowsEnabled();
}

void SettingsSections::syncThemeFontRows(const SettingsState& s) {
    if (auto* row = findRow(kIdUiFontSource))
        row->selected = static_cast<int>(s.uiFontSource);
    if (auto* row = findRow(kIdPickUiFont)) {
        row->valueText = s.uiFontDesc;
        row->enabled = s.uiFontSource == UiFontSource::Independent;
    }
    if (auto* row = findRow(kIdTaskbarTheme))
        row->selected = themeModeIndex(s.taskbarThemeMode);
    if (auto* row = findRow(kIdWindowTheme))
        row->selected = themeModeIndex(s.windowThemeMode);
    if (auto* row = findRow(kIdRenderMode))
        row->selected = std::clamp(s.renderMode, 0, kRenderModeMinimal);
    if (auto* row = findRow(kIdFrameRate)) {
        row->selected = std::clamp(s.frameRate, 0, 2);
        row->enabled = s.renderMode != static_cast<int>(RenderMode::Low) &&
                       s.renderMode != static_cast<int>(RenderMode::Stopped);
    }
    if (auto* row = findRow(kIdSoftwareRender))
        row->checked = s.softwareRenderEnabled;
    if (auto* row = findRow(kIdFullscreenRenderModeEnabled))
        row->checked = s.fullscreenRenderModeEnabled;
    if (auto* row = findRow(kIdFullscreenRenderModeMonitor)) {
        row->controlText = s.fullscreenRenderModeMonitorLabel;
        row->enabled = s.fullscreenRenderModeEnabled;
    }
    if (auto* row = findRow(kIdFullscreenRenderMode)) {
        row->selected = std::clamp(s.fullscreenRenderMode, 0, 2);
        row->enabled = s.fullscreenRenderModeEnabled;
    }
    if (auto* row = findRow(kIdPickFont)) {
        row->valueText = s.fontDesc;
        row->hint = kFontSettingNotice;
        row->showHint = true;
        row->minHeight = kRowTallH;
        row->height = row->minHeight;
    }
}

void SettingsSections::syncPlayerRows(const SettingsState& s) {
    if (auto* row = findRow(kIdPlaybackPriority)) {
        row->minHeight = kIdleAppsBaseH +
                         static_cast<float>(std::max<size_t>(1, s.playbackPriorities.size())) * kIdleAppItemH;
        row->height = row->minHeight;
    }
    const int mode = std::clamp(s.genericSmtcFilterMode, 0, 2);
    if (auto* row = findRow(kIdGenericSmtcEnabled))
        row->checked = s.genericSmtcEnabled;
    if (auto* row = findRow(kIdGenericSmtcFilterMode)) {
        row->selected = mode;
        row->enabled = s.genericSmtcEnabled;
    }
    if (auto* row = findRow(kIdGenericSmtcApps)) {
        row->text = mode == 1   ? L"白名单应用"
                    : mode == 2 ? L"黑名单应用"
                                : L"规则应用列表";
        row->hint =
            mode == 1
                ? L"仅识别列表中的通用 SMTC 应用。"
            : mode == 2
                ? L"忽略列表中的应用，其余应用正常识别。"
                : L"选择「仅白名单」或「排除黑名单」后可编辑。";
        row->showHint = true;
        const size_t visibleCount = mode == 0 ? 0 : s.genericSmtcRules.size();
        const size_t slots = std::max<size_t>(1, visibleCount);
        row->minHeight = kIdleAppsBaseH + static_cast<float>(slots) * kIdleAppItemH;
        row->height = row->minHeight;
        row->enabled = s.genericSmtcEnabled && mode != 0;
    }
    if (auto* row = findRow(kIdPlayerOpenRules)) {
        row->minHeight = kIdleAppsBaseH +
                         static_cast<float>(std::max<size_t>(1, s.playerOpenRules.size())) *
                             kIdleAppItemH;
        row->height = row->minHeight;
    }
    updatePluginRows();
}

void SettingsSections::update(const SettingsState& s) {
    state = s;
    syncThemeFontRows(s);
    syncIdleRows(s);
    syncDisplayRows(s);
    syncTaskbarModeRows(s);
    syncBackgroundRows(s);
    syncMediaControlRows(s);
    syncPlayerRows(s);
    syncFloatingCardRows(s);
    syncSongToastRows(s);
    syncBatteryAlertRows(s);
    settings_ui::updateLyricRows(rows[kLyricsPage], s);
    settings_ui::updateAiRows(rows[kAiPage], s);
    updateCacheCleanupRow();
}

const Row* SettingsSections::findRow(int id) const {
    for (const auto& page : rows) {
        for (const auto& row : page) {
            if (row.id == id)
                return &row;
        }
    }
    for (const auto& row : scopeRows) {
        if (row.id == id)
            return &row;
    }
    return nullptr;
}

} // namespace settings_ui
