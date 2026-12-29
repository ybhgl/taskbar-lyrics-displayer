#pragma once
#include "ui/settings_dialog.h"
#include "ui/settings_icons.h"
#include "ui/settings/ids.h"
#include <algorithm>
#include <string>

namespace settings_ui {
// 显示器选择按钮同时带出该显示器的展示模式，便于在其他页面确认当前按哪种模式配置。
inline std::wstring monitorScopeText(const SettingsState& state, bool monitorActive) {
    static constexpr const wchar_t* kModeNames[] = {L"内嵌", L"沉浸", L"Dock 模式", L"悬浮"};
    if (!state.multiMonitorConnected)
        return state.taskbarMonitorLabel;
    return state.taskbarMonitorLabel + L" · " +
           (monitorActive ? kModeNames[std::clamp(state.taskbarViewMode, 0, 3)] : L"未启用");
}

inline fluent::ThemeMode themeModeFromIndex(int index) {
    switch (index) {
    case 1:
        return fluent::ThemeMode::FollowApp;
    case 2:
        return fluent::ThemeMode::Light;
    case 3:
        return fluent::ThemeMode::Dark;
    case 0:
    default:
        return fluent::ThemeMode::FollowSystem;
    }
}

inline int themeModeIndex(fluent::ThemeMode mode) {
    switch (mode) {
    case fluent::ThemeMode::FollowApp:
        return 1;
    case fluent::ThemeMode::Light:
        return 2;
    case fluent::ThemeMode::Dark:
        return 3;
    case fluent::ThemeMode::FollowSystem:
    default:
        return 0;
    }
}

inline const wchar_t* idleQuoteSourceHint(int source) {
    if (source == 1)
        return L"按网络 IP、时间等推荐，并在本地保存接口 Token。";
    if (source == 2)
        return L"取自一言的网易云分类。";
    return L"";
}

inline const wchar_t* backgroundAdjustmentHint(bool supported) {
    if (!supported)
        return L"背景模糊层初始化失败，请查看运行日志中的 dock-backdrop 信息。";
    return L"";
}

inline const wchar_t* backgroundAdjustmentLabel(bool immersive, int mode) {
    if (immersive)
        return mode == 1 ? L"沉浸模式背景不透明度" : L"沉浸模式背景模糊程度";
    return mode == 1 ? L"背景不透明度" : L"背景模糊程度";
}

inline constexpr const wchar_t* kFontSettingNotice =
    L"用于任务栏中的歌词、每日一言、歌曲信息、时间日期和资源监视。";
// 每个设置行一个语义明确的图标；同一页面内只在概念相同时复用（如不透明度滑块、
// 两组背景调整、两个歌词目录），跨页面同一概念使用同一图标。
inline settings_icon::Kind iconForRow(int id) {
    using settings_icon::Kind;
    switch (id) {
    // 显示
    case kIdTaskbarTheme:
        return Kind::ThemeMode;
    case kIdWindowTheme:
        return Kind::WindowTheme;
    case kIdPickFont:
        return Kind::Font;
    case kIdUiFontSource:
        return Kind::Link;
    case kIdPickUiFont:
        return Kind::UiFont;
    case kIdSongInfo:
    case kIdSongInfoContent:
    case kIdSongInfoPosition:
        return Kind::SongInfo;
    case kIdAlbumCover:
        return Kind::AlbumCover;
    case kIdPlatformIcon:
        return Kind::AppBadge;
    case kIdCoverEffect:
        return Kind::Vinyl;
    case kIdPauseHideLyrics:
        return Kind::MusicNote;
    case kIdPauseHideCover:
        return Kind::AlbumCover;
    case kIdPauseHideSongInfo:
        return Kind::SongInfo;
    case kIdTaskbarContextMenu:
        return Kind::ContextMenu;
    case kIdPetVisible:
        return Kind::MusicNote;
    case kIdAutoStartMode:
        return Kind::Power;
    case kIdPetEmbeddedVisible:
        return Kind::Layout;
    case kIdProgressBackground:
        return Kind::Progress;
    case kIdTaskbarBackground:
        return Kind::Layers;
    case kIdIdleQuoteBackground:
        return Kind::Particles;
    case kIdIdleQuoteBackgroundScope:
        return Kind::SelectArea;
    case kIdProgressBackgroundOpacity:
    case kIdCoverBackgroundOpacity:
    case kIdFloatingBackgroundOpacity:
    case kIdSpectrumOpacity:
        return Kind::Opacity;
    // 展示模式与显示器作用域
    case kIdTaskbarViewMode:
        return Kind::Layout;
    case kIdAppBarEdge:
        return Kind::DockEdge;
    case kIdEmbeddedAutoWidth:
    case kIdEmbeddedMaxWidth:
    case kIdEmbeddedLength:
        return Kind::Width;
    case kIdResourceDoubleClickLaunch:
        return Kind::QuickLaunch;
    case kIdResourceLaunchApp:
        return Kind::Apps;
    case kIdFloatingStyle:
        return Kind::FloatingBar;
    case kIdFloatingBarScale:
        return Kind::Scale;
    case kIdFloatingBarSecondaryScale:
        return Kind::Font;
    case kIdFloatingBarSecondaryEffects:
        return Kind::Glow;
    case kIdFloatingPanelScale:
        return Kind::Scale;
    case kIdFloatingPanelLines:
        return Kind::DoubleLine;
    case kIdFloatingPanelControls:
        return Kind::PlayCircle;
    case kIdFloatingPanelArrangement:
        return Kind::Order;
    case kIdFloatingPanelFanCurvature:
        return Kind::Metronome;
    case kIdFloatingPanelDepthBlur:
        return Kind::DepthBlur;
    case kIdFloatingPanelDepthBlurStrength:
        return Kind::BlurStrength;
    case kIdFloatingPanelTiltPreset:
        return Kind::Cube;
    case kIdFloatingPanelYaw:
        return Kind::Position;
    case kIdFloatingPanelPitch:
        return Kind::Shapes;
    case kIdFloatingInvertBackground:
        return Kind::Invert;
    case kIdFloatingCapsuleOrientation:
        return Kind::Orientation;
    case kIdFloatingCapsuleAutoHide:
        return Kind::Collapse;
    case kIdFloatingTopmost:
        return Kind::Pin;
    case kIdFloatingIgnoreFullscreen:
        return Kind::Shield;
    case kIdFloatingLocked:
        return Kind::Lock;
    case kIdImmersiveBackgroundAdjustment:
    case kIdDockBackgroundAdjustment:
        return Kind::Tune;
    case kIdImmersiveBackgroundBlur:
    case kIdDockBackgroundBlur:
        return Kind::Blur;
    case kIdEmbeddedResourceMonitor:
        return Kind::Chip;
    case kIdDockResourcePlacement:
        return Kind::SidePlacement;
    case kIdDockResourceMetrics:
        return Kind::Checklist;
    case kIdResourceHardwareGpu:
        return Kind::Performance;
    case kIdResourceHardwareNetwork:
        return Kind::Globe;
    case kIdResourceHardwareDisk:
        return Kind::Drive;
    case kIdResourceHardwareBattery:
        return Kind::Battery;
    case kIdResourceBatteryPoll:
        return Kind::Duration;
    case kIdResourcePublicNetworkProbe:
        return Kind::Target;
    case kIdBatteryAlert:
        return Kind::Battery;
    case kIdBatteryAlertDevices:
        return Kind::Checklist;
    case kIdBatteryAlertDuration:
        return Kind::Duration;
    case kIdBatteryAlertSkipFullscreen:
        return Kind::Fullscreen;
    case kIdBatteryAlertMonitor:
        return Kind::Display;
    case kIdBatteryAlertPosition:
        return Kind::Position;
    case kIdBatteryAlertPreview:
        return Kind::PlayWindow;
    case kIdDockResourceSmallFont:
        return Kind::Compact;
    case kIdDockResourceLabelStyle:
        return Kind::Tag;
    case kIdTaskbarMonitor:
    case kIdMonitorEnabled:
        return Kind::Display;
    case kIdApplyMonitorToAll:
        return Kind::Sync;
    // 悬浮卡片
    case kIdFloatingCardTrigger:
        return Kind::Hover;
    case kIdFloatingCardBackground:
        return Kind::Frosted;
    case kIdFloatingCardBackgroundColor:
        return Kind::Swatch;
    case kIdFloatingCardFollowAlbum:
    case kIdFollowAlbum:
        return Kind::AlbumColor;
    case kIdFloatingCardAutoTextContrast:
        return Kind::TextContrast;
    // 媒体控件
    case kIdHoverControls:
        return Kind::PlayCircle;
    case kIdHoverControlStyle:
        return Kind::Control;
    case kIdInlineControlDisplayMode:
        return Kind::Eye;
    case kIdShowOtherAppVolumes:
        return Kind::Apps;
    case kIdFloatingCardLyricPanel:
        return Kind::MusicNote;
    // 识别播放器
    case kIdGenericSmtcEnabled:
        return Kind::MediaSession;
    case kIdGenericSmtcFilterMode:
    case kIdCustomLocalLyricsScope:
        return Kind::Filter;
    case kIdIdleApps:
    case kIdGenericSmtcApps:
    case kIdCustomLocalLyricsPlayers:
    case kIdAiTrackMatchFirstPlayers:
    case kIdPlayerOpenRules:
    case kIdPlaybackPriority:
        return Kind::Apps;
    // 频谱
    case kIdSpectrum:
        return Kind::Spectrum;
    case kIdSpectrumColorMode:
        return Kind::Color;
    case kIdSpectrumColor:
        return Kind::Dropper;
    case kIdSpectrumStyle:
        return Kind::Shapes;
    case kIdSpectrumEffectFirst:
        return Kind::Glow;
    case kIdSpectrumEffectFirst + 1:
        return Kind::Afterimage;
    case kIdSpectrumEffectFirst + 2:
        return Kind::PeakDots;
    case kIdSpectrumEffectFirst + 3:
        return Kind::Shine;
    case kIdSpectrumGradient:
    case kIdLyricPlayedGradient:
        return Kind::Gradient;
    case kIdSpectrumBackground:
        return Kind::Wave;
    // 歌词
    case kIdDoubleLine:
        return Kind::DoubleLine;
    case kIdAlignment:
    case kIdIdleQuoteAlignment:
    case kIdSongInfoAlignment:
        return Kind::Alignment;
    case kIdFontColor:
        return Kind::TextColor;
    case kIdSimulateWordByWord:
        return Kind::WordByWord;
    case kIdInterludeIndicator:
    case kIdInterludeIndicatorStyle:
        return Kind::InterludePulse;
    case kIdConvertTraditionalChinese:
        return Kind::Font;
    case kIdLyricEffectFirst:
        return Kind::Stardust;
    case kIdLyricEffectFirst + 1:
        return Kind::Streak;
    case kIdLyricEffectFirst + 2:
        return Kind::Underline;
    case kIdLyricEffectFirst + 3:
        return Kind::Ripple;
    case kIdLyricEffectFirst + 4:
        return Kind::FloatWave;
    case kIdLyricEffectFirst + 6:
        return Kind::LongGlow;
    case kIdLyricEffectFirst + 7:
        return Kind::Spotlight;
    case kIdLyricEffectFirst + 8:
        return Kind::PopIn;
    case kIdLyricEffectFirst + 9:
        return Kind::LiquidFill;
    case kIdSecondaryOn:
    case kIdAiSecondaryEnabled:
        return Kind::Translate;
    case kIdSecondaryType:
        return Kind::Language;
    case kIdLyricSourceOrderPreview:
        return Kind::Order;
    case kIdCustomLocalLyricsEnabled:
        return Kind::LocalLyrics;
    case kIdQqLocalLyricsEnabled:
        return Kind::MusicFolder;
    case kIdCustomLocalLyricsPath:
    case kIdQqLocalLyricsPath:
        return Kind::Folder;
    case kIdQqLocalLyricsPersistOrder:
        return Kind::History;
    // AI 辅助服务
    case kIdAiServiceEnabled:
        return Kind::Ai;
    case kIdAiBaseUrl:
        return Kind::Globe;
    case kIdAiApiKey:
    case kIdTickTickApiToken:
        return Kind::Key;
    case kIdAiModel:
        return Kind::Cube;
    case kIdAiTestConnection:
    case kIdTickTickConnect:
        return Kind::Connect;
    case kIdAiAlwaysTranslate:
        return Kind::Infinity;
    case kIdAiTranslationStyle:
        return Kind::Stack;
    case kIdAiSyllableTimingEnabled:
        return Kind::Metronome;
    case kIdAiEasterEggsEnabled:
        return Kind::Egg;
    case kIdAiPetChoreographyEnabled:
        return Kind::MusicNote;
    case kIdAiPetRemarksEnabled:
        return Kind::Toast;
    case kIdPetRemarkTone:
        return Kind::Stack;
    case kIdPetRemarkFrequency:
        return Kind::Duration;
    case kIdAiTrackMatchEnabled:
        return Kind::Search;
    // 切歌行为
    case kIdSongTransitionEnabled:
    case kIdSongTransitionStyle:
        return Kind::Transition;
    case kIdSongToast:
        return Kind::Toast;
    case kIdSongToastDuration:
        return Kind::Duration;
    case kIdSongToastSkipFullscreen:
    case kIdFullscreenRenderModeEnabled:
        return Kind::Fullscreen;
    case kIdSongToastMonitor:
    case kIdFullscreenRenderModeMonitor:
        return Kind::Display;
    case kIdSongToastPosition:
        return Kind::Position;
    case kIdSongToastInteractive:
        return Kind::PlayControls;
    case kIdSongToastPreview:
        return Kind::PlayWindow;
    // 性能与存储
    case kIdFrameRate:
        return Kind::Film;
    case kIdSoftwareRender:
    case kIdRenderMode:
        return Kind::Bolt;
    case kIdFullscreenRenderMode:
        return Kind::Target;
    case kIdMediaCacheLimit:
        return Kind::Media;
    case kIdAiCacheLimit:
        return Kind::Ai;
    case kIdCacheCleanup:
        return Kind::Trash;
    case kIdCacheList:
        return Kind::Layers;
    // 每日一言与更多
    case kIdIdleTextEnabled:
        return Kind::DailyQuote;
    case kIdIdleQuote:
        return Kind::Quote;
    case kIdIdleCustomWelcome:
        return Kind::Pencil;
    case kIdIdleQuoteSource:
        return Kind::Feed;
    case kIdIdleQuoteRefreshInterval:
        return Kind::Refresh;
    case kIdQuickStartEnabled:
        return Kind::QuickLaunch;
    case kIdTickTickEnabled:
        return Kind::CheckSquare;
    case kIdTickTickRefresh:
        return Kind::Sync;
    case kIdTickTickDisconnect:
        return Kind::Unplug;
    case kIdPlugins:
        return Kind::Connect;
    default:
        return Kind::None;
    }
}

} // namespace settings_ui
