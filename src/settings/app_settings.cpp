#include "settings/app_settings.h"
#include "ui/fluent_theme.h"
#include "ui/spectrum_effects.h"
#include "ui/lyric_effects.h"
#include "logging/runtime_logger.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <cwctype>
#include <utility>

namespace {
constexpr size_t kIdleCustomWelcomeMaxLen = 20;
std::string utf8Of(const std::wstring& w) {
    if (w.empty())
        return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring wideOf(const std::string& s) {
    if (s.empty())
        return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

DockResourceOrder dockResourceOrderFromJson(const nlohmann::json& j, const char* key,
                                             DockResourceOrder fallback) {
    if (!j.contains(key) || !j[key].is_array() || j[key].size() != kDockResourceMetricCount)
        return fallback;
    DockResourceOrder order{};
    for (size_t i = 0; i < kDockResourceMetricCount; ++i) {
        if (!j[key][i].is_number_integer())
            return fallback;
        order[i] = j[key][i].get<int>();
    }
    return isValidDockResourceOrder(order) ? order : fallback;
}

nlohmann::json dockResourceOrderToJson(const DockResourceOrder& order) {
    nlohmann::json result = nlohmann::json::array();
    for (int metric : order)
        result.push_back(metric);
    return result;
}

COLORREF defaultFloatingCardBackgroundColor() {
    return fluent::isDarkMode(fluent::ThemeTarget::Window) ? RGB(0, 0, 0) : RGB(255, 255, 255);
}

LyricFontStyle fontStyleOf(const std::string& value) {
    if (value == "bold")
        return LyricFontStyle::Bold;
    if (value == "italic")
        return LyricFontStyle::Italic;
    if (value == "boldItalic")
        return LyricFontStyle::BoldItalic;
    return LyricFontStyle::Normal;
}

const char* fontStyleName(LyricFontStyle style) {
    switch (style) {
    case LyricFontStyle::Bold:
        return "bold";
    case LyricFontStyle::Italic:
        return "italic";
    case LyricFontStyle::BoldItalic:
        return "boldItalic";
    default:
        return "normal";
    }
}

SpectrumStyle spectrumStyleFromConfig(const std::string& value) {
    if (value == "segmented")
        return SpectrumStyle::Segmented;
    if (value == "bottom-band")
        return SpectrumStyle::BottomBand;
    if (value == "bars" || value == "rounded-bars") {
        return SpectrumStyle::Bars;
    }
    if (value == "dreamy-wave") {
        return SpectrumStyle::DreamyWave;
    }
    if (value == "background-wave") {
        // 旧版本的背景波浪是“梦幻波浪 + 背景开关”的组合。
        return SpectrumStyle::DreamyWave;
    }
    return SpectrumStyle::Default;
}

const char* spectrumStyleConfigName(SpectrumStyle style) {
    switch (style) {
    case SpectrumStyle::Bars:
        return "bars";
    case SpectrumStyle::DreamyWave:
        return "dreamy-wave";
    case SpectrumStyle::Segmented:
        return "segmented";
    case SpectrumStyle::BottomBand:
        return "bottom-band";
    case SpectrumStyle::Default:
    default:
        return "default";
    }
}

IdleQuoteBackground idleQuoteBackgroundFromConfig(const std::string& value) {
    if (value == "leaves")
        return IdleQuoteBackground::FallingLeaves;
    if (value == "stars")
        return IdleQuoteBackground::TwinklingStars;
    if (value == "binary")
        return IdleQuoteBackground::BinaryRain;
    if (value == "particles")
        return IdleQuoteBackground::FloatingParticles;
    return IdleQuoteBackground::None;
}

const char* idleQuoteBackgroundConfigName(IdleQuoteBackground background) {
    switch (background) {
    case IdleQuoteBackground::FallingLeaves:
        return "leaves";
    case IdleQuoteBackground::TwinklingStars:
        return "stars";
    case IdleQuoteBackground::BinaryRain:
        return "binary";
    case IdleQuoteBackground::FloatingParticles:
        return "particles";
    case IdleQuoteBackground::None:
    default:
        return "none";
    }
}

IdleQuoteBackgroundScope idleQuoteBackgroundScopeFromConfig(const std::string& value) {
    if (value == "none")
        return IdleQuoteBackgroundScope::None;
    if (value == "lyrics")
        return IdleQuoteBackgroundScope::Lyrics;
    if (value == "all")
        return IdleQuoteBackgroundScope::All;
    return IdleQuoteBackgroundScope::DailyQuote;
}

const char* idleQuoteBackgroundScopeConfigName(IdleQuoteBackgroundScope scope) {
    switch (scope) {
    case IdleQuoteBackgroundScope::None:
        return "none";
    case IdleQuoteBackgroundScope::Lyrics:
        return "lyrics";
    case IdleQuoteBackgroundScope::All:
        return "all";
    case IdleQuoteBackgroundScope::DailyQuote:
    default:
        return "daily-quote";
    }
}

const char* idleQuoteSourceConfigName(IdleQuoteSource source) {
    return source == IdleQuoteSource::Jinrishici ? "jinrishici"
           : source == IdleQuoteSource::Netease  ? "netease"
                                                 : "hitokoto";
}

IdleQuoteSource idleQuoteSourceFromConfig(const std::string& value) {
    return value == "jinrishici" ? IdleQuoteSource::Jinrishici
           : value == "netease"  ? IdleQuoteSource::Netease
                                 : IdleQuoteSource::Hitokoto;
}

std::wstring normalizeIdleCustomWelcome(std::wstring text) {
    if (text.size() > kIdleCustomWelcomeMaxLen)
        text.resize(kIdleCustomWelcomeMaxLen);
    const bool allSpace =
        std::all_of(text.begin(), text.end(), [](wchar_t c) { return iswspace(c) != 0; });
    if (allSpace)
        text.clear();
    return text;
}

const char* idleQuoteIntervalConfigName(IdleQuoteRefreshInterval interval) {
    switch (interval) {
    case IdleQuoteRefreshInterval::HalfDay:
        return "half-day";
    case IdleQuoteRefreshInterval::Hourly:
        return "hourly";
    case IdleQuoteRefreshInterval::Daily:
    default:
        return "daily";
    }
}

IdleQuoteRefreshInterval idleQuoteIntervalFromConfig(const std::string& value) {
    if (value == "half-day")
        return IdleQuoteRefreshInterval::HalfDay;
    if (value == "hourly")
        return IdleQuoteRefreshInterval::Hourly;
    return IdleQuoteRefreshInterval::Daily;
}

fluent::ThemeMode themeModeFromConfig(const std::string& value, fluent::ThemeMode fallback) {
    if (value == "system")
        return fluent::ThemeMode::FollowSystem;
    if (value == "app")
        return fluent::ThemeMode::FollowApp;
    if (value == "light")
        return fluent::ThemeMode::Light;
    if (value == "dark")
        return fluent::ThemeMode::Dark;
    return fallback;
}

const char* themeModeConfigName(fluent::ThemeMode mode) {
    switch (mode) {
    case fluent::ThemeMode::FollowApp:
        return "app";
    case fluent::ThemeMode::Light:
        return "light";
    case fluent::ThemeMode::Dark:
        return "dark";
    case fluent::ThemeMode::FollowSystem:
    default:
        return "system";
    }
}

RenderMode fullscreenRenderModeFromConfig(const std::string& value) {
    if (value == "low")
        return RenderMode::Low;
    if (value == "minimal")
        return RenderMode::Minimal;
    return RenderMode::Stopped;
}

const char* fullscreenRenderModeConfigName(RenderMode mode) {
    switch (mode) {
    case RenderMode::Low:
        return "low";
    case RenderMode::Minimal:
        return "minimal";
    case RenderMode::Stopped:
    default:
        return "stopped";
    }
}
} // namespace

TaskbarAnchorSpec MonitorTaskbarSettings::anchor() const {
    if (taskbarPosition == 1)
        return TaskbarAnchorSpec::outerStart();
    if (taskbarPosition == 2)
        return TaskbarAnchorSpec::relative(taskbarAnchorRatio, taskbarAnchorEdge);
    return TaskbarAnchorSpec::outerEnd();
}

void MonitorTaskbarSettings::setAnchor(const TaskbarAnchorSpec& value) {
    const int mode = std::clamp(value.mode, 0, 2);
    taskbarPosition = mode;
    if (mode == 0) {
        taskbarAnchorRatio = 1.0;
        taskbarAnchorEdge = TaskbarAnchorEdge::End;
        return;
    }
    if (mode == 1) {
        taskbarAnchorRatio = 0.0;
        taskbarAnchorEdge = TaskbarAnchorEdge::Start;
        return;
    }
    const double finiteRatio = std::isfinite(value.ratio) ? value.ratio : 0.0;
    const double clamped = std::clamp(finiteRatio, 0.0, 1.0);
    taskbarAnchorRatio = std::round(clamped * 10000.0) / 10000.0;
    taskbarAnchorEdge =
        value.edge == TaskbarAnchorEdge::Start ? TaskbarAnchorEdge::Start : TaskbarAnchorEdge::End;
}

TaskbarAnchorSpec AppSettings::taskbarAnchor() const {
    if (taskbarPosition_ == 1)
        return TaskbarAnchorSpec::outerStart();
    if (taskbarPosition_ == 2)
        return TaskbarAnchorSpec::relative(taskbarAnchorRatio_, taskbarAnchorEdge_);
    return TaskbarAnchorSpec::outerEnd();
}

void AppSettings::setTaskbarAnchor(const TaskbarAnchorSpec& anchor) {
    const int mode = std::clamp(anchor.mode, 0, 2);
    taskbarPosition_ = mode;
    if (mode == 0) {
        taskbarAnchorRatio_ = 1.0;
        taskbarAnchorEdge_ = TaskbarAnchorEdge::End;
        return;
    }
    if (mode == 1) {
        taskbarAnchorRatio_ = 0.0;
        taskbarAnchorEdge_ = TaskbarAnchorEdge::Start;
        return;
    }
    const double finiteRatio = std::isfinite(anchor.ratio) ? anchor.ratio : 0.0;
    const double clamped = std::clamp(finiteRatio, 0.0, 1.0);
    taskbarAnchorRatio_ = std::round(clamped * 10000.0) / 10000.0;
    taskbarAnchorEdge_ =
        anchor.edge == TaskbarAnchorEdge::Start ? TaskbarAnchorEdge::Start : TaskbarAnchorEdge::End;
}

MonitorTaskbarSettings AppSettings::defaultMonitorTaskbarSettings(const std::wstring& deviceName,
                                                                  bool primary) const {
    MonitorTaskbarSettings profile;
    profile.deviceName = deviceName;
    if (monitorTaskbarSettings_.empty()) {
        if (taskbarMonitorId_ == L"all")
            profile.enabled = true;
        else if (taskbarMonitorId_.empty())
            profile.enabled = primary;
        else
            profile.enabled = !deviceName.empty() && deviceName == taskbarMonitorId_;
    } else {
        profile.enabled = primary || taskbarMonitorId_ == L"all";
    }
    profile.viewMode = taskbarViewMode_;
    profile.setAnchor(taskbarAnchor());
    profile.appBarEdge = appBarEdge_;
    profile.immersiveBackgroundBlur = immersiveBackgroundBlur_;
    profile.dockBackgroundBlur = dockBackgroundBlur_;
    profile.immersiveBackgroundAdjustment = immersiveBackgroundAdjustment_;
    profile.dockBackgroundAdjustment = dockBackgroundAdjustment_;
    profile.embeddedResourceMonitor = embeddedResourceMonitor_;
    profile.dockResourceCpuUsage = dockResourceCpuUsage_;
    profile.dockResourceMemoryUsage = dockResourceMemoryUsage_;
    profile.dockResourceGpuUsage = dockResourceGpuUsage_;
    profile.dockResourceDownload = dockResourceDownload_;
    profile.dockResourceUpload = dockResourceUpload_;
    profile.dockResourceCpuFrequency = dockResourceCpuFrequency_;
    profile.dockResourceSmallFont = dockResourceSmallFont_;
    profile.dockResourceHideLabels = dockResourceHideLabels_;
    profile.dockResourcePlacement = dockResourcePlacement_;
    profile.dockResourceOrder = dockResourceOrder_;
    return profile;
}

MonitorTaskbarSettings AppSettings::monitorTaskbarSettingsFor(const std::wstring& deviceName,
                                                              bool primary) const {
    if (!deviceName.empty()) {
        const auto found = std::find_if(
            monitorTaskbarSettings_.begin(), monitorTaskbarSettings_.end(),
            [&](const MonitorTaskbarSettings& item) { return item.deviceName == deviceName; });
        if (found != monitorTaskbarSettings_.end())
            return *found;
    }
    return defaultMonitorTaskbarSettings(deviceName, primary);
}

MonitorTaskbarSettings& AppSettings::ensureMonitorTaskbarSettings(const std::wstring& deviceName,
                                                                  bool primary) {
    const auto found = std::find_if(
        monitorTaskbarSettings_.begin(), monitorTaskbarSettings_.end(),
        [&](const MonitorTaskbarSettings& item) { return item.deviceName == deviceName; });
    if (found != monitorTaskbarSettings_.end())
        return *found;
    monitorTaskbarSettings_.push_back(defaultMonitorTaskbarSettings(deviceName, primary));
    return monitorTaskbarSettings_.back();
}

void AppSettings::syncLegacyTaskbarFieldsFromMonitor(const MonitorTaskbarSettings& profile) {
    taskbarViewMode_ = profile.viewMode;
    setTaskbarAnchor(profile.anchor());
    appBarEdge_ = profile.appBarEdge;
    immersiveBackgroundBlur_ = profile.immersiveBackgroundBlur;
    dockBackgroundBlur_ = profile.dockBackgroundBlur;
    immersiveBackgroundAdjustment_ = profile.immersiveBackgroundAdjustment;
    dockBackgroundAdjustment_ = profile.dockBackgroundAdjustment;
    embeddedResourceMonitor_ = profile.embeddedResourceMonitor;
    dockResourceCpuUsage_ = profile.dockResourceCpuUsage;
    dockResourceMemoryUsage_ = profile.dockResourceMemoryUsage;
    dockResourceGpuUsage_ = profile.dockResourceGpuUsage;
    dockResourceDownload_ = profile.dockResourceDownload;
    dockResourceUpload_ = profile.dockResourceUpload;
    dockResourceCpuFrequency_ = profile.dockResourceCpuFrequency;
    dockResourceSmallFont_ = profile.dockResourceSmallFont;
    dockResourceHideLabels_ = profile.dockResourceHideLabels;
    dockResourcePlacement_ = profile.dockResourcePlacement;
    dockResourceOrder_ = profile.dockResourceOrder;
}

void AppSettings::readJson(const nlohmann::json& j, bool hasTickTickToken,
                           bool& migrateLegacyLogDirectory) {
    tickTickEnabled_ = j.value("tickTickEnabled", hasTickTickToken);
    const std::wstring configuredLogDirectory =
        wideOf(j.value("logDirectory", utf8Of(logDirectory_)));
    if (configuredLogDirectory == runtime_log::RuntimeLogger::legacyDefaultDirectory())
        migrateLegacyLogDirectory = true;
    else if (!configuredLogDirectory.empty())
        logDirectory_ = configuredLogDirectory;
    logRetentionDays_ = std::clamp(j.value("logRetentionDays", 30), 0, 3650);
    frameRate_ = std::clamp(j.value("frameRate", 1), 0, 2);
    fullscreenRenderModeEnabled_ = j.value("fullscreenRenderModeEnabled", false);
    fullscreenRenderMode_ =
        fullscreenRenderModeFromConfig(j.value("fullscreenRenderMode", std::string("stopped")));
    fullscreenRenderModeMonitorId_ =
        wideOf(j.value("fullscreenRenderModeMonitor", std::string("all")));
    if (fullscreenRenderModeMonitorId_.empty())
        fullscreenRenderModeMonitorId_ = L"all";
    hasUserFont_ = j.value("hasUserFont", false);
    std::wstring fam = wideOf(j.value("fontFamily", std::string()));
    if (!fam.empty())
        fontFamily_ = fam;
    fontSize_ = (float)j.value("fontSize", 16.0);
    fontStyle_ = fontStyleOf(j.value("fontStyle", std::string("normal")));
    // 旧配置没有 fontWeight：粗体样式迁移为 700 档，其余保持常规。
    int storedWeight = legacyFontStyleWeight(fontStyle_);
    if (const auto it = j.find("fontWeight"); it != j.end() && it->is_number())
        storedWeight = it->get<int>();
    fontWeight_ = clampFontWeight(storedWeight);
    uiFontSource_ = static_cast<UiFontSource>(std::clamp(j.value("uiFontSource", 0), 0, 2));
    const auto uiFamily = wideOf(j.value("uiFontFamily", std::string()));
    if (!uiFamily.empty())
        uiFontFamily_ = uiFamily;
    uiFontStyle_ = fontStyleOf(j.value("uiFontStyle", std::string("normal")));
    LyricAppearance legacyAppearance;
    legacyAppearance.played = (COLORREF)j.value("lyricColor", (unsigned)legacyAppearance.played);
    // 未播放色默认跟随已播放色：旧配置进入双主题后视觉保持一致。
    legacyAppearance.unplayed =
        (COLORREF)j.value("lyricUnplayedColor", (unsigned)legacyAppearance.played);
    legacyAppearance.unplayedAlphaPct =
        std::clamp(j.value("lyricUnplayedAlpha", legacyAppearance.unplayedAlphaPct), 5, 100);
    // 光晕色默认跟随已播放色、描边色默认纯黑：旧配置进入双主题后视觉保持一致。
    legacyAppearance.glowColor =
        (COLORREF)j.value("lyricGlowColor", (unsigned)legacyAppearance.played);
    legacyAppearance.outlineColor =
        (COLORREF)j.value("lyricOutlineColor", (unsigned)legacyAppearance.outlineColor);
    legacyAppearance.glowOn = j.value("lyricGlow", legacyAppearance.glowOn);
    // 旧配置 lyricGlow 是描边+光晕总开关，升级时描边默认跟随它。
    legacyAppearance.outlineOn = j.value("lyricOutline", legacyAppearance.glowOn);

    auto loadAppearance = [&j](const char* suffix, LyricAppearance fallback) {
        const std::string suffixValue = suffix;
        fallback.played = static_cast<COLORREF>(
            j.value("lyricColor" + suffixValue, static_cast<unsigned>(fallback.played)));
        fallback.unplayed = static_cast<COLORREF>(
            j.value("lyricUnplayedColor" + suffixValue, static_cast<unsigned>(fallback.unplayed)));
        fallback.unplayedAlphaPct = std::clamp(
            j.value("lyricUnplayedAlpha" + suffixValue, fallback.unplayedAlphaPct), 5, 100);
        fallback.glowColor = static_cast<COLORREF>(
            j.value("lyricGlowColor" + suffixValue, static_cast<unsigned>(fallback.glowColor)));
        fallback.outlineColor = static_cast<COLORREF>(j.value(
            "lyricOutlineColor" + suffixValue, static_cast<unsigned>(fallback.outlineColor)));
        fallback.glowOn = j.value("lyricGlow" + suffixValue, fallback.glowOn);
        fallback.outlineOn = j.value("lyricOutline" + suffixValue, fallback.outlineOn);
        return fallback;
    };
    lightLyricAppearance_ = loadAppearance("Light", legacyAppearance);
    darkLyricAppearance_ = loadAppearance("Dark", legacyAppearance);
    hasGlobalLyricAppearance_ = j.contains("lyricColorGlobal");
    globalLyricAppearance_ = loadAppearance("Global", lightLyricAppearance_);
    lyricAppearanceGlobal_ = j.value("lyricAppearanceGlobal", false);
    if (lyricAppearanceGlobal_ && !hasGlobalLyricAppearance_) {
        globalLyricAppearance_ = fluent::isDarkMode(fluent::ThemeTarget::Taskbar)
                                     ? darkLyricAppearance_
                                     : lightLyricAppearance_;
        hasGlobalLyricAppearance_ = true;
    }
    const int pos = std::clamp(j.value("taskbarPosition", 0), 0, 2);
    const double ratio = std::clamp(j.value("taskbarAnchorRatio", pos == 1 ? 0.0 : 1.0), 0.0, 1.0);
    const TaskbarAnchorEdge edge =
        j.value("taskbarAnchorAlign", pos == 1 ? 0 : 1) == 0 ? TaskbarAnchorEdge::Start
                                                            : TaskbarAnchorEdge::End;
    setTaskbarAnchor({pos, ratio, edge});
    const int savedViewMode = j.contains("taskbarViewMode")
                                  ? j.value("taskbarViewMode", 0)
                                  : (j.value("taskbarImmersive", false) ? 1 : 0);
    taskbarViewMode_ = static_cast<TaskbarViewMode>(std::clamp(savedViewMode, 0, 3));
    songTransitionEnabled_ = j.value("songTransitionEnabled", true);
    taskbarMonitorId_ = wideOf(j.value("taskbarMonitor", std::string()));
    appBarEdge_ = j.value("appBarEdge", 0) == 1 ? AppBarEdge::Bottom : AppBarEdge::Top;
    const int legacyImmersiveMaskOpacity = std::clamp(j.value("immersiveMaskOpacity", 88), 0, 100);
    const int legacyDockMaskOpacity =
        std::clamp(j.value("dockMaskOpacity", legacyImmersiveMaskOpacity), 0, 100);
    const int legacyDockBlur = std::clamp(j.value("dockBackgroundBlur", 100), 0, 100);
    const int legacyDockBlurLevel = (legacyDockMaskOpacity * legacyDockBlur + 50) / 100;
    immersiveBackgroundBlur_ =
        std::clamp(j.value("immersiveBackgroundBlur", legacyImmersiveMaskOpacity), 0, 100);
    dockBackgroundBlur_ =
        std::clamp(j.value("dockBackgroundBlurLevel", legacyDockBlurLevel), 0, 100);
    immersiveBackgroundAdjustment_ = std::clamp(j.value("immersiveBackgroundAdjustment", 0), 0, 1);
    dockBackgroundAdjustment_ = std::clamp(j.value("dockBackgroundAdjustment", 0), 0, 1);
    embeddedResourceMonitor_ = j.value("embeddedResourceMonitor", false);
    embeddedAutoWidth_ = j.value("embeddedAutoWidth", true);
    embeddedMaxWidth_ =
        clampEmbeddedMaxWidth(j.value("embeddedMaxWidth", kEmbeddedMaxWidthDefault));
    dockResourceSmallFont_ = j.value("dockResourceSmallFont", false);
    dockResourceHideLabels_ = j.value("dockResourceHideLabels", false);
    dockResourcePlacement_ =
        j.value("dockResourcePlacement", 1) == 0 ? ResourcePlacement::Start : ResourcePlacement::End;
    dockResourceCpuUsage_ = j.value("dockResourceCpu", true);
    dockResourceMemoryUsage_ = j.value("dockResourceMemory", true);
    dockResourceGpuUsage_ = j.value("dockResourceGpu", false);
    dockResourceDownload_ = j.value("dockResourceDownload", true);
    dockResourceUpload_ = j.value("dockResourceUpload", true);
    dockResourceCpuFrequency_ = j.value("dockResourceCpuFrequency", false);
    dockResourceOrder_ = dockResourceOrderFromJson(j, "dockResourceOrder", dockResourceOrder_);
    monitorTaskbarSettings_.clear();
    if (j.contains("monitorTaskbarSettings") && j["monitorTaskbarSettings"].is_array()) {
        for (const auto& entry : j["monitorTaskbarSettings"]) {
            if (!entry.is_object())
                continue;
            const std::wstring deviceName = wideOf(entry.value("deviceName", std::string()));
            if (deviceName.empty())
                continue;
            const bool duplicate = std::any_of(
                monitorTaskbarSettings_.begin(), monitorTaskbarSettings_.end(),
                [&](const MonitorTaskbarSettings& existing) {
                    return existing.deviceName == deviceName;
                });
            if (duplicate)
                continue;
            MonitorTaskbarSettings profile = defaultMonitorTaskbarSettings(deviceName, false);
            profile.deviceName = deviceName;
            profile.enabled = entry.value("enabled", true);
            profile.viewMode = static_cast<TaskbarViewMode>(
                std::clamp(entry.value("viewMode", static_cast<int>(taskbarViewMode_)), 0, 3));
            const int entryPos = std::clamp(entry.value("taskbarPosition", taskbarPosition_), 0, 2);
            const double entryRatio = std::clamp(
                entry.value("taskbarAnchorRatio", entryPos == 1 ? 0.0 : 1.0), 0.0, 1.0);
            const TaskbarAnchorEdge entryEdge =
                entry.value("taskbarAnchorAlign", entryPos == 1 ? 0 : 1) == 0
                    ? TaskbarAnchorEdge::Start
                    : TaskbarAnchorEdge::End;
            profile.setAnchor({entryPos, entryRatio, entryEdge});
            profile.appBarEdge =
                entry.value("appBarEdge", appBarEdge_ == AppBarEdge::Bottom ? 1 : 0) == 1
                    ? AppBarEdge::Bottom
                    : AppBarEdge::Top;
            profile.floating.style = entry.value("floatingStyle", 0) == 1 ? FloatingStyle::Capsule
                                                                         : FloatingStyle::LyricBar;
            const FloatingLayout defaultFloating;
            const auto floatingRatio = [&](const char* key, double fallback) {
                const double value = entry.value(key, fallback);
                return std::isfinite(value) ? std::clamp(value, 0.0, 1.0) : fallback;
            };
            profile.floating.barCenterX = floatingRatio("floatingBarX", defaultFloating.barCenterX);
            profile.floating.barCenterY = floatingRatio("floatingBarY", defaultFloating.barCenterY);
            profile.floating.capsuleCenterX =
                floatingRatio("floatingCapsuleX", defaultFloating.capsuleCenterX);
            profile.floating.capsuleCenterY =
                floatingRatio("floatingCapsuleY", defaultFloating.capsuleCenterY);
            profile.floating.barScalePercent =
                std::clamp(entry.value("floatingBarScale", defaultFloating.barScalePercent),
                           kFloatingBarScaleMin, kFloatingBarScaleMax);
            profile.floating.barBackgroundOpacity = std::clamp(
                entry.value("floatingBarOpacity", defaultFloating.barBackgroundOpacity), 0, 100);
            profile.floating.capsuleBackgroundOpacity = std::clamp(
                entry.value("floatingCapsuleOpacity", defaultFloating.capsuleBackgroundOpacity), 0,
                100);
            profile.floating.capsuleAutoHide = entry.value("floatingCapsuleAutoHide", false);
            profile.floating.capsuleVertical = entry.value("floatingCapsuleVertical", false);
            profile.floating.invertBackground = entry.value("floatingInvertBackground", false);
            profile.floating.topmost = entry.value("floatingTopmost", true);
            profile.floating.ignoreFullscreenRenderMode =
                entry.value("floatingIgnoreFullscreen", false);
            profile.floating.locked = entry.value("floatingLocked", false);
            profile.embeddedWidthPercent =
                std::clamp(entry.value("embeddedWidthPercent", kEmbeddedLengthPercentDefault),
                           kEmbeddedWidthPercentMin, kEmbeddedWidthPercentMax);
            profile.embeddedVerticalLengthPercent = std::clamp(
                entry.value("embeddedVerticalLengthPercent", kEmbeddedLengthPercentDefault),
                kEmbeddedVerticalLengthPercentMin, kEmbeddedVerticalLengthPercentMax);
            profile.immersiveBackgroundBlur = std::clamp(
                entry.value("immersiveBackgroundBlur", immersiveBackgroundBlur_), 0, 100);
            profile.dockBackgroundBlur = std::clamp(
                entry.value("dockBackgroundBlurLevel", dockBackgroundBlur_), 0, 100);
            profile.immersiveBackgroundAdjustment = std::clamp(
                entry.value("immersiveBackgroundAdjustment", immersiveBackgroundAdjustment_), 0, 1);
            profile.dockBackgroundAdjustment = std::clamp(
                entry.value("dockBackgroundAdjustment", dockBackgroundAdjustment_), 0, 1);
            profile.embeddedResourceMonitor =
                entry.value("embeddedResourceMonitor", embeddedResourceMonitor_);
            profile.dockResourceSmallFont =
                entry.value("dockResourceSmallFont", dockResourceSmallFont_);
            profile.dockResourceHideLabels =
                entry.value("dockResourceHideLabels", dockResourceHideLabels_);
            profile.dockResourcePlacement =
                entry.value("dockResourcePlacement",
                            dockResourcePlacement_ == ResourcePlacement::Start ? 0 : 1) == 0
                    ? ResourcePlacement::Start
                    : ResourcePlacement::End;
            profile.dockResourceCpuUsage = entry.value("dockResourceCpu", dockResourceCpuUsage_);
            profile.dockResourceMemoryUsage =
                entry.value("dockResourceMemory", dockResourceMemoryUsage_);
            profile.dockResourceGpuUsage = entry.value("dockResourceGpu", dockResourceGpuUsage_);
            profile.dockResourceDownload =
                entry.value("dockResourceDownload", dockResourceDownload_);
            profile.dockResourceUpload = entry.value("dockResourceUpload", dockResourceUpload_);
            profile.dockResourceCpuFrequency =
                entry.value("dockResourceCpuFrequency", dockResourceCpuFrequency_);
            profile.dockResourceOrder =
                dockResourceOrderFromJson(entry, "dockResourceOrder", dockResourceOrder_);
            monitorTaskbarSettings_.push_back(std::move(profile));
        }
    }
    taskbarContextMenuEnabled_ = j.value("taskbarContextMenu", true);
    // 性能模式只对本次运行有效；忽略旧版本可能留下的持久化值，启动始终回到正常模式。
    hoverPlaybackControls_ = j.value("hoverPlaybackControls", true);
    hoverControlStyle_ =
        j.value("hoverControlStyle", 0) == 1 ? HoverControlStyle::Popup : HoverControlStyle::Inline;
    inlineControlDisplayMode_ = j.value("inlineControlDisplayMode", 0) == 1
                                    ? InlineControlDisplayMode::Always
                                    : InlineControlDisplayMode::Hover;
    const int floatingCardTrigger = j.value("floatingCardTrigger", j.value("mediaPopupTrigger", 0));
    floatingCardTrigger_ =
        floatingCardTrigger == 1 ? MediaPopupTrigger::Click : MediaPopupTrigger::Hover;
    const std::string floatingCardBackgroundValue = j.value(
        "floatingCardBackground",
        j.value("mediaPopupBackground", j.value("idleCardBackground", std::string("solid"))));
    floatingCardBackground_ = floatingCardBackgroundValue == "frosted"
                                  ? MediaPopupBackground::Frosted
                                  : MediaPopupBackground::Solid;
    floatingCardFollowAlbum_ =
        j.value("floatingCardFollowAlbum",
                j.value("mediaPopupFollowAlbum", j.value("idleCardFollowAlbum", false)));
    floatingCardAutoTextContrast_ =
        j.value("floatingCardAutoTextContrast", j.value("mediaPopupAutoTextContrast", true));
    songToastEnabled_ = j.value("songToast", false);
    songToastDurationSec_ = std::clamp(j.value("songToastDuration", 4), 1, 10);
    songToastSkipFullscreen_ = j.value("songToastSkipFullscreen", true);
    songToastTop_ = j.value("songToastPosition", std::string("bottom")) == "top";
    songToastFollowMouseMonitor_ = j.value("songToastFollowMouseMonitor", false);
    taskbarThemeMode_ = themeModeFromConfig(j.value("taskbarTheme", std::string("system")),
                                            fluent::ThemeMode::FollowSystem);
    windowThemeMode_ = themeModeFromConfig(j.value("windowTheme", std::string("app")),
                                           fluent::ThemeMode::FollowApp);
    fluent::setThemeModes(taskbarThemeMode_, windowThemeMode_);
    floatingCardBackgroundColorCustomized_ = j.contains("floatingCardBackgroundColor") ||
                                             j.contains("idleCardBackgroundColor") ||
                                             j.contains("mediaPopupBackgroundColor");
    floatingCardBackgroundColor_ = static_cast<COLORREF>(
        j.value("floatingCardBackgroundColor",
                j.value("idleCardBackgroundColor",
                        j.value("mediaPopupBackgroundColor",
                                static_cast<unsigned>(defaultFloatingCardBackgroundColor())))));
    spectrumOn_ = j.value("spectrum", false);
    const std::string spectrumStyleValue = j.value("spectrumStyle", std::string("default"));
    spectrumStyle_ = spectrumStyleFromConfig(spectrumStyleValue);
    spectrumColor_ =
        static_cast<COLORREF>(j.value("spectrumColor", static_cast<unsigned>(spectrumColor_)));
    spectrumCustomColor_ = j.value("spectrumCustomColor", false);
    spectrumFollowAlbum_ = j.value("spectrumFollowAlbum", false);
    if (spectrumCustomColor_)
        spectrumFollowAlbum_ = false;
    spectrumGradient_ = j.value("spectrumGradient", false);
    spectrumEffects_ = j.value("spectrumEffects", 0u) & kSpectrumEffectsMask;
    spectrumBackground_ = j.value("spectrumBackground", spectrumStyleValue == "background-wave");
    spectrumOpacity_ = std::clamp(j.value("spectrumOpacity", 40), 0, 100);
    progressBackground_ = j.value("progressBackground", false);
    progressBackgroundOpacity_ = std::clamp(j.value("progressBackgroundOpacity", 25), 0, 100);
    taskbarBackground_ = std::clamp(j.value("taskbarBackground", 0), 0, 2);
    coverBackgroundOpacity_ = std::clamp(j.value("coverBackgroundOpacity", 60), 0, 100);
    autoCheckOnStartup_ = j.value("autoCheckOnStartup", true);
    useGiteeUpdateSource_ = j.value("updateSource", std::string("github")) == "gitee";
    useSystemUpdateNotification_ =
        j.value("updateNotifyStyle", std::string("dialog")) == "system";
    updateLastCheckUnixSec_ = std::max<int64_t>(0, j.value("updateLastCheckTime", int64_t{0}));
    updateGithubEtag_ = j.value("updateGithubEtag", std::string());
    if (updateGithubEtag_.size() > 256)
        updateGithubEtag_.clear();
    updateGithubEtagVersion_ = wideOf(j.value("updateGithubEtagVersion", std::string()));
    updateGiteeEtag_ = j.value("updateGiteeEtag", std::string());
    if (updateGiteeEtag_.size() > 256)
        updateGiteeEtag_.clear();
    updateGiteeEtagVersion_ = wideOf(j.value("updateGiteeEtagVersion", std::string()));
    skippedUpdateVersion_ = wideOf(j.value("skippedUpdateVersion", std::string()));
    lyricFollowAlbum_ = j.value("lyricFollowAlbum", false);
    if (j.contains("secondaryLyricEnabled") || j.contains("secondaryLyricType")) {
        secondaryLyricEnabled_ = j.value("secondaryLyricEnabled", true);
        preferRomanization_ =
            j.value("secondaryLyricType", std::string("translation")) == "romanization";
    } else {
        // 从上一版的两个互斥开关迁移：两者都关时视为总开关关闭，类型保留翻译。
        bool oldTranslation = j.value("translationEnabled", true);
        bool oldRomanization = j.value("romanizationEnabled", false);
        secondaryLyricEnabled_ = oldTranslation || oldRomanization;
        preferRomanization_ = oldRomanization && !oldTranslation;
    }
    // 旧版本没有总开关，缺省为开启，保持已配置用户的 AI 功能不变。
    aiServiceEnabled_ = j.value("aiServiceEnabled", true);
    aiSecondaryEnabled_ = j.value("aiSecondaryEnabled", false);
    aiAlwaysTranslate_ = j.value("aiAlwaysTranslate", false);
    aiTrackMatchEnabled_ = j.value("aiTrackMatchEnabled", false);
    aiSyllableTimingEnabled_ = j.value("aiSyllableTimingEnabled", false);
    aiEasterEggsEnabled_ = j.value("aiEasterEggsEnabled", false);
    {
        const std::string style = j.value("aiTranslationStyle", std::string("standard"));
        aiTranslationStyle_ = AiTranslationStyle::Standard;
        for (int i = 0; i < kAiTranslationStyleCount; ++i) {
            if (style == aiTranslationStyleCode(static_cast<AiTranslationStyle>(i)))
                aiTranslationStyle_ = static_cast<AiTranslationStyle>(i);
        }
    }
    aiBaseUrl_ = wideOf(j.value("aiBaseUrl", std::string()));
    aiModel_ = wideOf(j.value("aiModel", std::string()));
    doubleLineLyricsEnabled_ = j.value("doubleLineLyrics", false);
    lyricPlayedGradient_ = j.value("lyricPlayedGradient", false);
    simulateWordByWordLyrics_ = j.value("simulateWordByWordLyrics", false);
    lyricEffects_ = j.value("lyricEffects", 0u) & kLyricEffectsMask;
    if ((lyricEffects_ & lyricEffectBit(LyricEffect::WordWave)) != 0)
        lyricEffects_ = withLyricEffect(lyricEffects_, LyricEffect::WordWave, true);
    if ((lyricEffects_ & lyricEffectBit(LyricEffect::Stardust)) != 0)
        secondaryLyricEnabled_ = false;
    const std::string lyricAlignment = j.value("lyricAlignment", std::string("left"));
    if (lyricAlignment == "center")
        lyricAlignment_ = LyricAlignment::Center;
    else if (lyricAlignment == "right")
        lyricAlignment_ = LyricAlignment::Right;
    else
        lyricAlignment_ = LyricAlignment::Left;
    const std::string idleQuoteAlignment = j.value("idleQuoteAlignment", std::string("left"));
    if (idleQuoteAlignment == "center")
        idleQuoteAlignment_ = LyricAlignment::Center;
    else if (idleQuoteAlignment == "right")
        idleQuoteAlignment_ = LyricAlignment::Right;
    else
        idleQuoteAlignment_ = LyricAlignment::Left;
    songInfoVisible_ = j.value("songInfoVisible", true);
    albumCoverVisible_ = j.value("albumCoverVisible", true);
    dockPetVisible_ = j.value("dockPetVisible", false);
    resourceDoubleClickLaunch_ = j.value("resourceDoubleClickLaunch", false);
    const auto resourceLaunchApp = wideOf(j.value("resourceLaunchApp", std::string()));
    if (!resourceLaunchApp.empty())
        resourceLaunchApp_ = resourceLaunchApp;
    platformIconVisible_ = j.value("platformIconVisible", false);
    {
        const std::string effect = j.value("albumCoverEffect", std::string("default"));
        albumCoverEffect_ = effect == "vinyl"   ? AlbumCoverEffect::Vinyl
                            : effect == "glow"  ? AlbumCoverEffect::Glow
                            : effect == "stack" ? AlbumCoverEffect::Stack
                                                : AlbumCoverEffect::Default;
    }
    idleTextEnabled_ = j.value("idleTextEnabled", true);
    idleTextMode_ = static_cast<IdleTextMode>(std::clamp(j.value("idleTextMode", 0), 0, 1));
    quickStartEnabled_ = j.value("quickStartEnabled", true);
    idleAppNamesVisible_ = j.value("idleAppNamesVisible", true);
    idleCustomWelcome_ =
        normalizeIdleCustomWelcome(wideOf(j.value("idleCustomWelcome", std::string())));
    idleQuoteSource_ =
        idleQuoteSourceFromConfig(j.value("idleQuoteSource", std::string("hitokoto")));
    idleQuoteRefreshInterval_ =
        idleQuoteIntervalFromConfig(j.value("idleQuoteRefreshInterval", std::string("daily")));
    idleQuoteBackground_ =
        idleQuoteBackgroundFromConfig(j.value("idleQuoteBackground", std::string("none")));
    idleQuoteBackgroundScope_ = idleQuoteBackgroundScopeFromConfig(
        j.value("idleQuoteBackgroundScope", std::string("daily-quote")));
    jinrishiciToken_ = wideOf(j.value("jinrishiciToken", std::string()));
    idleApps_.clear();
    if (j.contains("idleApps") && j["idleApps"].is_array()) {
        for (const auto& value : j["idleApps"]) {
            IdleAppInfo app;
            if (value.is_string()) {
                // 兼容旧版本仅保存 EXE 路径的格式。
                app.path = wideOf(value.get<std::string>());
            } else if (value.is_object()) {
                app.path = wideOf(value.value("path", std::string()));
                app.customName = wideOf(value.value("customName", std::string()));
            }
            if (!app.path.empty())
                idleApps_.push_back(std::move(app));
            if (idleApps_.size() >= kMaxIdleApps)
                break;
        }
    }
    if (j.contains("idleQuoteCache") && j["idleQuoteCache"].is_object()) {
        const auto& cache = j["idleQuoteCache"];
        idleQuoteCacheSource_ = cache.value("source", std::string());
        idleQuoteCachePeriod_ = cache.value("period", std::string());
        idleQuoteCacheText_ = wideOf(cache.value("text", std::string()));
        idleQuoteCacheOrigin_ = wideOf(cache.value("origin", std::string()));
        idleQuoteCacheUuid_ = wideOf(cache.value("uuid", std::string()));
    }
    holidayCalendarYear_ = 0;
    holidayCalendarUpdatedAt_ = 0;
    holidayCalendar_.clear();
    if (j.contains("holidayCalendar") && j["holidayCalendar"].is_object()) {
        const auto& cache = j["holidayCalendar"];
        holidayCalendarYear_ = cache.value("year", 0);
        holidayCalendarUpdatedAt_ = cache.value("updatedAt", int64_t{0});
        if (cache.contains("days") && cache["days"].is_array()) {
            for (const auto& value : cache["days"]) {
                if (!value.is_object())
                    continue;
                HolidayDayInfo day;
                day.date = value.value("date", std::string());
                day.type = value.value("type", -1);
                day.name = wideOf(value.value("name", std::string()));
                if (!day.date.empty() && day.type >= 0 && day.type <= 3)
                    holidayCalendar_.push_back(std::move(day));
            }
        }
    }
    qqLocalLyricsEnabled_ = j.value("qqLocalLyricsEnabled", false);
    qqLocalLyricsPersistOrder_ = j.value("qqLocalLyricsPersistOrder", false) ||
                                 j.value("customLocalLyricsPersistOrder", false);
    qqLocalLyricsPath_ = wideOf(j.value("qqLocalLyricsPath", std::string()));
    customLocalLyricsEnabled_ = j.value("customLocalLyricsEnabled", false);
    customLocalLyricsPath_ = wideOf(j.value("customLocalLyricsPath", std::string()));
    customLocalLyricsScope_ =
        j.value("customLocalLyricsScope", std::string("all")) == "selected"
            ? CustomLocalLyricsScope::SelectedPlayers
            : CustomLocalLyricsScope::All;
    genericSmtcEnabled_ = j.value("genericSmtcEnabled", false);
    {
        const std::string mode = j.value("genericSmtcFilterMode", std::string("all"));
        if (mode == "allowlist")
            genericSmtcFilterMode_ = GenericSmtcFilterMode::AllowList;
        else if (mode == "blocklist")
            genericSmtcFilterMode_ = GenericSmtcFilterMode::BlockList;
        else
            genericSmtcFilterMode_ = GenericSmtcFilterMode::All;
    }
    auto readRuleList = [&](const char* key, std::vector<GenericSmtcAppRule>& out) {
        out.clear();
        if (!j.contains(key) || !j[key].is_array())
            return;
        for (const auto& entry : j[key]) {
            if (!entry.is_object() || out.size() >= kMaxGenericSmtcRules)
                continue;
            GenericSmtcAppRule rule;
            rule.sourceId = wideOf(entry.value("sourceId", std::string()));
            rule.processName = wideOf(entry.value("processName", std::string()));
            rule.packageFamilyName = wideOf(entry.value("packageFamilyName", std::string()));
            rule.displayName = wideOf(entry.value("displayName", std::string()));
            if (rule.sourceId.empty() && rule.processName.empty() && rule.packageFamilyName.empty())
                continue;
            out.push_back(std::move(rule));
        }
    };
    readRuleList("genericSmtcAllowList", genericSmtcAllowList_);
    readRuleList("genericSmtcBlockList", genericSmtcBlockList_);
    readRuleList("customLocalLyricsPlayers", customLocalLyricsPlayers_);
    readRuleList("aiTrackMatchFirstPlayers", aiTrackMatchFirstPlayers_);
}

nlohmann::json AppSettings::toJson() const {
    nlohmann::json j;
    j["hasUserFont"] = hasUserFont_;
    j["fontFamily"] = utf8Of(fontFamily_);
    j["fontSize"] = fontSize_;
    j["fontStyle"] = fontStyleName(fontStyle_);
    j["fontWeight"] = clampFontWeight(fontWeight_);
    j["uiFontSource"] = static_cast<int>(uiFontSource_);
    j["uiFontFamily"] = utf8Of(uiFontFamily_);
    j["uiFontStyle"] = fontStyleName(uiFontStyle_);
    auto saveAppearance = [&j](const char* suffix, const LyricAppearance& appearance) {
        const std::string suffixValue = suffix;
        j["lyricColor" + suffixValue] = static_cast<unsigned>(appearance.played);
        j["lyricUnplayedColor" + suffixValue] = static_cast<unsigned>(appearance.unplayed);
        j["lyricUnplayedAlpha" + suffixValue] = appearance.unplayedAlphaPct;
        j["lyricGlowColor" + suffixValue] = static_cast<unsigned>(appearance.glowColor);
        j["lyricOutlineColor" + suffixValue] = static_cast<unsigned>(appearance.outlineColor);
        j["lyricGlow" + suffixValue] = appearance.glowOn;
        j["lyricOutline" + suffixValue] = appearance.outlineOn;
    };
    j["lyricAppearanceGlobal"] = lyricAppearanceGlobal_;
    saveAppearance("Light", lightLyricAppearance_);
    saveAppearance("Dark", darkLyricAppearance_);
    if (hasGlobalLyricAppearance_)
        saveAppearance("Global", globalLyricAppearance_);
    j["idleTextEnabled"] = idleTextEnabled_;
    j["idleTextMode"] = static_cast<int>(idleTextMode_);
    j["quickStartEnabled"] = quickStartEnabled_;
    j["idleAppNamesVisible"] = idleAppNamesVisible_;
    j["idleCustomWelcome"] = utf8Of(idleCustomWelcome_);
    j["idleQuoteSource"] = idleQuoteSourceConfigName(idleQuoteSource_);
    j["idleQuoteRefreshInterval"] = idleQuoteIntervalConfigName(idleQuoteRefreshInterval_);
    j["idleQuoteBackground"] = idleQuoteBackgroundConfigName(idleQuoteBackground_);
    j["idleQuoteBackgroundScope"] = idleQuoteBackgroundScopeConfigName(idleQuoteBackgroundScope_);
    j["jinrishiciToken"] = utf8Of(jinrishiciToken_);
    j["tickTickEnabled"] = tickTickEnabled_;
    j.erase("tickTickAppPath");
    j.erase("tickTickClientId");
    j["idleApps"] = nlohmann::json::array();
    for (const auto& app : idleApps_) {
        j["idleApps"].push_back({
            {"path", utf8Of(app.path)},
            {"customName", utf8Of(app.customName)},
        });
    }
    j["idleQuoteCache"] = {{"source", idleQuoteCacheSource_},
                           {"period", idleQuoteCachePeriod_},
                           {"text", utf8Of(idleQuoteCacheText_)},
                           {"origin", utf8Of(idleQuoteCacheOrigin_)},
                           {"uuid", utf8Of(idleQuoteCacheUuid_)}};
    j["holidayCalendar"] = nlohmann::json{{"year", holidayCalendarYear_},
                                          {"updatedAt", holidayCalendarUpdatedAt_},
                                          {"days", nlohmann::json::array()}};
    for (const auto& day : holidayCalendar_)
        j["holidayCalendar"]["days"].push_back(
            {{"date", day.date}, {"type", day.type}, {"name", utf8Of(day.name)}});
    j["taskbarPosition"] = taskbarPosition_;
    if (taskbarPosition_ == 2) {
        j["taskbarAnchorRatio"] = taskbarAnchorRatio_;
        j["taskbarAnchorAlign"] = taskbarAnchorEdge_ == TaskbarAnchorEdge::Start ? 0 : 1;
    } else {
        j.erase("taskbarAnchorRatio");
        j.erase("taskbarAnchorAlign");
    }
    j["taskbarViewMode"] = static_cast<int>(taskbarViewMode_);
    j["songTransitionEnabled"] = songTransitionEnabled_;
    j["taskbarMonitor"] = utf8Of(taskbarMonitorId_);
    j["appBarEdge"] = appBarEdge_ == AppBarEdge::Bottom ? 1 : 0;
    j.erase("taskbarImmersive");
    j["immersiveBackgroundBlur"] = immersiveBackgroundBlur_;
    j["dockBackgroundBlurLevel"] = dockBackgroundBlur_;
    j["immersiveBackgroundAdjustment"] = immersiveBackgroundAdjustment_;
    j["dockBackgroundAdjustment"] = dockBackgroundAdjustment_;
    j.erase("immersiveMaskOpacity");
    j.erase("dockMaskOpacity");
    j.erase("dockBackgroundBlur");
    j["embeddedResourceMonitor"] = embeddedResourceMonitor_;
    j["embeddedAutoWidth"] = embeddedAutoWidth_;
    j["embeddedMaxWidth"] = clampEmbeddedMaxWidth(embeddedMaxWidth_);
    j["dockResourceSmallFont"] = dockResourceSmallFont_;
    j["dockResourceHideLabels"] = dockResourceHideLabels_;
    j["dockResourcePlacement"] = dockResourcePlacement_ == ResourcePlacement::Start ? 0 : 1;
    j["dockResourceCpu"] = dockResourceCpuUsage_;
    j["dockResourceMemory"] = dockResourceMemoryUsage_;
    j["dockResourceGpu"] = dockResourceGpuUsage_;
    j["dockResourceDownload"] = dockResourceDownload_;
    j["dockResourceUpload"] = dockResourceUpload_;
    j.erase("dockResourceDisk");
    j.erase("dockResourceBattery");
    j.erase("dockResourceTemperature");
    j["dockResourceCpuFrequency"] = dockResourceCpuFrequency_;
    j["dockResourceOrder"] = dockResourceOrderToJson(dockResourceOrder_);
    if (!monitorTaskbarSettings_.empty()) {
        nlohmann::json monitors = nlohmann::json::array();
        for (const auto& profile : monitorTaskbarSettings_) {
            if (profile.deviceName.empty())
                continue;
            nlohmann::json entry = {
                {"deviceName", utf8Of(profile.deviceName)},
                {"enabled", profile.enabled},
                {"viewMode", static_cast<int>(profile.viewMode)},
                {"taskbarPosition", profile.taskbarPosition},
                {"appBarEdge", profile.appBarEdge == AppBarEdge::Bottom ? 1 : 0},
                {"floatingStyle", profile.floating.style == FloatingStyle::Capsule ? 1 : 0},
                {"floatingBarX", profile.floating.barCenterX},
                {"floatingBarY", profile.floating.barCenterY},
                {"floatingCapsuleX", profile.floating.capsuleCenterX},
                {"floatingCapsuleY", profile.floating.capsuleCenterY},
                {"floatingBarScale", profile.floating.barScalePercent},
                {"floatingBarOpacity", profile.floating.barBackgroundOpacity},
                {"floatingCapsuleOpacity", profile.floating.capsuleBackgroundOpacity},
                {"floatingCapsuleAutoHide", profile.floating.capsuleAutoHide},
                {"floatingCapsuleVertical", profile.floating.capsuleVertical},
                {"floatingInvertBackground", profile.floating.invertBackground},
                {"floatingTopmost", profile.floating.topmost},
                {"floatingIgnoreFullscreen", profile.floating.ignoreFullscreenRenderMode},
                {"floatingLocked", profile.floating.locked},
                {"embeddedWidthPercent", profile.embeddedWidthPercent},
                {"embeddedVerticalLengthPercent", profile.embeddedVerticalLengthPercent},
                {"immersiveBackgroundBlur", profile.immersiveBackgroundBlur},
                {"dockBackgroundBlurLevel", profile.dockBackgroundBlur},
                {"immersiveBackgroundAdjustment", profile.immersiveBackgroundAdjustment},
                {"dockBackgroundAdjustment", profile.dockBackgroundAdjustment},
                {"embeddedResourceMonitor", profile.embeddedResourceMonitor},
                {"dockResourceSmallFont", profile.dockResourceSmallFont},
                {"dockResourceHideLabels", profile.dockResourceHideLabels},
                {"dockResourcePlacement",
                 profile.dockResourcePlacement == ResourcePlacement::Start ? 0 : 1},
                {"dockResourceCpu", profile.dockResourceCpuUsage},
                {"dockResourceMemory", profile.dockResourceMemoryUsage},
                {"dockResourceGpu", profile.dockResourceGpuUsage},
                {"dockResourceDownload", profile.dockResourceDownload},
                {"dockResourceUpload", profile.dockResourceUpload},
                {"dockResourceCpuFrequency", profile.dockResourceCpuFrequency},
                {"dockResourceOrder", dockResourceOrderToJson(profile.dockResourceOrder)},
            };
            if (profile.taskbarPosition == 2) {
                entry["taskbarAnchorRatio"] = profile.taskbarAnchorRatio;
                entry["taskbarAnchorAlign"] =
                    profile.taskbarAnchorEdge == TaskbarAnchorEdge::Start ? 0 : 1;
            }
            monitors.push_back(std::move(entry));
        }
        j["monitorTaskbarSettings"] = std::move(monitors);
    } else {
        j.erase("monitorTaskbarSettings");
    }
    j.erase("immersiveMaskCustomColor");
    j.erase("immersiveMaskColor");
    j["taskbarContextMenu"] = taskbarContextMenuEnabled_;
    j["fullscreenRenderModeEnabled"] = fullscreenRenderModeEnabled_;
    j["fullscreenRenderMode"] = fullscreenRenderModeConfigName(fullscreenRenderMode_);
    j["fullscreenRenderModeMonitor"] = utf8Of(
        fullscreenRenderModeMonitorId_.empty() ? std::wstring(L"all")
                                               : fullscreenRenderModeMonitorId_);
    // 性能模式不写入配置，重启后由 loadSettings() 恢复正常模式。
    j["hoverPlaybackControls"] = hoverPlaybackControls_;
    j["hoverControlStyle"] = hoverControlStyle_ == HoverControlStyle::Popup ? 1 : 0;
    j["inlineControlDisplayMode"] =
        inlineControlDisplayMode_ == InlineControlDisplayMode::Always ? 1 : 0;
    j["floatingCardTrigger"] = floatingCardTrigger_ == MediaPopupTrigger::Click ? 1 : 0;
    j["floatingCardBackground"] =
        floatingCardBackground_ == MediaPopupBackground::Frosted ? "frosted" : "solid";
    if (floatingCardBackgroundColorCustomized_)
        j["floatingCardBackgroundColor"] = static_cast<unsigned>(floatingCardBackgroundColor_);
    j["floatingCardFollowAlbum"] = floatingCardFollowAlbum_;
    j["floatingCardAutoTextContrast"] = floatingCardAutoTextContrast_;
    j.erase("mediaPopupTrigger");
    j.erase("mediaPopupBackground");
    j.erase("mediaPopupBackgroundColor");
    j.erase("idleCardBackground");
    j.erase("idleCardBackgroundColor");
    j.erase("idleCardFollowAlbum");
    j.erase("idleCardTriggerSync");
    j.erase("idleCardTrigger");
    j.erase("mediaPopupFollowAlbum");
    j.erase("mediaPopupAutoTextContrast");
    j["songToast"] = songToastEnabled_;
    j["songToastDuration"] = songToastDurationSec_;
    j["songToastSkipFullscreen"] = songToastSkipFullscreen_;
    j["songToastPosition"] = songToastTop_ ? "top" : "bottom";
    j["songToastFollowMouseMonitor"] = songToastFollowMouseMonitor_;
    j["taskbarTheme"] = themeModeConfigName(taskbarThemeMode_);
    j["windowTheme"] = themeModeConfigName(windowThemeMode_);
    j["spectrum"] = spectrumOn_;
    j["spectrumStyle"] = spectrumStyleConfigName(spectrumStyle_);
    j["spectrumColor"] = static_cast<unsigned>(spectrumColor_);
    j["spectrumCustomColor"] = spectrumCustomColor_;
    j["spectrumFollowAlbum"] = spectrumFollowAlbum_;
    j["spectrumGradient"] = spectrumGradient_;
    j["spectrumEffects"] = spectrumEffects_;
    j["spectrumBackground"] = spectrumBackground_;
    j["spectrumOpacity"] = spectrumOpacity_;
    j["progressBackground"] = progressBackground_;
    j["progressBackgroundOpacity"] = progressBackgroundOpacity_;
    j["taskbarBackground"] = taskbarBackground_;
    j["coverBackgroundOpacity"] = coverBackgroundOpacity_;
    j["autoCheckOnStartup"] = autoCheckOnStartup_;
    j["updateSource"] = useGiteeUpdateSource_ ? "gitee" : "github";
    j["updateNotifyStyle"] = useSystemUpdateNotification_ ? "system" : "dialog";
    j["updateLastCheckTime"] = updateLastCheckUnixSec_;
    j["updateGithubEtag"] = updateGithubEtag_;
    j["updateGithubEtagVersion"] = utf8Of(updateGithubEtagVersion_);
    j["updateGiteeEtag"] = updateGiteeEtag_;
    j["updateGiteeEtagVersion"] = utf8Of(updateGiteeEtagVersion_);
    j["skippedUpdateVersion"] = utf8Of(skippedUpdateVersion_);
    j["lyricFollowAlbum"] = lyricFollowAlbum_;
    j["secondaryLyricEnabled"] = secondaryLyricEnabled_;
    j["secondaryLyricType"] = preferRomanization_ ? "romanization" : "translation";
    j["aiServiceEnabled"] = aiServiceEnabled_;
    j["aiSecondaryEnabled"] = aiSecondaryEnabled_;
    j["aiAlwaysTranslate"] = aiAlwaysTranslate_;
    j["aiTrackMatchEnabled"] = aiTrackMatchEnabled_;
    j["aiSyllableTimingEnabled"] = aiSyllableTimingEnabled_;
    j["aiEasterEggsEnabled"] = aiEasterEggsEnabled_;
    j["aiTranslationStyle"] = aiTranslationStyleCode(aiTranslationStyle_);
    j["aiBaseUrl"] = utf8Of(aiBaseUrl_);
    j["aiModel"] = utf8Of(aiModel_);
    j["doubleLineLyrics"] = doubleLineLyricsEnabled_;
    j["lyricEffects"] = lyricEffects_;
    j["lyricPlayedGradient"] = lyricPlayedGradient_;
    j["simulateWordByWordLyrics"] = simulateWordByWordLyrics_;
    j["lyricAlignment"] = lyricAlignment_ == LyricAlignment::Center  ? "center"
                          : lyricAlignment_ == LyricAlignment::Right ? "right"
                                                                     : "left";
    j["idleQuoteAlignment"] = idleQuoteAlignment_ == LyricAlignment::Center  ? "center"
                              : idleQuoteAlignment_ == LyricAlignment::Right ? "right"
                                                                             : "left";
    j["songInfoVisible"] = songInfoVisible_;
    j["albumCoverVisible"] = albumCoverVisible_;
    j["dockPetVisible"] = dockPetVisible_;
    j["resourceDoubleClickLaunch"] = resourceDoubleClickLaunch_;
    j["resourceLaunchApp"] = utf8Of(resourceLaunchApp_);
    j["platformIconVisible"] = platformIconVisible_;
    j["albumCoverEffect"] = albumCoverEffect_ == AlbumCoverEffect::Vinyl   ? "vinyl"
                            : albumCoverEffect_ == AlbumCoverEffect::Glow  ? "glow"
                            : albumCoverEffect_ == AlbumCoverEffect::Stack ? "stack"
                                                                           : "default";
    j["qqLocalLyricsEnabled"] = qqLocalLyricsEnabled_;
    j["qqLocalLyricsPersistOrder"] = qqLocalLyricsPersistOrder_;
    j["qqLocalLyricsPath"] = utf8Of(qqLocalLyricsPath_);
    j["customLocalLyricsEnabled"] = customLocalLyricsEnabled_;
    j["customLocalLyricsPath"] = utf8Of(customLocalLyricsPath_);
    j.erase("customLocalLyricsPersistOrder");
    j["genericSmtcEnabled"] = genericSmtcEnabled_;
    j["genericSmtcFilterMode"] =
        genericSmtcFilterMode_ == GenericSmtcFilterMode::AllowList ? "allowlist"
        : genericSmtcFilterMode_ == GenericSmtcFilterMode::BlockList ? "blocklist"
                                                                     : "all";
    auto writeRuleList = [&](const char* key, const std::vector<GenericSmtcAppRule>& rules) {
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& rule : rules) {
            arr.push_back({
                {"sourceId", utf8Of(rule.sourceId)},
                {"processName", utf8Of(rule.processName)},
                {"packageFamilyName", utf8Of(rule.packageFamilyName)},
                {"displayName", utf8Of(rule.displayName)},
            });
        }
        j[key] = std::move(arr);
    };
    writeRuleList("genericSmtcAllowList", genericSmtcAllowList_);
    writeRuleList("genericSmtcBlockList", genericSmtcBlockList_);
    j["customLocalLyricsScope"] =
        customLocalLyricsScope_ == CustomLocalLyricsScope::SelectedPlayers ? "selected" : "all";
    writeRuleList("customLocalLyricsPlayers", customLocalLyricsPlayers_);
    writeRuleList("aiTrackMatchFirstPlayers", aiTrackMatchFirstPlayers_);
    j["logDirectory"] = utf8Of(logDirectory_);
    j["logRetentionDays"] = logRetentionDays_;
    j["frameRate"] = frameRate_;

    return j;
}
