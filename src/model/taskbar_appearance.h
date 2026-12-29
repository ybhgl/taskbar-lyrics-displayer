#pragma once
#include "lyric/lyric_easter_egg_types.h"
#include "model/display_types.h"
#include <cstdint>

// 暂停时隐藏的内容；只在内嵌模式生效，是否处于收起状态由宿主运行期判定。
struct PauseHiddenContent {
    bool lyrics = false;
    bool cover = false;
    bool songInfo = false;
    bool any() const { return lyrics || cover || songInfo; }
    bool operator==(const PauseHiddenContent&) const = default;
};

// 每次提交包含完整的低频外观；播放进度、频谱采样与窗口生命周期独立更新。
struct TaskbarAppearance {
    int frameRate = 1;
    struct SecondaryLyricMode {
        bool translation{};
        bool romanization{};
        bool operator==(const SecondaryLyricMode&) const = default;
    } secondaryLyricMode;
    bool doubleLineLyrics{};
    uint32_t lyricEffects{};
    bool lyricEasterEggs{}; // AI 歌词彩蛋：竖向、小任务栏和极简模式由绘制侧停用
    LyricEggFestival lyricEggFestival{}; // 当天所在法定节假日，仅改变彩蛋外观
    bool lyricPlayedGradient{};
    bool simulateWordByWordLyrics{};
    bool interludeIndicator{};
    InterludeIndicatorStyle interludeIndicatorStyle = InterludeIndicatorStyle::Dots;
    LyricAlignment lyricAlignment{};
    LyricAlignment idleQuoteAlignment{};
    bool songInfoVisible{};
    SongInfoContent songInfoContent{};
    // 悬浮窗口固定为分栏；小任务栏与竖向宽度不足由宿主在运行期退回分栏。
    SongInfoPosition songInfoPosition{};
    SongInfoAlignment songInfoAlignment{};
    bool controlsOnHover{};
    HoverControlStyle hoverControlStyle{};
    InlineControlDisplayMode inlineControlDisplayMode{};
    MediaPopupTrigger floatingCardTrigger{};
    MediaPopupBackground floatingCardBackground{};
    struct FloatingCardBackgroundColor {
        COLORREF color{};
        bool customized{};
        bool operator==(const FloatingCardBackgroundColor&) const = default;
    } floatingCardBackgroundColor;
    IdleQuoteBackground idleQuoteBackground{};
    IdleQuoteBackgroundScope idleQuoteBackgroundScope{};
    bool floatingCardFollowAlbum{};
    bool floatingCardAutoTextContrast{};
    bool floatingCardLyricPanel{};
    AlbumCoverEffect albumCoverEffect{};
    SpectrumStyle spectrumStyle{};
    struct SpectrumColor {
        COLORREF color{};
        bool customized{};
        bool followAlbum{};
        bool operator==(const SpectrumColor&) const = default;
    } spectrumColor;
    struct SpectrumAlbumColor {
        COLORREF color{};
        bool available{};
        bool operator==(const SpectrumAlbumColor&) const = default;
    } spectrumAlbumColor;
    bool spectrumGradient{};
    uint32_t spectrumEffects{};
    bool spectrumBackground{};
    int spectrumOpacity{};
    bool progressBackground{};
    int progressBackgroundOpacity{};
    TaskbarBackground background{};
    int coverBackgroundOpacity{};
    int immersiveBackgroundAdjustment{};
    int dockBackgroundAdjustment{};
    int immersiveBackgroundBlur{};
    int dockBackgroundBlur{};
    DockResourceVisibility dockResourceVisibility{};
    ResourceHardwareSelection resourceHardwareSelection{}; // 资源监视全局硬件选择
    bool resourcePublicNetworkProbe = false; // 公网 IP 与公网延迟探测（默认关闭）
    FloatingLayout floatingLayout{};
    int embeddedWidthPercent = kEmbeddedLengthPercentDefault;
    int embeddedVerticalLengthPercent = kEmbeddedLengthPercentDefault;
    bool albumCoverVisible{};
    bool songTransitionEnabled = true;
    SongTransitionStyle songTransitionStyle = SongTransitionStyle::Slide;
    bool platformIconVisible{};
    PauseHiddenContent pauseHiddenContent;
    bool contextMenuEnabled{};
    bool petVisible = false;
    bool petEmbeddedVisible = false;
    int petRemarkFrequency = 1; // 0 少、1 适中、2 多
    struct FontColors {
        COLORREF played{};
        COLORREF unplayed{};
        int unplayedAlphaPct{};
        COLORREF secondary{};
        bool secondaryCustomized{};
        bool followAlbum{};
        COLORREF albumColor{};
        bool albumColorAvailable{};
        bool operator==(const FontColors&) const = default;
    } fontColors;
    bool fontGlow{};
    bool fontOutline{};
    struct FontGlowColors {
        COLORREF glow{};
        COLORREF outline{};
        bool operator==(const FontGlowColors&) const = default;
    } fontGlowColors;
    bool operator==(const TaskbarAppearance&) const = default;
};

struct MonitorTaskbarSettings;

struct AppearanceContext {
    RenderMode renderMode = RenderMode::Normal;
    bool vertical = false;
    const MonitorTaskbarSettings* monitorSettings = nullptr;
    LyricAppearance lyricAppearance;
    COLORREF playedColor = RGB(49, 194, 124);
    COLORREF albumColor = RGB(49, 194, 124);
    bool albumColorAvailable = false;
    bool lyricAlbumColorAvailable = false;
    COLORREF floatingCardBackground = RGB(255, 255, 255);
    LyricEggFestival festival = LyricEggFestival::None;
};
struct AppSettings;
TaskbarAppearance resolveTaskbarAppearance(const AppSettings& settings,
                                           const AppearanceContext& context);
