#include "test_support.h"

#include "idle/holiday_festival.h"
#include "model/taskbar_appearance.h"
#include "settings/app_settings.h"
#include "settings/display_rules.h"
#include "settings/settings_store.h"
#include "ui/lyric_effects.h"
#include "ui/spectrum_effects.h"
#include "ui/taskbar/interlude_indicator.h"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>

TEST_CASE("display_rules.constraints_and_lyric_conflict_resolution") {
    AppSettings settings;
    settings.spectrumOn_ = true;
    settings.taskbarViewMode_ = TaskbarViewMode::Embedded;

    const auto normalHorizontal = display_rules::resolveConstraints(
        settings, RenderMode::Normal, false, settings.taskbarViewMode_);
    EXPECT_FALSE(normalHorizontal.vertical);
    EXPECT_FALSE(normalHorizontal.minimal);
    EXPECT_TRUE(normalHorizontal.spectrumAllowed);
    EXPECT_TRUE(display_rules::spectrumRequested(settings, RenderMode::Normal, false,
                                                 settings.taskbarViewMode_));

    const auto normalVertical = display_rules::resolveConstraints(
        settings, RenderMode::Normal, true, settings.taskbarViewMode_);
    EXPECT_TRUE(normalVertical.vertical);
    EXPECT_FALSE(normalVertical.minimal);

    EXPECT_EQ(display_rules::effectiveTaskbarViewMode(TaskbarViewMode::Immersive, false),
              TaskbarViewMode::Immersive);
    EXPECT_EQ(display_rules::effectiveTaskbarViewMode(TaskbarViewMode::Immersive, true),
              TaskbarViewMode::Embedded);
    EXPECT_EQ(display_rules::effectiveTaskbarViewMode(TaskbarViewMode::AppBar, true),
              TaskbarViewMode::AppBar);
    EXPECT_FALSE(normalVertical.spectrumAllowed);
    EXPECT_FALSE(display_rules::spectrumRequested(settings, RenderMode::Normal, true,
                                                  settings.taskbarViewMode_));

    // AppBar 模式固定水平，不受原任务栏竖向影响
    settings.taskbarViewMode_ = TaskbarViewMode::AppBar;
    const auto appBarOnVertical = display_rules::resolveConstraints(
        settings, RenderMode::Normal, true, settings.taskbarViewMode_);
    EXPECT_FALSE(appBarOnVertical.vertical);
    EXPECT_TRUE(appBarOnVertical.spectrumAllowed);

    // 多显示器：主屏为 AppBar 时，副屏的竖向任务栏依然应用竖向限制且不显示频谱
    const auto secondaryVertical = display_rules::resolveConstraints(
        settings, RenderMode::Normal, true, TaskbarViewMode::Embedded);
    EXPECT_TRUE(secondaryVertical.vertical);
    EXPECT_FALSE(secondaryVertical.spectrumAllowed);
    EXPECT_FALSE(display_rules::spectrumRequested(settings, RenderMode::Normal, true,
                                                  TaskbarViewMode::Embedded));
    // 悬浮模式（含透明条与胶囊）始终不显示频谱，但不覆盖用户偏好
    EXPECT_FALSE(display_rules::spectrumRequested(settings, RenderMode::Normal, false,
                                                  TaskbarViewMode::Floating));
    EXPECT_TRUE(settings.spectrumOn_);

    const auto minimalMode = display_rules::resolveConstraints(
        settings, RenderMode::Minimal, false, settings.taskbarViewMode_);
    EXPECT_TRUE(minimalMode.minimal);
    EXPECT_FALSE(minimalMode.spectrumAllowed);
    EXPECT_FALSE(display_rules::spectrumRequested(settings, RenderMode::Minimal, false,
                                                  settings.taskbarViewMode_));

    // 星尘与逐字浮波互斥
    uint32_t effects = withLyricEffect(0u, LyricEffect::Stardust, true);
    EXPECT_NE(effects & lyricEffectBit(LyricEffect::Stardust), 0u);
    effects = withLyricEffect(effects, LyricEffect::WordWave, true);
    EXPECT_EQ(effects & lyricEffectBit(LyricEffect::Stardust), 0u);
    EXPECT_NE(effects & lyricEffectBit(LyricEffect::WordWave), 0u);
    effects = withLyricEffect(effects, LyricEffect::Stardust, true);
    EXPECT_NE(effects & lyricEffectBit(LyricEffect::Stardust), 0u);
    EXPECT_EQ(effects & lyricEffectBit(LyricEffect::WordWave), 0u);

    // 逐字弹入与逐字浮波互斥，且不影响星尘
    effects = withLyricEffect(effects, LyricEffect::PopIn, true);
    EXPECT_NE(effects & lyricEffectBit(LyricEffect::PopIn), 0u);
    EXPECT_NE(effects & lyricEffectBit(LyricEffect::Stardust), 0u);
    effects = withLyricEffect(effects, LyricEffect::WordWave, true);
    EXPECT_EQ(effects & lyricEffectBit(LyricEffect::PopIn), 0u);
    EXPECT_EQ(effects & lyricEffectBit(LyricEffect::Stardust), 0u);
    effects = withLyricEffect(effects, LyricEffect::PopIn, true);
    EXPECT_EQ(effects & lyricEffectBit(LyricEffect::WordWave), 0u);

    // 星尘与辅助歌词冲突按最后一次用户操作优先级裁决
    settings.secondaryLyricEnabled_ = true;
    settings.lyricEffects_ = lyricEffectBit(LyricEffect::Stardust) |
                             lyricEffectBit(LyricEffect::Ripple);
    EXPECT_TRUE(display_rules::resolveLyricConflict(settings, display_rules::LyricPriority::Secondary));
    EXPECT_TRUE(settings.secondaryLyricEnabled_);
    EXPECT_EQ(settings.lyricEffects_ & lyricEffectBit(LyricEffect::Stardust), 0u);
    EXPECT_NE(settings.lyricEffects_ & lyricEffectBit(LyricEffect::Ripple), 0u);

    settings.lyricEffects_ |= lyricEffectBit(LyricEffect::Stardust);
    EXPECT_TRUE(display_rules::resolveLyricConflict(settings, display_rules::LyricPriority::Effects));
    EXPECT_FALSE(settings.secondaryLyricEnabled_);
    EXPECT_NE(settings.lyricEffects_ & lyricEffectBit(LyricEffect::Stardust), 0u);
}

TEST_CASE("taskbar_appearance.temporary_restrictions_preserve_user_preferences") {
    AppSettings settings;
    settings.secondaryLyricEnabled_ = true;
    settings.preferRomanization_ = true;
    settings.doubleLineLyricsEnabled_ = true;
    settings.lyricAlignment_ = LyricAlignment::Right;
    settings.idleQuoteAlignment_ = LyricAlignment::Center;
    settings.songInfoVisible_ = true;
    settings.hoverControlStyle_ = HoverControlStyle::Popup;
    settings.idleQuoteBackground_ = IdleQuoteBackground::TwinklingStars;
    settings.idleQuoteBackgroundScope_ = IdleQuoteBackgroundScope::All;
    settings.albumCoverEffect_ = AlbumCoverEffect::Vinyl;
    settings.spectrumOn_ = true;
    settings.spectrumStyle_ = SpectrumStyle::DreamyWave;
    settings.spectrumCustomColor_ = true;
    settings.spectrumGradient_ = true;
    settings.spectrumBackground_ = true;
    settings.progressBackground_ = true;
    settings.taskbarBackground_ = static_cast<int>(TaskbarBackground::CoverBlur);

    AppearanceContext context;
    context.renderMode = RenderMode::Normal;
    context.vertical = false;
    const auto normal = resolveTaskbarAppearance(settings, context);
    EXPECT_FALSE(normal.secondaryLyricMode.translation);
    EXPECT_TRUE(normal.secondaryLyricMode.romanization);
    EXPECT_TRUE(normal.doubleLineLyrics);
    EXPECT_EQ(normal.lyricAlignment, LyricAlignment::Right);
    EXPECT_EQ(normal.idleQuoteAlignment, LyricAlignment::Center);
    EXPECT_TRUE(normal.songInfoVisible);
    EXPECT_EQ(normal.hoverControlStyle, HoverControlStyle::Popup);
    EXPECT_EQ(normal.albumCoverEffect, AlbumCoverEffect::Vinyl);
    EXPECT_EQ(normal.spectrumStyle, SpectrumStyle::DreamyWave);
    EXPECT_TRUE(normal.spectrumColor.customized);
    EXPECT_TRUE(normal.spectrumGradient);
    EXPECT_TRUE(normal.spectrumBackground);
    EXPECT_TRUE(normal.progressBackground);
    EXPECT_EQ(normal.background, TaskbarBackground::CoverBlur);

    // 切换到竖向任务栏：临时限制生效，但不修改 settings 本身
    context.vertical = true;
    const auto vertical = resolveTaskbarAppearance(settings, context);
    EXPECT_FALSE(vertical.secondaryLyricMode.translation);
    EXPECT_TRUE(vertical.secondaryLyricMode.romanization);
    EXPECT_FALSE(vertical.doubleLineLyrics);
    EXPECT_EQ(vertical.lyricAlignment, LyricAlignment::Left);
    EXPECT_EQ(vertical.idleQuoteAlignment, LyricAlignment::Left);
    EXPECT_TRUE(vertical.songInfoVisible);
    EXPECT_EQ(vertical.spectrumStyle, SpectrumStyle::Default);
    EXPECT_FALSE(vertical.spectrumColor.customized);
    EXPECT_FALSE(vertical.spectrumGradient);
    EXPECT_FALSE(vertical.spectrumBackground);

    // 切换到极简模式：控件退回内嵌、关闭背景与黑胶
    context.vertical = false;
    context.renderMode = RenderMode::Minimal;
    const auto minimal = resolveTaskbarAppearance(settings, context);
    EXPECT_EQ(minimal.hoverControlStyle, HoverControlStyle::Inline);
    EXPECT_EQ(minimal.idleQuoteBackground, IdleQuoteBackground::None);
    EXPECT_EQ(minimal.idleQuoteBackgroundScope, IdleQuoteBackgroundScope::None);
    EXPECT_EQ(minimal.albumCoverEffect, AlbumCoverEffect::Default);
    EXPECT_FALSE(minimal.spectrumBackground);
    EXPECT_FALSE(minimal.progressBackground);
    EXPECT_EQ(minimal.background, TaskbarBackground::None);

    // 限制解除后重新推导：完全恢复之前的有效外观，证明持久配置未被覆盖
    context.renderMode = RenderMode::Normal;
    context.vertical = false;
    const auto restored = resolveTaskbarAppearance(settings, context);
    EXPECT_TRUE(restored == normal);

    settings.songInfoVisible_ = false;
    context.vertical = true;
    EXPECT_FALSE(resolveTaskbarAppearance(settings, context).songInfoVisible);
}

TEST_CASE("app_settings.json_roundtrip_and_legacy_migrations") {
    AppSettings original;
    original.hasUserFont_ = true;
    original.fontFamily_ = L"Microsoft YaHei UI";
    original.fontSize_ = 15.5f;
    original.fontStyle_ = LyricFontStyle::BoldItalic;
    original.fontWeight_ = 550;
    original.embeddedAutoWidth_ = false;
    original.embeddedMaxWidth_ = 640;
    original.resourceDoubleClickLaunch_ = true;
    original.resourceLaunchApp_ = L"D:\\Apps\\player.exe";
    original.taskbarPosition_ = 1;
    original.taskbarViewMode_ = TaskbarViewMode::AppBar;
    original.appBarEdge_ = AppBarEdge::Bottom;
    original.spectrumOn_ = true;
    original.spectrumStyle_ = SpectrumStyle::Segmented;
    original.spectrumEffects_ =
        spectrumEffectBit(SpectrumEffect::Glow) | spectrumEffectBit(SpectrumEffect::Sparks);
    original.doubleLineLyricsEnabled_ = true;
    original.secondaryLyricEnabled_ = true;
    original.preferRomanization_ = true;
    original.lyricEffects_ =
        lyricEffectBit(LyricEffect::FollowLight) | lyricEffectBit(LyricEffect::WordWave);
    original.idleCustomWelcome_ = L"欢迎回来";
    original.logRetentionDays_ = 14;
    original.fullscreenRenderModeEnabled_ = true;
    original.fullscreenRenderMode_ = RenderMode::Low;
    original.fullscreenRenderModeMonitorId_ = L"\\\\.\\DISPLAY2";
    original.customLocalLyricsEnabled_ = true;
    original.qqLocalLyricsPersistOrder_ = true;
    original.customLocalLyricsPath_ = L"D:\\Music\\Lyrics";
    original.customLocalLyricsScope_ = CustomLocalLyricsScope::SelectedPlayers;
    original.customLocalLyricsPlayers_ = {
        {L"builtin:saltplayer", L"Salt Player for Windows.exe", L"", L"椒盐音乐"},
        {L"", L"foobar2000.exe", L"", L"foobar2000"},
    };
    original.aiTrackMatchEnabled_ = true;
    original.petVisible_ = true;
    original.aiTrackMatchFirstPlayers_ = {
        {L"", L"msedge.exe", L"", L"Microsoft Edge"},
    };

    const nlohmann::json dumped = original.toJson();
    AppSettings loaded;
    bool migrateLegacyLog = false;
    loaded.readJson(dumped, false, migrateLegacyLog);

    EXPECT_TRUE(loaded.hasUserFont_);
    EXPECT_EQ(loaded.fontFamily_, std::wstring(L"Microsoft YaHei UI"));
    EXPECT_NEAR(loaded.fontSize_, 15.5, 1e-4);
    EXPECT_EQ(loaded.fontStyle_, LyricFontStyle::BoldItalic);
    EXPECT_EQ(loaded.fontWeight_, 550);
    EXPECT_FALSE(loaded.embeddedAutoWidth_);
    EXPECT_EQ(loaded.embeddedMaxWidth_, 640);
    EXPECT_TRUE(loaded.resourceDoubleClickLaunch_);
    EXPECT_EQ(loaded.resourceLaunchApp_, std::wstring(L"D:\\Apps\\player.exe"));
    EXPECT_EQ(loaded.taskbarPosition_, 1);
    EXPECT_EQ(loaded.taskbarViewMode_, TaskbarViewMode::AppBar);
    EXPECT_EQ(loaded.appBarEdge_, AppBarEdge::Bottom);
    EXPECT_TRUE(loaded.spectrumOn_);
    EXPECT_EQ(loaded.spectrumStyle_, SpectrumStyle::Segmented);
    EXPECT_EQ(loaded.spectrumEffects_, original.spectrumEffects_);
    EXPECT_TRUE(loaded.doubleLineLyricsEnabled_);
    EXPECT_TRUE(loaded.secondaryLyricEnabled_);
    EXPECT_TRUE(loaded.preferRomanization_);
    EXPECT_EQ(loaded.lyricEffects_, original.lyricEffects_);
    EXPECT_EQ(loaded.idleCustomWelcome_, std::wstring(L"欢迎回来"));
    EXPECT_EQ(loaded.logRetentionDays_, 14);
    EXPECT_TRUE(loaded.petVisible_);
    EXPECT_TRUE(loaded.fullscreenRenderModeEnabled_);
    EXPECT_EQ(loaded.fullscreenRenderMode_, RenderMode::Low);
    EXPECT_EQ(loaded.fullscreenRenderModeMonitorId_, std::wstring(L"\\\\.\\DISPLAY2"));
    EXPECT_TRUE(loaded.customLocalLyricsEnabled_);
    EXPECT_TRUE(loaded.qqLocalLyricsPersistOrder_);
    EXPECT_EQ(loaded.customLocalLyricsPath_, std::wstring(L"D:\\Music\\Lyrics"));
    EXPECT_EQ(loaded.customLocalLyricsScope_, CustomLocalLyricsScope::SelectedPlayers);
    EXPECT_EQ(loaded.customLocalLyricsPlayers_.size(), 2u);
    EXPECT_EQ(loaded.customLocalLyricsPlayers_[0].sourceId, std::wstring(L"builtin:saltplayer"));
    EXPECT_EQ(loaded.customLocalLyricsPlayers_[1].processName, std::wstring(L"foobar2000.exe"));
    EXPECT_TRUE(loaded.aiTrackMatchEnabled_);
    EXPECT_EQ(loaded.aiTrackMatchFirstPlayers_.size(), 1u);
    EXPECT_EQ(loaded.aiTrackMatchFirstPlayers_[0].processName, std::wstring(L"msedge.exe"));

    // 验证旧版字段迁移、越界钳制与欢迎语规则
    nlohmann::json legacy = {
        {"taskbarImmersive", true},
        {"spectrumStyle", "background-wave"},
        {"translationEnabled", false},
        {"romanizationEnabled", true},
        {"songToastDuration", 99},
        {"logRetentionDays", -10},
        {"idleCustomWelcome", "   \t  "},
        {"idleApps", nlohmann::json::array({"C:\\app1.exe", {{"path", "C:\\app2.exe"}, {"customName", "App2"}}})},
        {"dockPetVisible", true},
    };
    AppSettings migrated;
    migrated.readJson(legacy, true, migrateLegacyLog);
    EXPECT_EQ(migrated.taskbarViewMode_, TaskbarViewMode::Immersive);
    EXPECT_EQ(migrated.spectrumStyle_, SpectrumStyle::DreamyWave);
    EXPECT_TRUE(migrated.spectrumBackground_);
    EXPECT_TRUE(migrated.secondaryLyricEnabled_);
    EXPECT_TRUE(migrated.preferRomanization_);
    EXPECT_EQ(migrated.songToastDurationSec_, 10);
    EXPECT_EQ(migrated.logRetentionDays_, 0);
    EXPECT_TRUE(migrated.idleCustomWelcome_.empty());
    EXPECT_TRUE(migrated.tickTickEnabled_);
    EXPECT_EQ(migrated.idleApps_.size(), 2u);
    EXPECT_EQ(migrated.idleApps_[0].path, std::wstring(L"C:\\app1.exe"));
    EXPECT_EQ(migrated.idleApps_[1].customName, std::wstring(L"App2"));
    EXPECT_FALSE(migrated.fullscreenRenderModeEnabled_);
    EXPECT_EQ(migrated.fullscreenRenderMode_, RenderMode::Stopped);
    EXPECT_EQ(migrated.fullscreenRenderModeMonitorId_, std::wstring(L"all"));
    // 旧版键 dockPetVisible 迁移到 petVisible；两键皆无时按本分支偏好默认关闭。
    EXPECT_TRUE(migrated.petVisible_);
    EXPECT_FALSE(AppSettings{}.petVisible_);
}

TEST_CASE("app_settings.font_weight_defaults_and_legacy_migration") {
    // 新配置缺省时落到常规 400，不应改变既有默认外观。
    AppSettings fresh;
    EXPECT_EQ(fresh.fontWeight_, kDefaultFontWeight);

    bool migrateLegacyLog = false;
    nlohmann::json legacyBold = {{"fontStyle", "bold"}};
    AppSettings boldSettings;
    boldSettings.readJson(legacyBold, false, migrateLegacyLog);
    EXPECT_EQ(boldSettings.fontWeight_, 700);
    EXPECT_EQ(boldSettings.fontStyle_, LyricFontStyle::Bold);

    nlohmann::json legacyItalic = {{"fontStyle", "italic"}};
    AppSettings italicSettings;
    italicSettings.readJson(legacyItalic, false, migrateLegacyLog);
    EXPECT_EQ(italicSettings.fontWeight_, kDefaultFontWeight);
    EXPECT_EQ(italicSettings.fontStyle_, LyricFontStyle::Italic);

    // 显式字重优先于样式位推导，并钳制到 100-900。
    nlohmann::json explicitWeight = {{"fontStyle", "bold"}, {"fontWeight", 250}};
    AppSettings weighted;
    weighted.readJson(explicitWeight, false, migrateLegacyLog);
    EXPECT_EQ(weighted.fontWeight_, 250);

    nlohmann::json clamped = {{"fontWeight", 5000}};
    AppSettings clampedSettings;
    clampedSettings.readJson(clamped, false, migrateLegacyLog);
    EXPECT_EQ(clampedSettings.fontWeight_, kMaximumFontWeight);

    // 整体平移保留标题相对正文的强调。
    EXPECT_EQ(shiftFontWeight(600, 400), 600);
    EXPECT_EQ(shiftFontWeight(600, 300), 500);
    EXPECT_EQ(shiftFontWeight(400, 900), 900);
    EXPECT_EQ(shiftFontWeight(900, 900), kMaximumFontWeight);
}

TEST_CASE("settings_store.atomic_save_and_error_statuses") {
    const auto tempDir =
        std::filesystem::temp_directory_path() / "qqmusic_lyric_logic_tests_store";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);
    const auto filePath = tempDir / "settings.json";

    const auto missing = settings_store::load(filePath);
    EXPECT_EQ(missing.status, settings_store::LoadStatus::Missing);

    nlohmann::json doc = {{"spectrum", true}, {"fontSize", 16}};
    settings_store::save(filePath, doc);
    const auto loaded = settings_store::load(filePath);
    EXPECT_EQ(loaded.status, settings_store::LoadStatus::Loaded);
    EXPECT_TRUE(loaded.document.value("spectrum", false));
    EXPECT_EQ(loaded.document.value("fontSize", 0), 16);

    {
        std::ofstream corrupt(filePath, std::ios::binary | std::ios::trunc);
        corrupt << "{not valid json";
    }
    const auto parseErr = settings_store::load(filePath);
    EXPECT_EQ(parseErr.status, settings_store::LoadStatus::ParseError);

    std::filesystem::remove_all(tempDir, ec);
}

TEST_CASE("app_settings.per_monitor_profiles_and_appearance_override") {
    // 1. 旧配置未写入 monitorTaskbarSettings 时，按 taskbarMonitorId_ 推导各屏默认启用态
    AppSettings legacyPrimaryOnly;
    legacyPrimaryOnly.taskbarViewMode_ = TaskbarViewMode::Immersive;
    legacyPrimaryOnly.immersiveBackgroundBlur_ = 72;
    legacyPrimaryOnly.taskbarMonitorId_.clear();
    EXPECT_TRUE(legacyPrimaryOnly.monitorTaskbarSettingsFor(L"\\\\.\\DISPLAY1", true).enabled);
    EXPECT_FALSE(legacyPrimaryOnly.monitorTaskbarSettingsFor(L"\\\\.\\DISPLAY2", false).enabled);

    AppSettings legacyAll = legacyPrimaryOnly;
    legacyAll.taskbarMonitorId_ = L"all";
    EXPECT_TRUE(legacyAll.monitorTaskbarSettingsFor(L"\\\\.\\DISPLAY1", true).enabled);
    EXPECT_TRUE(legacyAll.monitorTaskbarSettingsFor(L"\\\\.\\DISPLAY2", false).enabled);

    // 2. 每显示器独立配置写入、读取与边界校验
    AppSettings multi;
    auto& disp1 = multi.ensureMonitorTaskbarSettings(L"\\\\.\\DISPLAY1", true);
    disp1.enabled = true;
    disp1.viewMode = TaskbarViewMode::Embedded;
    disp1.setAnchor(TaskbarAnchorSpec::relative(0.35, TaskbarAnchorEdge::Start));
    disp1.embeddedResourceMonitor = true;
    disp1.dockResourceLabelStyle = ResourceLabelStyle::Icon;
    disp1.dockResourcePlacement = ResourcePlacement::Start;
    disp1.dockResourceGpuUsage = true;
    disp1.embeddedWidthPercent = 150;
    disp1.embeddedVerticalLengthPercent = 80;
    multi.syncLegacyTaskbarFieldsFromMonitor(disp1);

    auto& disp2 = multi.ensureMonitorTaskbarSettings(L"\\\\.\\DISPLAY2", false);
    disp2.enabled = true;
    disp2.viewMode = TaskbarViewMode::AppBar;
    disp2.appBarEdge = AppBarEdge::Bottom;
    disp2.dockBackgroundAdjustment = 1;
    disp2.dockBackgroundBlur = 55;
    disp2.dockResourceCpuUsage = false;
    disp2.dockResourceMemoryUsage = false;
    disp2.dockResourceDownload = false;
    disp2.dockResourceCpuFrequency = true;
    disp2.dockResourceLabelStyle = ResourceLabelStyle::Hidden;
    disp2.embeddedWidthPercent = 999;
    disp2.embeddedVerticalLengthPercent = 1;

    const nlohmann::json serialized = multi.toJson();
    AppSettings loaded;
    bool migrateLog = false;
    loaded.readJson(serialized, false, migrateLog);
    EXPECT_EQ(loaded.monitorTaskbarSettings_.size(), 2u);

    const auto loadedDisp1 = loaded.monitorTaskbarSettingsFor(L"\\\\.\\DISPLAY1", true);
    EXPECT_TRUE(loadedDisp1.enabled);
    EXPECT_EQ(loadedDisp1.viewMode, TaskbarViewMode::Embedded);
    EXPECT_EQ(loadedDisp1.taskbarPosition, 2);
    EXPECT_TRUE(loadedDisp1.embeddedResourceMonitor);
    EXPECT_EQ(loadedDisp1.dockResourceLabelStyle, ResourceLabelStyle::Icon);
    EXPECT_EQ(loadedDisp1.dockResourcePlacement, ResourcePlacement::Start);
    EXPECT_TRUE(loadedDisp1.dockResourceCpuUsage);
    EXPECT_TRUE(loadedDisp1.dockResourceMemoryUsage);
    EXPECT_TRUE(loadedDisp1.dockResourceGpuUsage);
    EXPECT_EQ(loadedDisp1.embeddedWidthPercent, 150);
    EXPECT_EQ(loadedDisp1.embeddedVerticalLengthPercent, 80);

    const auto loadedDisp2 = loaded.monitorTaskbarSettingsFor(L"\\\\.\\DISPLAY2", false);
    EXPECT_TRUE(loadedDisp2.enabled);
    EXPECT_EQ(loadedDisp2.viewMode, TaskbarViewMode::AppBar);
    EXPECT_EQ(loadedDisp2.appBarEdge, AppBarEdge::Bottom);
    EXPECT_EQ(loadedDisp2.dockBackgroundAdjustment, 1);
    EXPECT_EQ(loadedDisp2.dockBackgroundBlur, 55);
    EXPECT_FALSE(loadedDisp2.dockResourceCpuUsage);
    EXPECT_FALSE(loadedDisp2.dockResourceMemoryUsage);
    EXPECT_FALSE(loadedDisp2.dockResourceDownload);
    EXPECT_TRUE(loadedDisp2.dockResourceCpuFrequency);
    EXPECT_EQ(loadedDisp2.dockResourceLabelStyle, ResourceLabelStyle::Hidden);
    // 越界值读取时收敛到允许范围
    EXPECT_EQ(loadedDisp2.embeddedWidthPercent, kEmbeddedWidthPercentMax);
    EXPECT_EQ(loadedDisp2.embeddedVerticalLengthPercent, kEmbeddedVerticalLengthPercentMin);

    // 3. resolveTaskbarAppearance 按显示器独立覆盖背景与资源监视
    AppearanceContext ctx1;
    ctx1.monitorSettings = &loadedDisp1;
    const auto app1 = resolveTaskbarAppearance(loaded, ctx1);
    EXPECT_TRUE(app1.dockResourceVisibility.embeddedEnabled);
    EXPECT_TRUE(app1.dockResourceVisibility.cpuUsage);
    EXPECT_TRUE(app1.dockResourceVisibility.memoryUsage);
    EXPECT_TRUE(app1.dockResourceVisibility.hasAnyMetric());
    EXPECT_EQ(app1.dockResourceVisibility.placement, ResourcePlacement::Start);
    EXPECT_TRUE(app1.dockResourceVisibility.gpuUsage);
    EXPECT_EQ(app1.embeddedWidthPercent, 150);
    EXPECT_EQ(app1.embeddedVerticalLengthPercent, 80);
    EXPECT_EQ(resolveTaskbarAppearance(loaded, AppearanceContext{}).embeddedWidthPercent,
              kEmbeddedLengthPercentDefault);

    AppearanceContext ctx2;
    ctx2.monitorSettings = &loadedDisp2;
    const auto app2 = resolveTaskbarAppearance(loaded, ctx2);
    EXPECT_EQ(app2.dockBackgroundAdjustment, 1);
    EXPECT_EQ(app2.dockBackgroundBlur, 55);
    EXPECT_FALSE(app2.dockResourceVisibility.cpuUsage);
    EXPECT_FALSE(app2.dockResourceVisibility.memoryUsage);
    EXPECT_FALSE(app2.dockResourceVisibility.download);
    EXPECT_TRUE(app2.dockResourceVisibility.cpuFrequency);
    EXPECT_TRUE(app2.dockResourceVisibility.hasAnyMetric());

    // 全部 8 项监控指标关闭时，hasAnyMetric 返回 false
    DockResourceVisibility emptyMetrics{};
    emptyMetrics.embeddedEnabled = true;
    emptyMetrics.cpuUsage = false;
    emptyMetrics.memoryUsage = false;
    emptyMetrics.download = false;
    emptyMetrics.upload = false;
    emptyMetrics.gpuUsage = false;
    emptyMetrics.cpuFrequency = false;
    emptyMetrics.diskUsage = false;
    emptyMetrics.batteryUsage = false;
    EXPECT_FALSE(emptyMetrics.hasAnyMetric());
    emptyMetrics.batteryUsage = true;
    EXPECT_TRUE(emptyMetrics.hasAnyMetric());
}

TEST_CASE("dock_resource_order.reorder_persist_and_invalid_fallback") {
    const int cpu = static_cast<int>(DockResourceMetric::Cpu);
    const int memory = static_cast<int>(DockResourceMetric::Memory);
    const int upload = static_cast<int>(DockResourceMetric::Upload);
    const int download = static_cast<int>(DockResourceMetric::Download);
    const int frequency = static_cast<int>(DockResourceMetric::CpuFrequency);
    const int gpu = static_cast<int>(DockResourceMetric::Gpu);
    const int disk = static_cast<int>(DockResourceMetric::Disk);
    const int battery = static_cast<int>(DockResourceMetric::Battery);

    DockResourceOrder order = defaultDockResourceOrder();
    EXPECT_TRUE(isValidDockResourceOrder(order));
    EXPECT_EQ(order, (DockResourceOrder{cpu, memory, upload, download, gpu, frequency, disk,
                                        battery}));
    // 拖到首位
    order = movedDockResourceOrder(order, download, 0);
    EXPECT_EQ(order, (DockResourceOrder{download, cpu, memory, upload, gpu, frequency, disk,
                                        battery}));
    // 拖到末位
    order = movedDockResourceOrder(order, cpu, 5);
    EXPECT_EQ(order, (DockResourceOrder{download, memory, upload, gpu, frequency, cpu, disk,
                                        battery}));
    // 向后拖（当前位置小于目标位）
    order = movedDockResourceOrder(order, memory, 4);
    EXPECT_EQ(order, (DockResourceOrder{download, upload, gpu, frequency, memory, cpu, disk,
                                        battery}));
    // 向前拖（当前位置大于目标位）
    order = movedDockResourceOrder(order, frequency, 0);
    EXPECT_EQ(order, (DockResourceOrder{frequency, download, upload, gpu, memory, cpu, disk,
                                        battery}));
    EXPECT_TRUE(isValidDockResourceOrder(order));
    // 落在原位不动
    EXPECT_EQ(movedDockResourceOrder(order, frequency, 0), order);
    // 越界目标位收敛到末位
    EXPECT_EQ(movedDockResourceOrder(defaultDockResourceOrder(), cpu, 99),
              (DockResourceOrder{memory, upload, download, gpu, frequency, disk, battery, cpu}));
    EXPECT_EQ(movedDockResourceOrder(defaultDockResourceOrder(), cpu, -3),
              defaultDockResourceOrder());

    DockResourceOrder invalid{0, 0, 1, 2, 3, 4, 5, 6};
    EXPECT_FALSE(isValidDockResourceOrder(invalid));
    EXPECT_EQ(movedDockResourceOrder(invalid, cpu, 2), defaultDockResourceOrder());

    AppSettings settings;
    settings.dockResourceOrder_ = order;
    const auto profile = settings.defaultMonitorTaskbarSettings(L"ORDER-DISPLAY", true);
    EXPECT_EQ(profile.dockResourceOrder, order);
    auto& monitor = settings.ensureMonitorTaskbarSettings(L"ORDER-DISPLAY", true);
    monitor.dockResourceOrder = movedDockResourceOrder(order, download, 0);

    bool migrateLog = false;
    const nlohmann::json dumped = settings.toJson();
    AppSettings loaded;
    loaded.readJson(dumped, false, migrateLog);
    EXPECT_EQ(loaded.dockResourceOrder_, order);
    EXPECT_EQ(loaded.monitorTaskbarSettingsFor(L"ORDER-DISPLAY", true).dockResourceOrder,
              monitor.dockResourceOrder);

    nlohmann::json legacy = dumped;
    legacy.erase("dockResourceOrder");
    AppSettings withoutOrder;
    withoutOrder.readJson(legacy, false, migrateLog);
    EXPECT_EQ(withoutOrder.dockResourceOrder_, defaultDockResourceOrder());

    nlohmann::json corrupted = dumped;
    corrupted["dockResourceOrder"] = nlohmann::json::array({0, 0, 1, 2, 3, 4});
    AppSettings fallback;
    fallback.readJson(corrupted, false, migrateLog);
    EXPECT_EQ(fallback.dockResourceOrder_, defaultDockResourceOrder());
    EXPECT_EQ(fallback.monitorTaskbarSettingsFor(L"ORDER-DISPLAY", true).dockResourceOrder,
              monitor.dockResourceOrder);
}

TEST_CASE("app_settings.update_check_state_persistence_and_sanitization") {
    AppSettings original;
    original.autoCheckOnStartup_ = false;
    original.useGiteeUpdateSource_ = true;
    original.useSystemUpdateNotification_ = true;
    original.updateLastCheckUnixSec_ = 1796377757;
    original.updateGithubEtag_ = "W/\"gh-2250\"";
    original.updateGithubEtagVersion_ = L"2.25.0";
    original.updateGiteeEtag_ = "\"gt-2250\"";
    original.updateGiteeEtagVersion_ = L"2.25.0";
    original.skippedUpdateVersion_ = L"2.25.0";

    const nlohmann::json serialized = original.toJson();
    AppSettings loaded;
    bool migrateLog = false;
    loaded.readJson(serialized, false, migrateLog);
    EXPECT_FALSE(loaded.autoCheckOnStartup_);
    EXPECT_TRUE(loaded.useGiteeUpdateSource_);
    EXPECT_TRUE(loaded.useSystemUpdateNotification_);
    EXPECT_EQ(loaded.updateLastCheckUnixSec_, 1796377757);
    EXPECT_EQ(loaded.updateGithubEtag_, std::string("W/\"gh-2250\""));
    EXPECT_EQ(loaded.updateGithubEtagVersion_, std::wstring(L"2.25.0"));
    EXPECT_EQ(loaded.updateGiteeEtag_, std::string("\"gt-2250\""));
    EXPECT_EQ(loaded.updateGiteeEtagVersion_, std::wstring(L"2.25.0"));
    EXPECT_EQ(loaded.skippedUpdateVersion_, std::wstring(L"2.25.0"));

    nlohmann::json dirty = serialized;
    dirty["updateNotifyStyle"] = "unknown";
    dirty["updateLastCheckTime"] = -42;
    dirty["updateGithubEtag"] = std::string(300, 'a');
    AppSettings sanitized;
    sanitized.readJson(dirty, false, migrateLog);
    EXPECT_FALSE(sanitized.useSystemUpdateNotification_);
    EXPECT_EQ(sanitized.updateLastCheckUnixSec_, 0);
    EXPECT_TRUE(sanitized.updateGithubEtag_.empty());
}

TEST_CASE("taskbar_appearance.ai_easter_eggs_gating_and_retired_bit") {
    AppSettings original;
    EXPECT_FALSE(original.aiEasterEggsEnabled_);
    original.aiEasterEggsEnabled_ = true;
    original.lyricEffects_ = lyricEffectBit(LyricEffect::FollowLight);

    nlohmann::json serialized = original.toJson();
    serialized["lyricEffects"] =
        lyricEffectBit(LyricEffect::FollowLight) | lyricEffectBit(LyricEffect::RetiredEasterEggs);
    AppSettings loaded;
    bool migrateLog = false;
    loaded.readJson(serialized, false, migrateLog);
    EXPECT_TRUE(loaded.aiEasterEggsEnabled_);
    EXPECT_EQ(loaded.lyricEffects_, lyricEffectBit(LyricEffect::FollowLight));

    MonitorTaskbarSettings monitor;
    monitor.viewMode = TaskbarViewMode::Embedded;
    AppearanceContext context;
    context.monitorSettings = &monitor;
    context.festival = LyricEggFestival::MidAutumn;

    loaded.aiServiceEnabled_ = true;
    const auto enabled = resolveTaskbarAppearance(loaded, context);
    EXPECT_TRUE(enabled.lyricEasterEggs);
    EXPECT_EQ(enabled.lyricEggFestival, LyricEggFestival::MidAutumn);

    // 关闭 AI 总开关后有效外观立即停用彩蛋与节日外观，但保留子开关偏好
    loaded.aiServiceEnabled_ = false;
    const auto serviceOff = resolveTaskbarAppearance(loaded, context);
    EXPECT_FALSE(serviceOff.lyricEasterEggs);
    EXPECT_EQ(serviceOff.lyricEggFestival, LyricEggFestival::None);
    EXPECT_TRUE(loaded.aiEasterEggsEnabled_);

    // 恢复总开关后，悬浮胶囊仍临时停用彩蛋；切回透明歌词条后自动恢复
    loaded.aiServiceEnabled_ = true;
    monitor.viewMode = TaskbarViewMode::Floating;
    monitor.floating.style = FloatingStyle::Capsule;
    const auto capsule = resolveTaskbarAppearance(loaded, context);
    EXPECT_FALSE(capsule.lyricEasterEggs);
    EXPECT_EQ(capsule.lyricEggFestival, LyricEggFestival::None);

    monitor.floating.style = FloatingStyle::LyricBar;
    const auto lyricBar = resolveTaskbarAppearance(loaded, context);
    EXPECT_TRUE(lyricBar.lyricEasterEggs);
    EXPECT_EQ(lyricBar.lyricEggFestival, LyricEggFestival::MidAutumn);
}

TEST_CASE("holiday_festival.continuous_holiday_resolution") {
    const int holiday = static_cast<int>(IdleDayType::Holiday);
    const int workday = static_cast<int>(IdleDayType::Workday);
    const std::vector<HolidayDayInfo> days = {
        {"2026-02-15", workday, L""},
        {"2026-02-16", holiday, L"除夕"},
        {"2026-02-17", holiday, L""},
        {"2026-02-18", holiday, L"春节假期"},
        {"2026-02-19", workday, L""},
        {"2026-09-25", holiday, L""},
        {"2026-09-26", holiday, L"中秋节"},
    };
    EXPECT_EQ(holiday_festival::festivalOn(days, "2026-02-15"), LyricEggFestival::None);
    EXPECT_EQ(holiday_festival::festivalOn(days, "2026-02-16"), LyricEggFestival::SpringFestival);
    EXPECT_EQ(holiday_festival::festivalOn(days, "2026-02-17"), LyricEggFestival::SpringFestival);
    EXPECT_EQ(holiday_festival::festivalOn(days, "2026-09-25"), LyricEggFestival::MidAutumn);
    EXPECT_EQ(holiday_festival::festivalOn(days, "2026-10-01"), LyricEggFestival::None);
}

TEST_CASE("app_settings.floating_card_background_modes_and_legacy_migration") {
    AppSettings settings;
    settings.floatingCardBackground_ = MediaPopupBackground::MicaAlt;
    const nlohmann::json dumped = settings.toJson();
    EXPECT_TRUE(dumped["floatingCardBackground"].is_string());
    EXPECT_EQ(dumped["floatingCardBackground"].get<std::string>(), std::string("micaAlt"));

    bool migrateLog = false;
    AppSettings loaded;
    loaded.readJson(dumped, false, migrateLog);
    EXPECT_EQ(loaded.floatingCardBackground_, MediaPopupBackground::MicaAlt);

    for (const auto& [value, mode] : {
             std::pair{"solid", MediaPopupBackground::Solid},
             std::pair{"mica", MediaPopupBackground::Mica},
             std::pair{"micaAlt", MediaPopupBackground::MicaAlt},
             std::pair{"acrylic", MediaPopupBackground::Acrylic},
             std::pair{"albumGlow", MediaPopupBackground::AlbumGlow},
         }) {
        nlohmann::json json = dumped;
        json["floatingCardBackground"] = value;
        AppSettings parsed;
        parsed.readJson(json, false, migrateLog);
        EXPECT_EQ(parsed.floatingCardBackground_, mode);
        EXPECT_EQ(parsed.toJson()["floatingCardBackground"].get<std::string>(),
                  std::string(value));
    }

    // 旧版磨砂玻璃配置迁移为亚克力（含旧键 mediaPopupBackground / idleCardBackground）。
    nlohmann::json legacy = {{"floatingCardBackground", "frosted"}};
    AppSettings legacyLoaded;
    legacyLoaded.readJson(legacy, false, migrateLog);
    EXPECT_EQ(legacyLoaded.floatingCardBackground_, MediaPopupBackground::Acrylic);
    nlohmann::json legacyKey = {{"mediaPopupBackground", "frosted"}};
    AppSettings legacyKeyLoaded;
    legacyKeyLoaded.readJson(legacyKey, false, migrateLog);
    EXPECT_EQ(legacyKeyLoaded.floatingCardBackground_, MediaPopupBackground::Acrylic);
    nlohmann::json legacyIdleKey = {{"idleCardBackground", "frosted"}};
    AppSettings legacyIdleLoaded;
    legacyIdleLoaded.readJson(legacyIdleKey, false, migrateLog);
    EXPECT_EQ(legacyIdleLoaded.floatingCardBackground_, MediaPopupBackground::Acrylic);
}

TEST_CASE("app_settings.cache_limits_round_trip_and_clamp") {
    AppSettings defaults;
    EXPECT_EQ(defaults.mediaCacheLimitMb_, 100);
    EXPECT_EQ(defaults.aiCacheLimitMb_, 50);

    defaults.mediaCacheLimitMb_ = 200;
    defaults.aiCacheLimitMb_ = 0;
    const nlohmann::json serialized = defaults.toJson();

    AppSettings loaded;
    bool migrateLog = false;
    loaded.readJson(serialized, false, migrateLog);
    EXPECT_EQ(loaded.mediaCacheLimitMb_, 200);
    EXPECT_EQ(loaded.aiCacheLimitMb_, 0);

    nlohmann::json outOfRange = serialized;
    outOfRange["mediaCacheLimitMb"] = 3;
    outOfRange["aiCacheLimitMb"] = 99999;
    AppSettings clamped;
    clamped.readJson(outOfRange, false, migrateLog);
    EXPECT_EQ(clamped.mediaCacheLimitMb_, 10);
    EXPECT_EQ(clamped.aiCacheLimitMb_, 4096);
}

TEST_CASE("interlude_indicator.style_persistence_rules_and_audio_envelope") {
    AppSettings settings;
    EXPECT_FALSE(settings.interludeIndicator_);
    EXPECT_EQ(settings.interludeIndicatorStyle_, InterludeIndicatorStyle::Dots);
    EXPECT_FALSE(display_rules::interludeAudioRequested(settings, RenderMode::Normal));

    settings.interludeIndicator_ = true;
    settings.interludeIndicatorStyle_ = InterludeIndicatorStyle::AudioPulse;
    EXPECT_TRUE(display_rules::interludeAudioRequested(settings, RenderMode::Normal));
    EXPECT_FALSE(display_rules::interludeAudioRequested(settings, RenderMode::Low));
    EXPECT_FALSE(display_rules::interludeAudioRequested(settings, RenderMode::Minimal));
    EXPECT_FALSE(display_rules::interludeAudioRequested(settings, RenderMode::Stopped));

    const nlohmann::json serialized = settings.toJson();
    EXPECT_EQ(serialized.at("interludeIndicatorStyle"), "audioPulse");

    AppSettings loaded;
    bool migrateLog = false;
    loaded.readJson(serialized, false, migrateLog);
    EXPECT_TRUE(loaded.interludeIndicator_);
    EXPECT_EQ(loaded.interludeIndicatorStyle_, InterludeIndicatorStyle::AudioPulse);

    nlohmann::json unknownStyle = serialized;
    unknownStyle["interludeIndicatorStyle"] = "unknown";
    AppSettings fallback;
    fallback.readJson(unknownStyle, false, migrateLog);
    EXPECT_EQ(fallback.interludeIndicatorStyle_, InterludeIndicatorStyle::Dots);

    // 极简模式临时关闭指示器显示，同时保留已选样式偏好并在恢复后沿用。
    AppearanceContext minimalCtx;
    minimalCtx.renderMode = RenderMode::Minimal;
    const auto minimalAppearance = resolveTaskbarAppearance(loaded, minimalCtx);
    EXPECT_FALSE(minimalAppearance.interludeIndicator);
    EXPECT_EQ(minimalAppearance.interludeIndicatorStyle, InterludeIndicatorStyle::AudioPulse);

    AppearanceContext normalCtx;
    normalCtx.renderMode = RenderMode::Normal;
    const auto normalAppearance = resolveTaskbarAppearance(loaded, normalCtx);
    EXPECT_TRUE(normalAppearance.interludeIndicator);
    EXPECT_EQ(normalAppearance.interludeIndicatorStyle, InterludeIndicatorStyle::AudioPulse);

    // 长前奏状态精确输出剩余时间，方便倒计时微光细条做临近开口提示。
    std::vector<LyricLine> lines(1);
    lines[0].ms = 10000;
    lines[0].text = L"第一句";
    const auto st = taskbar_detail::evaluateInterlude({
        .enabled = true,
        .animations = true,
        .minimal = false,
        .playing = true,
        .scene = DisplayScene::Lyrics,
        .lines = lines,
        .currentLine = -1,
        .positionMs = 8850,
        .showsTrackInfoBeforeLyrics = true,
    });
    EXPECT_TRUE(st.active);
    EXPECT_TRUE(st.isPrelude);
    EXPECT_EQ(st.remainingMs, 1000);

    // 音频包络：有信号时上升并标记 presence，无信号时平滑回落，暂停时冻结。
    taskbar_detail::InterludeAudioEnvelope env;
    const std::array<float, 12> activeBands{0.9f, 0.7f, 0.5f, 0.4f, 0.3f, 0.3f,
                                            0.2f, 0.2f, 0.1f, 0.1f, 0.05f, 0.05f};
    env.update(activeBands, 1000, true, true);
    env.update(activeBands, 1060, true, true);
    EXPECT_TRUE(env.levels()[0] > 0.3f);
    EXPECT_TRUE(env.signalPresence() > 0.2f);

    const float frozenLevel = env.levels()[0];
    const float frozenPresence = env.signalPresence();
    env.update({}, 1200, false, false);
    EXPECT_EQ(env.levels()[0], frozenLevel);
    EXPECT_EQ(env.signalPresence(), frozenPresence);

    for (uint64_t t = 1300; t <= 2500; t += 100)
        env.update({}, t, true, false);
    EXPECT_TRUE(env.levels()[0] < 0.05f);
    EXPECT_TRUE(env.signalPresence() < 0.15f);
}
