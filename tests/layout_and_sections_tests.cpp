#include "test_support.h"

#include "ui/media_popup/page_layout.h"
#include "ui/lyric_effects.h"
#include "ui/settings/search_model.h"
#include "ui/settings/sections.h"
#include "ui/taskbar/layout.h"
#include "ui/taskbar/placement.h"

#include <shellapi.h>

using media_popup_detail::IdlePageLayout;
using media_popup_detail::IdleQuickTab;
using media_popup_detail::mediaPageLayout;
using settings_ui::SettingsSections;
using taskbar_detail::OccupiedRegions;
using taskbar_detail::PlacementInput;
using taskbar_detail::WindowPlacement;
using taskbar_detail::calculatePlacement;
using taskbar_detail::dynamicBackgroundRegions;
using taskbar_detail::expandedSideLayout;
using taskbar_detail::horizontalLayout;
using taskbar_detail::occupiedIntervals;
using taskbar_detail::verticalLayout;

TEST_CASE("taskbar_placement.safe_compressed_relocated_nospace_and_forced_overlap") {
    const RECT buttons[] = {{120, 0, 260, 48}, {240, 0, 320, 48}};
    OccupiedRegions regions{};
    regions.vertical = false;
    regions.hasStart = true;
    regions.startRect = {0, 0, 120, 48};
    regions.hasNotify = true;
    regions.notifyRect = {1700, 0, 1920, 48};
    regions.buttons = buttons;
    const auto merged = occupiedIntervals(regions);
    EXPECT_EQ(merged.size(), 2u);
    EXPECT_EQ(merged[0].first, 0);
    EXPECT_EQ(merged[0].second, 320);
    EXPECT_EQ(merged[1].first, 1700);
    EXPECT_EQ(merged[1].second, 1920);

    PlacementInput input{};
    input.taskbar = {0, 1032, 1920, 1080};
    input.edge = ABE_BOTTOM;
    input.vertical = false;
    input.positionMode = 0;
    input.gap = 6;
    input.minMajor = 300;
    input.compressedMinMajor = 180;
    input.maxMajor = 520;
    input.crossPixels = 48;
    input.occupied = merged;

    WindowPlacement placement{};
    EXPECT_EQ(calculatePlacement(input, placement), TaskbarPlacementStatus::Safe);
    EXPECT_EQ(placement.width, 520);
    EXPECT_EQ(placement.x, 1700 - 6 - 520);

    // 挤压首选区间至 [1460, 1700]，可用 228 < minMajor(300) 但 >= compressedMinMajor(180)
    input.occupied = {{0, 320}, {320, 1460}, {1700, 1920}};
    EXPECT_EQ(calculatePlacement(input, placement), TaskbarPlacementStatus::Compressed);
    EXPECT_EQ(placement.width, 228);

    // 首选右端区间 [1600, 1700] 放不下，换到中间最大空闲区 [400, 900]
    input.occupied = {{0, 400}, {900, 1600}, {1700, 1920}};
    EXPECT_EQ(calculatePlacement(input, placement), TaskbarPlacementStatus::Relocated);
    EXPECT_EQ(placement.width, 488);

    // 全部区间都小于 compressedMinMajor：默认返回 NoSpace；允许重叠时返回 ForcedOverlap 且保持压缩最小宽度
    input.occupied = {{0, 1800}, {1850, 1920}};
    input.allowOverlap = false;
    EXPECT_EQ(calculatePlacement(input, placement), TaskbarPlacementStatus::NoSpace);

    input.allowOverlap = true;
    EXPECT_EQ(calculatePlacement(input, placement), TaskbarPlacementStatus::ForcedOverlap);
    EXPECT_EQ(placement.width, input.compressedMinMajor);
    EXPECT_TRUE(placement.x >= input.taskbar.left);
    EXPECT_TRUE(placement.x + placement.width <= input.taskbar.right);
}

TEST_CASE("taskbar_placement.largest_free_span_for_embedded_auto_width") {
    PlacementInput input{};
    input.taskbar = {0, 1032, 1920, 1080};
    input.edge = ABE_BOTTOM;
    input.vertical = false;
    input.gap = 6;
    input.crossPixels = 48;

    // 空白区 [400, 900] 与 [1460, 1700]，后者更短；应取最长的 [400, 900]。
    input.occupied = {{0, 400}, {900, 1460}, {1700, 1920}};
    EXPECT_EQ(taskbar_detail::largestFreeSpanMajor(input), 500 - 12);

    // 图标移动后空白区变化，结果应随之更新（无需重启即可跟随）。
    input.occupied = {{0, 200}, {1700, 1920}};
    EXPECT_EQ(taskbar_detail::largestFreeSpanMajor(input), 1500 - 12);

    // 占用区覆盖整条任务栏时没有可用空白区。
    input.occupied = {{0, 1920}};
    EXPECT_EQ(taskbar_detail::largestFreeSpanMajor(input), 0);
}

TEST_CASE("taskbar_layout.horizontal_vertical_and_dynamic_background_merging") {
    const D2D1_RECT_F playbackRects[] = {
        {0.0f, 0.0f, 120.0f, 40.0f},
        {110.0f, 0.0f, 260.0f, 40.0f},
        {260.0f, 0.0f, 320.0f, 40.0f},
    };
    const auto merged = dynamicBackgroundRegions(
        300.0f, 40.0f, IdleQuoteBackgroundScope::Lyrics, playbackRects, {});
    EXPECT_EQ(merged.count, 1u);
    EXPECT_NEAR(merged.rects[0].left, 0.0, 1e-4);
    EXPECT_NEAR(merged.rects[0].right, 300.0, 1e-4);

    // 竖向布局在空间过矮时自动隐藏内嵌播放按钮，保留歌词区
    const auto tallVertical = verticalLayout(48.0f, 320.0f, DisplayScene::Lyrics, true, true);
    EXPECT_TRUE(tallVertical.showControls);
    const auto crampedVertical = verticalLayout(48.0f, 90.0f, DisplayScene::Lyrics, true, true);
    EXPECT_FALSE(crampedVertical.showControls);

    // 竖向基准长度缩放后，超出基准的部分仍优先留给歌曲信息，歌词区跟随基准长度伸缩
    const auto defaultInfo = verticalLayout(48.0f, 400.0f, DisplayScene::Lyrics, true, false);
    const auto shortBase = verticalLayout(48.0f, 400.0f, DisplayScene::Lyrics, true, false, false,
                                          0.0f, true, ResourcePlacement::End, false, false,
                                          240.0f);
    EXPECT_TRUE(shortBase.songInfo.bottom - shortBase.songInfo.top >
                defaultInfo.songInfo.bottom - defaultInfo.songInfo.top);
    const auto exactBase = verticalLayout(48.0f, 240.0f, DisplayScene::Lyrics, true, false, false,
                                          0.0f, true, ResourcePlacement::End, false, false,
                                          240.0f);
    EXPECT_TRUE(exactBase.songInfo.bottom <= exactBase.songInfo.top);
    EXPECT_NEAR(exactBase.lyricBottom, 240.0f - taskbar_detail::kTextPadding, 1e-4);

    const auto sideDock = expandedSideLayout(1920.0f, true, 160.0f);
    EXPECT_NEAR(sideDock.clockWidth, 0.0, 1e-4);
    EXPECT_NEAR(sideDock.resourceWidth, 160.0, 1e-4);
    EXPECT_TRUE(sideDock.spectrumWidth > 0.0f);
}

TEST_CASE("media_popup_layout.idle_and_media_geometry_and_scroll_bounds") {
    IdlePresentation content;
    content.showText = true;
    content.quickStartEnabled = true;
    content.todayTasksEnabled = true;
    content.todayTasks = {
        {L"1", L"p", L"task1", L"", false, false, IdleTaskPriority::High},
        {L"2", L"p", L"task2", L"", false, false, IdleTaskPriority::Medium},
        {L"3", L"p", L"task3", L"", false, false, IdleTaskPriority::Low},
        {L"4", L"p", L"task4", L"", false, false, IdleTaskPriority::None},
        {L"5", L"p", L"task5", L"", false, false, IdleTaskPriority::None},
        {L"6", L"p", L"task6", L"", false, false, IdleTaskPriority::None},
    };

    IdlePageLayout expanded(1.0f, IdleQuickTab::TodayTasks, true);
    const auto layout = expanded.idleLayout(content, 36.0f);
    const auto listLayout = expanded.list(320.0f, layout.listTop, content, 9999.0f);
    EXPECT_TRUE(listLayout.maxScroll > 0.0f);
    EXPECT_NEAR(listLayout.offset, listLayout.maxScroll, 1e-4); // 越界滚动自动钳制到 maxScroll
    EXPECT_TRUE(listLayout.thumb.bottom <= listLayout.track.bottom + 0.01f);

    const auto media = mediaPageLayout(320.0f, 0.0f);
    EXPECT_TRUE(media.buttons[0].left < media.buttons[1].left);
    EXPECT_TRUE(media.buttons[1].left < media.buttons[2].left);
    EXPECT_TRUE(media.buttons[2].left < media.buttons[3].left);
    // 歌词面板按钮在上一首左侧，与播放模式键以播放键为轴对称。
    EXPECT_TRUE(media.lyricButton.right < media.buttons[0].left);
    EXPECT_NEAR(160.0f - media.lyricButton.right, media.buttons[3].left - 160.0f, 1e-4);
    EXPECT_TRUE(media.track.right > media.track.left);
    // 关闭伴听宠物后标题与歌手延伸到宠物座位。
    const auto noPet = mediaPageLayout(320.0f, 0.0f, true, true, false);
    EXPECT_TRUE(noPet.title.right > media.title.right);
    EXPECT_NEAR(noPet.artist.right, noPet.title.right, 1e-4);
}

TEST_CASE("settings_sections.resource_monitor_toggle_preserves_idle_text_preferences") {
    SettingsSections sections;
    sections.state.taskbarViewMode = 0;
    sections.state.verticalTaskbar = false;
    sections.state.embeddedResourceMonitor = true;
    sections.state.idleTextEnabled = false;
    sections.state.idleTextMode = 1;
    sections.create();
    auto* text = sections.findRow(settings_ui::kIdIdleQuote);
    EXPECT_TRUE(text != nullptr);
    EXPECT_EQ(text->options.size(), 2u);
    EXPECT_EQ(text->selected, 1);
    EXPECT_FALSE(text->enabled);
    int requests = 0;
    bool requested = true;
    sections.actions.onEmbeddedResourceMonitor = [&](bool enabled) {
        ++requests;
        requested = enabled;
    };
    sections.onCommand(settings_ui::kIdEmbeddedResourceMonitor);
    EXPECT_EQ(requests, 1);
    EXPECT_FALSE(requested);
    EXPECT_EQ(text->selected, 1);
    EXPECT_FALSE(text->enabled);
    EXPECT_FALSE(sections.state.idleTextEnabled);
    EXPECT_EQ(sections.state.idleTextMode, 1);
    EXPECT_FALSE(sections.findRow(settings_ui::kIdIdleCustomWelcome)->enabled);

    sections.onCommand(settings_ui::kIdEmbeddedResourceMonitor);
    EXPECT_EQ(requests, 2);
    EXPECT_TRUE(requested);
    EXPECT_EQ(text->selected, 1);
    EXPECT_FALSE(text->enabled);
    EXPECT_FALSE(sections.findRow(settings_ui::kIdIdleCustomWelcome)->enabled);
}

TEST_CASE("settings_sections.idle_text_preferences_survive_orientation_and_mode_changes") {
    SettingsSections sections;
    sections.state.taskbarViewMode = 0;
    sections.state.embeddedResourceMonitor = true;
    sections.state.verticalTaskbar = false;
    sections.state.idleTextEnabled = false;
    sections.state.idleTextMode = 1;
    sections.create();
    auto* text = sections.findRow(settings_ui::kIdIdleQuote);
    EXPECT_TRUE(text != nullptr);
    EXPECT_EQ(text->selected, 1);
    EXPECT_FALSE(text->enabled);

    auto state = sections.state;
    state.verticalTaskbar = true;
    sections.update(state);
    EXPECT_EQ(text->selected, 1);
    EXPECT_FALSE(text->enabled);
    EXPECT_FALSE(sections.state.idleTextEnabled);

    state.verticalTaskbar = false;
    sections.update(state);
    EXPECT_EQ(text->selected, 1);
    EXPECT_FALSE(text->enabled);
    state.taskbarViewMode = 2;
    sections.update(state);
    EXPECT_EQ(text->selected, 1);
    EXPECT_FALSE(text->enabled);
    state.taskbarViewMode = 0;
    sections.update(state);
    EXPECT_EQ(text->selected, 1);
    EXPECT_FALSE(text->enabled);
}

TEST_CASE("settings_sections.search_and_interdependent_row_states") {
    SettingsSearchModel search;
    const std::vector<SettingsSearchEntry> entries{
        {5, settings_ui::kIdSpectrum, L"频谱 > 启用", L"频谱 梦幻波浪"},
        {6, settings_ui::kIdDoubleLine, L"歌词 > 排版", L"双行歌词 预览"},
    };
    search.refresh(L"  梦幻   频谱 ", entries);
    EXPECT_TRUE(search.active());
    EXPECT_EQ(search.results().size(), 1u);
    EXPECT_EQ(search.results()[0].id, settings_ui::kIdSpectrum);
    search.clear();
    EXPECT_FALSE(search.active());

    SettingsSections sections;
    sections.state.spectrumOn = true;
    sections.state.spectrumStyle = 2; // 梦幻波浪
    sections.state.spectrumBackground = true;
    sections.state.progressBackground = true;
    sections.state.doubleLineLyrics = true;
    sections.state.secondaryEnabled = true;
    sections.state.compactTaskbar = true;
    sections.state.editingMonitorDoubleLineEditable = false; // 由应用层按小任务栏推导
    sections.create();

    // 背景波浪激活时，播放进度背景被禁用
    const auto* progressBg = sections.findRow(settings_ui::kIdProgressBackground);
    EXPECT_TRUE(progressBg != nullptr);
    EXPECT_FALSE(progressBg->enabled);

    // 小任务栏下双行歌词显示为关闭并置灰，保存的偏好不变；翻译与罗马音为全局配置，
    // 仍可调整，只提示暂停
    const auto* doubleLine = sections.findRow(settings_ui::kIdDoubleLine);
    const auto* secondaryOn = sections.findRow(settings_ui::kIdSecondaryOn);
    EXPECT_TRUE(doubleLine != nullptr && secondaryOn != nullptr);
    EXPECT_FALSE(doubleLine->checked);
    EXPECT_FALSE(doubleLine->enabled);
    EXPECT_TRUE(sections.state.doubleLineLyrics);
    EXPECT_TRUE(secondaryOn->checked);
    EXPECT_TRUE(secondaryOn->enabled);
    EXPECT_TRUE(secondaryOn->showHint);

    // 未配置滴答清单 API 口令时点击开启开关，保持未勾选状态并将请求转发给回调
    bool tickTickRequested = false;
    sections.actions.onTickTickEnabled = [&](bool enabled) { tickTickRequested = enabled; };
    sections.onCommand(settings_ui::kIdTickTickEnabled);
    EXPECT_TRUE(tickTickRequested);
    EXPECT_FALSE(sections.findRow(settings_ui::kIdTickTickEnabled)->checked);

    // 全屏应用自动切换开关关闭时禁用子项，开启后恢复启用并同步目标模式
    const auto* fsMonitor = sections.findRow(settings_ui::kIdFullscreenRenderModeMonitor);
    const auto* fsTarget = sections.findRow(settings_ui::kIdFullscreenRenderMode);
    EXPECT_TRUE(fsMonitor != nullptr && fsTarget != nullptr);
    EXPECT_FALSE(fsMonitor->enabled);
    EXPECT_FALSE(fsTarget->enabled);
    auto fsState = sections.state;
    fsState.fullscreenRenderModeEnabled = true;
    fsState.fullscreenRenderMode = 2;
    sections.update(fsState);
    EXPECT_TRUE(fsMonitor->enabled);
    EXPECT_TRUE(fsTarget->enabled);
    EXPECT_EQ(fsTarget->selected, 2);
}

TEST_CASE("settings_sections.toggle_notice_linked_changes_and_requirement") {
    SettingsSections sections;
    sections.state.lyricEffects = lyricEffectBit(LyricEffect::WordWave);
    sections.state.secondaryEnabled = true;
    sections.create();
    // 模拟应用层：开启星尘跟唱后关闭辅助歌词并同步回设置页。
    sections.actions.onLyricEffect = [&](int, bool) {
        auto synced = sections.state;
        synced.secondaryEnabled = false;
        sections.update(synced);
    };
    sections.onCommand(settings_ui::kIdLyricEffectFirst);
    const auto linked = sections.takeNotice();
    EXPECT_EQ(linked.sourceId, settings_ui::kIdLyricEffectFirst);
    EXPECT_TRUE(linked.sourceChecked);
    EXPECT_EQ(linked.linked.size(), 2u);
    EXPECT_EQ(linked.requiredId, 0);
    for (const auto& [id, checked] : linked.linked) {
        EXPECT_TRUE(id == settings_ui::kIdSecondaryOn ||
                    id == settings_ui::kIdLyricEffectFirst + static_cast<int>(LyricEffect::WordWave));
        EXPECT_FALSE(checked);
    }
    EXPECT_TRUE(sections.takeNotice().empty());

    sections.onCommand(settings_ui::kIdLyricEffectFirst + 1);
    EXPECT_TRUE(sections.takeNotice().empty());

    sections.state.aiBaseUrl = L"https://example.com/v1";
    sections.state.aiModel = L"model";
    sections.state.aiApiKeyConfigured = true;
    sections.state.simulateWordByWordLyrics = false;
    sections.create();
    sections.onCommand(settings_ui::kIdAiSyllableTimingEnabled);
    const auto required = sections.takeNotice();
    EXPECT_EQ(required.requiredId, settings_ui::kIdSimulateWordByWord);
    EXPECT_TRUE(required.linked.empty());
    sections.onCommand(settings_ui::kIdAiSyllableTimingEnabled);
    EXPECT_TRUE(sections.takeNotice().empty());
}

TEST_CASE("settings_sections.disabled_row_reasons") {
    SettingsSections lengthRows;
    lengthRows.state.taskbarViewMode = 0;
    lengthRows.state.embeddedWidthPercent = 150;
    lengthRows.state.embeddedVerticalLengthPercent = 80;
    lengthRows.create();
    const auto* length = lengthRows.findRow(settings_ui::kIdEmbeddedLength);
    EXPECT_TRUE(length != nullptr);
    EXPECT_TRUE(length->enabled);
    EXPECT_EQ(length->value, 150);
    EXPECT_EQ(length->maxValue, kEmbeddedWidthPercentMax);
    auto verticalState = lengthRows.state;
    verticalState.editingMonitorVertical = true;
    lengthRows.update(verticalState);
    EXPECT_EQ(length->value, 80);
    EXPECT_EQ(length->maxValue, kEmbeddedVerticalLengthPercentMax);
    // 拖动竖向滑块只写入竖向高度，横向宽度保留
    bool lengthReported = false;
    lengthRows.actions.onEmbeddedLength = [&](int) { lengthReported = true; };
    lengthRows.findRow(settings_ui::kIdEmbeddedLength)->value = 120;
    lengthRows.onCommand(settings_ui::kIdEmbeddedLength);
    EXPECT_TRUE(lengthReported);
    EXPECT_EQ(lengthRows.state.embeddedVerticalLengthPercent, 120);
    EXPECT_EQ(lengthRows.state.embeddedWidthPercent, 150);
    auto dockState = lengthRows.state;
    dockState.taskbarViewMode = 2;
    lengthRows.update(dockState);
    EXPECT_FALSE(length->enabled);
    EXPECT_EQ(lengthRows.disabledReason(settings_ui::kIdEmbeddedLength)[1].rowId,
              settings_ui::kIdTaskbarViewMode);

    SettingsSections reasons;
    reasons.state.spectrumOn = false;
    reasons.state.idleTextEnabled = false;
    reasons.state.quickStartEnabled = false;
    reasons.state.tickTickEnabled = false;
    reasons.state.hoverControls = false;
    reasons.create();
    const auto spectrumStyle = reasons.disabledReason(settings_ui::kIdSpectrumStyle);
    EXPECT_EQ(spectrumStyle.size(), 2u);
    EXPECT_EQ(spectrumStyle[1].rowId, settings_ui::kIdSpectrum);
    const auto cardTrigger = reasons.disabledReason(settings_ui::kIdFloatingCardTrigger);
    EXPECT_TRUE(cardTrigger.size() > 2u);
    EXPECT_EQ(cardTrigger[1].rowId, settings_ui::kIdHoverControlStyle);
    EXPECT_FALSE(reasons.findRow(settings_ui::kIdFloatingCardLyricPanel)->enabled);
    EXPECT_EQ(reasons.disabledReason(settings_ui::kIdFloatingCardLyricPanel)[1].rowId,
              settings_ui::kIdHoverControls);
    EXPECT_TRUE(reasons.disabledReason(settings_ui::kIdSongInfo).empty());

    auto minimalState = reasons.state;
    minimalState.renderMode = settings_ui::kRenderModeMinimal;
    reasons.update(minimalState);
    const auto simulate = reasons.disabledReason(settings_ui::kIdSimulateWordByWord);
    EXPECT_EQ(simulate.size(), 3u);
    EXPECT_EQ(simulate[1].rowId, settings_ui::kIdRenderMode);
    EXPECT_EQ(reasons.disabledReason(settings_ui::kIdFloatingCardTrigger)[1].rowId,
              settings_ui::kIdRenderMode);
    EXPECT_EQ(reasons.disabledReason(settings_ui::kIdFloatingCardLyricPanel)[1].rowId,
              settings_ui::kIdRenderMode);
}

TEST_CASE("settings_sections.per_monitor_mode_constraints_and_single_display_guard") {
    SettingsSections sections;
    sections.state.multiMonitorConnected = false;
    sections.state.monitorEnabled = true;
    sections.state.monitorDisableAllowed = false;
    sections.state.editingMonitorHasTaskbar = true;
    sections.state.editingMonitorVertical = false;
    sections.state.taskbarViewMode = 0;
    sections.create();

    // 单显示器时不允许关闭「在此显示器显示」，也不启用多屏切换与一键同步
    const auto* monitorBtn = sections.findRow(settings_ui::kIdTaskbarMonitor);
    const auto* monitorToggle = sections.findRow(settings_ui::kIdMonitorEnabled);
    const auto* applyAllBtn = sections.findRow(settings_ui::kIdApplyMonitorToAll);
    EXPECT_TRUE(monitorBtn != nullptr && monitorToggle != nullptr && applyAllBtn != nullptr);
    EXPECT_FALSE(monitorBtn->enabled);
    EXPECT_TRUE(monitorToggle->checked);
    EXPECT_FALSE(monitorToggle->enabled);
    EXPECT_FALSE(applyAllBtn->enabled);

    // 多显示器且副屏未开启系统任务栏时，仅允许选择 Dock 模式；关闭显示器时保留原模式值
    auto multiState = sections.state;
    multiState.multiMonitorConnected = true;
    multiState.monitorEnabled = true;
    multiState.monitorDisableAllowed = true;
    multiState.editingMonitorHasTaskbar = false;
    multiState.taskbarViewMode = 2;
    sections.update(multiState);
    const auto* viewMode = sections.findRow(settings_ui::kIdTaskbarViewMode);
    EXPECT_TRUE(viewMode != nullptr);
    EXPECT_TRUE(monitorBtn->enabled);
    EXPECT_TRUE(monitorToggle->enabled);
    EXPECT_TRUE(applyAllBtn->enabled);
    EXPECT_FALSE(viewMode->optionEnabled[0]);
    EXPECT_FALSE(viewMode->optionEnabled[1]);
    EXPECT_TRUE(viewMode->optionEnabled[2]);

    bool enabledCallbackFired = false;
    bool enabledValue = true;
    sections.actions.onMonitorEnabled = [&](bool on) {
        enabledCallbackFired = true;
        enabledValue = on;
    };
    sections.onCommand(settings_ui::kIdMonitorEnabled);
    EXPECT_TRUE(enabledCallbackFired);
    EXPECT_FALSE(enabledValue);
    EXPECT_FALSE(viewMode->enabled);
    EXPECT_EQ(viewMode->selected, 2);
}

TEST_CASE("resource_monitor.zero_metrics_layout_and_settings_guard") {
    // Dock 模式资源区宽度为 0 时折叠右侧空白并扩展频谱可用边界
    const auto dockEmpty = expandedSideLayout(1920.0f, true, 0.0f);
    EXPECT_NEAR(dockEmpty.resourceWidth, 0.0, 1e-4);
    EXPECT_NEAR(dockEmpty.spectrumRight, 1920.0 - 8.0, 1e-4);

    // 开启资源监视但通过多选浮窗取消全部 6 项指标：入口按钮仍可点击（不锁死），纯样式项置灰且给出明确提示
    SettingsSections sections;
    sections.state.taskbarViewMode = 0;
    sections.state.embeddedResourceMonitor = true;
    sections.state.dockResourceCpuUsage = true;
    sections.state.dockResourceMemoryUsage = true;
    sections.state.dockResourceDownload = false;
    sections.state.dockResourceUpload = false;
    sections.state.dockResourceGpuUsage = false;
    sections.state.dockResourceCpuFrequency = false;
    sections.create();

    const auto* embedded = sections.findRow(settings_ui::kIdEmbeddedResourceMonitor);
    const auto* metrics = sections.findRow(settings_ui::kIdDockResourceMetrics);
    const auto* placement = sections.findRow(settings_ui::kIdDockResourcePlacement);
    const auto* smallFont = sections.findRow(settings_ui::kIdDockResourceSmallFont);
    const auto* hideLabels = sections.findRow(settings_ui::kIdDockResourceHideLabels);
    EXPECT_TRUE(embedded != nullptr && metrics != nullptr && placement != nullptr &&
                smallFont != nullptr && hideLabels != nullptr);
    EXPECT_EQ(metrics->kind, settings_ui::ControlKind::Button);
    EXPECT_EQ(metrics->controlText, L"已选 2/6 项");
    EXPECT_TRUE(metrics->hint.find(L"已选 2 项") != std::wstring::npos);
    EXPECT_EQ(metrics->options.size(), static_cast<size_t>(settings_ui::kDockResourceMetricCount));

    // 取消勾选 CPU 与内存后进入 0 监控项保护状态
    sections.onCommand(settings_ui::kIdDockResourceMetrics, settings_ui::kDockResourceMetricCpu);
    sections.onCommand(settings_ui::kIdDockResourceMetrics, settings_ui::kDockResourceMetricMemory);
    EXPECT_TRUE(embedded->checked);
    EXPECT_TRUE(embedded->hint.find(L"未勾选任何监控项") != std::wstring::npos);
    EXPECT_TRUE(metrics->hint.find(L"未选择任何监控项") != std::wstring::npos);
    EXPECT_EQ(metrics->controlText, L"选择监控项…");
    EXPECT_FALSE(sections.state.dockResourceCpuUsage);
    EXPECT_FALSE(sections.state.dockResourceMemoryUsage);
    EXPECT_TRUE(metrics->enabled);
    EXPECT_FALSE(placement->enabled);
    EXPECT_FALSE(smallFont->enabled);
    EXPECT_FALSE(hideLabels->enabled);

    // 重新勾选任意一项后立即恢复样式项、按钮计数与摘要提示
    sections.onCommand(settings_ui::kIdDockResourceMetrics, settings_ui::kDockResourceMetricCpu);
    EXPECT_TRUE(sections.state.dockResourceCpuUsage);
    EXPECT_EQ(metrics->controlText, L"已选 1/6 项");
    EXPECT_TRUE(metrics->hint.find(L"已选 1 项：CPU") != std::wstring::npos);
    EXPECT_TRUE(placement->enabled);
    EXPECT_TRUE(smallFont->enabled);
    EXPECT_TRUE(hideLabels->enabled);
    EXPECT_TRUE(embedded->hint.find(L"未勾选任何监控项") == std::wstring::npos);

    // 关闭资源监视开关时禁用监控项选择按钮
    sections.onCommand(settings_ui::kIdEmbeddedResourceMonitor);
    EXPECT_FALSE(metrics->enabled);
}

TEST_CASE("lyric_section.dynamic_source_order_preview") {
    SettingsSections sections;
    sections.state.genericSmtcEnabled = false;
    sections.state.qqLocalLyricsEnabled = false;
    sections.state.customLocalLyricsEnabled = false;
    sections.create();

    const auto* preview = sections.findRow(settings_ui::kIdLyricSourceOrderPreview);
    EXPECT_TRUE(preview != nullptr);
    EXPECT_EQ(preview->kind, settings_ui::ControlKind::Info);
    EXPECT_EQ(preview->infoLines.size(), 7u);

    // 默认状态：QQ 音乐为 手动搜索 -> 在线歌词；其他通用播放器呈弱化未开启状态
    EXPECT_EQ(preview->infoLines[0].label, L"QQ 音乐");
    EXPECT_EQ(preview->infoLines[0].steps.size(), 2u);
    EXPECT_EQ(preview->infoLines[0].steps[0].text, L"手动搜索");
    EXPECT_EQ(preview->infoLines[0].steps[1].text, L"在线歌词");
    EXPECT_EQ(preview->infoLines[5].label, L"酷狗音乐");
    EXPECT_TRUE(preview->infoLines[6].muted);
    EXPECT_TRUE(preview->infoLines[6].label.find(L"未开启") != std::wstring::npos);

    // 开启 QQ 音乐本地歌词（未选目录）：立即出现弱化态“QQ 本地（未选目录）”
    sections.onCommand(settings_ui::kIdQqLocalLyricsEnabled);
    EXPECT_EQ(preview->infoLines[0].steps.size(), 3u);
    EXPECT_EQ(preview->infoLines[0].steps[1].text, L"QQ 本地（未选目录）");
    EXPECT_EQ(preview->infoLines[0].steps[1].tone, settings_ui::InfoBadgeTone::Muted);

    // 配置 QQ 本地目录并启用自定义本地歌词（全部应用）：QQ 音乐按 手动 -> 自定义本地 -> QQ 本地 -> 在线
    auto s = sections.state;
    s.qqLocalLyricsPath = L"C:\\QQMusicLyric";
    s.customLocalLyricsEnabled = true;
    s.customLocalLyricsPath = L"C:\\MyLyrics";
    s.customLocalLyricsScope = 0;
    s.genericSmtcEnabled = true;
    sections.update(s);
    EXPECT_EQ(preview->infoLines[0].steps.size(), 4u);
    EXPECT_EQ(preview->infoLines[0].steps[1].text, L"自定义本地");
    EXPECT_EQ(preview->infoLines[0].steps[1].tone, settings_ui::InfoBadgeTone::AccentSoft);
    EXPECT_EQ(preview->infoLines[0].steps[2].text, L"QQ 本地歌词");
    EXPECT_EQ(preview->infoLines[0].steps[2].tone, settings_ui::InfoBadgeTone::AccentSoft);
    EXPECT_EQ(preview->infoLines[1].steps.size(), 3u); // 网易云：手动 -> 自定义本地 -> 在线（网易云优先）
    EXPECT_EQ(preview->infoLines[5].steps.size(), 3u); // 酷狗：手动 -> 自定义本地 -> 在线
    EXPECT_FALSE(preview->infoLines[6].muted);
    EXPECT_EQ(preview->infoLines[6].steps.size(), 3u);

    // 切换为“仅指定播放器”（仅指定椒盐音乐与 foobar2000）：仅对应条目保留自定义本地节点
    s.customLocalLyricsScope = 1;
    GenericSmtcAppRule saltRule;
    saltRule.sourceId = L"builtin:saltplayer";
    saltRule.displayName = L"椒盐音乐";
    GenericSmtcAppRule genericRule;
    genericRule.processName = L"foobar2000.exe";
    genericRule.displayName = L"foobar2000";
    s.customLocalLyricsPlayers = {saltRule, genericRule};
    sections.update(s);
    EXPECT_EQ(preview->infoLines[0].steps.size(), 3u); // QQ：手动 -> QQ 本地 -> 在线
    EXPECT_EQ(preview->infoLines[0].steps[1].text, L"QQ 本地歌词");
    EXPECT_EQ(preview->infoLines[1].steps.size(), 2u); // 网易云：手动 -> 在线（网易云优先）
    EXPECT_EQ(preview->infoLines[4].steps.size(), 3u); // 椒盐：手动 -> 自定义本地 -> 在线
    EXPECT_EQ(preview->infoLines[4].steps[1].text, L"自定义本地");
    EXPECT_EQ(preview->infoLines[5].steps.size(), 2u); // 酷狗：手动 -> 在线
    EXPECT_EQ(preview->infoLines[6].steps.size(), 3u); // 通用：手动 -> 自定义本地（已指定） -> 在线
    EXPECT_EQ(preview->infoLines[6].steps[1].text, L"自定义本地（已指定）");
}

TEST_CASE("settings_sections.monitor_scope_and_ai_easter_eggs_sync") {
    SettingsSections sections;
    sections.state.multiMonitorConnected = false;
    sections.state.taskbarMonitorLabel = L"显示器 1";
    sections.state.taskbarViewMode = 0;
    sections.state.floatingStyle = 0;
    sections.state.aiServiceEnabled = true;
    sections.state.aiBaseUrl = L"https://api.example.com/v1";
    sections.state.aiModel = L"gpt-4o-mini";
    sections.state.aiApiKeyConfigured = true;
    sections.state.aiEasterEggsEnabled = true;
    sections.state.lyricEffects = lyricEffectBit(LyricEffect::Stardust);
    sections.create();

    // 单显示器下作用域栏在所有页面均隐藏
    for (int page = 0; page < settings_ui::kSettingsPageCount; ++page) {
        EXPECT_FALSE(sections.monitorScopeVisible(page));
        EXPECT_FALSE(sections.scopeRowOnPage(page, settings_ui::kIdTaskbarMonitor));
    }

    // 多显示器下在展示模式、频谱、歌词与 AI 页可见，且仅展示模式页显示开关与同步按钮
    auto multi = sections.state;
    multi.multiMonitorConnected = true;
    multi.monitorEnabled = true;
    sections.update(multi);
    EXPECT_TRUE(sections.monitorScopeVisible(settings_ui::kTaskbarModePage));
    EXPECT_TRUE(sections.monitorScopeVisible(settings_ui::kSpectrumPage));
    EXPECT_TRUE(sections.monitorScopeVisible(settings_ui::kLyricsPage));
    EXPECT_TRUE(sections.monitorScopeVisible(settings_ui::kAiPage));
    EXPECT_FALSE(sections.monitorScopeVisible(settings_ui::kPerformancePage));
    EXPECT_TRUE(sections.scopeRowOnPage(settings_ui::kTaskbarModePage, settings_ui::kIdMonitorEnabled));
    EXPECT_TRUE(
        sections.scopeRowOnPage(settings_ui::kTaskbarModePage, settings_ui::kIdApplyMonitorToAll));
    EXPECT_TRUE(sections.scopeRowOnPage(settings_ui::kAiPage, settings_ui::kIdTaskbarMonitor));
    EXPECT_FALSE(sections.scopeRowOnPage(settings_ui::kAiPage, settings_ui::kIdMonitorEnabled));

    // 通过命令直接切到悬浮胶囊：AI 歌词彩蛋与星尘跟唱应立即置灰并保留勾选偏好
    const auto* easterEggs = sections.findRow(settings_ui::kIdAiEasterEggsEnabled);
    const auto* stardust = sections.findRow(settings_ui::kIdLyricEffectFirst);
    auto* viewMode = sections.findRow(settings_ui::kIdTaskbarViewMode);
    auto* floatingStyle = sections.findRow(settings_ui::kIdFloatingStyle);
    EXPECT_TRUE(easterEggs != nullptr && stardust != nullptr && viewMode != nullptr &&
                floatingStyle != nullptr);
    EXPECT_TRUE(easterEggs->enabled);
    EXPECT_TRUE(easterEggs->checked);
    viewMode->selected = 3;
    sections.onCommand(settings_ui::kIdTaskbarViewMode);
    EXPECT_TRUE(easterEggs->enabled);
    floatingStyle->selected = 1;
    sections.onCommand(settings_ui::kIdFloatingStyle);
    // 可用态由应用层统一计算后推回设置页：模拟切到胶囊后的同步。
    auto capsule = sections.state;
    capsule.editingMonitorEasterEggsAvailable = false;
    sections.update(capsule);
    EXPECT_FALSE(easterEggs->enabled);
    EXPECT_TRUE(easterEggs->checked);
    EXPECT_FALSE(stardust->enabled);
    const auto multiReason = sections.disabledReason(settings_ui::kIdAiEasterEggsEnabled);
    EXPECT_EQ(multiReason.size(), 1u);
    EXPECT_TRUE(multiReason[0].text.find(L"页面标题右侧") != std::wstring::npos);

    // 单显示器胶囊下禁用提示不包含切换显示器引导；切回透明条后恢复可用
    auto singleCapsule = sections.state;
    singleCapsule.multiMonitorConnected = false;
    sections.update(singleCapsule);
    const auto singleReason = sections.disabledReason(settings_ui::kIdAiEasterEggsEnabled);
    EXPECT_EQ(singleReason.size(), 1u);
    EXPECT_TRUE(singleReason[0].text.find(L"页面标题右侧") == std::wstring::npos);

    floatingStyle->selected = 0;
    sections.onCommand(settings_ui::kIdFloatingStyle);
    auto lyricBar = sections.state;
    lyricBar.editingMonitorEasterEggsAvailable = true;
    sections.update(lyricBar);
    EXPECT_TRUE(easterEggs->enabled);

    // 关闭 AI 总开关时禁用原因指向总开关行
    auto aiOff = sections.state;
    aiOff.aiServiceEnabled = false;
    sections.update(aiOff);
    EXPECT_FALSE(easterEggs->enabled);
    const auto offReason = sections.disabledReason(settings_ui::kIdAiEasterEggsEnabled);
    EXPECT_EQ(offReason.size(), 2u);
    EXPECT_EQ(offReason[1].rowId, settings_ui::kIdAiServiceEnabled);
}
