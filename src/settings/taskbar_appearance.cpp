#include "model/taskbar_appearance.h"
#include "settings/app_settings.h"
#include "settings/display_rules.h"
#include "ui/lyric_effects.h"
#include <algorithm>

TaskbarAppearance resolveTaskbarAppearance(const AppSettings& settings,
                                           const AppearanceContext& context) {
    const auto* monitor = context.monitorSettings;
    // 悬浮窗口不受系统任务栏方向影响：只有竖向胶囊使用竖排规则。
    const bool floating = monitor && monitor->viewMode == TaskbarViewMode::Floating;
    const bool contextVertical =
        floating ? monitor->floating.style == FloatingStyle::Capsule &&
                       monitor->floating.capsuleVertical
                 : context.vertical;
    const TaskbarViewMode contextViewMode =
        monitor ? monitor->viewMode : settings.taskbarViewMode_;
    const auto constraints = display_rules::resolveConstraints(
        settings, context.renderMode, contextVertical, contextViewMode);
    const bool vertical = constraints.vertical;
    const bool minimal = constraints.minimal;
    // 透明歌词条只承载歌词：临时隐藏封面与歌曲信息并居中，不改写用户的显示偏好。
    const bool floatingBar = monitor && monitor->viewMode == TaskbarViewMode::Floating &&
                             monitor->floating.style == FloatingStyle::LyricBar;
    // 胶囊高度有限：星尘跟唱需要下沉歌词的空间，歌词彩蛋需要背景区域，均临时停用并保留偏好。
    const bool floatingCapsule = monitor && monitor->viewMode == TaskbarViewMode::Floating &&
                                 monitor->floating.style == FloatingStyle::Capsule;
    // 歌词面板自行排布多行歌词：双行歌词与背景彩蛋临时停用，每日一言跟随歌词对齐，
    // 封面与歌曲信息沿用用户的显示开关，均不改写用户偏好。
    const bool floatingPanel = monitor && monitor->viewMode == TaskbarViewMode::Floating &&
                               monitor->floating.style == FloatingStyle::LyricPanel;
    // 扇形面板的圆心在歌词区一侧，居中没有明确的转动方向：保存的居中偏好临时按左对齐显示。
    const bool fanPanel =
        floatingPanel && monitor->floating.panelArrangement == FloatingPanelArrangement::Fan;
    TaskbarAppearance result;
    result.frameRate = settings.frameRate_;
    result.secondaryLyricMode = {
        settings.secondaryLyricEnabled_ && !settings.preferRomanization_,
        settings.secondaryLyricEnabled_ && settings.preferRomanization_};
    result.doubleLineLyrics = vertical || floatingPanel ? false : settings.doubleLineLyricsEnabled_;
    result.lyricEffects =
        floatingCapsule ? settings.lyricEffects_ & ~lyricEffectBit(LyricEffect::Stardust)
                        : settings.lyricEffects_;
    result.lyricEasterEggs = !floatingCapsule && !floatingPanel && settings.aiServiceEnabled_ &&
                             settings.aiEasterEggsEnabled_;
    result.lyricEggFestival = result.lyricEasterEggs ? context.festival : LyricEggFestival::None;
    result.lyricPlayedGradient = settings.lyricPlayedGradient_;
    result.simulateWordByWordLyrics = minimal ? false : settings.simulateWordByWordLyrics_;
    result.interludeIndicator = minimal ? false : settings.interludeIndicator_;
    result.interludeIndicatorStyle = settings.interludeIndicatorStyle_;
    result.lyricAlignment = vertical      ? LyricAlignment::Left
                            : floatingBar ? LyricAlignment::Center
                            : fanPanel && settings.lyricAlignment_ == LyricAlignment::Center
                                ? LyricAlignment::Left
                                : settings.lyricAlignment_;
    result.idleQuoteAlignment = vertical        ? LyricAlignment::Left
                                : floatingBar   ? LyricAlignment::Center
                                : floatingPanel ? result.lyricAlignment
                                                : settings.idleQuoteAlignment_;
    result.songInfoVisible = !floatingBar && settings.songInfoVisible_;
    result.songInfoContent = settings.songInfoContent_;
    // 悬浮窗口各自排布歌曲信息：歌词面板放在头部，胶囊高度不足以叠放，均按分栏显示。
    result.songInfoPosition = floating ? SongInfoPosition::Column : settings.songInfoPosition_;
    result.songInfoAlignment = settings.songInfoAlignment_;
    result.controlsOnHover = settings.hoverPlaybackControls_;
    result.hoverControlStyle = minimal ? HoverControlStyle::Inline : settings.hoverControlStyle_;
    result.inlineControlDisplayMode =
        vertical || (minimal && settings.hoverControlStyle_ != HoverControlStyle::Inline)
            ? InlineControlDisplayMode::Hover
            : settings.inlineControlDisplayMode_;
    result.floatingCardTrigger = settings.floatingCardTrigger_;
    result.floatingCardBackground = settings.floatingCardBackground_;
    result.floatingCardBackgroundColor = {context.floatingCardBackground,
                                          settings.floatingCardBackgroundColorCustomized_};
    result.idleQuoteBackground =
        minimal ? IdleQuoteBackground::None : settings.idleQuoteBackground_;
    result.idleQuoteBackgroundScope =
        minimal ? IdleQuoteBackgroundScope::None : settings.idleQuoteBackgroundScope_;
    result.floatingCardFollowAlbum = settings.floatingCardFollowAlbum_;
    result.floatingCardAutoTextContrast = settings.floatingCardAutoTextContrast_;
    result.floatingCardLyricPanel = settings.floatingCardLyricPanel_;
    result.albumCoverEffect = minimal ? AlbumCoverEffect::Default : settings.albumCoverEffect_;
    result.spectrumStyle = vertical ? SpectrumStyle::Default : settings.spectrumStyle_;
    result.spectrumColor = {settings.spectrumColor_, !vertical && settings.spectrumCustomColor_,
                            !vertical && settings.spectrumFollowAlbum_};
    result.spectrumAlbumColor = {context.albumColor, context.albumColorAvailable};
    result.spectrumGradient = !vertical && settings.spectrumGradient_;
    result.spectrumEffects = settings.spectrumEffects_;
    result.spectrumBackground = minimal || vertical ? false : settings.spectrumBackground_;
    result.spectrumOpacity = settings.spectrumOpacity_;
    result.progressBackground = minimal ? false : settings.progressBackground_;
    result.progressBackgroundOpacity = settings.progressBackgroundOpacity_;
    result.background = minimal ? TaskbarBackground::None
                                : static_cast<TaskbarBackground>(settings.taskbarBackground_);
    result.coverBackgroundOpacity = settings.coverBackgroundOpacity_;
    result.immersiveBackgroundAdjustment =
        monitor ? monitor->immersiveBackgroundAdjustment : settings.immersiveBackgroundAdjustment_;
    result.dockBackgroundAdjustment =
        monitor ? monitor->dockBackgroundAdjustment : settings.dockBackgroundAdjustment_;
    result.immersiveBackgroundBlur =
        monitor ? monitor->immersiveBackgroundBlur : settings.immersiveBackgroundBlur_;
    result.dockBackgroundBlur =
        monitor ? monitor->dockBackgroundBlur : settings.dockBackgroundBlur_;
    DockResourceVisibility resourceVisibility;
    if (monitor) {
        resourceVisibility.embeddedEnabled = monitor->embeddedResourceMonitor;
        resourceVisibility.cpuUsage = monitor->dockResourceCpuUsage;
        resourceVisibility.memoryUsage = monitor->dockResourceMemoryUsage;
        resourceVisibility.download = monitor->dockResourceDownload;
        resourceVisibility.upload = monitor->dockResourceUpload;
        resourceVisibility.gpuUsage = monitor->dockResourceGpuUsage;
        resourceVisibility.cpuFrequency = monitor->dockResourceCpuFrequency;
        resourceVisibility.diskUsage = monitor->dockResourceDiskUsage;
        resourceVisibility.batteryUsage = monitor->dockResourceBatteryUsage;
        resourceVisibility.smallFont = monitor->dockResourceSmallFont;
        resourceVisibility.labelStyle = monitor->dockResourceLabelStyle;
        resourceVisibility.placement = monitor->dockResourcePlacement;
        resourceVisibility.order = monitor->dockResourceOrder;
    } else {
        resourceVisibility.embeddedEnabled = settings.embeddedResourceMonitor_;
        resourceVisibility.cpuUsage = settings.dockResourceCpuUsage_;
        resourceVisibility.memoryUsage = settings.dockResourceMemoryUsage_;
        resourceVisibility.download = settings.dockResourceDownload_;
        resourceVisibility.upload = settings.dockResourceUpload_;
        resourceVisibility.gpuUsage = settings.dockResourceGpuUsage_;
        resourceVisibility.cpuFrequency = settings.dockResourceCpuFrequency_;
        resourceVisibility.diskUsage = settings.dockResourceDiskUsage_;
        resourceVisibility.batteryUsage = settings.dockResourceBatteryUsage_;
        resourceVisibility.smallFont = settings.dockResourceSmallFont_;
        resourceVisibility.labelStyle = settings.dockResourceLabelStyle_;
        resourceVisibility.placement = settings.dockResourcePlacement_;
        resourceVisibility.order = settings.dockResourceOrder_;
    }
    result.dockResourceVisibility = resourceVisibility;
    result.resourceHardwareSelection = settings.resourceHardwareSelection_;
    result.resourcePublicNetworkProbe = settings.resourcePublicNetworkProbe_;
    result.floatingLayout = monitor ? monitor->floating : FloatingLayout{};
    result.embeddedWidthPercent =
        monitor ? std::clamp(monitor->embeddedWidthPercent, kEmbeddedWidthPercentMin,
                             kEmbeddedWidthPercentMax)
                : kEmbeddedLengthPercentDefault;
    result.embeddedVerticalLengthPercent =
        monitor ? std::clamp(monitor->embeddedVerticalLengthPercent,
                             kEmbeddedVerticalLengthPercentMin, kEmbeddedVerticalLengthPercentMax)
                : kEmbeddedLengthPercentDefault;
    result.albumCoverVisible = !floatingBar && settings.albumCoverVisible_;
    result.pauseHiddenContent = {settings.pauseHideLyrics_, settings.pauseHideCover_,
                                 settings.pauseHideSongInfo_};
    result.songTransitionEnabled = settings.songTransitionEnabled_;
    result.songTransitionStyle = settings.songTransitionStyle_;
    result.platformIconVisible = settings.platformIconVisible_;
    result.contextMenuEnabled = settings.taskbarContextMenuEnabled_;
    result.petVisible = settings.petVisible_;
    result.petEmbeddedVisible = settings.petEmbeddedVisible_;
    result.petRemarkFrequency = settings.petRemarkFrequency_;
    result.fontColors = {context.playedColor,
                         context.lyricAppearance.unplayed,
                         context.lyricAppearance.unplayedAlphaPct,
                         context.lyricAppearance.secondaryColor,
                         context.lyricAppearance.secondaryCustom,
                         settings.lyricFollowAlbum_,
                         context.albumColor,
                         context.lyricAlbumColorAvailable};
    result.fontGlow = context.lyricAppearance.glowOn;
    result.fontOutline = context.lyricAppearance.outlineOn;
    result.fontGlowColors = {context.lyricAppearance.glowColor,
                             context.lyricAppearance.outlineColor};
    return result;
}
