#include "test_support.h"

#include "ui/media_popup/page_layout.h"
#include "ui/lyric_effects.h"
#include "ui/settings/search_model.h"
#include "ui/settings/section_metrics.h"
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

TEST_CASE("taskbar_layout.paused_length_fits_controls_and_resources") {
    using taskbar_detail::verticalPausedLength;
    // 歌词隐藏后按所需长度排布，竖向控件与资源区都能完整放下
    const float length = verticalPausedLength(48.0f, true, true, true, 60.0f, true);
    const auto layout = verticalLayout(48.0f, length, DisplayScene::Lyrics, true, true, true, 60.0f,
                                       false, ResourcePlacement::End, false, true, length, false);
    EXPECT_TRUE(layout.showControls);
    EXPECT_TRUE(layout.showProgressControl);
    EXPECT_TRUE(layout.resources.bottom > layout.resources.top);

    const float coverAndResource = verticalPausedLength(48.0f, true, false, false, 60.0f, false);
    const auto compact =
        verticalLayout(48.0f, coverAndResource, DisplayScene::Lyrics, true, false, false, 60.0f,
                       false, ResourcePlacement::End, false, false, coverAndResource, false);
    EXPECT_TRUE(compact.resources.top >= compact.coverY + compact.coverSize);

    // 悬停控件在理想宽度内取最大按钮，两侧边距对称
    const float width = taskbar_detail::inlineHoverControlsIdealWidth(48.0f, true, false, true);
    float centers[taskbar_detail::kInlineControlCount]{};
    float cy = 0.0f;
    float radius = 0.0f;
    taskbar_detail::layoutInlineHoverControls(0.0f, width, 48.0f, true, false, centers, cy, radius,
                                              true);
    EXPECT_NEAR(radius, 48.0f * 0.26f, 1e-3);
    EXPECT_NEAR(centers[0] - radius, taskbar_detail::kInlineHoverMargin, 1e-2);
    EXPECT_NEAR(width - centers[4] - radius, taskbar_detail::kInlineHoverMargin, 1e-2);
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
    // 标题与歌手直接延伸到卡片右侧留白处。
    EXPECT_NEAR(media.title.right, 320.0f - media_popup_detail::kPopupTextRightPaddingDip, 1e-4);
    EXPECT_NEAR(media.artist.right, media.title.right, 1e-4);
}

TEST_CASE("media_popup_layout.idle_card_height_follows_content") {
    using media_popup_detail::kIdlePopupHeightDip;
    auto listBottom = [](const IdlePresentation& content, float progress, IdleQuickTab tab) {
        const IdlePageLayout page(progress, tab, false);
        const float top = page.idleLayout(content, 18.0f).listTop;
        return page.list(media_popup_detail::kPopupWidthDip, top, content, 0.0f).rect.bottom;
    };

    // 只有一排应用时明显矮于固定高度，且列表完整落在卡片内
    IdlePresentation quickOnly;
    quickOnly.showText = false;
    quickOnly.quickStartEnabled = true;
    quickOnly.todayTasksEnabled = false;
    quickOnly.apps.resize(3);
    const float oneRow = IdlePageLayout::contentHeight(quickOnly, 18.0f);
    EXPECT_TRUE(oneRow < kIdlePopupHeightDip - 60.0f);
    EXPECT_TRUE(listBottom(quickOnly, 1.0f, IdleQuickTab::QuickStart) < oneRow);

    // 应用增多时逐排变高，放不下后停在固定高度并改为列表内滚动
    quickOnly.apps.resize(8);
    EXPECT_TRUE(IdlePageLayout::contentHeight(quickOnly, 18.0f) > oneRow);
    quickOnly.apps.resize(40);
    EXPECT_NEAR(IdlePageLayout::contentHeight(quickOnly, 18.0f), kIdlePopupHeightDip, 1e-4);

    // 同一高度容得下展开、收起与两个 Tab 的列表
    IdlePresentation combined;
    combined.showText = true;
    combined.quickStartEnabled = true;
    combined.todayTasksEnabled = true;
    combined.apps.resize(2);
    combined.todayTasks.resize(3);
    const float combinedHeight = IdlePageLayout::contentHeight(combined, 18.0f);
    EXPECT_TRUE(combinedHeight <= kIdlePopupHeightDip);
    for (const float progress : {0.0f, 1.0f}) {
        EXPECT_TRUE(listBottom(combined, progress, IdleQuickTab::QuickStart) < combinedHeight);
        EXPECT_TRUE(listBottom(combined, progress, IdleQuickTab::TodayTasks) < combinedHeight);
    }

    // 每日一言始终预留来源行，来源晚到时高度不变
    IdlePresentation quote;
    quote.showText = true;
    quote.showQuote = true;
    quote.quickStartEnabled = false;
    quote.todayTasksEnabled = false;
    const float quoteHeight = IdlePageLayout::contentHeight(quote, 18.0f);
    EXPECT_TRUE(quoteHeight < kIdlePopupHeightDip);
    quote.source = L"source";
    EXPECT_NEAR(IdlePageLayout::contentHeight(quote, 18.0f), quoteHeight, 1e-4);
}

TEST_CASE("media_popup_layout.idle_card_width_follows_content") {
    using media_popup_detail::kPopupWidthDip;
    using media_popup_detail::kIdleMinWidthDip;
    using media_popup_detail::kIdleTaskMinWidthDip;

    IdlePresentation twoApps;
    twoApps.showText = false;
    twoApps.quickStartEnabled = true;
    twoApps.todayTasksEnabled = false;
    twoApps.apps.resize(2);
    const float twoAppWidth = IdlePageLayout::contentWidth(twoApps, 0.0f, 0.0f);
    EXPECT_TRUE(twoAppWidth >= kIdleMinWidthDip);
    EXPECT_TRUE(twoAppWidth < kPopupWidthDip);

    twoApps.apps.resize(5);
    const float fiveAppWidth = IdlePageLayout::contentWidth(twoApps, 0.0f, 0.0f);
    EXPECT_TRUE(fiveAppWidth > twoAppWidth);
    EXPECT_TRUE(fiveAppWidth <= kPopupWidthDip);
    twoApps.apps.resize(8);
    EXPECT_NEAR(IdlePageLayout::contentWidth(twoApps, 0.0f, 0.0f), fiveAppWidth, 1e-4);

    IdlePresentation shortQuote;
    shortQuote.showText = true;
    shortQuote.showQuote = true;
    shortQuote.quickStartEnabled = false;
    shortQuote.todayTasksEnabled = false;
    EXPECT_NEAR(IdlePageLayout::contentWidth(shortQuote, 40.0f, 20.0f), kIdleMinWidthDip, 1e-4);
    EXPECT_NEAR(IdlePageLayout::contentWidth(shortQuote, 800.0f, 20.0f), kPopupWidthDip, 1e-4);

    IdlePresentation tasks;
    tasks.showText = false;
    tasks.quickStartEnabled = false;
    tasks.todayTasksEnabled = true;
    EXPECT_NEAR(IdlePageLayout::contentWidth(tasks, 0.0f, 0.0f), kIdleTaskMinWidthDip, 1e-4);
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

    // 开启资源监视但通过多选浮窗取消全部指标：入口按钮仍可点击（不锁死），纯样式项置灰且给出明确提示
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
    const auto* labelStyle = sections.findRow(settings_ui::kIdDockResourceLabelStyle);
    EXPECT_TRUE(embedded != nullptr && metrics != nullptr && placement != nullptr &&
                smallFont != nullptr && labelStyle != nullptr);
    EXPECT_EQ(labelStyle->kind, settings_ui::ControlKind::Radio);
    EXPECT_EQ(labelStyle->options.size(), 3u);
    EXPECT_EQ(metrics->kind, settings_ui::ControlKind::Button);
    EXPECT_EQ(metrics->controlText, L"已选 2/8 项");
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
    EXPECT_FALSE(labelStyle->enabled);

    // 重新勾选任意一项后立即恢复样式项、按钮计数与摘要提示
    sections.onCommand(settings_ui::kIdDockResourceMetrics, settings_ui::kDockResourceMetricCpu);
    EXPECT_TRUE(sections.state.dockResourceCpuUsage);
    EXPECT_EQ(metrics->controlText, L"已选 1/8 项");
    EXPECT_TRUE(metrics->hint.find(L"已选 1 项：CPU") != std::wstring::npos);
    EXPECT_TRUE(placement->enabled);
    EXPECT_TRUE(smallFont->enabled);
    EXPECT_TRUE(labelStyle->enabled);
    EXPECT_TRUE(embedded->hint.find(L"未勾选任何监控项") == std::wstring::npos);

    // 关闭资源监视开关时禁用监控项选择按钮
    sections.onCommand(settings_ui::kIdEmbeddedResourceMonitor);
    EXPECT_FALSE(metrics->enabled);
}

TEST_CASE("resource_hardware_settings.rows_selection_fallback_and_metric_gate") {
    SettingsSections sections;
    auto& st = sections.state;
    st.taskbarViewMode = 2; // Dock 模式资源监视可用
    st.dockResourceGpuUsage = true;
    st.dockResourceDownload = true;
    st.dockResourceUpload = false;
    st.dockResourceDiskUsage = true;
    st.dockResourceBatteryUsage = true;
    st.resourceHardwareSelection = {};
    st.resourceHardwareCatalog.gpus = {{L"gpu-a", L"GPU A"}, {L"gpu-b", L"GPU B"}};
    st.resourceHardwareCatalog.networks = {{L"nic-a", L"以太网"}};
    st.resourceHardwareCatalog.disks = {{L"disk0", L"磁盘 0 · SSD (C:)"}};
    st.resourceHardwareCatalog.batteries = {{L"bat-a", L"电脑电池"}};
    sections.create();

    const auto* gpuRow = sections.findRow(settings_ui::kIdResourceHardwareGpu);
    const auto* diskRow = sections.findRow(settings_ui::kIdResourceHardwareDisk);
    const auto* nicRow = sections.findRow(settings_ui::kIdResourceHardwareNetwork);
    const auto* batteryRow = sections.findRow(settings_ui::kIdResourceHardwareBattery);
    EXPECT_TRUE(gpuRow && diskRow && nicRow && batteryRow);
    EXPECT_TRUE(gpuRow->enabled);
    EXPECT_TRUE(diskRow->enabled);
    EXPECT_TRUE(nicRow->enabled);
    EXPECT_TRUE(batteryRow->enabled);
    EXPECT_EQ(gpuRow->controlText, L"自动");

    int changedKind = -1;
    std::wstring changedId;
    sections.actions.onResourceHardwareChanged =
        [&](ResourceHardwareKind kind, const std::wstring& id) {
            changedKind = static_cast<int>(kind);
            changedId = id;
        };
    sections.onCommand(settings_ui::kIdResourceHardwareGpu, 2); // 菜单选项 0=自动，2=第二项
    EXPECT_EQ(st.resourceHardwareSelection.gpu, L"gpu-b");
    EXPECT_EQ(gpuRow->controlText, L"GPU B");
    EXPECT_EQ(changedKind, static_cast<int>(ResourceHardwareKind::Gpu));
    EXPECT_EQ(changedId, L"gpu-b");

    sections.onCommand(settings_ui::kIdResourceHardwareGpu, 0);
    EXPECT_TRUE(st.resourceHardwareSelection.gpu.empty());
    EXPECT_EQ(gpuRow->controlText, L"自动");

    // 指定硬件不在目录中时保留配置并显示自动回退提示。
    st.resourceHardwareSelection.disk = L"disk-missing";
    sections.update(st);
    EXPECT_EQ(diskRow->controlText, L"未检测到设备（自动回退）");

    // 对应监控项关闭后该硬件选择行禁用并给出原因。
    sections.onCommand(settings_ui::kIdDockResourceMetrics, settings_ui::kDockResourceMetricDisk);
    EXPECT_FALSE(st.dockResourceDiskUsage);
    EXPECT_FALSE(diskRow->enabled);
    EXPECT_FALSE(sections.disabledReason(settings_ui::kIdResourceHardwareDisk).empty());
    sections.onCommand(settings_ui::kIdDockResourceMetrics, settings_ui::kDockResourceMetricDisk);
    EXPECT_TRUE(diskRow->enabled);

    // 公网 IP 与延迟探测开关：默认关闭，切换上报动作；无任何监控项时禁用并给出原因。
    const auto* probeRow = sections.findRow(settings_ui::kIdResourcePublicNetworkProbe);
    EXPECT_TRUE(probeRow != nullptr);
    EXPECT_TRUE(probeRow->enabled);
    EXPECT_FALSE(probeRow->checked);
    bool probeChanged = false;
    sections.actions.onResourcePublicNetworkProbe = [&](bool on) { probeChanged = on; };
    sections.onCommand(settings_ui::kIdResourcePublicNetworkProbe);
    EXPECT_TRUE(st.resourcePublicNetworkProbe);
    EXPECT_TRUE(probeRow->checked);
    EXPECT_TRUE(probeChanged);

    st.dockResourceCpuUsage = false;
    st.dockResourceMemoryUsage = false;
    st.dockResourceGpuUsage = false;
    st.dockResourceDownload = false;
    st.dockResourceUpload = false;
    st.dockResourceCpuFrequency = false;
    st.dockResourceDiskUsage = false;
    st.dockResourceBatteryUsage = false;
    sections.update(st);
    EXPECT_FALSE(probeRow->enabled);
    EXPECT_FALSE(sections.disabledReason(settings_ui::kIdResourcePublicNetworkProbe).empty());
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
    EXPECT_TRUE(sections.monitorScopeVisible(settings_ui::kResourceMonitorPage));
    EXPECT_TRUE(sections.monitorScopeVisible(settings_ui::kAiPage));
    EXPECT_FALSE(sections.monitorScopeVisible(settings_ui::kPerformancePage));
    EXPECT_TRUE(sections.scopeRowOnPage(settings_ui::kTaskbarModePage, settings_ui::kIdMonitorEnabled));
    EXPECT_TRUE(
        sections.scopeRowOnPage(settings_ui::kTaskbarModePage, settings_ui::kIdApplyMonitorToAll));
    EXPECT_TRUE(sections.scopeRowOnPage(settings_ui::kAiPage, settings_ui::kIdTaskbarMonitor));
    EXPECT_FALSE(sections.scopeRowOnPage(settings_ui::kAiPage, settings_ui::kIdMonitorEnabled));
    EXPECT_TRUE(sections.scopeRowOnPage(settings_ui::kResourceMonitorPage, settings_ui::kIdTaskbarMonitor));
    EXPECT_FALSE(
        sections.scopeRowOnPage(settings_ui::kResourceMonitorPage, settings_ui::kIdMonitorEnabled));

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

TEST_CASE("resource_battery.multiselect_reorder_and_summary") {
    SettingsSections sections;
    sections.state.taskbarViewMode = 2;
    sections.state.dockResourceBatteryUsage = true;
    sections.state.resourceHardwareCatalog.batteries = {
        {kSystemBatteryOptionId, L"电脑电池"},
        {L"mouse-1", L"罗技鼠标"},
        {L"kbd-1", L"蓝牙键盘"},
    };
    sections.state.resourceHardwareSelection.batteries = {kSystemBatteryOptionId};
    sections.state.resourceHardwareSelection.batteryOrder = {kSystemBatteryOptionId, L"mouse-1",
                                                             L"kbd-1"};
    sections.create();

    const auto* row = sections.findRow(settings_ui::kIdResourceHardwareBattery);
    EXPECT_TRUE(row != nullptr);
    if (!row)
        return;
    EXPECT_TRUE(row->enabled);
    EXPECT_EQ(row->controlText, L"已选 1 项");

    std::vector<std::wstring> changedBatteries;
    std::vector<std::wstring> changedOrder;
    sections.actions.onResourceBatterySelectionChanged =
        [&](const std::vector<std::wstring>& batteries, const std::vector<std::wstring>& order) {
            changedBatteries = batteries;
            changedOrder = order;
        };
    // 勾选鼠标与键盘并调整为 键盘 → 电脑电池 → 鼠标；显示顺序按菜单顺序重排。
    sections.setResourceBatterySelection(
        {L"mouse-1", L"kbd-1", kSystemBatteryOptionId},
        {L"kbd-1", kSystemBatteryOptionId, L"mouse-1"});
    EXPECT_EQ(sections.state.resourceHardwareSelection.batteries,
              (std::vector<std::wstring>{L"kbd-1", kSystemBatteryOptionId, L"mouse-1"}));
    EXPECT_EQ(changedBatteries, sections.state.resourceHardwareSelection.batteries);
    EXPECT_EQ(changedOrder, (std::vector<std::wstring>{L"kbd-1", kSystemBatteryOptionId, L"mouse-1"}));
    EXPECT_EQ(row->controlText, L"已选 3 项");

    // 取消全部勾选后给出占位与提示。
    sections.setResourceBatterySelection({}, {kSystemBatteryOptionId, L"mouse-1", L"kbd-1"});
    EXPECT_TRUE(sections.state.resourceHardwareSelection.batteries.empty());
    EXPECT_EQ(row->controlText, L"选择电池…");
    EXPECT_TRUE(row->hint.find(L"未选择任何电池") != std::wstring::npos);
}

TEST_CASE("settings_sections.battery_alert_popup_rows_and_commands") {
    SettingsSections sections;
    sections.state.renderMode = 0;
    sections.state.batteryAlertEnabled = true;
    sections.state.batteryAlertSkipFullscreen = true;
    sections.state.batteryAlertPosition = 4;
    sections.create();

    auto* toggle = sections.findRow(settings_ui::kIdBatteryAlert);
    auto* devices = sections.findRow(settings_ui::kIdBatteryAlertDevices);
    auto* duration = sections.findRow(settings_ui::kIdBatteryAlertDuration);
    auto* skip = sections.findRow(settings_ui::kIdBatteryAlertSkipFullscreen);
    auto* monitor = sections.findRow(settings_ui::kIdBatteryAlertMonitor);
    auto* position = sections.findRow(settings_ui::kIdBatteryAlertPosition);
    auto* preview = sections.findRow(settings_ui::kIdBatteryAlertPreview);
    EXPECT_TRUE(toggle != nullptr && devices != nullptr && duration != nullptr &&
                skip != nullptr && monitor != nullptr && position != nullptr &&
                preview != nullptr);
    if (!toggle || !devices || !duration || !skip || !monitor || !position || !preview)
        return;
    EXPECT_TRUE(toggle->enabled && devices->enabled && duration->enabled && skip->enabled &&
                monitor->enabled && position->enabled && preview->enabled);
    // 低电量提醒沿用切歌弹窗的说明行样式、六方位位置卡片与高度。
    EXPECT_EQ(skip->text, L"全屏应用时关闭弹窗");
    EXPECT_EQ(monitor->hint, L"弹窗出现时确定，之后不随鼠标移动。");
    EXPECT_EQ(position->height, settings_ui::kSongToastPositionRowH);
    EXPECT_EQ(position->options.size(), 6u);
    EXPECT_EQ(position->selected, 4);
    EXPECT_EQ(position->options,
              (std::vector<std::wstring>{L"左上", L"中上", L"右上", L"左下", L"中下", L"右下"}));
    EXPECT_EQ(preview->controlText, L"预览弹窗");
    EXPECT_TRUE(devices->nested && duration->nested && skip->nested);

    bool skipChanged = false;
    bool previewed = false;
    int batteryPosition = -1;
    sections.actions.onBatteryAlertSkipFullscreen = [&](bool on) { skipChanged = !on; };
    sections.actions.onPreviewBatteryAlert = [&] { previewed = true; };
    sections.actions.onBatteryAlertPosition = [&](int position) { batteryPosition = position; };
    sections.onCommand(settings_ui::kIdBatteryAlertSkipFullscreen);
    EXPECT_FALSE(sections.state.batteryAlertSkipFullscreen);
    EXPECT_TRUE(skipChanged);
    sections.onCommand(settings_ui::kIdBatteryAlertPreview);
    EXPECT_TRUE(previewed);
    position->selected = 0;
    sections.onCommand(settings_ui::kIdBatteryAlertPosition);
    EXPECT_EQ(sections.state.batteryAlertPosition, 0);
    EXPECT_EQ(batteryPosition, 0);

    auto updated = sections.state;
    updated.batteryAlertSkipFullscreen = true;
    sections.update(updated);
    EXPECT_TRUE(skip->checked);

    sections.onCommand(settings_ui::kIdBatteryAlert);
    EXPECT_FALSE(sections.state.batteryAlertEnabled);
    EXPECT_FALSE(devices->enabled);
    EXPECT_FALSE(duration->enabled);
    EXPECT_FALSE(skip->enabled);
    EXPECT_FALSE(monitor->enabled);
    EXPECT_FALSE(position->enabled);
    EXPECT_FALSE(preview->enabled);
    const auto reason = sections.disabledReason(settings_ui::kIdBatteryAlertPreview);
    EXPECT_EQ(reason.size(), 2u);
    EXPECT_EQ(reason[1].rowId, settings_ui::kIdBatteryAlert);
}

TEST_CASE("settings_sections.card_background_modes_and_text_contrast_availability") {
    SettingsSections sections;
    SettingsState state;
    state.taskbarViewMode = static_cast<int>(TaskbarViewMode::Embedded);
    state.editingMonitorInlineLayout = true;
    state.idleTextEnabled = true;
    state.floatingCardBackground = 0;
    sections.state = state;
    sections.create();

    const auto* background = sections.findRow(settings_ui::kIdFloatingCardBackground);
    EXPECT_TRUE(background != nullptr);
    if (!background)
        return;
    EXPECT_EQ(background->options.size(), 5u);
    if (background->options.size() == 5u) {
        EXPECT_EQ(background->options[0], L"纯色");
        EXPECT_EQ(background->options[1], L"Mica");
        EXPECT_EQ(background->options[2], L"Mica Alt");
        EXPECT_EQ(background->options[3], L"亚克力");
        EXPECT_EQ(background->options[4], L"动态凝光");
    }

    const int modes[] = {0, 1, 2, 3, 4};
    for (int mode : modes) {
        SettingsState updated = state;
        updated.floatingCardBackground = mode;
        sections.update(updated);
        const auto* color = sections.findRow(settings_ui::kIdFloatingCardBackgroundColor);
        const auto* follow = sections.findRow(settings_ui::kIdFloatingCardFollowAlbum);
        const auto* contrast = sections.findRow(settings_ui::kIdFloatingCardAutoTextContrast);
        EXPECT_TRUE(color != nullptr && follow != nullptr && contrast != nullptr);
        if (!color || !follow || !contrast)
            continue;
        // 颜色与跟随专辑仅纯色可调；字体动态变化对所有背景都可用。
        EXPECT_EQ(color->enabled, mode == 0);
        EXPECT_EQ(follow->enabled, mode == 0);
        EXPECT_TRUE(contrast->enabled);
    }
}

TEST_CASE("settings_sections.auto_start_mode_three_state_row") {
    SettingsSections sections;
    sections.state.autoStartMode = 0;
    sections.create();

    const auto* row = sections.findRow(settings_ui::kIdAutoStartMode);
    EXPECT_TRUE(row != nullptr);
    if (!row)
        return;
    EXPECT_EQ(row->kind, settings_ui::ControlKind::Radio);
    EXPECT_EQ(row->options.size(), 3u);
    if (row->options.size() == 3u) {
        EXPECT_EQ(row->options[0], L"关闭");
        EXPECT_EQ(row->options[1], L"普通权限");
        EXPECT_EQ(row->options[2], L"管理员权限");
    }
    EXPECT_EQ(row->selected, 0);
    EXPECT_TRUE(row->enabled);

    int reported = -1;
    sections.actions.onAutoStartMode = [&](int mode) { reported = mode; };
    if (auto* mutableRow = sections.findRow(settings_ui::kIdAutoStartMode))
        mutableRow->selected = 2;
    sections.onCommand(settings_ui::kIdAutoStartMode);
    EXPECT_EQ(sections.state.autoStartMode, 2);
    EXPECT_EQ(reported, 2);

    SettingsState updated = sections.state;
    updated.autoStartMode = 1;
    sections.update(updated);
    EXPECT_EQ(row->selected, 1);

    updated.autoStartMode = 2;
    sections.update(updated);
    EXPECT_EQ(row->selected, 2);
}

TEST_CASE("settings_sections.storage_cache_controls_and_per_category_cleanup") {
    SettingsSections sections;
    sections.state.mediaCacheLimitMb = 100;
    sections.state.aiCacheLimitMb = 50;
    sections.state.cacheHasRenewableData = true;
    sections.state.cacheOverviewSummary = L"可清理缓存共 12.0 MB（100 个文件），不含手动选择的歌词。";
    sections.state.cacheItems = {
        {CacheCategory::OnlineLyrics, L"在线歌词缓存", L"2.0 MB · 40 个文件 · 上限 25 MB", true,
         false, false, false},
        {CacheCategory::AlbumCovers, L"专辑封面缓存", L"10.0 MB · 60 个文件 · 上限 75 MB", true,
         false, false, false},
        {CacheCategory::ManualLyrics, L"手动选择的歌词", L"无手动歌词 · 不参与自动清理", false,
         false, false, true},
    };
    int mediaLimitSelected = -1;
    int aiLimitSelected = -1;
    bool clearedAll = false;
    CacheCategory clearedCategory = CacheCategory::ManualLyrics;
    sections.actions.onMediaCacheLimit = [&](int option) { mediaLimitSelected = option; };
    sections.actions.onAiCacheLimit = [&](int option) { aiLimitSelected = option; };
    sections.actions.onClearCache = [&] { clearedAll = true; };
    sections.actions.onClearCacheCategory = [&](CacheCategory cat) { clearedCategory = cat; };
    sections.create();

    auto* mediaLimit = sections.findRow(settings_ui::kIdMediaCacheLimit);
    auto* aiLimit = sections.findRow(settings_ui::kIdAiCacheLimit);
    auto* clearAll = sections.findRow(settings_ui::kIdCacheCleanup);
    auto* cacheList = sections.findRow(settings_ui::kIdCacheList);
    EXPECT_TRUE(mediaLimit != nullptr && aiLimit != nullptr && clearAll != nullptr &&
                cacheList != nullptr);
    EXPECT_EQ(mediaLimit->selected, 1);
    EXPECT_EQ(aiLimit->selected, 1);
    EXPECT_TRUE(clearAll->enabled);
    EXPECT_EQ(cacheList->options.size(), 3u);

    mediaLimit->selected = 2;
    sections.onCommand(settings_ui::kIdMediaCacheLimit);
    EXPECT_EQ(mediaLimitSelected, 2);
    EXPECT_EQ(sections.state.mediaCacheLimitMb, 200);

    aiLimit->selected = 4;
    sections.onCommand(settings_ui::kIdAiCacheLimit);
    EXPECT_EQ(aiLimitSelected, 4);
    EXPECT_EQ(sections.state.aiCacheLimitMb, 0);

    sections.onCommand(settings_ui::kIdCacheCleanup);
    EXPECT_TRUE(clearedAll);

    // 仅允许触发有数据的分类清理，空分类调用被拦截
    sections.onCommand(settings_ui::kIdCacheList, 1);
    EXPECT_EQ(clearedCategory, CacheCategory::AlbumCovers);
    sections.onCommand(settings_ui::kIdCacheList, 2);
    EXPECT_EQ(clearedCategory, CacheCategory::AlbumCovers);

    auto busyState = sections.state;
    busyState.cacheCleanupRunning = true;
    sections.update(busyState);
    EXPECT_FALSE(mediaLimit->enabled);
    EXPECT_FALSE(aiLimit->enabled);
    EXPECT_FALSE(clearAll->enabled);
}
