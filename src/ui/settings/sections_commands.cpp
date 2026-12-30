#include "ui/settings/sections.h"
#include "ui/settings/section_labels.h"
#include "ui/settings/section_metrics.h"
#include "ui/settings/ai_section.h"
#include "ui/settings/lyric_section.h"
#include "ui/settings/spectrum_section.h"
#include <algorithm>

namespace settings_ui {
bool SettingsSections::onIdleCommand(int id, Row* row, int option) {
    switch (id) {
    case kIdIdleTextEnabled:
        row->checked = !row->checked;
        state.idleTextEnabled = row->checked;
        updateIdleRowsEnabled();
        updateFloatingCardRowsEnabled();
        if (actions.onIdleTextEnabled)
            actions.onIdleTextEnabled(row->checked);
        break;
    case kIdQuickStartEnabled:
        row->checked = !row->checked;
        state.quickStartEnabled = row->checked;
        updateIdleRowsEnabled();
        updateFloatingCardRowsEnabled();
        if (actions.onQuickStartEnabled)
            actions.onQuickStartEnabled(row->checked);
        break;
    case kIdResourceDoubleClickLaunch:
        row->checked = !row->checked;
        state.resourceDoubleClickLaunch = row->checked;
        updateIdleRowsEnabled();
        if (actions.onResourceDoubleClickLaunch)
            actions.onResourceDoubleClickLaunch(row->checked);
        break;
    case kIdResourceLaunchApp:
        if (actions.onPickResourceLaunchApp)
            actions.onPickResourceLaunchApp();
        break;
    case kIdIdleQuote:
        state.idleTextMode = row->selected;
        updateIdleRowsEnabled();
        if (actions.onIdleTextMode)
            actions.onIdleTextMode(row->selected);
        break;
    case kIdIdleCustomWelcome:
        if (actions.onEditIdleWelcome)
            actions.onEditIdleWelcome();
        break;
    case kIdTickTickEnabled: {
        const bool requested = !row->checked;
        state.tickTickEnabled = requested && state.tickTickApiTokenConfigured;
        row->checked = state.tickTickEnabled;
        updateTickTickRows();
        updateFloatingCardRowsEnabled();
        if (actions.onTickTickEnabled)
            actions.onTickTickEnabled(requested);
        break;
    }
    case kIdTickTickApiToken:
        if (actions.onEditTickTickApiToken)
            actions.onEditTickTickApiToken();
        break;
    case kIdTickTickConnect:
        if (actions.onTickTickConnect)
            actions.onTickTickConnect();
        break;
    case kIdTickTickRefresh:
        if (actions.onTickTickRefresh)
            actions.onTickTickRefresh();
        break;
    case kIdTickTickDisconnect:
        if (actions.onTickTickDisconnect)
            actions.onTickTickDisconnect();
        break;
    case kIdIdleQuoteSource:
        state.idleQuoteSource = row->selected;
        updateIdleQuoteSourceRow();
        if (actions.onIdleQuoteSource)
            actions.onIdleQuoteSource(row->selected);
        break;
    case kIdIdleQuoteRefreshInterval:
        state.idleQuoteRefreshInterval = row->selected;
        if (actions.onIdleQuoteRefreshInterval)
            actions.onIdleQuoteRefreshInterval(row->selected);
        break;
    case kIdIdleQuoteAlignment:
        state.idleQuoteAlignment = row->selected;
        if (actions.onIdleQuoteAlignment)
            actions.onIdleQuoteAlignment(row->selected);
        break;
    case kIdIdleQuoteBackground:
        state.idleQuoteBackground = row->selected;
        if (actions.onIdleQuoteBackground)
            actions.onIdleQuoteBackground(row->selected);
        updateCoverBackgroundRowsEnabled();
        break;
    case kIdIdleQuoteBackgroundScope:
        state.idleQuoteBackgroundScope = row->selected;
        if (actions.onIdleQuoteBackgroundScope)
            actions.onIdleQuoteBackgroundScope(row->selected);
        break;
    case kIdIdleApps:
        if (isIdleAppDragOption(option)) {
            // 应用条目的普通点击只用于启动拖动，不触发其他操作。
        } else if (option == kIdleAppNamesOption) {
            row->checked = !row->checked;
            state.idleAppNamesVisible = row->checked;
            if (actions.onIdleAppNamesVisible)
                actions.onIdleAppNamesVisible(row->checked);
        } else if (option >= kIdleAppEditOptionBase) {
            const int index = option - kIdleAppEditOptionBase;
            if (index >= 0 && static_cast<size_t>(index) < state.idleApps.size() &&
                actions.onEditIdleApp)
                actions.onEditIdleApp(index);
        } else if (option >= 0) {
            if (actions.onRemoveIdleApp)
                actions.onRemoveIdleApp(option);
        } else if (state.idleApps.size() < kMaxIdleApps && actions.onAddIdleApp) {
            actions.onAddIdleApp();
        }
        break;
    default:
        return false;
    }
    return true;
}

bool SettingsSections::onSpectrumCommand(int id, Row* row) {
    switch (id) {
    case kIdSpectrum:
        row->checked = !row->checked;
        for (int i = 0; i < kSpectrumEffectCount; ++i) {
            if (auto* effect = findRow(kIdSpectrumEffectFirst + i))
                effect->enabled = row->checked;
        }
        if (auto* colorMode = findRow(kIdSpectrumColorMode))
            colorMode->enabled = row->checked;
        if (auto* color = findRow(kIdSpectrumColor))
            color->enabled = row->checked && findRow(kIdSpectrumColorMode) &&
                             findRow(kIdSpectrumColorMode)->selected == 2;
        if (auto* style = findRow(kIdSpectrumStyle))
            style->enabled = row->checked;
        if (auto* gradient = findRow(kIdSpectrumGradient))
            gradient->enabled = row->checked;
        if (auto* background = findRow(kIdSpectrumBackground))
            background->enabled = spectrumBackgroundAvailable();
        if (auto* opacity = findRow(kIdSpectrumOpacity))
            opacity->enabled = spectrumBackgroundAvailable() && findRow(kIdSpectrumBackground) &&
                               findRow(kIdSpectrumBackground)->checked;
        if (actions.onSpectrum)
            actions.onSpectrum(row->checked);
        updateCoverBackgroundRowsEnabled();
        break;
    case kIdSpectrumColorMode:
        row->selected = std::clamp(row->selected, 0, 2);
        state.spectrumCustomColor = row->selected == 2;
        state.spectrumFollowAlbum = row->selected == 1;
        if (auto* color = findRow(kIdSpectrumColor))
            color->enabled =
                state.spectrumCustomColor && findRow(kIdSpectrum) && findRow(kIdSpectrum)->checked;
        if (actions.onSpectrumColorMode)
            actions.onSpectrumColorMode(row->selected);
        break;
    case kIdSpectrumStyle:
        if (auto* background = findRow(kIdSpectrumBackground))
            background->enabled = spectrumBackgroundAvailable();
        if (auto* opacity = findRow(kIdSpectrumOpacity))
            opacity->enabled = spectrumBackgroundAvailable() && findRow(kIdSpectrumBackground) &&
                               findRow(kIdSpectrumBackground)->checked;
        if (actions.onSpectrumStyle)
            actions.onSpectrumStyle(row->selected);
        updateCoverBackgroundRowsEnabled();
        break;
    case kIdSpectrumEffectFirst:
    case kIdSpectrumEffectFirst + 1:
    case kIdSpectrumEffectFirst + 2:
    case kIdSpectrumEffectFirst + 3:
        row->checked = !row->checked;
        if (actions.onSpectrumEffect)
            actions.onSpectrumEffect(row->id - kIdSpectrumEffectFirst, row->checked);
        break;
    case kIdSpectrumGradient:
        row->checked = !row->checked;
        if (actions.onSpectrumGradient)
            actions.onSpectrumGradient(row->checked);
        break;
    case kIdSpectrumBackground:
        row->checked = !row->checked;
        if (auto* opacity = findRow(kIdSpectrumOpacity))
            opacity->enabled = row->checked && spectrumBackgroundAvailable();
        if (actions.onSpectrumBackground)
            actions.onSpectrumBackground(row->checked);
        updateCoverBackgroundRowsEnabled();
        break;
    case kIdSpectrumOpacity:
        state.spectrumOpacity = row->value;
        if (actions.onSpectrumOpacity)
            actions.onSpectrumOpacity(row->value);
        break;
    default:
        return false;
    }
    return true;
}

bool SettingsSections::onFloatingCardCommand(int id, Row* row) {
    switch (id) {
    case kIdFloatingCardTrigger:
        state.floatingCardTrigger = row->selected;
        if (actions.onFloatingCardTrigger)
            actions.onFloatingCardTrigger(row->selected);
        break;
    case kIdFloatingCardBackground:
        state.floatingCardBackground = row->selected;
        if (actions.onFloatingCardBackground)
            actions.onFloatingCardBackground(row->selected);
        updateFloatingCardRowsEnabled();
        break;
    case kIdFloatingCardFollowAlbum:
        row->checked = !row->checked;
        state.floatingCardFollowAlbum = row->checked;
        if (actions.onFloatingCardFollowAlbum)
            actions.onFloatingCardFollowAlbum(row->checked);
        break;
    case kIdFloatingCardAutoTextContrast:
        row->checked = !row->checked;
        state.floatingCardAutoTextContrast = row->checked;
        if (actions.onFloatingCardAutoTextContrast)
            actions.onFloatingCardAutoTextContrast(row->checked);
        break;
    default:
        return false;
    }
    return true;
}

bool SettingsSections::onSongToastCommand(int id, Row* row) {
    switch (id) {
    case kIdSongToast:
        row->checked = !row->checked;
        state.songToastEnabled = row->checked;
        if (auto* monitor = findRow(kIdSongToastMonitor))
            monitor->enabled = row->checked;
        if (auto* preview = findRow(kIdSongToastPreview))
            preview->enabled = row->checked && state.songToastPreviewAvailable;
        if (auto* duration = findRow(kIdSongToastDuration))
            duration->enabled = row->checked;
        if (auto* skipFullscreen = findRow(kIdSongToastSkipFullscreen))
            skipFullscreen->enabled = row->checked;
        if (auto* interactive = findRow(kIdSongToastInteractive))
            interactive->enabled = row->checked;
        if (auto* position = findRow(kIdSongToastPosition))
            position->enabled = row->checked;
        if (actions.onSongToastEnabled)
            actions.onSongToastEnabled(row->checked);
        break;
    case kIdSongToastDuration:
        state.songToastDurationSec = row->value;
        if (actions.onSongToastDuration)
            actions.onSongToastDuration(row->value);
        break;
    case kIdSongToastSkipFullscreen:
        row->checked = !row->checked;
        if (actions.onSongToastSkipFullscreen)
            actions.onSongToastSkipFullscreen(row->checked);
        break;
    case kIdSongToastInteractive:
        row->checked = !row->checked;
        state.songToastInteractive = row->checked;
        if (actions.onSongToastInteractive)
            actions.onSongToastInteractive(row->checked);
        break;
    case kIdSongToastPosition:
        state.songToastPosition = row->selected;
        if (actions.onSongToastPosition)
            actions.onSongToastPosition(row->selected);
        break;
    case kIdSongToastMonitor:
        state.songToastFollowMouseMonitor = row->selected == 1;
        if (actions.onSongToastFollowMouseMonitor)
            actions.onSongToastFollowMouseMonitor(state.songToastFollowMouseMonitor);
        break;
    case kIdSongToastPreview:
        if (actions.onPreviewSongToast)
            actions.onPreviewSongToast();
        break;
    default:
        return false;
    }
    return true;
}

void SettingsSections::reorderDockResourceMetric(int metric, int targetIndex) {
    if (metric < 0 || metric >= kDockResourceMetricCount || targetIndex < 0 ||
        targetIndex >= kDockResourceMetricCount)
        return;
    state.dockResourceOrder = movedDockResourceOrder(state.dockResourceOrder, metric, targetIndex);
    updateImmersiveRowsEnabled();
    if (actions.onDockResourceReorder)
        actions.onDockResourceReorder(metric, targetIndex);
}

void SettingsSections::setResourceBatterySelection(std::vector<std::wstring> batteries,
                                                   std::vector<std::wstring> order) {
    // 去重并保持菜单顺序完整：所有已勾选项必须出现在排序列表里。
    const auto dedupe = [](std::vector<std::wstring>& ids) {
        std::vector<std::wstring> unique;
        for (auto& id : ids) {
            if (!id.empty() && std::find(unique.begin(), unique.end(), id) == unique.end())
                unique.push_back(std::move(id));
        }
        ids = std::move(unique);
    };
    dedupe(batteries);
    dedupe(order);
    if (order.empty())
        order = batteries;
    for (const auto& id : batteries) {
        if (std::find(order.begin(), order.end(), id) == order.end())
            order.push_back(id);
    }
    // 已勾选集合按菜单顺序重排，保证任务栏/悬停/详情显示顺序与排序结果一致。
    std::vector<std::wstring> orderedSelected;
    orderedSelected.reserve(batteries.size());
    for (const auto& id : order) {
        if (std::find(batteries.begin(), batteries.end(), id) != batteries.end())
            orderedSelected.push_back(id);
    }
    for (const auto& id : batteries) {
        if (std::find(orderedSelected.begin(), orderedSelected.end(), id) ==
            orderedSelected.end())
            orderedSelected.push_back(id);
    }
    batteries = std::move(orderedSelected);
    auto& selection = state.resourceHardwareSelection;
    if (selection.batteries == batteries && selection.batteryOrder == order)
        return;
    selection.batteries = std::move(batteries);
    selection.batteryOrder = std::move(order);
    updateImmersiveRowsEnabled();
    if (actions.onResourceBatterySelectionChanged)
        actions.onResourceBatterySelectionChanged(selection.batteries, selection.batteryOrder);
}

// 操作前后比较全部开关，连带改变既包括本地互斥规则，也包括应用层同步回来的约束结果。
void SettingsSections::onCommand(int id, int option) {
    const Row* source = findRow(id);
    if (!source || source->kind != ControlKind::Toggle || !source->enabled) {
        handleCommand(id, option);
        return;
    }
    std::vector<std::pair<int, bool>> before;
    for (const auto& page : rows) {
        for (const auto& row : page) {
            if (row.kind == ControlKind::Toggle && row.id != id)
                before.emplace_back(row.id, row.checked);
        }
    }
    handleCommand(id, option);
    const Row* after = findRow(id);
    if (!after)
        return;
    SettingsNotice notice;
    notice.sourceId = id;
    notice.sourceChecked = after->checked;
    for (const auto& [rowId, checked] : before) {
        if (const Row* row = findRow(rowId); row && row->checked != checked)
            notice.linked.emplace_back(rowId, row->checked);
    }
    if (after->checked && after->requiresId != 0) {
        if (const Row* required = findRow(after->requiresId); required && !required->checked)
            notice.requiredId = after->requiresId;
    }
    if (!notice.empty())
        notice_ = std::move(notice);
}

void SettingsSections::handleCommand(int id, int option) {
    if (id >= kIdOpenDocs && id <= kIdOpenOnboarding) {
        const auto& action = id == kIdOpenDocs       ? actions.onOpenDocs
                             : id == kIdOpenFeedback ? actions.onOpenFeedback
                             : id == kIdOpenAbout    ? actions.onOpenAbout
                                                     : actions.onOpenOnboarding;
        if (action)
            action();
        return;
    }
    if (id == kIdNav)
        return;
    if (id == kIdIdleAppNames) {
        Row* appRow = findRow(kIdIdleApps);
        if (!appRow || !appRow->enabled)
            return;
        appRow->checked = !appRow->checked;
        state.idleAppNamesVisible = appRow->checked;
        if (actions.onIdleAppNamesVisible)
            actions.onIdleAppNamesVisible(appRow->checked);
        return;
    }
    Row* row = findRow(id);
    if (!row || !row->enabled)
        return;
    if (settings_ui::handleLyricCommand(id, *row, rows[kLyricsPage], state, actions, option)) {
        return;
    }
    if (settings_ui::handleAiCommand(id, *row, rows[kAiPage], state, actions, option))
        return;
    if (onIdleCommand(id, row, option) || onSpectrumCommand(id, row) ||
        onFloatingCardCommand(id, row) || onSongToastCommand(id, row)) {
        return;
    }
    switch (id) {
    case kIdSongInfo:
        row->checked = !row->checked;
        updateCoverBackgroundRowsEnabled();
        if (actions.onSongInfoVisible)
            actions.onSongInfoVisible(row->checked);
        break;
    case kIdSongInfoContent:
        state.songInfoContent = row->selected;
        if (actions.onSongInfoContent)
            actions.onSongInfoContent(row->selected);
        break;
    case kIdSongInfoPosition:
        state.songInfoPosition = row->selected;
        if (actions.onSongInfoPosition)
            actions.onSongInfoPosition(row->selected);
        break;
    case kIdSongInfoAlignment:
        state.songInfoAlignment = row->selected;
        if (actions.onSongInfoAlignment)
            actions.onSongInfoAlignment(row->selected);
        break;
    case kIdAlbumCover:
        row->checked = !row->checked;
        if (actions.onAlbumCoverVisible)
            actions.onAlbumCoverVisible(row->checked);
        updateCoverBackgroundRowsEnabled();
        break;
    case kIdPlatformIcon:
        row->checked = !row->checked;
        if (actions.onPlatformIconVisible)
            actions.onPlatformIconVisible(row->checked);
        break;
    case kIdPauseHideLyrics:
        row->checked = !row->checked;
        if (actions.onPauseHideLyrics)
            actions.onPauseHideLyrics(row->checked);
        break;
    case kIdPauseHideCover:
        row->checked = !row->checked;
        if (actions.onPauseHideCover)
            actions.onPauseHideCover(row->checked);
        break;
    case kIdPauseHideSongInfo:
        row->checked = !row->checked;
        if (actions.onPauseHideSongInfo)
            actions.onPauseHideSongInfo(row->checked);
        break;
    case kIdGenericSmtcEnabled:
        row->checked = !row->checked;
        state.genericSmtcEnabled = row->checked;
        syncPlayerRows(state);
        settings_ui::updateLyricRows(rows[kLyricsPage], state);
        if (actions.onGenericSmtcEnabled)
            actions.onGenericSmtcEnabled(row->checked);
        break;
    case kIdGenericSmtcFilterMode:
        state.genericSmtcFilterMode = std::clamp(row->selected, 0, 2);
        syncPlayerRows(state);
        if (actions.onGenericSmtcFilterMode)
            actions.onGenericSmtcFilterMode(state.genericSmtcFilterMode);
        break;
    case kIdGenericSmtcApps:
        if (option >= 0) {
            if (static_cast<size_t>(option) < state.genericSmtcRules.size() &&
                actions.onRemoveGenericSmtcApp)
                actions.onRemoveGenericSmtcApp(option);
        } else if (state.genericSmtcRules.size() < kMaxGenericSmtcRules &&
                   actions.onAddGenericSmtcApp) {
            actions.onAddGenericSmtcApp();
        }
        break;
    case kIdPlaybackPriority: {
        if (option == -1) {
            if (actions.onAddPlaybackPriority)
                actions.onAddPlaybackPriority();
            break;
        }
        if (option < 0)
            break;
        const size_t index = static_cast<size_t>(option / kPlaybackPriorityActionCount);
        const auto action = static_cast<PlaybackPriorityAction>(option % kPlaybackPriorityActionCount);
        if (!playbackPriorityActionEnabled(index, state.playbackPriorities.size(), action))
            break;
        const auto sourceId = state.playbackPriorities[index].sourceId;
        if (action == PlaybackPriorityAction::Remove) {
            if (actions.onRemovePlaybackPriority)
                actions.onRemovePlaybackPriority(sourceId);
        } else if (actions.onMovePlaybackPriority) {
            actions.onMovePlaybackPriority(sourceId, action == PlaybackPriorityAction::MoveUp ? -1 : 1);
        }
        break;
    }
    case kIdPlayerOpenRules:
        if (option >= 0) {
            if (static_cast<size_t>(option) < state.playerOpenRules.size() &&
                actions.onRemovePlayerOpenRule)
                actions.onRemovePlayerOpenRule(option);
        } else if (state.playerOpenRules.size() < kMaxGenericSmtcRules &&
                   actions.onAddPlayerOpenRule) {
            actions.onAddPlayerOpenRule();
        }
        break;
    case kIdPlugins: {
        const bool toggle = option >= kPluginToggleOptionBase;
        const int index = toggle ? option - kPluginToggleOptionBase : option;
        if (index < 0 || static_cast<size_t>(index) >= state.plugins.size())
            break;
        auto& plugin = state.plugins[static_cast<size_t>(index)];
        if (toggle) {
            if (!pluginToggleEnabled(plugin))
                break;
            plugin.enabled = !plugin.enabled;
            if (actions.onPluginEnabled)
                actions.onPluginEnabled(plugin.id, plugin.enabled);
        } else if (pluginActionEnabled(plugin)) {
            const auto& action = plugin.installed ? actions.onUninstallPlugin
                                                  : actions.onInstallPlugin;
            if (action)
                action(plugin.id);
        }
        break;
    }
    case kIdCoverEffect:
        if (actions.onCoverEffect)
            actions.onCoverEffect(static_cast<AlbumCoverEffect>(
                std::clamp(row->selected, 0, static_cast<int>(AlbumCoverEffect::Progress))));
        break;
    case kIdTaskbarContextMenu:
        row->checked = !row->checked;
        if (actions.onTaskbarContextMenu)
            actions.onTaskbarContextMenu(row->checked);
        break;
    case kIdPetVisible:
        row->checked = !row->checked;
        state.petVisible = row->checked;
        updatePetRowsEnabled();
        settings_ui::updateAiRows(rows[kAiPage], state);
        if (actions.onPetVisible)
            actions.onPetVisible(row->checked);
        break;
    case kIdAutoStartMode:
        state.autoStartMode = std::clamp(row->selected, 0, 2);
        if (actions.onAutoStartMode)
            actions.onAutoStartMode(state.autoStartMode);
        break;
    case kIdPetEmbeddedVisible:
        row->checked = !row->checked;
        state.petEmbeddedVisible = row->checked;
        if (actions.onPetEmbeddedVisible)
            actions.onPetEmbeddedVisible(row->checked);
        break;
    case kIdTaskbarViewMode:
        if ((row->selected == 0 && !state.editingMonitorHasTaskbar) ||
            (row->selected == 1 && (!state.editingMonitorHasTaskbar || state.editingMonitorVertical))) {
            row->selected = std::clamp(state.taskbarViewMode, 0, 3);
            break;
        }
        state.taskbarViewMode = std::clamp(row->selected, 0, 3);
        updateImmersiveRowsEnabled();
        updateIdleRowsEnabled();
        settings_ui::updateLyricRows(rows[kLyricsPage], state);
        settings_ui::updateAiRows(rows[kAiPage], state);
        if (actions.onTaskbarViewMode)
            actions.onTaskbarViewMode(state.taskbarViewMode);
        break;
    case kIdSongTransitionEnabled:
        row->checked = !row->checked;
        state.songTransitionEnabled = row->checked;
        if (auto* style = findRow(kIdSongTransitionStyle))
            style->enabled = row->checked;
        if (actions.onSongTransitionEnabled)
            actions.onSongTransitionEnabled(row->checked);
        break;
    case kIdSongTransitionStyle:
        state.songTransitionStyle = std::clamp(row->selected, 0, 4);
        if (actions.onSongTransitionStyle)
            actions.onSongTransitionStyle(state.songTransitionStyle);
        break;
    case kIdTaskbarMonitor:
        if (state.multiMonitorConnected && actions.onChooseTaskbarMonitor)
            actions.onChooseTaskbarMonitor();
        break;
    case kIdMonitorEnabled: {
        if (!state.multiMonitorConnected)
            break;
        const bool next = !row->checked;
        if (!next && !state.monitorDisableAllowed)
            break;
        row->checked = next;
        state.monitorEnabled = next;
        updateImmersiveRowsEnabled();
        if (actions.onMonitorEnabled)
            actions.onMonitorEnabled(next);
        break;
    }
    case kIdApplyMonitorToAll:
        if (state.multiMonitorConnected && actions.onApplyMonitorSettingsToAll)
            actions.onApplyMonitorSettingsToAll();
        break;
    case kIdAppBarEdge:
        state.appBarEdge = std::clamp(row->selected, 0, 1);
        if (actions.onAppBarEdge)
            actions.onAppBarEdge(state.appBarEdge);
        break;
    case kIdFloatingStyle:
        state.floatingStyle = std::clamp(row->selected, 0, 2);
        updateImmersiveRowsEnabled();
        settings_ui::updateLyricRows(rows[kLyricsPage], state);
        settings_ui::updateAiRows(rows[kAiPage], state);
        if (actions.onFloatingStyle)
            actions.onFloatingStyle(state.floatingStyle);
        break;
    case kIdFloatingBarScale:
        state.floatingBarScale = row->value;
        if (actions.onFloatingBarScale)
            actions.onFloatingBarScale(row->value);
        break;
    case kIdFloatingBarSecondaryScale:
        state.floatingBarSecondaryScale = row->value;
        if (actions.onFloatingBarSecondaryScale)
            actions.onFloatingBarSecondaryScale(row->value);
        break;
    case kIdFloatingBarSecondaryEffects:
        row->checked = !row->checked;
        state.floatingBarSecondaryEffects = row->checked;
        if (actions.onFloatingBarSecondaryEffects)
            actions.onFloatingBarSecondaryEffects(row->checked);
        break;
    case kIdFloatingPanelScale:
        state.floatingPanelScale = row->value;
        if (actions.onFloatingPanelScale)
            actions.onFloatingPanelScale(row->value);
        break;
    case kIdFloatingPanelLines:
        state.floatingPanelLines = row->value;
        if (actions.onFloatingPanelLines)
            actions.onFloatingPanelLines(row->value);
        break;
    case kIdFloatingPanelArrangement:
        state.floatingPanelArrangement = std::clamp(row->selected, 0, 1);
        updateImmersiveRowsEnabled();
        settings_ui::updateLyricRows(rows[kLyricsPage], state);
        if (actions.onFloatingPanelArrangement)
            actions.onFloatingPanelArrangement(state.floatingPanelArrangement);
        break;
    case kIdFloatingPanelControls:
        row->checked = !row->checked;
        state.floatingPanelControls = row->checked;
        if (actions.onFloatingPanelControls)
            actions.onFloatingPanelControls(row->checked);
        break;
    case kIdFloatingPanelFanCurvature:
        state.floatingPanelFanCurvature = row->value;
        if (actions.onFloatingPanelFanCurvature)
            actions.onFloatingPanelFanCurvature(row->value);
        break;
    case kIdFloatingPanelDepthBlur:
        row->checked = !row->checked;
        state.floatingPanelDepthBlur = row->checked;
        updateImmersiveRowsEnabled();
        if (actions.onFloatingPanelDepthBlur)
            actions.onFloatingPanelDepthBlur(row->checked);
        break;
    case kIdFloatingPanelDepthBlurStrength:
        state.floatingPanelDepthBlurStrength = row->value;
        if (actions.onFloatingPanelDepthBlurStrength)
            actions.onFloatingPanelDepthBlurStrength(row->value);
        break;
    case kIdFloatingPanelTiltPreset: {
        // 预设只是一次性套用角度，不保留选中态；实际角度以下方滑块为准。
        const int preset = row->selected;
        row->selected = -1;
        if (preset < 0 || static_cast<size_t>(preset) >= kFloatingPanelTiltPresets.size())
            break;
        const auto tilt = kFloatingPanelTiltPresets[static_cast<size_t>(preset)];
        state.floatingPanelPitch = tilt.pitch;
        state.floatingPanelYaw = tilt.yaw;
        if (auto* yaw = findRow(kIdFloatingPanelYaw))
            yaw->value = tilt.yaw;
        if (auto* pitch = findRow(kIdFloatingPanelPitch))
            pitch->value = tilt.pitch;
        if (actions.onFloatingPanelTiltPreset)
            actions.onFloatingPanelTiltPreset(preset);
        break;
    }
    case kIdFloatingPanelYaw:
        state.floatingPanelYaw = row->value;
        if (actions.onFloatingPanelYaw)
            actions.onFloatingPanelYaw(row->value);
        break;
    case kIdFloatingPanelPitch:
        state.floatingPanelPitch = row->value;
        if (actions.onFloatingPanelPitch)
            actions.onFloatingPanelPitch(row->value);
        break;
    case kIdEmbeddedLength:
        (state.editingMonitorVertical ? state.embeddedVerticalLengthPercent
                                      : state.embeddedWidthPercent) = row->value;
        if (actions.onEmbeddedLength)
            actions.onEmbeddedLength(row->value);
        break;
    case kIdFloatingBackgroundOpacity:
        state.floatingBackgroundOpacity = row->value;
        if (actions.onFloatingBackgroundOpacity)
            actions.onFloatingBackgroundOpacity(row->value);
        break;
    case kIdFloatingCapsuleAutoHide:
        row->checked = !row->checked;
        state.floatingCapsuleAutoHide = row->checked;
        if (actions.onFloatingCapsuleAutoHide)
            actions.onFloatingCapsuleAutoHide(row->checked);
        break;
    case kIdFloatingCapsuleOrientation:
        state.floatingCapsuleVertical = row->selected == 1;
        if (actions.onFloatingCapsuleVertical)
            actions.onFloatingCapsuleVertical(row->selected == 1 ? 1 : 0);
        break;
    case kIdFloatingTopmost:
        row->checked = !row->checked;
        state.floatingTopmost = row->checked;
        if (actions.onFloatingTopmost)
            actions.onFloatingTopmost(row->checked);
        break;
    case kIdFloatingInvertBackground:
        row->checked = !row->checked;
        state.floatingInvertBackground = row->checked;
        if (actions.onFloatingInvertBackground)
            actions.onFloatingInvertBackground(row->checked);
        break;
    case kIdFloatingIgnoreFullscreen:
        row->checked = !row->checked;
        state.floatingIgnoreFullscreen = row->checked;
        if (actions.onFloatingIgnoreFullscreen)
            actions.onFloatingIgnoreFullscreen(row->checked);
        break;
    case kIdFloatingLocked:
        row->checked = !row->checked;
        state.floatingLocked = row->checked;
        if (actions.onFloatingLocked)
            actions.onFloatingLocked(row->checked);
        break;
    case kIdImmersiveBackgroundAdjustment:
        state.immersiveBackgroundAdjustment = std::clamp(row->selected, 0, 1);
        updateBackgroundAdjustmentPresentation();
        if (actions.onImmersiveBackgroundAdjustment)
            actions.onImmersiveBackgroundAdjustment(state.immersiveBackgroundAdjustment);
        break;
    case kIdDockBackgroundAdjustment:
        state.dockBackgroundAdjustment = std::clamp(row->selected, 0, 1);
        updateBackgroundAdjustmentPresentation();
        if (actions.onDockBackgroundAdjustment)
            actions.onDockBackgroundAdjustment(state.dockBackgroundAdjustment);
        break;
    case kIdImmersiveBackgroundBlur:
        state.immersiveBackgroundBlur = row->value;
        if (actions.onImmersiveBackgroundBlur)
            actions.onImmersiveBackgroundBlur(row->value);
        break;
    case kIdDockBackgroundBlur:
        state.dockBackgroundBlur = row->value;
        if (actions.onDockBackgroundBlur)
            actions.onDockBackgroundBlur(row->value);
        break;
    case kIdEmbeddedAutoWidth:
        row->checked = !row->checked;
        state.embeddedAutoWidth = row->checked;
        updateImmersiveRowsEnabled();
        if (actions.onEmbeddedAutoWidth)
            actions.onEmbeddedAutoWidth(row->checked);
        break;
    case kIdEmbeddedMaxWidth:
        state.embeddedMaxWidth = clampEmbeddedMaxWidth(row->value);
        if (actions.onEmbeddedMaxWidth)
            actions.onEmbeddedMaxWidth(state.embeddedMaxWidth);
        break;
    case kIdEmbeddedResourceMonitor:
        row->checked = !row->checked;
        state.embeddedResourceMonitor = row->checked;
        updateImmersiveRowsEnabled();
        updateIdleRowsEnabled();
        if (actions.onEmbeddedResourceMonitor)
            actions.onEmbeddedResourceMonitor(row->checked);
        break;
    case kIdDockResourceMetrics:
        if (option == kDockResourceMetricCpu) {
            state.dockResourceCpuUsage = !state.dockResourceCpuUsage;
            updateImmersiveRowsEnabled();
            if (actions.onDockResourceCpuUsage)
                actions.onDockResourceCpuUsage(state.dockResourceCpuUsage);
        } else if (option == kDockResourceMetricMemory) {
            state.dockResourceMemoryUsage = !state.dockResourceMemoryUsage;
            updateImmersiveRowsEnabled();
            if (actions.onDockResourceMemoryUsage)
                actions.onDockResourceMemoryUsage(state.dockResourceMemoryUsage);
        } else if (option == kDockResourceMetricUpload) {
            state.dockResourceUpload = !state.dockResourceUpload;
            updateImmersiveRowsEnabled();
            if (actions.onDockResourceUpload)
                actions.onDockResourceUpload(state.dockResourceUpload);
        } else if (option == kDockResourceMetricDownload) {
            state.dockResourceDownload = !state.dockResourceDownload;
            updateImmersiveRowsEnabled();
            if (actions.onDockResourceDownload)
                actions.onDockResourceDownload(state.dockResourceDownload);
        } else if (option == kDockResourceMetricGpu) {
            state.dockResourceGpuUsage = !state.dockResourceGpuUsage;
            updateImmersiveRowsEnabled();
            if (actions.onDockResourceGpuUsage)
                actions.onDockResourceGpuUsage(state.dockResourceGpuUsage);
        } else if (option == kDockResourceMetricCpuFrequency) {
            state.dockResourceCpuFrequency = !state.dockResourceCpuFrequency;
            updateImmersiveRowsEnabled();
            if (actions.onDockResourceCpuFrequency)
                actions.onDockResourceCpuFrequency(state.dockResourceCpuFrequency);
        } else if (option == kDockResourceMetricDisk) {
            state.dockResourceDiskUsage = !state.dockResourceDiskUsage;
            updateImmersiveRowsEnabled();
            if (actions.onDockResourceDiskUsage)
                actions.onDockResourceDiskUsage(state.dockResourceDiskUsage);
        } else if (option == kDockResourceMetricBattery) {
            state.dockResourceBatteryUsage = !state.dockResourceBatteryUsage;
            updateImmersiveRowsEnabled();
            if (actions.onDockResourceBatteryUsage)
                actions.onDockResourceBatteryUsage(state.dockResourceBatteryUsage);
        }
        break;
    case kIdResourceHardwareGpu:
    case kIdResourceHardwareNetwork:
    case kIdResourceHardwareDisk:
    case kIdResourceHardwareBattery: {
        if (option < 0)
            break;
        ResourceHardwareKind kind = ResourceHardwareKind::Gpu;
        const std::vector<ResourceHardwareOption>* options = nullptr;
        switch (id) {
        case kIdResourceHardwareGpu:
            kind = ResourceHardwareKind::Gpu;
            options = &state.resourceHardwareCatalog.gpus;
            break;
        case kIdResourceHardwareNetwork:
            kind = ResourceHardwareKind::Network;
            options = &state.resourceHardwareCatalog.networks;
            break;
        case kIdResourceHardwareDisk:
            kind = ResourceHardwareKind::Disk;
            options = &state.resourceHardwareCatalog.disks;
            break;
        case kIdResourceHardwareBattery:
            kind = ResourceHardwareKind::Battery;
            options = &state.resourceHardwareCatalog.batteries;
            break;
        default:
            break;
        }
        std::wstring hardwareId;
        if (option > 0) {
            if (!options || static_cast<size_t>(option - 1) >= options->size())
                break;
            hardwareId = (*options)[static_cast<size_t>(option - 1)].id;
        }
        if (kind == ResourceHardwareKind::Battery) {
            std::vector<std::wstring> batteries;
            std::vector<std::wstring> order = state.resourceHardwareSelection.batteryOrder;
            if (!hardwareId.empty())
                batteries.push_back(hardwareId);
            if (order.empty())
                order = batteries;
            setResourceBatterySelection(std::move(batteries), std::move(order));
            break;
        }
        switch (kind) {
        case ResourceHardwareKind::Gpu:
            state.resourceHardwareSelection.gpu = hardwareId;
            break;
        case ResourceHardwareKind::Network:
            state.resourceHardwareSelection.network = hardwareId;
            break;
        case ResourceHardwareKind::Disk:
            state.resourceHardwareSelection.disk = hardwareId;
            break;
        case ResourceHardwareKind::Battery:
            break;
        }
        updateImmersiveRowsEnabled();
        if (actions.onResourceHardwareChanged)
            actions.onResourceHardwareChanged(kind, hardwareId);
        break;
    }
    case kIdDockResourcePlacement:
        state.dockResourcePlacement = std::clamp(row->selected, 0, 1);
        if (actions.onDockResourcePlacement)
            actions.onDockResourcePlacement(state.dockResourcePlacement);
        break;
    case kIdDockResourceSmallFont:
        row->checked = !row->checked;
        state.dockResourceSmallFont = row->checked;
        if (actions.onDockResourceSmallFont)
            actions.onDockResourceSmallFont(row->checked);
        break;
    case kIdDockResourceLabelStyle:
        state.dockResourceLabelStyle = std::clamp(row->selected, 0, 2);
        if (actions.onDockResourceLabelStyle)
            actions.onDockResourceLabelStyle(state.dockResourceLabelStyle);
        break;
    case kIdResourcePublicNetworkProbe:
        row->checked = !row->checked;
        state.resourcePublicNetworkProbe = row->checked;
        if (actions.onResourcePublicNetworkProbe)
            actions.onResourcePublicNetworkProbe(row->checked);
        break;
    case kIdBatteryAlert:
        row->checked = !row->checked;
        state.batteryAlertEnabled = row->checked;
        updateBatteryAlertRowsEnabled();
        if (actions.onBatteryAlertEnabled)
            actions.onBatteryAlertEnabled(row->checked);
        break;
    case kIdBatteryAlertDevices:
        if (actions.onEditBatteryAlertDevices)
            actions.onEditBatteryAlertDevices();
        break;
    case kIdBatteryAlertDuration:
        state.batteryAlertDurationSec = row->value;
        if (actions.onBatteryAlertDuration)
            actions.onBatteryAlertDuration(row->value);
        break;
    case kIdBatteryAlertSkipFullscreen:
        row->checked = !row->checked;
        state.batteryAlertSkipFullscreen = row->checked;
        if (actions.onBatteryAlertSkipFullscreen)
            actions.onBatteryAlertSkipFullscreen(row->checked);
        break;
    case kIdBatteryAlertPosition:
        state.batteryAlertPosition = std::clamp(row->selected, 0, 5);
        if (actions.onBatteryAlertPosition)
            actions.onBatteryAlertPosition(state.batteryAlertPosition);
        break;
    case kIdBatteryAlertMonitor:
        state.batteryAlertFollowMouseMonitor = row->selected == 1;
        if (actions.onBatteryAlertFollowMouseMonitor)
            actions.onBatteryAlertFollowMouseMonitor(state.batteryAlertFollowMouseMonitor);
        break;
    case kIdBatteryAlertPreview:
        if (actions.onPreviewBatteryAlert)
            actions.onPreviewBatteryAlert();
        break;
    case kIdTaskbarBackground:
        state.taskbarBackground = row->selected;
        updateCoverBackgroundRowsEnabled();
        updateImmersiveRowsEnabled();
        if (actions.onTaskbarBackground)
            actions.onTaskbarBackground(row->selected);
        break;
    case kIdCoverBackgroundOpacity:
        state.coverBackgroundOpacity = row->value;
        if (actions.onCoverBackgroundOpacity)
            actions.onCoverBackgroundOpacity(row->value);
        break;
    case kIdProgressBackground:
        row->checked = !row->checked;
        updateCoverBackgroundRowsEnabled();
        if (actions.onProgressBackground)
            actions.onProgressBackground(row->checked);
        break;
    case kIdProgressBackgroundOpacity:
        state.progressBackgroundOpacity = row->value;
        if (actions.onProgressBackgroundOpacity)
            actions.onProgressBackgroundOpacity(row->value);
        break;
    case kIdHoverControls:
        row->checked = !row->checked;
        state.hoverControls = row->checked;
        if (actions.onHoverControls)
            actions.onHoverControls(row->checked);
        updateMediaControlRowsEnabled();
        updateFloatingCardRowsEnabled();
        break;
    case kIdHoverControlStyle:
        state.hoverControlStyle = std::clamp(row->selected, 0, 1);
        if (actions.onHoverControlStyle)
            actions.onHoverControlStyle(row->selected);
        updateMediaControlRowsEnabled();
        updateFloatingCardRowsEnabled();
        updateIdleRowsEnabled();
        break;
    case kIdInlineControlDisplayMode:
        state.inlineControlDisplayMode = std::clamp(row->selected, 0, 1);
        if (actions.onInlineControlDisplayMode)
            actions.onInlineControlDisplayMode(state.inlineControlDisplayMode);
        break;
    case kIdShowOtherAppVolumes:
        row->checked = !row->checked;
        state.showOtherAppVolumes = row->checked;
        if (actions.onShowOtherAppVolumes)
            actions.onShowOtherAppVolumes(row->checked);
        break;
    case kIdFloatingCardLyricPanel:
        row->checked = !row->checked;
        state.floatingCardLyricPanel = row->checked;
        if (actions.onFloatingCardLyricPanel)
            actions.onFloatingCardLyricPanel(row->checked);
        break;
    case kIdTaskbarTheme:
        if (actions.onTaskbarTheme)
            actions.onTaskbarTheme(themeModeFromIndex(row->selected));
        break;
    case kIdWindowTheme:
        if (actions.onWindowTheme)
            actions.onWindowTheme(themeModeFromIndex(row->selected));
        break;
    case kIdRenderMode:
        state.renderMode = std::clamp(row->selected, 0, kRenderModeMinimal);
        if (actions.onRenderMode)
            actions.onRenderMode(row->selected);
        break;
    case kIdFrameRate:
        if (actions.onFrameRate)
            actions.onFrameRate(row->selected);
        break;
    case kIdSoftwareRender:
        row->checked = !row->checked;
        state.softwareRenderEnabled = row->checked;
        if (actions.onSoftwareRender)
            actions.onSoftwareRender(row->checked);
        break;
    case kIdFullscreenRenderModeEnabled:
        row->checked = !row->checked;
        state.fullscreenRenderModeEnabled = row->checked;
        if (auto* monitor = findRow(kIdFullscreenRenderModeMonitor))
            monitor->enabled = row->checked;
        if (auto* target = findRow(kIdFullscreenRenderMode))
            target->enabled = row->checked;
        if (actions.onFullscreenRenderModeEnabled)
            actions.onFullscreenRenderModeEnabled(row->checked);
        break;
    case kIdFullscreenRenderModeMonitor:
        if (actions.onChooseFullscreenRenderModeMonitor)
            actions.onChooseFullscreenRenderModeMonitor();
        break;
    case kIdMediaCacheLimit: {
        const int idx = std::clamp(row->selected, 0,
                                   static_cast<int>(kMediaCacheLimitPresetsMb.size()) - 1);
        state.mediaCacheLimitMb = kMediaCacheLimitPresetsMb[static_cast<size_t>(idx)];
        if (actions.onMediaCacheLimit)
            actions.onMediaCacheLimit(idx);
        break;
    }
    case kIdAiCacheLimit: {
        const int idx =
            std::clamp(row->selected, 0, static_cast<int>(kAiCacheLimitPresetsMb.size()) - 1);
        state.aiCacheLimitMb = kAiCacheLimitPresetsMb[static_cast<size_t>(idx)];
        if (actions.onAiCacheLimit)
            actions.onAiCacheLimit(idx);
        break;
    }
    case kIdCacheCleanup:
        if (actions.onClearCache)
            actions.onClearCache();
        break;
    case kIdCacheList:
        if (option >= 0 && static_cast<size_t>(option) < state.cacheItems.size()) {
            const auto& item = state.cacheItems[static_cast<size_t>(option)];
            if (cacheItemActionEnabled(item) && actions.onClearCacheCategory)
                actions.onClearCacheCategory(item.category);
        }
        break;
    case kIdFullscreenRenderMode:
        state.fullscreenRenderMode = std::clamp(row->selected, 0, 2);
        if (actions.onFullscreenRenderMode)
            actions.onFullscreenRenderMode(state.fullscreenRenderMode);
        break;
    case kIdPickFont:
        if (actions.onPickFont)
            actions.onPickFont();
        break;
    case kIdUiFontSource:
        if (actions.onUiFontSource)
            actions.onUiFontSource(static_cast<UiFontSource>(row->selected));
        break;
    case kIdPickUiFont:
        if (actions.onPickUiFont)
            actions.onPickUiFont();
        break;
    }
}

} // namespace settings_ui
