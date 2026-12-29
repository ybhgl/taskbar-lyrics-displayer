#include "taskbar_host.h"
#include "diagnostics/self_healing.h"
#include "util/text_encoding.h"
#include "ui/font_sizes.h"
#include <mutex>
#include "lyric/lyric_provider.h"
#include "lyric/simulated_karaoke.h"
#include "media/player_source.h"
#include "ui/taskbar/vinyl_animation.h"
#include "ui/taskbar/vinyl_renderer.h"
#include "ui/taskbar/cover_effects.h"
#include "ui/taskbar/idle_background_renderer.h"
#include "ui/taskbar/lyric_transition.h"
#include "ui/taskbar/color_transition.h"
#include "ui/taskbar/paused_content.h"
#include "ui/taskbar/scene_transition.h"
#include "ui/taskbar/song_overlay_transition.h"
#include "ui/taskbar/lyric_typesetter.h"
#include "ui/taskbar/karaoke_tracker.h"
#include "ui/taskbar/marquee.h"
#include "ui/taskbar/text_scroll.h"
#include "ui/taskbar/lyric_text_renderer.h"
#include "ui/taskbar/interaction.h"
#include "ui/taskbar/lyric_effects_renderer.h"
#include "ui/taskbar/appbar_registration.h"
#include "ui/taskbar/placement.h"
#include "ui/taskbar/popup_cards.h"
#include "ui/taskbar/placement_probe.h"
#include "ui/taskbar/floating_controller.h"
#include "ui/taskbar/floating_renderer.h"
#include "ui/taskbar/lyric_panel_layout.h"
#include "ui/taskbar/lyric_panel_renderer.h"
#include "ui/taskbar/interlude_indicator.h"
using taskbar_detail::FloatingController;
using taskbar_detail::FloatingDockEdge;
using taskbar_detail::FloatingRenderer;
using taskbar_detail::LyricPanelProjection;
using taskbar_detail::WindowPlacement;
#include "ui/taskbar/spectrum_renderer.h"
#include "ui/taskbar/animation_clock.h"
#include "ui/taskbar/frame_scheduler.h"
using taskbar_detail::kImmersiveSpectrumBarCount;
using taskbar_detail::kImmersiveSpectrumWideBarCount;
using taskbar_detail::kImmersiveSpectrumWideZoneThreshold;
using taskbar_detail::kSpectrumBarRadius;
using taskbar_detail::kSpectrumBarW;
using taskbar_detail::kSpectrumBottomPadding;
using taskbar_detail::kSpectrumGap;
using taskbar_detail::monotonicNowMs;
#include "ui/taskbar/render_state.h"
#include "ui/taskbar/platform.h"
#include "ui/taskbar/window_attachment.h"
#include "ui/taskbar/layout.h"

using taskbar_detail::findTrafficMonitorWnd;
using taskbar_detail::InvalidationSnapshot;
using taskbar_detail::isTaskbarCenterAlign;
using taskbar_detail::isValidTaskbarEdge;
using taskbar_detail::isVerticalTaskbarEdge;
using taskbar_detail::kCoverPadding;
using taskbar_detail::kLeftRatio;
using taskbar_detail::kSongInfoLyricGap;
using taskbar_detail::kTextPadding;
using taskbar_detail::kVerticalControlsGap;
using taskbar_detail::kVerticalLyricGap;
using taskbar_detail::LayoutMetrics;
using taskbar_detail::queryKugouTaskbarWindows;
using taskbar_detail::queryTaskbarButtonsUia;
using taskbar_detail::queryTaskbarEdge;
using taskbar_detail::RenderInvalidation;
using taskbar_detail::RenderInvalidationMask;
using taskbar_detail::RenderState;
using taskbar_detail::taskbarCrossPixels;
using taskbar_detail::toMask;
using taskbar_detail::VerticalLayout;
#include "logging/runtime_logger.h"
#include "ui/app_icon.h"
#include "fluent_theme.h"
#include "dock_pet.h"
#include "graphics/composition_renderer.h"
#include "lyric_star.h"
#include "media_control_icons.h"
#include "media_popup.h"
#include "ui/taskbar/resource_panel.h"
#include "ui/taskbar/cover_image.h"
#include "dock_backdrop.h"
#include "graphics/album_glow.h"
#include "graphics/color_contrast.h"
#include "graphics/pixel_luminance.h"
#include "util/dominant_color.h"
#include "platform_icon.h"
#include "progress_popup.h"
#include "resource_detail_popup.h"
#include "resource_hover_panel.h"
#include "pet_bubble.h"
#include "ui/taskbar/pet_remarks.h"
#include "settings_icons.h"
#include "ui/resource_format.h"
#include "song_transition.h"
#include "volume_popup.h"

#include <d2d1.h>
#include <d2d1effects.h>
#include <dwrite.h>
#include <objbase.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <uiautomation.h>
#include <windowsx.h>

#include <algorithm>
#include <utility>
#include <wrl/client.h>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <cwchar>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

constexpr UINT kFrameMessage = WM_APP + 41;
constexpr UINT_PTR kTaskbarAttachTimerId = 3;
constexpr double kTimerPausedMs = 1000.0 / 30.0; // 低渲染/节电/静态跑马灯：~30fps 对齐合成器时钟分频
constexpr double kTimerIdleMs = 100.0;           // 完全无动画与滚动时 10Hz 低唤醒巡检（走等待定时器）
constexpr float kProgressRingMinCoverDip = 20.0f; // 更小的封面留白不足以清晰显示进度环
constexpr UINT kTaskbarAttachRetryMs = 250;
constexpr UINT_PTR kPlacementTimerId = 4;
// 沉浸模式让出任务栏：悬停确认（单次）与显隐过渡/离开检测（轮询）。
constexpr UINT_PTR kImmersiveYieldTimerId = 5;
constexpr UINT_PTR kImmersivePresenceTimerId = 6;
// 点击循环按钮后，模式名短暂显示一会儿（单次定时器）。
constexpr UINT_PTR kRepeatHintTimerId = 7;
constexpr UINT kRepeatHintMs = 1600;
constexpr UINT kImmersiveYieldDelayMs = 100;   // 悬停非控件区多久后让出任务栏
constexpr float kImmersiveControlHitSlopDip = 4.0f; // 沉浸控件命中半径在按钮半径外的余量
constexpr UINT kImmersiveHideMs = TaskbarPresence::kHideMs; // 淡出时长
constexpr UINT kImmersiveShowMs = TaskbarPresence::kShowMs; // 淡入时长
constexpr UINT kImmersivePresencePollMs = 20;
constexpr UINT kAppBarCallbackMessage = WM_APP + 40;
constexpr UINT kPlacementTimerMs = 500; // 隐藏时只拾取避让结果，不运行完整渲染帧
constexpr UINT kProbeIntervalMs = 3000;
constexpr UINT kNoSpaceProbeIntervalMs = 1000;
constexpr ULONGLONG kSlowTickIntervalMs = 250; // 慢速分支（任务栏位置跟踪与避让拾取）固定 250ms 间隔，与刷新率解耦
constexpr wchar_t kWndClassName[] = L"QQMusicLyricTaskbar";

constexpr float kMinWidthDip = 160.0f;
constexpr float kMaxWidthDip = 280.0f;
constexpr float kCompressedMinWidthRatio = 0.5f;
// 只显示音符图标时，窗口沿任务栏方向比厚度略长：悬浮卡片按锚点窗口的长宽比判断任务栏方向。
constexpr float kQuickStartIconExtraLengthDip = 4.0f;
constexpr float kQuickStartIconMaxSizeDip = 20.0f;

constexpr wchar_t kDragPreviewText[] = L"松手固定到这里";
constexpr float kLyricDragThresholdDip = 6.0f;
// 滚动文本左缘（滚出侧）的渐隐宽度
constexpr float kLyricEdgeFadeDip = 18.0f;
// 歌曲信息与歌词之间的分隔间距
constexpr float kSongInfoDividerWidth = 1.0f;
constexpr float kSongInfoDividerInset = 5.0f;
constexpr float kCornerRadius = 8.0f;
// 悬停填充不透明度：落在 WinUI 的 SubtleFillColorSecondary（浅 #09000000≈3.5%、
// 深 #0FFFFFFF≈5.9%）到 ControlFillColorSecondary（深 #15FFFFFF≈8.2%）之间，
// 也与 Windows 11 任务栏按钮自带的 hover 量级一致。
constexpr float kHoverFillAlpha = 0.09f;
// 按压时在悬停填充上加深的倍数，与内嵌控件按钮的按压反馈保持一致。
constexpr float kPressedFillAlphaScale = 1.8f;
constexpr float kVerticalMinLengthDip = 220.0f;

constexpr float kLyricTransitionMs = 280.0f;         // 相邻歌词上下切换时长
constexpr float kSceneTransitionMs = taskbar_detail::SceneTransition::kDurationMs;
constexpr float kSongTransitionTravelDip = 24.0f;    // 切歌时新内容的水平入场距离
constexpr float kLyricPreviewGap = 3.0f;             // 普通双行模式的核心行与下一行间距
constexpr float kLyricPreviewOpacity = 0.90f;        // 下一行预览透明度
constexpr float kSecondaryLyricScale = 0.78f;        // 翻译/罗马音相对用户字号的比例
constexpr int kImmersiveControlPrevious = 0;
constexpr int kImmersiveControlPlayPause = 1;
constexpr int kImmersiveControlNext = 2;
constexpr int kImmersiveControlRepeat = 3;
constexpr int kImmersiveControlVolume = 4;
using taskbar_detail::kInlineControlCount;
using taskbar_detail::kInlineProgressControl;
using taskbar_detail::kInlineSourceControl;
constexpr int kImmersiveControlExit = 6;
// Dock 的快捷应用入口使用独立图标和命中项，沉浸模式不显示。
constexpr int kDockControlQuickApps = 7;
constexpr int kImmersiveControlMenu = 8;
constexpr int kImmersiveControlProgress = 9;
constexpr int kExpandedControlCount = 10;
constexpr float kAppBarHeightDip = 48.0f;
// 悬浮模式光标轮询定时器（逻辑与延迟常量归属 FloatingController）。
constexpr UINT_PTR kFloatingPollTimerId = 8;
// 歌词面板滚轮临时浏览的自动回弹定时器与点击跳转等待兜底定时器。
constexpr UINT_PTR kPanelBrowseReturnTimerId = 9;
constexpr UINT_PTR kResourceDetailTimerId = 10;
constexpr UINT_PTR kPinnedCardTimerId = 11;
constexpr float kImmersiveControlRadiusFactor = 0.24f;
constexpr float kImmersiveControlMinRadius = 8.0f;
constexpr float kImmersiveControlMaxRadius = 12.0f;
constexpr float kImmersiveControlPitchFactor = 3.0f;
constexpr float kLyricPreviewScale =
    fluent::font_sizes::taskbar::previewScale / fluent::font_sizes::taskbar::mainScale;
constexpr float kCompactTaskbarHeightDip = 36.0f;
constexpr float kTaskbarCrossMarginDip = 2.0f;
constexpr float kNativeTaskbarCrossMarginDip = 4.0f;


constexpr float kImmersiveSpectrumClockGap = 10.0f;
constexpr float kDockResourceZoneGap = 10.0f;
constexpr float kDockResourceRightPadding = 3.0f;
// 听歌座位比角色宽，右侧刚好容下头部旁飘出的粒子（最远约到座位 46 DIP 处）。
constexpr float kDockPetSeatW = 48.0f;
constexpr float kEmbeddedPetSeatW = 48.0f;
// 空闲入口由宠物代替音符时的窗口长度，宠物只做漫游，不需要粒子空间。
constexpr float kIdlePetEntryW = 44.0f;
constexpr float kPetLaneMinWidthDip = 44.0f;
// 歌词隐藏且空间不足时，为常驻播放控件保留的紧凑宽度。
constexpr float kPausedPinnedCompactWidthDip = 104.0f;

// 读取注册表 DWORD，失败返回默认值

bool sameLyricLine(const LyricLine& a, const LyricLine& b) {
    if (a.ms != b.ms || a.text != b.text || a.translation != b.translation ||
        a.romanization != b.romanization || a.translationAi != b.translationAi ||
        a.romanizationAi != b.romanizationAi || a.syllableCounts != b.syllableCounts ||
        a.easterEggs != b.easterEggs || a.chars.size() != b.chars.size())
        return false;
    for (size_t i = 0; i < a.chars.size(); ++i) {
        const LyricChar& ac = a.chars[i];
        const LyricChar& bc = b.chars[i];
        if (ac.startMs != bc.startMs || ac.endMs != bc.endMs || ac.text != bc.text)
            return false;
    }
    return true;
}

bool sameLyrics(const std::vector<LyricLine>& a, const std::vector<LyricLine>& b) {
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (!sameLyricLine(a[i], b[i]))
            return false;
    }
    return true;
}

// 媒体卡片歌词面板只需要行时间与原文，按值交给卡片线程。
std::shared_ptr<const std::vector<MediaPopupLyricLine>>
mediaPopupLyrics(const std::vector<LyricLine>& lyrics) {
    auto lines = std::make_shared<std::vector<MediaPopupLyricLine>>();
    lines->reserve(lyrics.size());
    for (const auto& line : lyrics)
        lines->push_back({line.ms, line.text});
    return lines;
}

// 没有歌词时沿用宿主的状态文字（如“歌词加载中…”），歌曲信息类文字不作为提示。
std::wstring mediaPopupLyricPlaceholder(const PresentationFrame& frame) {
    if (!frame.lyrics.empty() || frame.statusTextIsTrackInfo || frame.statusText.empty())
        return L"暂无歌词";
    return frame.statusText;
}

// 这些位表示“需要重新处理什么”，不再分别由多个布尔量表达。它们不是
// 生命周期阶段：阶段使用下面 RenderState 中的枚举表示，失效位只描述待处理工作。
} // namespace

struct TaskbarHost::Impl : std::enable_shared_from_this<TaskbarHost::Impl> {
    using PopupCard = taskbar_popup::PopupCard;

    bool destroying_ = false;
    // 统一居中卡片浮层：同一时刻显示一张卡片（媒体/快捷启动/资源监视），按钮在会话内轮询。
    PopupCard activeCard_ = PopupCard::None;
    // 资源区（快捷启动/资源监视）会话内记住上次显示或手动切换到的卡片，不持久化配置。
    PopupCard rememberedResourceCard_ = PopupCard::QuickStart;
    bool contextMenuActive_ = false;
    uint64_t contextMenuSetMs_ = 0;
    bool unifiedTimerRunning_ = false;
    bool pinnedCursorResting_ = false;
    POINT pinnedCursor_{};
    uint64_t hoverStartMs_ = 0;
    uint64_t outsideSinceMs_ = 0;

    mutable SpectrumRenderer spectrum_;
    SpectrumContext spectrumContext(ID2D1DeviceContext* target = nullptr) const {
        SpectrumContext context;
        context.target = target;
        context.visible = spectrumVisible_;
        context.animations = clientAnimations_;
        context.scene = scene_;
        context.nowMs = frameNowMs_;
        context.style = spectrumStyle_;
        context.customColor = spectrumCustomColor_;
        context.color = spectrumColor_;
        context.followAlbum = spectrumFollowAlbum_;
        context.albumColor = (spectrumFollowAlbum_ && spectrumAlbumColorAvailable_)
                                 ? graphics::adaptColorRefForBackdrop(
                                       spectrumAlbumColor_, effectiveBackdropContext(),
                                       graphics::ColorContrastRole::GraphicAccent)
                                 : spectrumAlbumColor_;
        context.hasAlbumColor = spectrumAlbumColorAvailable_;
        context.gradient = spectrumGradient_;
        context.effects = spectrumEffects_;
        context.background = spectrumBackground_;
        context.opacity = spectrumOpacityPct_;
        context.playedColor = currentLyricColor();
        context.compactHeight = compactTaskbarHeight_;
        context.playing = media.playing;
        context.minimal = isMinimalMode();
        context.stopped = isStoppedMode();
        context.horizontalImmersive = horizontalImmersiveMode();
        return context;
    }
    mutable LyricEffectsRenderer lyricEffectsRenderer_;
    LyricEffectsContext lyricEffectsContext(ID2D1DeviceContext* target = nullptr) const {
        LyricEffectsContext context;
        context.target = target;
        context.lines = &lines;
        context.effects = lyricEffects_;
        context.easterEggs = lyricEasterEggs_;
        context.festival = lyricEggFestival_;
        context.animations = clientAnimations_;
        context.scene = scene_;
        context.currentLine = lyricEffectLayoutLine_;
        context.outgoingLine = outgoingLyricEffectLine_;
        context.currentLayout = typesetter_.resources().lyricLayout_.Get();
        context.outgoingLayout = typesetter_.resources().outgoingLyricLayout_.Get();
        context.width = lyricWidth_;
        context.outgoingWidth = outgoingLyricWidth_;
        context.positionMs = positionMs_;
        context.outgoingDoubleLine = transition_.outgoingDoubleLine();
        context.compactHeight = compactTaskbarHeight_;
        context.doubleLineEnabled = doubleLineLyricsEnabled_;
        context.songInfoAbove = songInfoAboveActive();
        context.color = currentLyricColor();
        context.glow = lyricGlow_;
        context.outline = lyricOutline_;
        context.fontSize = fontSize_;
        context.outlineBrush = brushLyricOutline_.Get();
        context.playing = media.playing;
        context.minimal = isMinimalMode();
        context.stopped = isStoppedMode();
        context.vertical = isVerticalTaskbar();
        context.currentDoubleLine = useDoubleLineLyrics();
        return context;
    }
    LyricTypesetter typesetter_;
    LyricTransition transition_;
    taskbar_detail::ColorTransition lyricColorTransition_;
    VinylAnimation vinyl_;
    taskbar_detail::CoverEffectAnimation coverEffect_;
    RenderState renderState_;
    std::optional<TaskbarAppearance> appearance_;
    unsigned updateDepth_ = 0;
    bool committingUpdates_ = false;
    bool rendering_ = false;
    bool positionPending_ = false;
    bool brushesPending_ = false;
    bool formatsPending_ = false;
    bool paintPending_ = false;
    bool themePending_ = false;
    bool floatingWindowStylePending_ = false;
    bool visibilityPending_ = false;
    bool visibilityPrewarmPending_ = false;
    bool floatingZOrderPending_ = false;
    std::optional<bool> floatingIslandTargetPending_;

    // 完整状态写入期间只收集副作用，最外层提交统一执行资源、定位和绘制。
    class UpdateScope {
    public:
        explicit UpdateScope(Impl& owner) : owner_(owner) { ++owner_.updateDepth_; }
        ~UpdateScope() {
            if (--owner_.updateDepth_ == 0 && !owner_.committingUpdates_)
                owner_.commitPendingUpdates();
        }
        UpdateScope(const UpdateScope&) = delete;
        UpdateScope& operator=(const UpdateScope&) = delete;
    private:
        Impl& owner_;
    };

    void commitPendingUpdates() {
        committingUpdates_ = true;
        // 定位产生的同步窗口消息可能追加设置更新；先处理完主题、资源、样式、灵动岛与位置，再显窗和绘制。
        while (themePending_ || formatsPending_ || brushesPending_ ||
               floatingWindowStylePending_ || floatingIslandTargetPending_.has_value() ||
               positionPending_ || floatingZOrderPending_ || visibilityPending_) {
            if (std::exchange(themePending_, false))
                syncEffectiveTheme();
            if (std::exchange(formatsPending_, false))
                recreateFormats();
            if (std::exchange(brushesPending_, false))
                createLyricBrushes();
            if (std::exchange(floatingWindowStylePending_, false))
                syncFloatingWindowStyle();
            if (const auto target = std::exchange(floatingIslandTargetPending_, std::nullopt))
                startFloatingIslandAnimation(*target);
            if (std::exchange(positionPending_, false))
                adjustPosition();
            if (std::exchange(floatingZOrderPending_, false))
                ensureFloatingFallbackZOrder(true);
            // 显窗（及其首帧预热）必须在本轮追加的资源、样式与定位全部处理完之后执行。
            if (themePending_ || formatsPending_ || brushesPending_ ||
                floatingWindowStylePending_ || floatingIslandTargetPending_.has_value() ||
                positionPending_ || floatingZOrderPending_)
                continue;
            if (std::exchange(visibilityPending_, false))
                reconcileWindowVisibility(std::exchange(visibilityPrewarmPending_, false));
        }
        committingUpdates_ = false;
        if (std::exchange(paintPending_, false))
            flushRenderRequest();
    }

    void applyAppearance(const TaskbarAppearance& value) {
        const auto lifetime = shared_from_this();
        if (appearance_ && *appearance_ == value)
            return;
        hoverTip_.hide();
        sourceWheelRemainder_ = 0;
        const UpdateScope update(*this);
        // 关闭切歌动画或更换样式时撤下进行中的转场，新样式从下一次切歌开始。
        const bool disableSongTransition =
            (!value.songTransitionEnabled &&
             (!appearance_ || appearance_->songTransitionEnabled)) ||
            (appearance_ && appearance_->songTransitionStyle != value.songTransitionStyle);
        applyTextAppearance(value);
        applyPopupAppearance(value);
        applyPlaybackVisualAppearance(value);
        applyBackgroundAppearance(value);
        applyCoverAndFontAppearance(value);
        appearance_ = value;
        if (disableSongTransition)
            cancelSongTransition();
        refreshFrameTimer();
    }

    void applyTextAppearance(const TaskbarAppearance& value) {
        if (!appearance_ || appearance_->secondaryLyricMode != value.secondaryLyricMode)
            setSecondaryLyricMode(value.secondaryLyricMode.translation,
                                  value.secondaryLyricMode.romanization);
        if (!appearance_ || appearance_->doubleLineLyrics != value.doubleLineLyrics)
            setDoubleLineLyrics(value.doubleLineLyrics);
        if (!appearance_ ||
            appearance_->simulateWordByWordLyrics != value.simulateWordByWordLyrics)
            setSimulateWordByWordLyrics(value.simulateWordByWordLyrics);
        if (!appearance_ || appearance_->interludeIndicator != value.interludeIndicator)
            setInterludeIndicator(value.interludeIndicator);
        if (!appearance_ || appearance_->interludeIndicatorStyle != value.interludeIndicatorStyle)
            setInterludeIndicatorStyle(value.interludeIndicatorStyle);
        if (!appearance_ || appearance_->lyricEffects != value.lyricEffects)
            setLyricEffects(value.lyricEffects);
        if (!appearance_ || appearance_->lyricEasterEggs != value.lyricEasterEggs)
            setLyricEasterEggs(value.lyricEasterEggs);
        if (!appearance_ || appearance_->lyricEggFestival != value.lyricEggFestival) {
            lyricEggFestival_ = value.lyricEggFestival;
            requestFrame();
        }
        if (!appearance_ || appearance_->lyricAlignment != value.lyricAlignment)
            setLyricAlignment(value.lyricAlignment);
        if (!appearance_ || appearance_->idleQuoteAlignment != value.idleQuoteAlignment)
            setIdleQuoteAlignment(value.idleQuoteAlignment);
        if (!appearance_ || appearance_->songInfoVisible != value.songInfoVisible)
            setSongInfoVisible(value.songInfoVisible);
        if (!appearance_ || appearance_->songInfoContent != value.songInfoContent ||
            appearance_->songInfoPosition != value.songInfoPosition ||
            appearance_->songInfoAlignment != value.songInfoAlignment)
            setSongInfoLayout(value.songInfoContent, value.songInfoPosition,
                              value.songInfoAlignment);
    }

    void applyPopupAppearance(const TaskbarAppearance& value) {
        if (!appearance_ || appearance_->songTransitionEnabled != value.songTransitionEnabled)
            mediaPopup.setSongTransitionEnabled(value.songTransitionEnabled);
        if (!appearance_ || appearance_->songTransitionStyle != value.songTransitionStyle)
            mediaPopup.setSongTransitionStyle(value.songTransitionStyle);
        if (!appearance_ || appearance_->controlsOnHover != value.controlsOnHover)
            setControlsOnHover(value.controlsOnHover);
        if (!appearance_ || appearance_->hoverControlStyle != value.hoverControlStyle)
            setHoverControlStyle(value.hoverControlStyle);
        if (!appearance_ || appearance_->inlineControlDisplayMode != value.inlineControlDisplayMode)
            setInlineControlDisplayMode(value.inlineControlDisplayMode);
        if (!appearance_ || appearance_->floatingCardTrigger != value.floatingCardTrigger)
            setFloatingCardTrigger(value.floatingCardTrigger);
        if (!appearance_ || appearance_->floatingCardBackground != value.floatingCardBackground)
            setFloatingCardBackground(value.floatingCardBackground);
        if (!appearance_ ||
            appearance_->floatingCardBackgroundColor != value.floatingCardBackgroundColor)
            setFloatingCardBackgroundColor(value.floatingCardBackgroundColor.color,
                                           value.floatingCardBackgroundColor.customized);
        if (!appearance_ || appearance_->idleQuoteBackground != value.idleQuoteBackground)
            setIdleQuoteBackground(value.idleQuoteBackground);
        if (!appearance_ || appearance_->idleQuoteBackgroundScope != value.idleQuoteBackgroundScope)
            setIdleQuoteBackgroundScope(value.idleQuoteBackgroundScope);
        if (!appearance_ || appearance_->floatingCardFollowAlbum != value.floatingCardFollowAlbum)
            setFloatingCardFollowAlbum(value.floatingCardFollowAlbum);
        if (!appearance_ ||
            appearance_->floatingCardAutoTextContrast != value.floatingCardAutoTextContrast)
            setFloatingCardAutoTextContrast(value.floatingCardAutoTextContrast);
        if (!appearance_ || appearance_->floatingCardLyricPanel != value.floatingCardLyricPanel)
            mediaPopup.setLyricPanelEnabled(value.floatingCardLyricPanel);
        applyResourceCardTheme(value);
    }

    void applyResourceCardTheme(const TaskbarAppearance& value) {
        PopupCardTheme theme;
        theme.enabled = true;
        theme.mode = value.floatingCardBackground;
        theme.color = value.floatingCardBackgroundColor.color;
        theme.colorCustomized = value.floatingCardBackgroundColor.customized;
        theme.followAlbum = value.floatingCardFollowAlbum;
        theme.autoTextContrast = value.floatingCardAutoTextContrast;
        theme.albumColorAvailable = media.hasDominantColor;
        theme.albumColor = media.hasDominantColor ? media.dominantColor : fluent::accentColor();
        theme.albumPaletteAvailable = media.hasDominantColor;
        theme.albumPalette = media.albumPalette;
        theme.flowEnabled = clientAnimations_ && !isRenderMode(RenderMode::Low);
        // 使用宿主当前生效档位，多显示器下全屏降档只作用于目标宿主。
        theme.renderMode = static_cast<int>(renderState_.mode());
        resourceHoverPanel_.setCardTheme(theme);
        resourceDetailPopup_.setCardTheme(theme);
    }

    void applyPlaybackVisualAppearance(const TaskbarAppearance& value) {
        if (!appearance_ || appearance_->albumCoverEffect != value.albumCoverEffect)
            setAlbumCoverEffect(value.albumCoverEffect);
        if (!appearance_ || appearance_->spectrumStyle != value.spectrumStyle)
            setSpectrumStyle(value.spectrumStyle);
        if (!appearance_ || appearance_->spectrumColor != value.spectrumColor)
            setSpectrumColor(value.spectrumColor.color, value.spectrumColor.customized,
                             value.spectrumColor.followAlbum);
        if (!appearance_ || appearance_->spectrumAlbumColor != value.spectrumAlbumColor)
            setSpectrumAlbumColor(value.spectrumAlbumColor.color,
                                  value.spectrumAlbumColor.available);
        if (!appearance_ || appearance_->spectrumGradient != value.spectrumGradient)
            setSpectrumGradient(value.spectrumGradient);
        if (!appearance_ || appearance_->spectrumEffects != value.spectrumEffects)
            setSpectrumEffects(value.spectrumEffects);
        if (!appearance_ || appearance_->spectrumBackground != value.spectrumBackground)
            setSpectrumBackground(value.spectrumBackground);
        if (!appearance_ || appearance_->spectrumOpacity != value.spectrumOpacity)
            setSpectrumOpacity(value.spectrumOpacity);
        if (!appearance_ || appearance_->progressBackground != value.progressBackground)
            setProgressBackground(value.progressBackground);
        if (!appearance_ ||
            appearance_->progressBackgroundOpacity != value.progressBackgroundOpacity)
            setProgressBackgroundOpacity(value.progressBackgroundOpacity);
    }

    void applyBackgroundAppearance(const TaskbarAppearance& value) {
        if (!appearance_ || appearance_->background != value.background)
            setBackground(value.background);
        if (!appearance_ || appearance_->coverBackgroundOpacity != value.coverBackgroundOpacity)
            setCoverBackgroundOpacity(value.coverBackgroundOpacity);
        if (!appearance_ ||
            appearance_->immersiveBackgroundAdjustment != value.immersiveBackgroundAdjustment)
            setImmersiveBackgroundAdjustment(value.immersiveBackgroundAdjustment);
        if (!appearance_ || appearance_->dockBackgroundAdjustment != value.dockBackgroundAdjustment)
            setDockBackgroundAdjustment(value.dockBackgroundAdjustment);
        if (!appearance_ || appearance_->immersiveBackgroundBlur != value.immersiveBackgroundBlur)
            setImmersiveBackgroundBlur(value.immersiveBackgroundBlur);
        if (!appearance_ || appearance_->dockBackgroundBlur != value.dockBackgroundBlur)
            setDockBackgroundBlur(value.dockBackgroundBlur);
        if (!appearance_ || appearance_->dockResourceVisibility != value.dockResourceVisibility)
            setDockResourceVisibility(value.dockResourceVisibility);
        if (!appearance_ ||
            appearance_->resourceHardwareSelection != value.resourceHardwareSelection)
            setResourceHardwareSelection(value.resourceHardwareSelection);
        if (!appearance_ ||
            appearance_->resourcePublicNetworkProbe != value.resourcePublicNetworkProbe)
            setResourcePublicNetworkProbe(value.resourcePublicNetworkProbe);
        if (!appearance_ || appearance_->floatingLayout != value.floatingLayout)
            setFloatingLayout(value.floatingLayout);
        if (!appearance_ || appearance_->embeddedWidthPercent != value.embeddedWidthPercent ||
            appearance_->embeddedVerticalLengthPercent != value.embeddedVerticalLengthPercent)
            setEmbeddedLength(value.embeddedWidthPercent, value.embeddedVerticalLengthPercent);
    }

    void applyCoverAndFontAppearance(const TaskbarAppearance& value) {
        if (!appearance_ || appearance_->lyricPlayedGradient != value.lyricPlayedGradient)
            requestFrameAndFlush();
        if (!appearance_ || appearance_->albumCoverVisible != value.albumCoverVisible)
            setAlbumCoverVisible(value.albumCoverVisible);
        if (!appearance_ || appearance_->pauseHiddenContent != value.pauseHiddenContent) {
            pausedContent_.setHiddenContent(value.pauseHiddenContent);
            syncPausedContent();
        }
        if (!appearance_ || appearance_->platformIconVisible != value.platformIconVisible)
            setPlatformIconVisible(value.platformIconVisible);
        if (!appearance_ || appearance_->contextMenuEnabled != value.contextMenuEnabled)
            contextMenuEnabled_ = value.contextMenuEnabled;
        if (!appearance_ || appearance_->petVisible != value.petVisible)
            setPetVisible(value.petVisible);
        if (!appearance_ || appearance_->petEmbeddedVisible != value.petEmbeddedVisible)
            setPetEmbeddedVisible(value.petEmbeddedVisible);
        if (!appearance_ || appearance_->petRemarkFrequency != value.petRemarkFrequency) {
            petRemarkFrequency_ = value.petRemarkFrequency;
            petRemarkScheduleDirty_ = true;
        }
        if (!appearance_ || appearance_->fontColors != value.fontColors)
            setFontColors(value.fontColors.played, value.fontColors.unplayed,
                          value.fontColors.unplayedAlphaPct, value.fontColors.secondary,
                          value.fontColors.secondaryCustomized, value.fontColors.followAlbum,
                          value.fontColors.albumColor, value.fontColors.albumColorAvailable);
        if (!appearance_ || appearance_->fontGlow != value.fontGlow)
            setFontGlow(value.fontGlow);
        if (!appearance_ || appearance_->fontOutline != value.fontOutline)
            setFontOutline(value.fontOutline);
        if (!appearance_ || appearance_->fontGlowColors != value.fontGlowColors)
            setFontGlowColors(value.fontGlowColors.glow, value.fontGlowColors.outline);
    }

    HINSTANCE inst = nullptr;
    HWND hwnd = nullptr;
    bool timerRunning_ = false;
    double timerMs_ = 0;
    bool timerVSync_ = true;
    taskbar_detail::FrameScheduler frameScheduler_;
    bool placementTimerRunning_ = false;
    double displayRefreshHz_ = 60.0;
    std::wstring frameDisplayName_;
    bool displaySuspended_ = false;
    bool powerSaving_ = false;
    bool allowOverlap_ = false;
    bool embeddedAutoWidth_ = true;
    int embeddedMaxWidthDip_ = kEmbeddedMaxWidthDefault;
    bool probeReady_ = false;
    TaskbarPlacementStatus placementStatus_ = TaskbarPlacementStatus::Unavailable;
    // 当前空间下显示频谱后的放置结果；当前已无法放置时为 Unavailable。仅由 calculateWindowPlacement 写入。
    TaskbarPlacementStatus spectrumPlacementStatus_ = TaskbarPlacementStatus::Unavailable;
    std::function<void(TaskbarPlacementStatus)> onPlacementStatusChanged_;
    std::vector<std::pair<int, int>> diagOccupiedIntervals_;
    WindowPlacement diagLastPlacement_{};
    mutable std::mutex diagMutex_;
    TaskbarHostDiagnostics diagSnapshot_;

    static const char* placementStatusDiagName(TaskbarPlacementStatus status) noexcept {
        switch (status) {
        case TaskbarPlacementStatus::Safe:
            return "Safe";
        case TaskbarPlacementStatus::Compressed:
            return "Compressed";
        case TaskbarPlacementStatus::Relocated:
            return "Relocated";
        case TaskbarPlacementStatus::ForcedOverlap:
            return "ForcedOverlap";
        case TaskbarPlacementStatus::NoSpace:
            return "NoSpace";
        default:
            return "Unavailable";
        }
    }

    void publishDiagnosticsSnapshot() {
        TaskbarHostDiagnostics snap;
        snap.monitorDeviceName = targetMonitorDeviceName_;
        snap.viewMode = viewMode_;
        snap.renderMode = renderState_.mode();
        snap.displayed = isWindowVisible();
        snap.verticalTaskbar = isVerticalTaskbar();
        snap.verticalSystemTaskbar = isVerticalSystemTaskbar();
        snap.compactTaskbar = compactTaskbarHeight_ > 0.0f;
        snap.placementStatus = placementStatus_;
        snap.spectrumPlacementStatus = spectrumPlacementStatus();
        snap.allowOverlap = allowOverlap_;
        snap.visibilitySuppressed = renderState_.visibilitySuppressed();
        snap.displaySuspended = displaySuspended_;
        snap.powerSaving = powerSaving_;
        snap.dpi = dpi_;
        if (hwnd && IsWindow(hwnd))
            GetWindowRect(hwnd, &snap.windowRect);
        else
            snap.windowRect = RECT{diagLastPlacement_.x, diagLastPlacement_.y,
                                   diagLastPlacement_.x + diagLastPlacement_.width,
                                   diagLastPlacement_.y + diagLastPlacement_.height};
        snap.availableMajor = diagLastPlacement_.availableMajor;
        snap.probeReady = probeReady_;
        snap.uiaButtonCount = uiaButtons_.size();
        snap.kugouWindowCount = kugouTaskbarWindows_.size();
        snap.hasTrafficMonitor = !IsRectEmpty(&rcTrafficMonitor_);
        snap.occupiedIntervals = diagOccupiedIntervals_;
        snap.deviceGeneration = renderer.deviceGeneration();
        snap.lastUpdateTickMs = GetTickCount64();
        std::lock_guard<std::mutex> lock(diagMutex_);
        diagSnapshot_ = std::move(snap);
    }

    // 任务栏句柄与子部件
    HWND taskbar_ = nullptr;
    HMONITOR targetMonitor_ = nullptr;
    std::wstring targetMonitorDeviceName_;
    TaskbarWindowAttachment attachment_;
    ULONGLONG floatingZOrderCooldownUntilMs_ = 0;
    AppBarRegistration appBar_;
    AppBarEdge appBarEdge_ = AppBarEdge::Top;
    HWND notify_ = nullptr;
    bool notifyIsSecondaryClock_ = false;
    HWND start_ = nullptr;
    RECT rcTaskbar_{};        // 任务栏屏幕坐标（缓存）
    RECT rcNotify_{};         // 通知区屏幕坐标（缓存）
    RECT rcStart_{};          // 开始按钮屏幕坐标（缓存，找不到时为空）
    RECT rcTrafficMonitor_{}; // TrafficMonitor 屏幕坐标（缓存，未运行时为 empty）
    // 任务栏 XAML 按钮（开始/搜索/任务视图/小组件/应用图标）包围矩形缓存（屏幕坐标）。
    // 以上探测数据由工作线程产出、UI 线程拾取（由 PlacementProbe 交付）
    std::vector<RECT> uiaButtons_;
    // 酷狗进程中与任务栏相交的可见窗口（屏幕坐标）。
    std::vector<RECT> kugouTaskbarWindows_;
    UINT dpi_ = 96;
    bool centerAlign_ = true;
    UINT taskbarEdge_ = ABE_BOTTOM;
    bool lightTheme_ = false;
    TaskbarAnchorSpec anchor_ = TaskbarAnchorSpec::outerEnd();

    // 工作线程只持有独立状态，不持有 Impl；窗口销毁只发停止信号，不能 join。
    // 最后一个持有者负责回收尚未拾取的结果，允许跨进程调用晚于窗口销毁返回。
    PlacementProbe placementProbe_;

    // 歌词状态：sourceLines_ 保持原始歌词不变，lines 为渲染使用的派生视图。
    std::vector<LyricLine> sourceLines_;
    std::vector<LyricLine> lines;
    std::wstring statusText = L"等待播放…";
    bool statusTextIsTrackInfo = false;
    bool idleMusicNote_ = false; // 来自展示帧；是否实际显示由 idleMusicNoteVisible 判定
    std::function<void()> onStatusTextCycleCompleted_;
    int currentLine = -1;
    int64_t positionMs_ = 0; // 播放进度（每帧更新），驱动逐字高亮
    PlaybackPatch playbackAnchor_;
    std::function<std::array<float, kPresentationSpectrumBands>()> spectrumReader_;
    ULONGLONG lastFrameTick_ = 0;
    // 帧间隔诊断：上一帧 onTimer 总耗时，以及上次帧消息以来 render 与 Present 的累计耗时。
    ULONGLONG lastFrameWorkMs_ = 0;
    ULONGLONG frameRenderMs_ = 0;
    ULONGLONG framePresentMs_ = 0;
    std::function<void()> onClose_;
    DisplayScene scene_ = DisplayScene::NoPlayback;
    std::wstring trackKey_;
    uint64_t requestGeneration_ = 0;
    uint64_t frameRevision_ = 0;

    // 任务栏默认字体独立于用户选择的界面字体。
    float fontSize_ = fluent::font_sizes::taskbar::base;
    float compactTaskbarHeight_ = 0.0f;
    std::wstring fontFamily_ = kDefaultUiFontFamily;
    LyricFontStyle fontStyle_ = LyricFontStyle::Normal;
    int fontWeight_ = kDefaultFontWeight;

    // 媒体信息
    OverlayMediaInfo media;
    IdlePresentation idle;
    CoverImage cover_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> platformIconBmp;

    // 交互
    std::function<void()> tick;
    // 竖向排版或小任务栏状态变化时通知主线程（回调已合并为最多一个待处理请求）。
    std::function<void()> onOrientationChanged_;
    unsigned publishedOrientation_ = 0;
    static constexpr unsigned kOrientationVertical = 1u;
    static constexpr unsigned kOrientationCompact = 2u;

    void publishOrientation() {
        const unsigned flags = (isVerticalTaskbar() ? kOrientationVertical : 0u) |
                               (compactTaskbarHeight_ > 0.0f ? kOrientationCompact : 0u);
        if (flags == publishedOrientation_)
            return;
        publishedOrientation_ = flags;
        if (onOrientationChanged_)
            onOrientationChanged_();
    }
    std::function<void(MediaControl, uint64_t, int64_t)> onControl;
    std::function<void(const std::wstring&)> onSourceOpen;
    TaskbarTooltip hoverTip_;
    std::wstring pressedCoverSource_;
    std::function<void()> onImmersiveExit;
    std::function<void(TaskbarContextMenuRequest)> onContextMenu;
    std::function<void(POINT)> onImmersiveMenu;
    std::function<void(POINT)> onDockQuickApps;
    std::function<void()> onElevatedRestart;
    std::function<void(const std::wstring&)> onIdleAppOpen;
    std::function<void(const ResourceHardwareCatalog&)> onResourceHardwareCatalog;
    std::function<void(TaskbarAnchorSpec)> onAnchorChanged_;
    std::function<void(std::vector<TaskbarAnchorOption>)> onAnchorOptionsChanged_;
    std::vector<TaskbarAnchorOption> publishedAnchorOptions_;
    bool mouseOver_ = false;
    // 鼠标位于歌词面板的歌曲信息区（内容坐标判定），仅在面板播放控件可用时置位。
    bool panelInfoHover_ = false;
    bool resourceHovered_ = false;
    bool resourceLaunchEnabled_ = false;
    std::wstring resourceLaunchApp_;
    DWORD lastResourceClickTime_ = 0;
    POINT lastResourceClickPos_{};
    bool resourceDetailPending_ = false;
    DockResourceMetric pendingResourceDetail_ = DockResourceMetric::Cpu;
    std::wstring pendingResourceDetailId_;
    POINT pendingResourceDetailPoint_{};
    // 统一卡片打开时记录触发光标位置，卡片切换与尺寸变化沿用同一锚点避免漂移。
    POINT unifiedAnchorPoint_{};
    bool unifiedAnchorSet_ = false;
    bool resourceHoverSuppressedByMedia_ = false;
    ResourceHardwareSelection resourceHardwareSelection_;
    bool resourcePublicNetworkProbe_ = false;
    bool hasPublishedResourceCatalog_ = false;
    ResourceHardwareCatalog lastPublishedResourceCatalog_;
    ResourceHoverPanel resourceHoverPanel_;
    ResourceDetailPopup resourceDetailPopup_;
    bool verticalResourceHovered_ = false;
    bool trackingLeave_ = false;
    int immersiveControlHover_ = -1;
    int inlineControlHover_ = -1;
    bool inlineSourcePressed_ = false;
    // 本次按下松开后会展开悬浮卡片：只有这种按下才绘制整窗按压反馈。
    bool pressOpensCard_ = false;
    int sourceWheelRemainder_ = 0;
    int immersiveControlPressed_ = -1;
    uint64_t pressedControlSessionGeneration_ = 0;
    bool controlsOnHover_ = true;
    bool contextMenuEnabled_ = true;
    HoverControlStyle hoverControlStyle_ = HoverControlStyle::Inline;
    InlineControlDisplayMode inlineControlDisplayMode_ = InlineControlDisplayMode::Hover;
    MediaPopupTrigger floatingCardTrigger_ = MediaPopupTrigger::Hover;
    MediaPopup mediaPopup;
    bool mediaPopupEnabled_ = false;

    // 沉浸模式默认覆盖任务栏；鼠标悬停在播放控件以外的区域时淡出并隐藏窗口，
    // 把任务栏交还给用户，鼠标离开任务栏后再淡入恢复。
    using ImmersivePresence = TaskbarPresence::Phase;
    TaskbarPresence presence_;
    TaskbarDragGesture drag_;
    std::vector<taskbar_detail::TaskbarAnchorSlot> dragAnchors_;
    bool dragVertical_ = false;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> dragPreviewLayout_;
    bool dragPreviewLayoutVertical_ = false;
    float dragPreviewTextWidth_ = 0.0f;
    float dragPreviewTextHeight_ = 0.0f;
    taskbar_detail::MarqueeState dragPreviewScroll_;
    ULONGLONG dragPreviewScrollTickMs_ = 0;
    bool dragPreviewScrollAnimating_ = false;
    bool immersiveYieldArmed_ = false;
    bool immersivePresenceTimerRunning_ = false;

    // 应用音量（内嵌控件音量图标 + 悬停滑块浮窗）
    AppVolumeState appVolume_;
    AudioMixerState audioMixer_; // 其他应用的音量，仅转交浮窗与媒体卡片展示
    VolumePopup volumePopup_;
    std::function<void(AppVolumeRequest)> onAppVolume;
    bool volumeHover_ = false;

    // 音量浮窗可展开：当前播放器可控，或开启了其他应用且存在可控的其他应用。
    bool volumeControlAvailable() const {
        return appVolume_.available || (audioMixer_.enabled && !audioMixer_.apps.empty());
    }
    // 播放进度（内嵌控件进度图标 + 悬停单行滑块浮窗）
    ProgressPopup progressPopup_;
    bool progressHover_ = false;

    bool inlineProgressAvailable() const {
        return scene_ != DisplayScene::Idle && scene_ != DisplayScene::NoPlayback &&
               media.canSeek && media.durationMs > 0;
    }

    void syncProgressPopup() {
        progressPopup_.setProgress(media.sessionGeneration, positionMs_, media.durationMs,
                                   inlineProgressAvailable());
    }

    void hideProgressPopup() {
        progressHover_ = false;
        progressPopup_.onAnchorLeave();
        progressPopup_.hide();
    }

    KaraokeTracker karaoke_;
    TextScroll scroll_;
    LyricTextRenderer lyricTextRenderer_;

    // 滚动字幕（歌名、歌手、歌词独立滚动）
    float titleWidth_ = 0.0f;
    float titleHeight_ = 0.0f;
    float artistWidth_ = 0.0f;
    float artistHeight_ = 0.0f;
    float lyricWidth_ = 0.0f;
    float lyricHeight_ = 0.0f;
    float secondaryWidth_ = 0.0f;
    float secondaryHeight_ = 0.0f;
    std::wstring lastTitle_;
    std::wstring lastArtist_;
    std::wstring lastLyric_;
    std::wstring lastSecondary_;
    std::wstring clockTimeText_;
    std::wstring clockDateText_;
    uint64_t clockMinuteKey_ = 0;
    ResourcePanel resourcePanel_;
    ULONGLONG lastSlowTickMs_ = 0; // 上次慢速分支执行时刻

    // 渲染

    CompositionRenderer renderer;
    uint64_t deviceGeneration_ = 0;
    // 沉浸模式切歌时，歌曲内容会先绘制到独立的 DirectComposition 表面。
    // 绘制辅助函数统一从这里取目标，普通帧保持使用交换链上下文。
    ID2D1DeviceContext* drawTargetOverride_ = nullptr;
    int lyricEffectLayoutLine_ = -1;
    int outgoingLyricEffectLine_ = -1;
    uint32_t lyricEffects_ = 0;
    bool lyricEasterEggs_ = false;
    LyricEggFestival lyricEggFestival_ = LyricEggFestival::None;
    bool lyricFxWasAnimating_ = false;

    // 侧边任务栏使用独立的竖排布局；中文/符号逐字排列，连续英文片段整组旋转。
    // 横向布局仍保留给上下任务栏和逐字时间轴计算，避免两种排版互相改变测量结果。
    // 行切换动画保留上一帧的布局，避免新行直接替换导致文字瞬移。
    bool lyricLayoutDoubleLine_ = false;
    float outgoingLyricWidth_ = 0.0f;
    float outgoingLyricHeight_ = 0.0f;
    float verticalLyricWidth_ = 0.0f;
    float verticalLyricHeight_ = 0.0f;
    bool verticalLyricRotated_ = false;
    VerticalLyricColumns verticalLyricColumns_;
    float outgoingVerticalLyricWidth_ = 0.0f;
    float outgoingVerticalLyricHeight_ = 0.0f;
    bool outgoingVerticalLyricRotated_ = false;
    VerticalLyricColumns outgoingVerticalLyricColumns_;
    float outgoingLyricBlockHeight_ = 0.0f;
    float outgoingLyricScrollOffset_ = 0.0f;
    bool outgoingLyricDualCopy_ = false;
    float outgoingSecondaryWidth_ = 0.0f;
    float outgoingSecondaryHeight_ = 0.0f;
    float outgoingSecondaryScrollOffset_ = 0.0f;
    bool outgoingSecondaryDualCopy_ = false;
    float outgoingNextLyricWidth_ = 0.0f;
    float outgoingNextLyricHeight_ = 0.0f;
    float nextLyricWidth_ = 0.0f;
    float nextLyricHeight_ = 0.0f;

    // 行过渡目标：currentLine 是逻辑当前行；transition_.target() 是本次动画要进入的行，
    // transition_.pending() 是动画期间收到的最新目标（latest-frame-wins，只覆盖不累积），
    // 动画结束收尾时统一消费，不让旧的结束逻辑覆盖新行。

    ULONGLONG frameNowMs_ = 0;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushBg_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushHover_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushText_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushDim_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushBtn_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushBtnDisabled_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushLyric_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushLyricDim_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushLyricGlow_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushLyricOutline_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushLyricSecondary_;
    std::wstring repeatHintText_;     // 提示词文本（等回读结果确定后再填）
    int repeatHintTarget_ = -1;       // 本次点击期望的模式；>=0 表示正在等结果
    ULONGLONG repeatHintUntil_ = 0;   // 提示词消失时刻（0 表示未激活）
    taskbar_detail::TaskbarVinylRenderer vinylRenderer_;
    taskbar_detail::TaskbarCoverEffectRenderer coverEffectRenderer_;
    COLORREF rawLyricColor_ = RGB(49, 194, 124);      // 未经 APCA 适配的原始已播放色
    bool lyricFollowAlbum_ = false;
    COLORREF lyricAlbumColor_ = RGB(49, 194, 124);
    bool lyricAlbumColorAvailable_ = false;
    graphics::BackdropMetrics sampledBackdrop_{};
    bool hasSampledBackdrop_ = false;
    ULONGLONG lastBackdropSampleMs_ = 0;
    RECT lastBackdropSampleRect_{};
    std::optional<bool> lastLyricPreferDark_;
    COLORREF lyricColor_ = RGB(49, 194, 124);         // 实际渲染用已播放颜色，默认 QQ 绿
    COLORREF lyricUnplayedColor_ = RGB(49, 194, 124); // 逐字未播放颜色
    int lyricUnplayedAlphaPct_ = 45;                  // 逐字未播放不透明度（%）
    COLORREF lyricGlowColor_ = RGB(49, 194, 124);     // 光晕颜色
    COLORREF lyricOutlineColor_ = RGB(0, 0, 0);       // 描边颜色
    COLORREF lyricSecondaryColor_ = RGB(49, 194, 124); // 辅助歌词（翻译/罗马音）颜色
    bool lyricSecondaryCustom_ = false;               // 未自定义时辅助歌词沿用主题弱化色
    bool lyricGlow_ = false;                          // 光晕开关
    bool lyricOutline_ = false;                       // 描边开关
    bool translationEnabled_ = true;
    bool romanizationEnabled_ = false;
    bool doubleLineLyricsEnabled_ = false;
    bool simulateWordByWordLyrics_ = false;
    LyricAlignment lyricAlignment_ = LyricAlignment::Left;
    LyricAlignment idleQuoteAlignment_ = LyricAlignment::Left;
    IdleQuoteBackground idleQuoteBackground_ = IdleQuoteBackground::None;
    IdleQuoteBackgroundScope idleQuoteBackgroundScope_ = IdleQuoteBackgroundScope::DailyQuote;
    // 封面、歌曲信息与歌词的实际显示结果由用户开关和暂停收起状态共同决定，
    // 只由 syncContentVisibility（含收起尺寸动画结束或取消时的延后提交）写入。
    struct ContentVisibility {
        bool lyrics = true;
        bool cover = true;
        bool songInfo = true;
        bool operator==(const ContentVisibility&) const = default;
    };
    taskbar_detail::PausedContent pausedContent_;
    std::optional<ContentVisibility> pendingContentVisibility_;
    bool songInfoEnabled_ = true;
    bool albumCoverEnabled_ = true;
    bool lyricAreaVisible_ = true;
    // 歌词隐藏期间，悬停使窗口展开以容纳播放控件；空间不足时本次悬停不再重试。
    bool pausedControlsExpanded_ = false;
    // 最近一次内容增减前的内嵌控件位置，只由 captureInlineControlsSlide 写入，仅在独立尺寸动画期间使用。
    struct InlineControlsSlide {
        float firstCenter = 0.0f;
        float windowWidth = 0.0f;
    };
    std::optional<InlineControlsSlide> inlineControlsSlide_;
    bool pausedExpandBlocked_ = false;
    bool songInfoVisible_ = true;
    SongInfoContent songInfoContent_ = SongInfoContent::TitleArtistAlbum;
    SongInfoPosition songInfoPosition_ = SongInfoPosition::Column;
    SongInfoAlignment songInfoAlignment_ = SongInfoAlignment::Center;
    // 主歌词字号的标准行高：歌词上方模式据此固定歌曲信息行与歌词的位置，不随每行内容跳动。
    float lyricReferenceHeight_ = 0.0f;
    bool albumCoverVisible_ = true;
    bool platformIconVisible_ = false;
    AlbumCoverEffect albumCoverEffect_ = AlbumCoverEffect::Default;
    bool clientAnimations_ = true;
    // 渲染模式：0 正常；1 低渲染（播放中也固定 ~30fps）；2 完全停止（窗口隐藏、
    // 帧定时器停止、GPU 设备释放，数据状态保留在内存）；3 极简（保留歌词刷新率，
    // 仅关闭附加视觉、媒体卡片和切歌弹窗）
    // 频谱：基色可跟随已播放色、专辑主题色或自定义色（createLyricBrushes），
    // bands 由 UI 线程每帧写入
    SpectrumStyle spectrumStyle_ = SpectrumStyle::Default;
    COLORREF spectrumColor_ = RGB(49, 194, 124);
    bool spectrumCustomColor_ = false;
    bool spectrumFollowAlbum_ = false;
    COLORREF spectrumAlbumColor_ = RGB(49, 194, 124);
    bool spectrumAlbumColorAvailable_ = false;
    bool spectrumGradient_ = false;
    uint32_t spectrumEffects_ = 0;
    bool spectrumBackground_ = false;
    int spectrumOpacityPct_ = 40;
    // 播放进度背景：与背景波浪互斥，颜色取专辑主色（无封面时回退系统强调色）
    bool progressBackground_ = false;
    int progressBackgroundOpacityPct_ = 25;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushProgressBg_;
    // 任务栏歌词背景：封面模糊（GaussianBlur → Scale 效果链 + 主题遮罩）或纯色；
    // 画在最底层，可与进度背景、背景波浪叠加
    TaskbarBackground background_ = TaskbarBackground::None;
    int coverBackgroundOpacityPct_ = 60;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushBackground_;
    // 沉浸模式使用完整任务栏客户区；AppBar 使用独立的 Shell 工作区协议。
    TaskbarViewMode viewMode_ = TaskbarViewMode::Embedded;
    // 悬浮模式的位置、灵动岛与交互态由 FloatingController 与 FloatingRenderer 持有；宿主只负责桥接。
    FloatingController floating_;
    FloatingRenderer floatingRenderer_;
    // 歌词面板：滚动位置与非焦点行排版缓存。歌词替换时递增版本，面板据此直接跳到新焦点行。
    taskbar_detail::LyricPanelScroll panelScroll_;
    taskbar_detail::LyricPanelRenderer panelRows_;
    uint64_t panelLyricsRevision_ = 0;
    uint64_t panelScrollRevision_ = 0;
    // 滚动时间轴结束后还需提交一帧停在目标行的画面。
    bool panelScrollFinalRendered_ = true;
    int panelLyricHover_ = -1;
    int panelLyricPressed_ = -1;
    uint64_t panelLyricPressedRevision_ = 0;
    int panelWheelRemainder_ = 0;
    // 最近一次绘制的可见行几何，供悬停与点击命中测试直接复用。
    std::vector<taskbar_detail::LyricPanelRowGeometry> panelRenderedRows_;
    taskbar_detail::LyricPanelLayoutParams panelRenderedLayout_{};
    taskbar_detail::LyricPanelFan panelRenderedFan_{};
    uint64_t panelRenderedRevision_ = 0;
    bool interludeIndicator_ = false;
    InterludeIndicatorStyle interludeIndicatorStyle_ = InterludeIndicatorStyle::Dots;
    bool interludeWasActive_ = false;
    taskbar_detail::InterludeAudioEnvelope interludeAudio_;
    // 倾斜面板的窗口区域：只让投影后的面板接收鼠标，四角透明区交给下层窗口。
    bool panelRegionApplied_ = false;
    std::array<POINT, 4> panelRegionQuad_{};
    graphics::AlbumGlowPainter albumGlow_;
    // 内嵌模式歌词区长度百分比（横向宽度 / 竖向高度），由应用层按显示器下发。
    int embeddedWidthPercent_ = kEmbeddedLengthPercentDefault;
    int embeddedVerticalLengthPercent_ = kEmbeddedLengthPercentDefault;
    std::function<void(FloatingLayout)> onFloatingLayoutChanged_;
    std::function<void(FloatingToolAction)> onFloatingTool_;
    int immersiveBackgroundBlurPct_ = 88;
    int dockBackgroundBlurPct_ = 88;
    int immersiveBackgroundAdjustment_ = 0;
    int dockBackgroundAdjustment_ = 0;
    bool backgroundBlurSupported_ = true;
    DockBackdrop dockBackdrop_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushIdleWarm_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushIdleCool_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushIdleAccent_;
    DockPet dockPet_;
    // 用户是否显示伴听宠物；关闭时歌词区不再为宠物预留座位。
    bool petVisible_ = true;
    // 用户是否在内嵌模式显示伴听宠物，需同时开启 petVisible_。
    bool petEmbeddedVisible_ = false;
    // 最近一次内嵌定位是否容得下宠物座位；只由 calculateWindowPlacement 写入。
    bool embeddedPetSeat_ = false;
    // 伴听宠物已见到的曲目（title|artist），用于检测"播放中切歌"并触发雀跃。
    std::wstring dockPetTrack_;
    // AI 宠物编排：完整帧写入，时间线在绘制宠物时按需重建；只在宿主线程读写。
    PetChoreography petChoreography_;
    taskbar_detail::PetTimeline petTimeline_;
    bool petTimelineDirty_ = true;
    // 上一次查询编排时的播放位置；-1 表示没有可比较的位置，不触发点缀动作。
    int64_t petLastPositionMs_ = -1;
    // AI 宠物评论：完整帧写入，本次播放的说话安排在绘制宠物时按需重建；只在宿主线程读写。
    PetRemarks petRemarks_;
    std::vector<taskbar_detail::PetRemarkCue> petRemarkSchedule_;
    bool petRemarkScheduleDirty_ = true;
    int petRemarkFrequency_ = 1;
    // 本次运行中当前曲目连续播放的次数，切歌时复位为 1，只用于挑选评论，不保存。
    int petPlayCount_ = 1;
    int64_t petRemarkLastPositionMs_ = -1;
    // 说话期间暂停编排的点缀动作；气泡提前关闭时一并结束。
    ULONGLONG petSpeakingUntilMs_ = 0;
    PetBubble petBubble_;
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> dragPreviewStroke_;
    bool spectrumVisible_ = false;
    Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> coverClip_;
    Microsoft::WRL::ComPtr<ID2D1Layer> coverLayer_;
    // 滚动歌词左缘渐隐：固定两停止点，渐变轴每帧按滚动偏移更新
    // 右缘渐隐带：完全位于歌词区右缘之外的留白（到频谱/窗口边缘的间隙），
    // 不遮挡可读区域内的文字
    // 歌曲信息与歌词之间的悬浮分隔线，使用上下渐隐的主题色画刷
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> songInfoDividerBrush_;
    media_control::Geometry controlGeometry;
    taskbar_detail::SceneTransition sceneTransition_;
    struct SongContentTransition {
        ULONGLONG startMs = 0;
        bool compositorLayer = false;
        bool pendingConsumed = false;
        bool finishRequested = false;
    };
    std::optional<SongContentTransition> songContentTransition_;
    // 淡化、擦除、封面翻转：上一帧画面作为合成覆盖层盖在新内容上。
    taskbar_detail::SongOverlayTransition songOverlay_;
    bool songRootAnimationInstalled_ = false;
    int lastPxW_ = 0;
    int lastPxH_ = 0;
    int lastLogicalPxW_ = 0;
    int lastLogicalPxH_ = 0;
    // 滚动与逐字平滑分别报告是否仍在变化，静止且无脏状态时跳过整帧重绘。
    // 光晕/描边离屏缓存：glow+outline+本体三层只合成一次，滚动/淡变时做 DrawImage 平移，
    // 避免每帧对主歌词重复 16+ 次 DrawTextLayout。转场同时绘制旧/新布局，透明歌词条第二行
    // 也可能带效果，缓存保留四个槽位避免同帧互相驱逐。布局、画刷或效果组合变化时由效果缓存的失效代次控制。

    bool isWindowVisible() const {
        return renderState_.windowPhase() == RenderState::WindowPhase::Visible;
    }

    bool isSessionVisible() const { return renderState_.sessionVisible(); }

    bool isRenderMode(RenderMode mode) const { return renderState_.mode() == mode; }

    bool isStoppedMode() const { return isRenderMode(RenderMode::Stopped); }

    bool isLyricTransitionPending() const {
        return transition_.phase() == LyricTransition::Phase::Pending;
    }

    bool isLyricTransitionActive() const {
        return transition_.phase() == LyricTransition::Phase::Running;
    }

    bool isLyricTransitionInProgress() const {
        return transition_.phase() != LyricTransition::Phase::Idle;
    }

    void setLyricTransitionPending() { transition_.setPhase(LyricTransition::Phase::Pending); }

    void setLyricTransitionActive() { transition_.setPhase(LyricTransition::Phase::Running); }

    void clearLyricTransitionPhase() { transition_.setPhase(LyricTransition::Phase::Idle); }

    bool isLyricDCompActive() const {
        return renderState_.dcompTransitionPhase() == RenderState::DCompTransitionPhase::Active;
    }

    bool isLyricDCompEndRequested() const {
        return renderState_.dcompTransitionPhase() ==
               RenderState::DCompTransitionPhase::EndRequested;
    }

    void requestLyricDCompEnd() {
        if (isLyricDCompActive())
            renderState_.setDCompTransitionPhase(RenderState::DCompTransitionPhase::EndRequested);
    }

    void clearLyricDCompState() {
        renderState_.setDCompTransitionPhase(RenderState::DCompTransitionPhase::Inactive);
    }

    bool isSongTransitionPending() const { return renderState_.songTransitionPending(); }

    void setSongTransitionPending(bool pending) { renderState_.setSongTransitionPending(pending); }

    bool usesSongContentTransition() const {
        return !songTransitionUsesOutgoingFrame() &&
               (isExpandedView() || (!isVerticalTaskbar() && embeddedResourceVisible()));
    }

    SongTransitionStyle songTransitionStyle() const {
        return appearance_ ? appearance_->songTransitionStyle : SongTransitionStyle::Slide;
    }

    bool songTransitionUsesOutgoingFrame() const {
        return song_transition::usesOutgoingFrame(songTransitionStyle());
    }

    float songTransitionDurationMs() const {
        return song_transition::durationMs(songTransitionStyle());
    }

    bool songCoverFlipHidesCover() const {
        return songOverlay_.hidesCover();
    }

    bool immersiveSongContentLayerActive() const {
        return songContentTransition_ && songContentTransition_->compositorLayer;
    }

    bool isSceneResizeActive() const { return sceneTransition_.resizing(); }

    void requestInvalidation(RenderInvalidation value) { renderState_.requestInvalidation(value); }

    void requestInvalidation(RenderInvalidationMask mask) {
        renderState_.requestInvalidation(mask);
    }

    bool isInvalidated(RenderInvalidation value) const { return renderState_.isInvalidated(value); }

    void requestFrame() { requestInvalidation(RenderInvalidation::Paint); }

    void flushRenderRequest() {
        if (updateDepth_ != 0 || committingUpdates_) {
            paintPending_ = true;
            return;
        }
        if (rendering_) {
            requestFrame();
            return;
        }
        if (displaySuspended_)
            return;
        if (isWindowVisible() && hwnd)
            render();
    }

    void requestFrameAndFlush() {
        requestFrame();
        flushRenderRequest();
    }

    bool isExpandedView() const {
        return viewMode_ == TaskbarViewMode::Immersive || viewMode_ == TaskbarViewMode::AppBar;
    }

    bool isAppBarView() const { return viewMode_ == TaskbarViewMode::AppBar; }

    bool isFloatingView() const { return viewMode_ == TaskbarViewMode::Floating; }

    // 任务栏内容的深浅色；悬浮窗口开启背景颜色反转时与任务栏主题相反。
    bool effectiveLightTheme() const {
        const bool light = !fluent::isDarkMode(fluent::ThemeTarget::Taskbar);
        return isFloatingView() && floating_.invertBackground() ? !light : light;
    }

    // 反转开关或展示模式变化后原地刷新主题画刷，避免整套销毁设备链造成闪烁。
    void syncEffectiveTheme() {
        if (updateDepth_ != 0) {
            themePending_ = true;
            return;
        }
        const bool light = effectiveLightTheme();
        if (light == lightTheme_)
            return;
        lightTheme_ = light;
        updateBackdropSolidColor();
        if (brushBg_.Get()) {
            applyThemeBrushColors();
            songInfoDividerBrush_.Reset();
            lyricTextRenderer_.invalidate();
        }
        syncAdaptedColors(false);
        requestInvalidation(RenderInvalidation::Paint);
    }

    bool isFloatingBar() const { return floating_.isBar(isFloatingView()); }

    bool isFloatingPanel() const { return floating_.isPanel(isFloatingView()); }

    // Dock 与悬浮模式脱离任务栏，不参与任务栏附着、避让探测和紧凑高度适配。
    bool isDetachedView() const { return isAppBarView() || isFloatingView(); }

    bool resourceMonitoringEnabled() const {
        return resourcePanel_.visibility().hasAnyMetric() &&
               (isAppBarView() || (viewMode_ == TaskbarViewMode::Embedded &&
                                   resourcePanel_.visibility().embeddedEnabled));
    }

    bool embeddedResourceVisible() const {
        return viewMode_ == TaskbarViewMode::Embedded &&
               resourcePanel_.visibility().embeddedEnabled &&
               resourcePanel_.visibility().hasAnyMetric() && !isVerticalTaskbar();
    }

    bool embeddedResourceAtStart() const {
        return embeddedResourceVisible() &&
               resourcePanel_.visibility().placement == ResourcePlacement::Start;
    }

    // 暂停收起后没有任何播放内容可显示，窗口只剩资源区、宠物或音符图标。
    bool pausedEntryOnly() const {
        return !lyricAreaVisible_ && !albumCoverVisible_ && !songInfoVisible_ &&
               !pausedControlsExpanded_ && !pinnedInlineControlsConfigured();
    }

    bool embeddedResourceOnly() const {
        return embeddedResourceVisible() &&
               ((scene_ == DisplayScene::Idle && statusText.empty()) || pausedEntryOnly());
    }

    bool verticalResourceVisible() const {
        return viewMode_ == TaskbarViewMode::Embedded &&
               resourcePanel_.visibility().embeddedEnabled &&
               resourcePanel_.visibility().hasAnyMetric() && isVerticalTaskbar();
    }

    bool verticalResourceOnly() const {
        return verticalResourceVisible() &&
               ((scene_ == DisplayScene::Idle && statusText.empty()) || pausedEntryOnly());
    }

    // 播放器未启动且没有空闲文字，或暂停后内容全部隐藏时，没有资源监视的入口收成一小段。
    // 沉浸模式常驻横栏已有控件和时钟，不走这段。
    bool idleCompactEntry() const {
        if (embeddedResourceVisible() || verticalResourceVisible())
            return false;
        return pausedEntryOnly() ||
               (idleMusicNote_ && scene_ == DisplayScene::Idle && statusText.empty() &&
                viewMode_ != TaskbarViewMode::Immersive);
    }

    // 宠物已经出现在空闲入口上时，音符不再重复占位。
    bool idleMusicNoteVisible() const {
        if (!idleCompactEntry())
            return false;
        if (embeddedPetSeatW() > 0.0f)
            return false;
        if (isAppBarView() && dockPetMode() != DockPetMode::Hidden)
            return false;
        return true;
    }

    // 内嵌窗口在空闲入口收窄：有宠物座位时按宠物宽度，否则按图标大小。
    bool idleMusicNoteOnly() const {
        return idleCompactEntry() && viewMode_ == TaskbarViewMode::Embedded;
    }

    float idleCompactLengthDip(int crossPx) const {
        const float iconLength = dip(crossPx) + kQuickStartIconExtraLengthDip;
        if (!embeddedPetAllowed())
            return iconLength;
        // 宠物窗口也要比任务栏厚度略长，悬浮卡片才能按长宽比判断横向任务栏。
        return std::max(iconLength, kIdlePetEntryW);
    }

    float resourceZoneWidth() const { return resourcePanel_.width(); }

    float embeddedResourceExtra() const {
        if (embeddedResourceOnly())
            return resourceZoneWidth() + 2.0f * kTextPadding;
        return embeddedResourceVisible() ? resourceZoneWidth() + kDockResourceZoneGap : 0.0f;
    }

    float embeddedResourceLeftOffset() const {
        return embeddedResourceAtStart() ? embeddedResourceExtra() : 0.0f;
    }

    float embeddedResourceRightExtra() const {
        return embeddedResourceVisible() && !embeddedResourceAtStart() ? embeddedResourceExtra()
                                                                       : 0.0f;
    }

    // 内嵌宠物只在横向标准高度任务栏上显示，极简模式下不预留座位。
    bool embeddedPetAllowed() const {
        return petVisible_ && petEmbeddedVisible_ && viewMode_ == TaskbarViewMode::Embedded &&
               !isVerticalTaskbar() && compactTaskbarHeight_ <= 0.0f && !isMinimalMode();
    }

    // 宠物座位是窗口最右端的最后一项，位于资源区或频谱之后；空闲入口的座位即整个入口。
    float embeddedPetSeatW() const {
        if (!embeddedPetSeat_ || !embeddedPetAllowed())
            return 0.0f;
        return idleMusicNoteOnly() ? kIdlePetEntryW : kEmbeddedPetSeatW;
    }

    float embeddedTrailingExtra() const {
        return embeddedResourceRightExtra() + embeddedPetSeatW();
    }

    void setEmbeddedPetSeat(bool on) {
        if (embeddedPetSeat_ == on)
            return;
        embeddedPetSeat_ = on;
        requestInvalidation(toMask(RenderInvalidation::Layout) | toMask(RenderInvalidation::Text) |
                            toMask(RenderInvalidation::Paint));
    }

    // ---------- 暂停时隐藏内容 ----------

    // 歌词区是否改为显示播放控件：歌词可见时由悬停决定，歌词隐藏后由展开状态决定；
    // 常驻控件放不下时没有歌词可让位，直接占用剩余区域。
    bool inlineControlsRequested() const {
        if (!controlsOnHover_ || hoverControlStyle_ != HoverControlStyle::Inline)
            return false;
        if (lyricAreaVisible_)
            return mouseOver_;
        return pausedControlsExpanded_ || pinnedInlineControlsConfigured();
    }

    // 歌词隐藏时左侧栏沿用播放时按基准长度分到的宽度，收起前后封面与歌名位置不变。
    float pausedLeadingWidth(float heightDip) const {
        const float slot = coverSlotWidth(heightDip);
        return songInfoVisible_ ? std::max(embeddedBaseLengthDip(false) * kLeftRatio,
                                           slot + taskbar_detail::kMinSongInfoWidth)
                                : slot;
    }

    float hoverControlsIdealWidth(float heightDip) const {
        return taskbar_detail::inlineHoverControlsIdealWidth(
            heightDip, media.canRepeat, media.canSwitchSource, inlineProgressAvailable());
    }

    float verticalPausedBaseLength(float widthDip) const {
        return taskbar_detail::verticalPausedLength(
            widthDip, albumCoverVisible_, pausedControlsExpanded_, media.canSwitchSource,
            resourceMonitoringEnabled() ? resourcePanel_.verticalHeight(widthDip) : 0.0f,
            inlineProgressAvailable());
    }

    struct PausedLength {
        float compressed = 0.0f;
        float minimum = 0.0f;
        float maximum = 0.0f;
    };

    // 歌词隐藏时窗口沿任务栏方向的长度，不含横向资源区与宠物座位；
    // 常驻控件的完整宽度由定位入口追加到最小与最大长度，这里只计入压缩时的紧凑宽度。
    PausedLength pausedContentLength(float crossDip, bool vertical) const {
        if (vertical) {
            const float base = verticalPausedBaseLength(crossDip);
            if (!songInfoVisible_)
                return {base, base, base};
            const float minimum =
                std::max(base, taskbar_detail::kVerticalSongInfoLengthDip * 0.5f);
            return {minimum, minimum, base + taskbar_detail::kVerticalSongInfoLengthDip};
        }
        const bool pinned = pinnedInlineControlsConfigured();
        float extra = 0.0f;
        if (pinned)
            extra = lyricStartPadding();
        else if (pausedControlsExpanded_)
            extra = hoverControlsIdealWidth(crossDip);
        else if (!songInfoVisible_)
            // 只剩封面时左右留白相同；长度须大于厚度，悬浮卡片才能判断任务栏方向。
            extra = crossDip + 1.0f - coverSlotWidth(crossDip);
        PausedLength length;
        length.minimum = coverSlotWidth(crossDip) + extra +
                         (songInfoVisible_ ? taskbar_detail::kMinSongInfoWidth : 0.0f);
        length.maximum = pausedLeadingWidth(crossDip) + extra;
        length.compressed = length.minimum + (pinned ? kPausedPinnedCompactWidthDip : 0.0f);
        return length;
    }

    ContentVisibility currentContentVisibility() const {
        return {lyricAreaVisible_, albumCoverVisible_, songInfoVisible_};
    }

    ContentVisibility effectivePlacementVisibility() const {
        return pendingContentVisibility_.value_or(currentContentVisibility());
    }

    // 延后隐藏期间，定位计算按目标显示状态求终点几何；绘制与命中继续读取当前显示状态。
    class PlacementVisibilityScope {
    public:
        explicit PlacementVisibilityScope(Impl& owner)
            : owner_(owner), saved_(owner.currentContentVisibility()),
              active_(owner.pendingContentVisibility_.has_value()) {
            if (active_) {
                owner_.lyricAreaVisible_ = owner_.pendingContentVisibility_->lyrics;
                owner_.albumCoverVisible_ = owner_.pendingContentVisibility_->cover;
                owner_.songInfoVisible_ = owner_.pendingContentVisibility_->songInfo;
            }
        }
        ~PlacementVisibilityScope() {
            if (active_) {
                owner_.lyricAreaVisible_ = saved_.lyrics;
                owner_.albumCoverVisible_ = saved_.cover;
                owner_.songInfoVisible_ = saved_.songInfo;
            }
        }
        PlacementVisibilityScope(const PlacementVisibilityScope&) = delete;
        PlacementVisibilityScope& operator=(const PlacementVisibilityScope&) = delete;

    private:
        Impl& owner_;
        ContentVisibility saved_;
        bool active_ = false;
    };

    float settledWidthDip() const {
        const auto* target = sceneTransition_.independentResizeTarget();
        return target ? dip(target->width) : 0.0f;
    }

    // 独立尺寸动画期间横向布局参考的稳定宽度：
    // 延后隐藏封面或歌曲信息时按较宽一端排布，避免收起首帧挤压左侧栏；其余情况按终点宽度。
    float layoutSettledWidthDip() const {
        const auto* target = sceneTransition_.independentResizeTarget();
        if (!target)
            return 0.0f;
        if (pendingContentVisibility_) {
            if (const auto* origin = sceneTransition_.independentResizeOrigin())
                return dip(std::max(origin->width, target->width));
        }
        return dip(target->width);
    }

    // 传给横向布局的左侧栏固定宽度；歌词可见时为 0，按原比例分配。
    float pausedLayoutLeadingWidth(DisplayScene scene, float widthDip, float heightDip) const {
        if (lyricAreaVisible_ || !songInfoVisible_)
            return 0.0f;
        const float settled = layoutSettledWidthDip();
        const float available = (settled > 0.0f ? settled : widthDip) -
                                trailingExtraForScene(scene, widthDip) -
                                (pausedControlsExpanded_ ? hoverControlsIdealWidth(heightDip) : 0.0f);
        return std::clamp(available, 1.0f, pausedLeadingWidth(heightDip));
    }

    // 内容增减前记下已显示的内嵌控件位置，随后的尺寸动画从这里移动到终点；控件未显示时清空。
    void captureInlineControlsSlide() {
        float centers[kInlineControlCount]{};
        float cy = 0.0f;
        float radius = 0.0f;
        int pxW = 0;
        int pxH = 0;
        const bool shown = inlineControlsLayout(centers, cy, radius);
        logicalClientPixelSize(pxW, pxH);
        inlineControlsSlide_.reset();
        if (shown)
            inlineControlsSlide_ = InlineControlsSlide{centers[0], dip(pxW)};
    }

    bool applyContentVisibility(const ContentVisibility& next, bool captureControlsSlide = true) {
        const bool lyricsChanged = lyricAreaVisible_ != next.lyrics;
        const bool coverChanged = albumCoverVisible_ != next.cover;
        const bool songInfoChanged = songInfoVisible_ != next.songInfo;
        if (!lyricsChanged && !coverChanged && !songInfoChanged)
            return false;
        if (captureControlsSlide)
            captureInlineControlsSlide();
        else
            inlineControlsSlide_.reset();
        lyricAreaVisible_ = next.lyrics;
        albumCoverVisible_ = next.cover;
        songInfoVisible_ = next.songInfo;
        // 播放控件随布局移动，悬停状态与锚定在按钮上的浮窗不再对应原位置，由下一次鼠标移动重新判定。
        inlineControlHover_ = -1;
        volumeHover_ = false;
        volumePopup_.hide();
        hideProgressPopup();
        if (lyricsChanged) {
            pausedControlsExpanded_ = false;
            pausedExpandBlocked_ = false;
            resetLyricTransition();
            requestInvalidation(toMask(RenderInvalidation::Text) |
                                toMask(RenderInvalidation::Layout));
        }
        if (coverChanged) {
            if (!next.cover)
                platformIconBmp.Reset();
            requestInvalidation(toMask(RenderInvalidation::PlatformIcon) |
                                toMask(RenderInvalidation::Text));
        }
        const bool songInfoAbove = songInfoPosition_ == SongInfoPosition::AboveLyrics;
        if (songInfoChanged || (lyricsChanged && songInfoAbove)) {
            scroll_.resetTitle();
            scroll_.resetArtist();
            requestInvalidation(RenderInvalidation::SongInfo);
            // 歌词上方模式随歌曲信息或歌词的显示生效或解除，翻译与双行歌词需要按新状态重新排版。
            if (songInfoAbove) {
                resetLyricTransition();
                requestInvalidation(toMask(RenderInvalidation::Text) |
                                    toMask(RenderInvalidation::Layout));
            }
        }
        if (coverChanged || songInfoChanged)
            syncFloatingPanelHeader();
        return true;
    }

    bool commitPendingContentVisibility() {
        if (!pendingContentVisibility_)
            return false;
        const ContentVisibility pending = *std::exchange(pendingContentVisibility_, std::nullopt);
        if (!applyContentVisibility(pending, false))
            return false;
        requestFrame();
        return true;
    }

    // 按用户开关和暂停收起状态更新各项内容的实际显示，返回是否变化；定位与重绘由调用方负责。
    // deferHide 为 true 时，封面或歌曲信息的隐藏延后到独立尺寸动画结束，让收起过程与展开对称。
    bool syncContentVisibility(bool deferHide = false) {
        // 按下与拖动期间保持布局，松开后由帧定时器补上。
        if (drag_.pressed() || drag_.dragging())
            return false;
        pausedContent_.update(
            {.eligible = viewMode_ == TaskbarViewMode::Embedded && isTaskbarMediaScene(scene_),
             .playing = media.playing,
             .interacting = mouseOver_ || mediaPopup.isVisible() || volumePopup_.isVisible() ||
                            progressPopup_.isVisible()},
            monotonicNowMs());
        const ContentVisibility desired{
            !pausedContent_.hidesLyrics(),
            albumCoverEnabled_ && !pausedContent_.hidesCover(),
            songInfoEnabled_ && !pausedContent_.hidesSongInfo(),
        };
        const ContentVisibility current = currentContentVisibility();
        const ContentVisibility effective = effectivePlacementVisibility();
        if (desired == effective) {
            if (!deferHide && pendingContentVisibility_) {
                pendingContentVisibility_.reset();
                return applyContentVisibility(desired, false);
            }
            return false;
        }
        // 收起封面或歌曲信息时先保持原绘制内容，等尺寸动画到达终点后再隐藏；
        // 若有内容恢复显示或不允许延后，立即同步到目标状态。
        const bool canDefer =
            deferHide && viewMode_ == TaskbarViewMode::Embedded && clientAnimations_ &&
            !isMinimalMode() && isWindowVisible() && !drag_.dragging() &&
            !(desired.lyrics && !current.lyrics) && !(desired.cover && !current.cover) &&
            !(desired.songInfo && !current.songInfo);
        if (canDefer) {
            const bool lyricsHiding = current.lyrics && !desired.lyrics;
            const bool coverHiding = current.cover && !desired.cover;
            // 歌曲信息位于歌词上方且歌词一并隐藏时随歌词立刻收起，避免动画期间短暂退回左侧栏。
            const bool songInfoHiding =
                current.songInfo && !desired.songInfo &&
                !(lyricsHiding && songInfoPosition_ == SongInfoPosition::AboveLyrics);
            if (coverHiding || songInfoHiding) {
                const ContentVisibility immediate{
                    desired.lyrics,
                    coverHiding ? true : desired.cover,
                    songInfoHiding ? true : desired.songInfo,
                };
                pendingContentVisibility_ = desired;
                applyContentVisibility(immediate);
                return true;
            }
        }
        pendingContentVisibility_.reset();
        return applyContentVisibility(desired) || effective != current;
    }

    // 歌词隐藏期间悬停时为播放控件展开窗口，返回是否变化。展开后放不下或离开指针时保持收起。
    bool updatePausedControls() {
        if (drag_.pressed() || drag_.dragging())
            return false;
        if (!mouseOver_)
            pausedExpandBlocked_ = false;
        const bool wanted =
            !lyricAreaVisible_ && controlsOnHover_ &&
            hoverControlStyle_ == HoverControlStyle::Inline && !pinnedInlineControlsConfigured() &&
            (mouseOver_ || (pausedControlsExpanded_ &&
                            (volumePopup_.isVisible() || progressPopup_.isVisible())));
        if (wanted == pausedControlsExpanded_)
            return false;
        if (!wanted) {
            pausedControlsExpanded_ = false;
            inlineControlHover_ = -1;
            return true;
        }
        if (pausedExpandBlocked_)
            return false;
        const bool petSeat = embeddedPetSeat_;
        pausedControlsExpanded_ = true;
        WindowPlacement target;
        POINT cursor{};
        const bool fits = placementAvailable(calculateWindowPlacement(target, false)) &&
                          GetCursorPos(&cursor) && cursor.x >= target.x &&
                          cursor.x < target.x + target.width && cursor.y >= target.y &&
                          cursor.y < target.y + target.height;
        if (fits)
            return true;
        pausedControlsExpanded_ = false;
        pausedExpandBlocked_ = true;
        setEmbeddedPetSeat(petSeat);
        return false;
    }

    // 内容增减使用独立的尺寸动画；不能播放动画时直接提交延后隐藏并定位。
    void relayoutPausedContent() {
        WindowPlacement from;
        WindowPlacement to;
        const bool animated =
            viewMode_ == TaskbarViewMode::Embedded && clientAnimations_ && !isMinimalMode() &&
            isWindowVisible() && !drag_.dragging() && effectiveWindowPlacement(from) &&
            placementAvailable(calculateWindowPlacement(to)) &&
            sceneTransition_.beginResize(from, to, monotonicNowMs(), false);
        if (!animated) {
            commitPendingContentVisibility();
            requestInvalidation(RenderInvalidation::Layout);
            adjustPosition();
        }
        refreshFrameTimer();
        requestFrameAndFlush();
    }

    void syncPausedContent() {
        const bool contentChanged = syncContentVisibility(true);
        const bool controlsChanged = updatePausedControls();
        if (controlsChanged && pausedControlsExpanded_)
            commitPendingContentVisibility();
        if (contentChanged || controlsChanged)
            relayoutPausedContent();
    }

    bool expandedControlVisible(int index) const {
        if (index < 0 || index >= kExpandedControlCount)
            return false;
        if (index == kImmersiveControlRepeat)
            return media.canRepeat;
        if (index == kImmersiveControlProgress)
            return inlineProgressAvailable();
        if (index == kInlineSourceControl)
            return media.canSwitchSource;
        if (index == kDockControlQuickApps)
            return isAppBarView();
        return true;
    }

    int expandedControlCount() const {
        int count = 0;
        for (int i = 0; i < kExpandedControlCount; ++i) {
            if (expandedControlVisible(i))
                ++count;
        }
        return count;
    }

    bool shouldShowWindow() const {
        if (!hwnd || isStoppedMode() || !isSessionVisible() || renderState_.visibilitySuppressed())
            return false;
        if (presence_.phase() == ImmersivePresence::Hidden)
            return false;
        if (!allowOverlap_ && (placementStatus_ == TaskbarPlacementStatus::NoSpace ||
                               placementStatus_ == TaskbarPlacementStatus::Unavailable))
            return false;
        return true;
    }

    bool reconcileWindowVisibility(bool prewarmBeforeShow = false) {
        if (updateDepth_ != 0) {
            visibilityPending_ = true;
            visibilityPrewarmPending_ |= prewarmBeforeShow;
            return false;
        }
        const bool wantVisible = shouldShowWindow();
        const bool nativeVisible = hwnd && IsWindowVisible(hwnd);
        const bool appBarRegistrationMismatch =
            isAppBarView() && (wantVisible != appBar_.registered());
        if (wantVisible == isWindowVisible() && wantVisible == nativeVisible &&
            !appBarRegistrationMismatch)
            return false;

        renderState_.setWindowPhase(wantVisible ? RenderState::WindowPhase::Visible
                                                : RenderState::WindowPhase::Hidden);
        if (wantVisible) {
            if (isAppBarView() && !registerAppBar()) {
                renderState_.setWindowPhase(RenderState::WindowPhase::Hidden);
                ShowWindow(hwnd, SW_HIDE);
                setPlacementStatus(TaskbarPlacementStatus::Unavailable);
                return false;
            }
            // 完全停止模式会释放 DComp 设备链。先在原生窗口仍隐藏时完成首帧，
            // 让设备/交换链/字体和位图资源的重建成本不落到用户可见的第一帧。
            // 批量提交期间 flushRenderRequest 只会延后到显窗之后，这里直接绘制；
            // 提交阶段的嵌套更新仍由 commitPendingUpdates 的循环接收。
            if (prewarmBeforeShow) {
                requestFrame();
                if (!rendering_)
                    render();
            }
            ShowWindow(hwnd, SW_SHOWNA);
            ensureImmersiveZOrder();
            ensureFloatingFallbackZOrder(true);
            startFrameTimer();
        } else {
            stopFrameTimer();
            clearSongTransitionLayers();
            if (hwnd)
                ShowWindow(hwnd, SW_HIDE);
            if (isAppBarView())
                unregisterAppBar();
        }
        return true;
    }

    float scale() const { return static_cast<float>(dpi_) / 96.0f; }

    ID2D1DeviceContext* drawTarget() {
        return drawTargetOverride_ ? drawTargetOverride_ : renderer.renderTarget();
    }
    float dip(int px) const { return static_cast<float>(px) / scale(); }

    bool isVerticalTaskbar() const {
        // 悬浮窗口不跟随系统任务栏方向，只有竖向胶囊使用竖排布局。
        if (isFloatingView())
            return floatingVerticalCapsule();
        return !isDetachedView() && isVerticalTaskbarEdge(taskbarEdge_);
    }

    bool isVerticalSystemTaskbar() const { return taskbar_ && isVerticalTaskbarEdge(taskbarEdge_); }

    void clientPixelSize(int& width, int& height) const {
        width = 0;
        height = 0;
        if (!hwnd)
            return;
        RECT rc{};
        if (GetClientRect(hwnd, &rc)) {
            width = rc.right - rc.left;
            height = rc.bottom - rc.top;
        }
    }

    bool isResizeViewportActive() const {
        return sceneTransition_.resizeViewport() != nullptr &&
               sceneTransition_.resizeCanvas() != nullptr;
    }

    // 尺寸动画期间宿主固定在起止并集矩形上，返回当前动画矩形相对宿主左上角的物理像素偏移。
    bool resizeViewportOffsetPx(int& offsetX, int& offsetY) const {
        const auto* current = sceneTransition_.resizeViewport();
        const auto* canvas = sceneTransition_.resizeCanvas();
        if (!current || !canvas) {
            offsetX = 0;
            offsetY = 0;
            return false;
        }
        offsetX = current->x - canvas->x;
        offsetY = current->y - canvas->y;
        return true;
    }

    void logicalClientPixelSize(int& width, int& height) const {
        if (const auto* active = sceneTransition_.resizeViewport()) {
            width = active->width;
            height = active->height;
            return;
        }
        clientPixelSize(width, height);
    }

    void clientPointToLogicalDip(float clientX, float clientY, float& xDip, float& yDip) const {
        // 歌词面板的控件按面板内容坐标排布，倾斜时先还原到面板平面；落在面板外时返回远离内容的坐标。
        if (isFloatingPanel()) {
            float x = 0.0f;
            float y = 0.0f;
            if (!floatingPanelProjection().toContent(clientX, clientY, x, y)) {
                xDip = -1.0e6f;
                yDip = -1.0e6f;
                return;
            }
            xDip = x / scale();
            yDip = y / scale();
            return;
        }
        int offsetX = 0;
        int offsetY = 0;
        resizeViewportOffsetPx(offsetX, offsetY);
        xDip = (clientX - static_cast<float>(offsetX)) / scale();
        yDip = (clientY - static_cast<float>(offsetY)) / scale();
    }

    POINT logicalDipToClientPoint(float xDip, float yDip) const {
        if (isFloatingPanel()) {
            const auto point = floatingPanelProjection().toWindow(xDip * scale(), yDip * scale());
            return POINT{static_cast<LONG>(std::lround(point.x)),
                         static_cast<LONG>(std::lround(point.y))};
        }
        int offsetX = 0;
        int offsetY = 0;
        resizeViewportOffsetPx(offsetX, offsetY);
        return POINT{static_cast<LONG>(std::lround(xDip * scale())) + offsetX,
                     static_cast<LONG>(std::lround(yDip * scale())) + offsetY};
    }

    bool updateMediaInfo(const OverlayMediaInfo& info, bool resetDisc) {
        bool thumbChanged = info.thumbnail != media.thumbnail;
        bool textChanged = info.title != media.title || info.artist != media.artist ||
                           info.album != media.album;
        const bool canRepeatChanged = info.canRepeat != media.canRepeat;
        const bool canSwitchSourceChanged = info.canSwitchSource != media.canSwitchSource;
        bool controlsChanged = info.canPrev != media.canPrev ||
                               info.canPlayPause != media.canPlayPause ||
                               info.canNext != media.canNext ||
                               info.canSeek != media.canSeek ||
                               canRepeatChanged || canSwitchSourceChanged ||
                               info.repeatMode != media.repeatMode;
        bool playingChanged = info.playing != media.playing;
        bool platformChanged = info.sourceAppUserModelId != media.sourceAppUserModelId;
        const bool sessionChanged = info.sessionGeneration != media.sessionGeneration;
        bool dominantColorChanged =
            info.hasDominantColor != media.hasDominantColor ||
            (info.hasDominantColor && (info.dominantColor != media.dominantColor ||
                                       info.albumPalette != media.albumPalette));
        // 切歌后新封面取色完成前沿用上一首的凝光，避免短暂回退到强调色。
        if (info.hasDominantColor)
            albumGlow_.setPalette(info.albumPalette,
                                  clientAnimations_ && isWindowVisible() && albumGlowActive());
        const bool previousSeekAvailable = media.canSeek && media.durationMs > 0;
        const bool nextSeekAvailable = info.canSeek && info.durationMs > 0;
        const bool canSeekChanged = previousSeekAvailable != nextSeekAvailable;
        const bool durationChanged = info.durationMs != media.durationMs;
        media = info;
        if (appearance_ && dominantColorChanged)
            applyResourceCardTheme(*appearance_);
        if (dominantColorChanged &&
            (background_ == TaskbarBackground::CoverBlur ||
             background_ == TaskbarBackground::AlbumGlow || progressBackgroundActive())) {
            syncAdaptedColors(true);
        }
        if ((canRepeatChanged || canSwitchSourceChanged || canSeekChanged) &&
            (isExpandedView() || pinnedInlineControlsConfigured())) {
            requestInvalidation(RenderInvalidation::Layout);
            if (drag_.dragging())
                adjustPosition();
            immersiveControlHover_ = -1;
            immersiveControlPressed_ = -1;
            inlineControlHover_ = -1;
            volumeHover_ = false;
            volumePopup_.hide();
            hideProgressPopup();
        } else if ((canRepeatChanged || canSwitchSourceChanged || canSeekChanged) &&
                   pausedControlsExpanded_) {
            // 展开的窗口宽度取决于按钮数量。
            requestInvalidation(RenderInvalidation::Layout);
        }
        if (!nextSeekAvailable) {
            hideProgressPopup();
            if (inlineControlHover_ == kInlineProgressControl)
                inlineControlHover_ = -1;
            panelLyricHover_ = -1;
            panelLyricPressed_ = -1;
            panelLyricPressedRevision_ = 0;
        }
        if (canSwitchSourceChanged) {
            hoverTip_.hide();
            sourceWheelRemainder_ = 0;
            inlineSourcePressed_ = false;
            if (inlineControlHover_ == kInlineSourceControl)
                inlineControlHover_ = -1;
        }
        if (sessionChanged || !media.canRepeat) {
            if (hwnd && (repeatHintTarget_ >= 0 || repeatHintUntil_ != 0))
                KillTimer(hwnd, kRepeatHintTimerId);
            repeatHintTarget_ = -1;
            repeatHintUntil_ = 0;
        }
        if (!media.canRepeat && inlineControlHover_ == 3)
            inlineControlHover_ = -1;
        if (thumbChanged)
            requestInvalidation(RenderInvalidation::Cover);
        if (platformChanged)
            requestInvalidation(RenderInvalidation::PlatformIcon);
        // 同曲的封面可能随媒体属性刷新重新加载，转盘角度只随曲目切换重置。
        if (resetDisc)
            vinyl_.resetDisc();
        if (textChanged)
            requestInvalidation(RenderInvalidation::SongInfo);
        if (resetDisc || playingChanged)
            vinyl_.resetClock(monotonicNowMs());
        if (playingChanged)
            updateVinylRotation();
        return thumbChanged || textChanged || controlsChanged || playingChanged ||
               platformChanged || dominantColorChanged || durationChanged;
    }

    // ---------- 窗口创建与定位 ----------

    bool findTaskbar() {
        const auto displays = enumerateTaskbarDisplays();
        auto display = std::find_if(displays.begin(), displays.end(), [this](const auto& item) {
            return !targetMonitorDeviceName_.empty() && item.deviceName == targetMonitorDeviceName_;
        });
        if (display == displays.end())
            display = std::find_if(displays.begin(), displays.end(),
                                   [](const auto& item) { return item.primary; });
        if (display == displays.end() && !displays.empty())
            display = displays.begin();
        if (display == displays.end())
            return false;

        if (targetMonitor_ != display->monitor) {
            targetMonitor_ = display->monitor;
            if (renderer.renderTarget()) {
                lyricTextRenderer_.invalidate();
                clearLyricEffectGeometry();
            }
        }
        if (targetMonitorDeviceName_.empty())
            targetMonitorDeviceName_ = display->deviceName;
        taskbar_ = display->taskbarWindow;
        placementProbe_.setTaskbar(taskbar_); // 同步给探测工作线程
        if (!taskbar_ && !isDetachedView())
            return false;
        notify_ = taskbar_ ? FindWindowExW(taskbar_, nullptr, L"TrayNotifyWnd", nullptr) : nullptr;
        notifyIsSecondaryClock_ = false;
        if (!notify_ && taskbar_) {
            notify_ = FindWindowExW(taskbar_, nullptr, L"ClockButton", nullptr);
            notifyIsSecondaryClock_ = notify_ != nullptr;
        }
        start_ = taskbar_ ? FindWindowExW(taskbar_, nullptr, L"Start", nullptr) : nullptr;
        if (isDetachedView()) {
            UINT dpiX = 0;
            UINT dpiY = 0;
            if (SUCCEEDED(GetDpiForMonitor(appBarMonitor(), MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) &&
                dpiX != 0)
                dpi_ = dpiX;
            else
                dpi_ = GetDpiForSystem();
        } else {
            dpi_ = taskbar_ ? GetDpiForWindow(taskbar_) : GetDpiForSystem();
        }
        if (dpi_ == 0)
            dpi_ = 96;
        centerAlign_ = isTaskbarCenterAlign();
        lightTheme_ = effectiveLightTheme();
        updateRects();
        if (taskbar_)
            taskbarEdge_ = queryTaskbarEdge(taskbar_, rcTaskbar_);
        else
            taskbarEdge_ = ABE_BOTTOM;
        publishOrientation();
        return true;
    }

    bool notifyWindowActive() const {
        return notify_ != nullptr && (!notifyIsSecondaryClock_ || IsWindowVisible(notify_));
    }

    void updateRects() {
        if (taskbar_)
            GetWindowRect(taskbar_, &rcTaskbar_);
        if (notifyWindowActive())
            GetWindowRect(notify_, &rcNotify_);
        else
            rcNotify_ = {};
        if (start_)
            GetWindowRect(start_, &rcStart_);
        else
            rcStart_ = {};
    }

    void scheduleTaskbarAttachRetry() {
        if (hwnd && !isStoppedMode() && !attachment_.retriesExhausted())
            SetTimer(hwnd, kTaskbarAttachTimerId, kTaskbarAttachRetryMs, nullptr);
    }

    void cancelTaskbarAttachRetry() {
        if (hwnd)
            KillTimer(hwnd, kTaskbarAttachTimerId);
    }

    bool attachToTaskbar(HWND window) { return attachment_.attach(window, taskbar_); }

    bool detachFromTaskbar() {
        cancelTaskbarAttachRetry();
        return attachment_.detach(hwnd);
    }

    HMONITOR appBarMonitor() const {
        if (targetMonitor_)
            return targetMonitor_;
        if (taskbar_ && IsWindow(taskbar_))
            return MonitorFromWindow(taskbar_, MONITOR_DEFAULTTOPRIMARY);
        if (hwnd)
            return MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY);
        return MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    }

    void updateAppBarZOrder() { appBar_.updateZOrder(hwnd); }

    bool updateAppBarPosition() {
        if (destroying_ || !isAppBarView() || !hwnd || !appBar_.registered())
            return false;
        MONITORINFO monitor{};
        monitor.cbSize = sizeof(monitor);
        if (!GetMonitorInfoW(appBarMonitor(), &monitor))
            return false;

        // 首次注册时窗口仍在创建位置（可能是另一块屏幕），高度必须按目标显示器 DPI 计算。
        syncDetachedDpi();

        const LONG height =
            std::max<LONG>(1, static_cast<LONG>(std::lround(kAppBarHeightDip * dpi_ / 96.0f)));
        const HWND window = hwnd;
        if (!appBar_.positionWindow(window, appBarMonitor(), appBarEdge_, height))
            return false;
        // Shell 调用可能处理同步消息；返回时模式或窗口生命周期可能已经改变。
        if (destroying_ || hwnd != window || !isAppBarView() || !appBar_.registered())
            return false;
        mediaPopup.setAnchor(hwnd);
        setPlacementStatus(TaskbarPlacementStatus::Safe);
        return true;
    }

    bool registerAppBar() {
        if (!isAppBarView() || !hwnd)
            return false;
        if (appBar_.registered())
            return updateAppBarPosition();
        if (!detachFromTaskbar())
            return false;
        if (!appBar_.registerWindow(hwnd, kAppBarCallbackMessage)) {
            runtime_log::writef(L"[appbar] ABM_NEW failed");
            return false;
        }
        if (!updateAppBarPosition()) {
            unregisterAppBar();
            return false;
        }
        runtime_log::writef(L"[appbar] registered edge=%s",
                            appBarEdge_ == AppBarEdge::Top ? L"top" : L"bottom");
        return true;
    }

    void unregisterAppBar() { appBar_.unregisterWindow(hwnd); }

    void retryTaskbarAttach() {
        if (!hwnd || isDetachedView())
            return;
        if (!findTaskbar())
            return;

        const bool immersiveBackdropPrepared =
            viewMode_ == TaskbarViewMode::Immersive && !dockBackdrop_.available();
        if (immersiveBackdropPrepared)
            initializeBackdropForCurrentViewMode();
        if (!attachToTaskbar(hwnd)) {
            if (attachment_.retriesExhausted())
                cancelTaskbarAttachRetry();
            // 附着失败时仍保持顶层窗口，但必须使用屏幕坐标，避免落到屏幕顶部。
            adjustPosition();
            return;
        }

        cancelTaskbarAttachRetry();
        if (!immersiveBackdropPrepared)
            initializeBackdropForCurrentViewMode();
        adjustPosition();
        if (isWindowVisible())
            requestFrameAndFlush();
    }

    bool createWindow(HINSTANCE inst, const std::wstring& monitorDeviceName,
                      TaskbarViewMode initialViewMode) {
        const auto lifetime = shared_from_this();
        this->inst = inst;
        targetMonitorDeviceName_ = monitorDeviceName;
        viewMode_ = initialViewMode;
        BOOL animations = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0);
        clientAnimations_ = animations != FALSE;

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = Impl::wndProc;
        wc.hInstance = inst;
        wc.lpszClassName = kWndClassName;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        const HICON icon = app_icon::taskbarIcon();
        wc.hIcon = icon;
        wc.hIconSm = icon;
        RegisterClassExW(&wc);

        if (!findTaskbar())
            return false;

        // 内容完全由 DirectComposition visual 提供；禁用窗口自身的不透明重定向位图，
        // 避免登录或解锁后重建的底面透过半透明遮罩显示为灰底。
        DWORD ex = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP;
        HWND h = CreateWindowExW(ex, kWndClassName, L"QQMusicLyricTaskbar", WS_POPUP, 0, 0, 1, 1,
                                 nullptr, nullptr, inst, this);
        if (!h)
            return false;

        hwnd = h;
        app_icon::applyTaskbarIcon(hwnd);
        const bool immersiveBackdropPrepared = viewMode_ == TaskbarViewMode::Immersive;
        if (immersiveBackdropPrepared)
            initializeBackdropForCurrentViewMode();
        if (isDetachedView()) {
            attachment_.reset();
            renderState_.setVisibilitySuppressed(false);
            setPlacementStatus(TaskbarPlacementStatus::Safe);
        } else if (!attachToTaskbar(h)) {
            scheduleTaskbarAttachRetry();
        }
        if (!immersiveBackdropPrepared)
            initializeBackdropForCurrentViewMode();
        syncFloatingWindowStyle();
        syncFloatingPollTimer();
        if (!mediaPopup.create(inst, hwnd))
            runtime_log::writef(L"[taskbar] media popup creation failed");
        if (!volumePopup_.create(inst))
            runtime_log::writef(L"[taskbar] volume popup creation failed");
        if (!progressPopup_.create(inst))
            runtime_log::writef(L"[taskbar] progress popup creation failed");
        if (!resourceHoverPanel_.create(inst))
            runtime_log::writef(L"[taskbar] resource hover panel creation failed");
        if (!resourceDetailPopup_.create(inst))
            runtime_log::writef(L"[taskbar] resource detail popup creation failed");
        resourceDetailPopup_.setElevatedStartCallback([this] {
            if (onElevatedRestart)
                onElevatedRestart();
        });
        resourceHoverPanel_.setLaunchAppCallback([this](const std::wstring& path) {
            if (onIdleAppOpen)
                onIdleAppOpen(path);
        });
        resourceHoverPanel_.setSwitchCardHandler(
            [this] { onResourcePanelSwitchCard(); },
            [this] { return resourcePanelSwitchLabel(); });
        if (!petBubble_.create(inst))
            runtime_log::writef(L"[taskbar] pet bubble creation failed");
        progressPopup_.setCallback([this](uint64_t generation, int64_t posMs) {
            if (onControl)
                onControl(MediaControl::Seek, generation, posMs);
        });
        updateResourceColumnWidths();
        adjustPosition();
        if (!isDetachedView())
            startProbe(); // 避让探测（阻塞型跨进程调用）全程在工作线程执行
        if (resourceMonitoringEnabled() && !isStoppedMode())
            startResourceMonitoring();
        if (renderState_.visibilitySuppressed() && !isStoppedMode())
            startPlacementTimer();
        return true;
    }

    // 任务栏主轴上的占用区间（屏幕坐标，已合并）：横向任务栏取 [left, right)，
    // 纵向任务栏取 [top, bottom)。来源为 UIA 按钮 + 通知区 + TrafficMonitor + 酷狗窗口。
    // 开始按钮的 HWND 矩形与 UIA StartButton 重复，合并后无害，留着可在 UIA
    // 不可用时兜底。
    std::vector<std::pair<int, int>> occupiedIntervals() const {
        return taskbar_detail::occupiedIntervals(
            {isVerticalTaskbar(), notifyWindowActive(), start_ != nullptr, rcNotify_, rcStart_,
             rcTrafficMonitor_, uiaButtons_, kugouTaskbarWindows_});
    }

    void startPlacementTimer() {
        if (placementTimerRunning_ || !hwnd || isStoppedMode() || displaySuspended_)
            return;
        if (SetTimer(hwnd, kPlacementTimerId, kPlacementTimerMs, nullptr))
            placementTimerRunning_ = true;
    }

    void stopPlacementTimer() {
        if (placementTimerRunning_ && hwnd)
            KillTimer(hwnd, kPlacementTimerId);
        placementTimerRunning_ = false;
    }

    void resumeAfterPlacementAvailable() {
        if ((!probeReady_ && !allowOverlap_) ||
            placementStatus_ == TaskbarPlacementStatus::NoSpace ||
            placementStatus_ == TaskbarPlacementStatus::Unavailable)
            return;

        renderState_.setVisibilitySuppressed(false);
        placementProbe_.setFast(false);
        stopPlacementTimer();
        if (isSessionVisible() && !isStoppedMode()) {
            // 隐藏期间不运行完整帧定时器；恢复前补一次播放进度/当前行，
            // 避免窗口重新出现时先显示旧歌词，等下一帧才追上。
            if (tick)
                tick();
            const bool visibilityChanged = reconcileWindowVisibility(true);
            if (isWindowVisible() && !visibilityChanged)
                requestFrameAndFlush();
        } else if (!isWindowVisible()) {
            stopFrameTimer();
        }
    }

    TaskbarPlacementStatus setPlacementStatus(TaskbarPlacementStatus status) {
        if (placementStatus_ == status)
            return status;
        const TaskbarPlacementStatus previous = placementStatus_;
        placementStatus_ = status;
        if (status == TaskbarPlacementStatus::NoSpace ||
            status == TaskbarPlacementStatus::ForcedOverlap ||
            status == TaskbarPlacementStatus::Relocated) {
            diagnostics::self_healing::record(
                diagnostics::HealingCategory::PlacementFallback,
                status == TaskbarPlacementStatus::NoSpace ? diagnostics::HealingOutcome::Degraded
                                                          : diagnostics::HealingOutcome::Recovered,
                std::string("placement_") + placementStatusDiagName(status),
                "monitor=" + text_encoding::toUtf8(targetMonitorDeviceName_) +
                    " prev=" + placementStatusDiagName(previous) +
                    " uia_buttons=" + std::to_string(uiaButtons_.size()));
        }
        if (status == TaskbarPlacementStatus::NoSpace ||
            status == TaskbarPlacementStatus::Unavailable) {
            placementProbe_.setFast(status == TaskbarPlacementStatus::NoSpace);
            startPlacementTimer();
            reconcileWindowVisibility();
            stopFrameTimer();
        } else if (previous == TaskbarPlacementStatus::NoSpace ||
                   previous == TaskbarPlacementStatus::Unavailable) {
            resumeAfterPlacementAvailable();
        }
        publishDiagnosticsSnapshot();
        if (onPlacementStatusChanged_)
            onPlacementStatusChanged_(status);
        return status;
    }

    void releaseVisibilitySuppression() {
        if (!renderState_.visibilitySuppressed() || !probeReady_)
            return;

        if (placementStatus_ == TaskbarPlacementStatus::NoSpace) {
            // 首次真实探测已经完成：解除“等待首次结果”的抑制，但仍保持隐藏，
            // 后续由低频避让计时器等待空间恢复。
            renderState_.setVisibilitySuppressed(false);
            placementProbe_.setFast(true);
            startPlacementTimer();
            return;
        }
        if (placementStatus_ == TaskbarPlacementStatus::Unavailable)
            return;
        resumeAfterPlacementAvailable();
    }

    void setVisibilitySuppressed(bool on) {
        if (on) {
            renderState_.setVisibilitySuppressed(true);
            reconcileWindowVisibility();
            if (hwnd && !isStoppedMode())
                startPlacementTimer();
            return;
        }

        if (!probeReady_)
            return;
        releaseVisibilitySuppression();
    }

    void show() {
        if (isDetachedView()) {
            renderState_.setVisibilitySuppressed(false);
            setPlacementStatus(TaskbarPlacementStatus::Safe);
            renderState_.setSessionVisible(true);
            reconcileWindowVisibility();
            requestFrameAndFlush();
            return;
        }
        if (renderState_.visibilitySuppressed() && !allowOverlap_)
            return;
        if ((placementStatus_ == TaskbarPlacementStatus::NoSpace ||
             placementStatus_ == TaskbarPlacementStatus::Unavailable) &&
            !allowOverlap_)
            return;
        if (allowOverlap_) {
            renderState_.setVisibilitySuppressed(false);
            placementProbe_.setFast(false);
            stopPlacementTimer();
        }
        renderState_.setSessionVisible(true);
        reconcileWindowVisibility();
        requestFrameAndFlush();
    }

    void hide() {
        renderState_.setSessionVisible(false);
        reconcileWindowVisibility();
        volumeHover_ = false;
        immersiveControlHover_ = -1;
        inlineControlHover_ = -1;
        volumePopup_.hide();
        hideProgressPopup();
        mediaPopup.hideImmediate();
        panelRows_.invalidate();
        panelRows_.discardDeviceResources();
    }

    static TaskbarAnchorSpec normalizeAnchor(TaskbarAnchorSpec anchor) {
        const int mode = std::clamp(anchor.mode, 0, 2);
        if (mode == 0)
            return TaskbarAnchorSpec::outerEnd();
        if (mode == 1)
            return TaskbarAnchorSpec::outerStart();
        const double finiteRatio = std::isfinite(anchor.ratio) ? anchor.ratio : 0.0;
        const double rounded =
            std::round(std::clamp(finiteRatio, 0.0, 1.0) * 10000.0) / 10000.0;
        return TaskbarAnchorSpec::relative(
            rounded, anchor.edge == TaskbarAnchorEdge::Start ? TaskbarAnchorEdge::Start
                                                             : TaskbarAnchorEdge::End);
    }

    static std::vector<TaskbarAnchorOption> anchorOptionsFromSlots(
        const std::vector<taskbar_detail::TaskbarAnchorSlot>& slots, int activeIndex,
        bool vertical) {
        std::vector<TaskbarAnchorOption> options;
        options.reserve(slots.size());
        for (size_t i = 0; i < slots.size(); ++i) {
            TaskbarAnchorOption option;
            option.spec = slots[i].spec;
            option.spanIndex = slots[i].spanIndex;
            option.spanCount = slots[i].spanCount;
            option.spanHasBothEdges = slots[i].spanHasBothEdges;
            option.vertical = vertical;
            option.active = static_cast<int>(i) == activeIndex;
            options.push_back(option);
        }
        return options;
    }

    bool buildEmbeddedPlacementInput(taskbar_detail::PlacementInput& input,
                                     const TaskbarAnchorSpec& anchor) {
        if (!hwnd || !taskbar_)
            return false;
        const PlacementVisibilityScope visibilityScope(*this);

        updateRects();

        const bool vertical = isVerticalTaskbar();
        const int taskbarCross = taskbarCrossPixels(rcTaskbar_, taskbarEdge_);
        const int crossMargin = taskbarCrossMarginPixels();
        int crossPx = taskbarCross - crossMargin * 2;
        if (crossPx < 16)
            crossPx = taskbarCross;
        if (crossPx <= 0)
            return false;
        syncCompactTaskbarLayout(vertical ? 0 : crossPx);

        int gap = std::max(4, (int)std::lround(4.0f * scale()));
        const std::vector<std::pair<int, int>> occupied = occupiedIntervals();
        // 用户长度只缩放基准最大长度；标准最小长度不超过它，压缩下限与避让规则保持不变。
        float maxWidthDip = embeddedBaseLengthDip(vertical);
        float minWidthDip =
            std::min(vertical ? kVerticalMinLengthDip : kMinWidthDip, maxWidthDip);
        float compressedMinWidthDip = minWidthDip * kCompressedMinWidthRatio;
        if (embeddedResourceOnly()) {
            minWidthDip = 0.0f;
            compressedMinWidthDip = 0.0f;
            maxWidthDip = 0.0f;
        } else if (idleMusicNoteOnly()) {
            minWidthDip = idleCompactLengthDip(crossPx);
            compressedMinWidthDip = minWidthDip;
            maxWidthDip = minWidthDip;
        } else if (!lyricAreaVisible_ && isTaskbarMediaScene(scene_) && !verticalResourceOnly()) {
            if (vertical && resourceMonitoringEnabled() && !typesetter_.resources().fmtResource_)
                updateResourceColumnWidths();
            const auto length = pausedContentLength(dip(crossPx), vertical);
            minWidthDip = length.minimum;
            compressedMinWidthDip = length.compressed;
            maxWidthDip = std::max(length.minimum, length.maximum);
        } else if (vertical) {
            if (verticalResourceOnly()) {
                if (!typesetter_.resources().fmtResource_)
                    updateResourceColumnWidths();
                const float resourceHeight = resourcePanel_.verticalHeight(dip(crossPx));
                if (resourceHeight > 0.0f) {
                    const float resourceOnlyHeight = resourceHeight + 2.0f * kTextPadding;
                    minWidthDip = resourceOnlyHeight;
                    compressedMinWidthDip = resourceOnlyHeight;
                    maxWidthDip = resourceOnlyHeight;
                }
            } else if (songInfoVisible_ && !songInfoAboveActive(dip(crossPx)) &&
                       isTaskbarMediaScene(scene_)) {
                // 歌曲信息改为歌词旁的一列时与歌词共用长度，不再额外预留分段。
                maxWidthDip += taskbar_detail::kVerticalSongInfoLengthDip;
            }
        } else if (!songInfoColumnShown() && scene_ != DisplayScene::Idle) {
            // 保留原歌词区宽度，只扣除歌曲信息区；左侧压缩为可见的封面区域。
            const float compactLeftDip = albumCoverVisible_ ? coverSlotWidth(dip(crossPx)) : 0.0f;
            const float flexibleMinDip = minWidthDip * (1.0f - kLeftRatio);
            minWidthDip = flexibleMinDip + compactLeftDip;
            compressedMinWidthDip = flexibleMinDip * kCompressedMinWidthRatio + compactLeftDip;
            maxWidthDip = maxWidthDip * (1.0f - kLeftRatio) + compactLeftDip;
        }
        // 内嵌内容长度：自动跟随任务栏最大空白区，手动使用用户上限；
        // 放置时仍会按实际空白区裁切，因此内容不会覆盖任务栏图标。
        if (!vertical && !embeddedResourceOnly()) {
            if (embeddedAutoWidth_) {
                taskbar_detail::PlacementInput probe{};
                probe.taskbar = rcTaskbar_;
                probe.edge = taskbarEdge_;
                probe.vertical = false;
                probe.gap = gap;
                probe.crossPixels = crossPx;
                probe.occupied = occupied;
                const int span = taskbar_detail::largestFreeSpanMajor(probe);
                if (span > 0)
                    maxWidthDip = dip(span);
            } else {
                maxWidthDip =
                    static_cast<float>(clampEmbeddedMaxWidth(embeddedMaxWidthDip_));
            }
            maxWidthDip = std::max(maxWidthDip, minWidthDip);
        }
        int minW = (int)std::lround(minWidthDip * scale());        int compressedMinW = (int)std::lround(compressedMinWidthDip * scale());
        int maxW = (int)std::lround(maxWidthDip * scale());
        // 独立频谱和内嵌资源区整体加宽；背景波浪复用内容区。
        const float spectrumExtra = spectrumExtraForScene(scene_);
        if (!vertical && spectrumExtra > 0.0f) {
            int extra = (int)std::lround(spectrumExtra * scale());
            minW += extra;
            compressedMinW += extra;
            maxW += extra;
        }
        if (!vertical && pinnedInlineControlsForScene(scene_)) {
            const float pinnedExtra = taskbar_detail::pinnedInlineControlsIdealWidth(
                dip(crossPx), media.canRepeat, pinnedInlineLyricFontSize(), media.canSwitchSource,
                inlineProgressAvailable());
            if (pinnedExtra > 0.0f) {
                const int extra = (int)std::lround(pinnedExtra * scale());
                minW += extra;
                maxW += extra;
            }
        }

        input = taskbar_detail::PlacementInput{};
        input.taskbar = rcTaskbar_;
        input.edge = taskbarEdge_;
        input.vertical = vertical;
        input.allowOverlap = allowOverlap_;
        input.positionMode = anchor.mode;
        input.anchorRatio = anchor.ratio;
        input.anchorEdge = anchor.edge;
        input.gap = gap;
        input.minMajor = minW;
        input.compressedMinMajor = compressedMinW;
        input.maxMajor = maxW;
        input.crossPixels = crossPx;
        input.crossMargin = crossMargin;
        input.minDistinctAnchorOffset = std::max(24, (int)std::lround(32.0f * scale()));
        input.occupied = occupied;
        return true;
    }

    void syncAvailableAnchorOptions(const taskbar_detail::PlacementInput& input,
                                    const WindowPlacement& placement,
                                    TaskbarPlacementStatus status) {
        std::vector<TaskbarAnchorOption> options;
        if (status != TaskbarPlacementStatus::NoSpace &&
            status != TaskbarPlacementStatus::Unavailable) {
            const auto slots = taskbar_detail::collectAvailableAnchors(input, 0);
            const int activeIndex =
                taskbar_detail::findActiveAnchorIndex(slots, anchor_, placement, input.vertical);
            options = anchorOptionsFromSlots(slots, activeIndex, input.vertical);
        }
        if (options == publishedAnchorOptions_)
            return;
        publishedAnchorOptions_ = std::move(options);
        if (onAnchorOptionsChanged_)
            onAnchorOptionsChanged_(publishedAnchorOptions_);
    }

    // ---------- 悬浮模式 ----------

    bool floatingWorkArea(RECT& work) const {
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (!GetMonitorInfoW(appBarMonitor(), &info))
            return false;
        work = info.rcWork;
        return work.right > work.left && work.bottom > work.top;
    }

    bool floatingVerticalCapsule() const { return floating_.isVerticalCapsule(isFloatingView()); }

    bool verticalPopupOnRight() const {
        return isFloatingView() ? floating_.verticalPopupOnRight() : taskbarEdge_ == ABE_LEFT;
    }

    float floatingHeightDip() const { return floating_.heightDip(isFloatingView()); }

    float floatingToolsWidthDip() const { return floating_.toolsReserveDip(isFloatingView()); }

    taskbar_detail::FloatingSizeMetrics floatingSizeMetrics() const {
        taskbar_detail::FloatingSizeMetrics m;
        m.songInfoVisible = songInfoColumnShown();
        m.albumCoverVisible = albumCoverVisible_;
        m.idleScene = scene_ == DisplayScene::Idle;
        m.mediaScene = isTaskbarMediaScene(scene_);
        const float hDip = floating_.heightDip(isFloatingView());
        m.coverSlotWidthDip = albumCoverVisible_ ? coverSlotWidth(hDip) : 0.0f;
        m.spectrumExtraDip = spectrumExtraForScene(scene_);
        if (pinnedInlineControlsForScene(scene_))
            m.pinnedControlsWidthDip = taskbar_detail::pinnedInlineControlsIdealWidth(
                hDip, media.canRepeat, pinnedInlineLyricFontSize(), media.canSwitchSource,
                inlineProgressAvailable());
        m.lyricHeightDip = lyricHeight_;
        m.secondaryHeightDip = secondaryHeight_;
        m.hasSecondaryLayout = typesetter_.resources().secondaryLayout_.Get() != nullptr;
        return m;
    }

    bool calculateFloatingFullPlacement(WindowPlacement& placement) const {
        RECT work{};
        if (!floatingWorkArea(work))
            return false;
        placement =
            floating_.calculateFullPlacement(isFloatingView(), work, scale(), floatingSizeMetrics());
        return true;
    }

    bool calculateFloatingPlacement(WindowPlacement& placement) const {
        RECT work{};
        if (!floatingWorkArea(work))
            return false;
        placement =
            floating_.calculatePlacement(isFloatingView(), work, scale(), floatingSizeMetrics());
        return true;
    }

    // ---------- 胶囊贴边自动折叠（灵动岛） ----------

    bool floatingIslandEnabled() const { return floating_.islandEnabled(isFloatingView()); }

    bool floatingIslandAnimating() const { return floating_.islandAnimating(isFloatingView()); }

    bool floatingIslandShrunk() const { return floating_.islandShrunk(isFloatingView()); }

    void syncFloatingIslandDock() {
        RECT work{};
        WindowPlacement full{};
        bool hasFull = false;
        if (floatingWorkArea(work)) {
            full = floating_.calculateFullPlacement(isFloatingView(), work, scale(),
                                                    floatingSizeMetrics());
            hasFull = true;
        }
        bool cursorInside = false;
        if (hasFull && hwnd) {
            POINT cursor{};
            RECT bounds{};
            cursorInside =
                GetCursorPos(&cursor) && GetWindowRect(hwnd, &bounds) && PtInRect(&bounds, cursor);
        }
        const int tolerancePx = std::max(1, static_cast<int>(std::lround(2.0f * scale())));
        if (floating_.syncDockEdge(isFloatingView() && hasFull, work, full, tolerancePx,
                                   cursorInside, monotonicNowMs()))
            requestInvalidation(toMask(RenderInvalidation::Layout) |
                                toMask(RenderInvalidation::Paint));
    }

    void syncFloatingPollTimer() {
        const bool wanted = hwnd && !displaySuspended_ && floating_.wantsPollTimer(isFloatingView());
        if (wanted == floating_.pollTimerRunning())
            return;
        if (wanted) {
            floating_.setPollTimerRunning(
                SetTimer(hwnd, kFloatingPollTimerId, FloatingController::kPollMs, nullptr) != 0);
        } else {
            if (hwnd)
                KillTimer(hwnd, kFloatingPollTimerId);
            floating_.setPollTimerRunning(false);
        }
    }

    void startFloatingIslandAnimation(bool expand) {
        if (updateDepth_ != 0) {
            floatingIslandTargetPending_ = expand;
            return;
        }
        const auto start = floating_.startIslandAnimation(
            isFloatingView(), expand, clientAnimations_ && !isMinimalMode(), monotonicNowMs());
        if (!start.changed)
            return;
        if (start.collapsing) {
            hoverTip_.hide();
            inlineControlHover_ = -1;
            volumeHover_ = false;
            progressHover_ = false;
            volumePopup_.hide();
            hideProgressPopup();
            mediaPopup.onAnchorLeave();
        }
        if (start.animating) {
            refreshFrameTimer();
        } else if (start.finishedImmediately) {
            adjustPosition();
            onFloatingIslandAnimationFinished(start.expanded, true);
        }
        requestFrameAndFlush();
    }

    void onFloatingIslandAnimationFinished(bool expanded, bool placementApplied) {
        cancelSceneWindowResize();
        const RenderInvalidationMask mask =
            placementApplied
                ? toMask(RenderInvalidation::Paint)
                : (toMask(RenderInvalidation::Layout) | toMask(RenderInvalidation::Paint));
        requestInvalidation(mask);
        if (!expanded) {
            refreshFrameTimer();
            return;
        }
        // 封面按显示尺寸解码，收起态解码的小图在展开后重新按完整尺寸解码。
        requestInvalidation(RenderInvalidation::Cover);
        mediaPopup.setAnchor(hwnd);
        if (floating_.islandCursorInside() && mouseOver_ && mediaPopupEnabledForScene())
            mediaPopup.onAnchorEnter();
        refreshFrameTimer();
    }

    void onFloatingPollTimer() {
        if (floating_.locked())
            updateFloatingPeek();
        else
            updateFloatingIsland();
    }

    bool floatingPeekAvailable() const { return isFloatingView() && floating_.locked(); }

    void updateFloatingPeek() {
        if (!floatingPeekAvailable() || !hwnd)
            return;
        const bool hiddenPhase = presence_.phase() == ImmersivePresence::Hidden;
        const bool visible = isWindowVisible();
        POINT cursor{};
        const bool inside = !hiddenPhase && visible && GetCursorPos(&cursor) &&
                            floatingWindowContainsScreenPoint(cursor);
        bool inToolZone = false;
        if (inside) {
            POINT client = cursor;
            ScreenToClient(hwnd, &client);
            // 锁定后可点击的热区：快捷按钮区与专辑封面（点击打开播放器）。停在热区时撤掉
            // 鼠标穿透且不淡出窗口；按住封面期间同样保持。
            const float x = static_cast<float>(client.x);
            const float y = static_cast<float>(client.y);
            inToolZone = floatingToolZoneContains(x, y) || hitAlbumCover(x, y) ||
                         !pressedCoverSource_.empty();
        }
        const auto action = floating_.pollPeek(
            isFloatingView(), monotonicNowMs(), visible, hiddenPhase,
            immersiveYieldAllowedState(), inside, inToolZone, kImmersiveYieldDelayMs);
        if (action.toolHotChanged) {
            if (!action.toolHot) {
                floating_.setToolHover(-1);
                hoverTip_.hide();
            }
            syncFloatingWindowStyle();
            requestFrameAndFlush();
        }
        if (action.cancelHide)
            cancelImmersiveHide();
        else if (action.beginHide)
            beginImmersiveHide();
    }

    void updateFloatingIsland() {
        if (!floating_.islandEnabled(isFloatingView()) || floating_.locked() || !isWindowVisible() ||
            !hwnd)
            return;
        if (drag_.pressed() || drag_.dragging())
            return;
        POINT cursor{};
        RECT bounds{};
        if (!GetCursorPos(&cursor))
            return;
        const bool overWindow = GetWindowRect(hwnd, &bounds) && PtInRect(&bounds, cursor);
        const bool overPopup =
            volumePopup_.holdsPointer(cursor) || progressPopup_.holdsPointer(cursor);
        const auto action = floating_.pollIsland(isFloatingView(), monotonicNowMs(), overWindow,
                                                overPopup, mouseOver_);
        if (action.needMouseLeave)
            handleMouseLeave();
        if (action.startAnimation)
            startFloatingIslandAnimation(action.expand);
    }

    float floatingPanelAlpha() const {
        return floating_.panelAlpha(isFloatingView(), mouseOver_, drag_.dragging());
    }

    // ---------- 歌词面板 ----------

    LyricPanelProjection floatingPanelProjection() const {
        return floating_.panelProjection(scale());
    }

    taskbar_detail::FloatingPanelContentLayout floatingPanelContentLayout() const {
        return floating_.panelContentLayout(albumCoverVisible_);
    }

    bool floatingPanelScrolling() const {
        return isFloatingPanel() &&
               (!panelScrollFinalRendered_ || panelScroll_.animating(monotonicNowMs()));
    }

    bool panelLyricSceneActive() const {
        return scene_ != DisplayScene::NoPlayback && scene_ != DisplayScene::Idle &&
               scene_ != DisplayScene::Searching && scene_ != DisplayScene::Message;
    }

    bool panelLyricBrowseAvailable() const {
        return isFloatingPanel() && !floating_.locked() && panelLyricSceneActive() &&
               !lines.empty();
    }

    bool panelLyricSeekAvailable() const {
        return panelLyricBrowseAvailable() && onControl && media.canSeek && media.durationMs > 0;
    }

    void cancelPanelBrowseTimer() {
        if (hwnd)
            KillTimer(hwnd, kPanelBrowseReturnTimerId);
    }

    void schedulePanelBrowseTimer(UINT delayMs) {
        if (!hwnd)
            return;
        if (delayMs == 0)
            KillTimer(hwnd, kPanelBrowseReturnTimerId);
        else
            SetTimer(hwnd, kPanelBrowseReturnTimerId, delayMs, nullptr);
    }

    void clearPanelLyricPointerState() {
        panelLyricHover_ = -1;
        panelLyricPressed_ = -1;
        panelLyricPressedRevision_ = 0;
        panelWheelRemainder_ = 0;
    }

    void resetPanelBrowseState(bool animateReturn) {
        clearPanelLyricPointerState();
        cancelPanelBrowseTimer();
        if (animateReturn && isFloatingPanel() && panelScroll_.manualActive()) {
            const ULONGLONG now = monotonicNowMs();
            panelScroll_.returnToFollow(displayLyricLine(), now,
                                        clientAnimations_ && !isMinimalMode());
            panelScrollFinalRendered_ = !panelScroll_.animating(now);
            refreshFrameTimer();
        } else {
            panelScroll_.reset(displayLyricLine());
            panelScrollFinalRendered_ = true;
            panelRenderedRows_.clear();
        }
    }

    int hitPanelLyricLine(float clientX, float clientY) const {
        if (!panelLyricSeekAvailable() || panelRenderedRows_.empty() ||
            panelRenderedRevision_ != panelLyricsRevision_)
            return -1;
        float xDip = 0.0f;
        float yDip = 0.0f;
        clientPointToLogicalDip(clientX, clientY, xDip, yDip);
        const int line = taskbar_detail::hitTestLyricPanelRow(
            panelRenderedRows_, panelRenderedLayout_, panelRenderedFan_, xDip, yDip);
        return (line >= 0 && static_cast<size_t>(line) < lines.size()) ? line : -1;
    }

    bool updatePanelLyricHover(float clientX, float clientY) {
        const int next = (!panelInfoHover_ && floating_.toolHover() < 0 && !drag_.pressed() &&
                          !drag_.dragging())
                             ? hitPanelLyricLine(clientX, clientY)
                             : -1;
        if (next == panelLyricHover_)
            return false;
        panelLyricHover_ = next;
        // 浏览态下主动移动指针瞄准某句时，若距离自动回弹不足 1 秒则补足到 1 秒，避免正要点击时弹走。
        if (next >= 0 && panelScroll_.browsing()) {
            if (const UINT extended = panelScroll_.extendBrowseDeadline(monotonicNowMs());
                extended > 0)
                schedulePanelBrowseTimer(extended);
        }
        return true;
    }

    void onPanelBrowseReturnTimer() {
        cancelPanelBrowseTimer();
        if (!isFloatingPanel() || !panelScroll_.manualActive())
            return;
        // 按下歌词或拖拽窗口期间推迟回弹，防止点击瞬间目标移走。
        if (panelLyricPressed_ >= 0 || drag_.pressed() || drag_.dragging()) {
            schedulePanelBrowseTimer(250);
            return;
        }
        const ULONGLONG now = monotonicNowMs();
        const UINT remaining = panelScroll_.remainingDeadlineMs(now);
        if (remaining > 0) {
            schedulePanelBrowseTimer(remaining);
            return;
        }
        panelScroll_.returnToFollow(displayLyricLine(), now,
                                    clientAnimations_ && !isMinimalMode());
        panelScrollFinalRendered_ = !panelScroll_.animating(now);
        refreshFrameTimer();
        requestFrameAndFlush();
    }

    // 悬浮内容尺寸（DIP）：歌词面板为投影前的面板尺寸，其余样式与客户区一致。
    bool floatingContentSizeDip(float& wDip, float& hDip) const {
        if (!isFloatingView() || !hwnd)
            return false;
        if (isFloatingPanel()) {
            const auto projection = floatingPanelProjection();
            wDip = dip(projection.contentWidth);
            hDip = dip(projection.contentHeight);
            return true;
        }
        int pxW = 0;
        int pxH = 0;
        clientPixelSize(pxW, pxH);
        wDip = dip(pxW);
        hDip = dip(pxH);
        return true;
    }

    // 客户区坐标 → 悬浮内容坐标（物理像素）。倾斜的歌词面板还原到面板平面。
    bool floatingContentPoint(float clientX, float clientY, float& x, float& y) const {
        if (!isFloatingView() || !hwnd)
            return false;
        if (isFloatingPanel())
            return floatingPanelProjection().toContent(clientX, clientY, x, y);
        x = clientX;
        y = clientY;
        return true;
    }

    // 屏幕坐标是否落在悬浮窗口的有效区域内。倾斜的歌词面板只认投影四边形内部，
    // 外接矩形四角的透明区属于下层窗口。
    bool floatingWindowContainsScreenPoint(POINT screen) const {
        RECT bounds{};
        if (!hwnd || !GetWindowRect(hwnd, &bounds) || !PtInRect(&bounds, screen))
            return false;
        if (!isFloatingPanel())
            return true;
        POINT client = screen;
        if (!ScreenToClient(hwnd, &client))
            return false;
        const auto projection = floatingPanelProjection();
        float x = 0.0f;
        float y = 0.0f;
        return projection.toContent(static_cast<float>(client.x), static_cast<float>(client.y),
                                    x, y) &&
               x >= 0.0f && y >= 0.0f && x < static_cast<float>(projection.contentWidth) &&
               y < static_cast<float>(projection.contentHeight);
    }

    // 内容坐标矩形（物理像素）→ 客户区外接矩形，供悬停提示定位。
    RECT floatingContentRectToClient(const RECT& rect) const {
        if (!isFloatingPanel())
            return rect;
        const auto projection = floatingPanelProjection();
        const D2D1_POINT_2F corners[4] = {
            projection.toWindow(static_cast<float>(rect.left), static_cast<float>(rect.top)),
            projection.toWindow(static_cast<float>(rect.right), static_cast<float>(rect.top)),
            projection.toWindow(static_cast<float>(rect.right), static_cast<float>(rect.bottom)),
            projection.toWindow(static_cast<float>(rect.left), static_cast<float>(rect.bottom))};
        float left = corners[0].x, right = corners[0].x;
        float top = corners[0].y, bottom = corners[0].y;
        for (const auto& corner : corners) {
            left = std::min(left, corner.x);
            right = std::max(right, corner.x);
            top = std::min(top, corner.y);
            bottom = std::max(bottom, corner.y);
        }
        return RECT{static_cast<LONG>(std::floor(left)), static_cast<LONG>(std::floor(top)),
                    static_cast<LONG>(std::ceil(right)), static_cast<LONG>(std::ceil(bottom))};
    }

    // 倾斜面板只让投影四边形接收鼠标；未倾斜或离开面板时撤除窗口区域。
    void syncFloatingPanelRegion() {
        if (!hwnd)
            return;
        const bool wanted = isFloatingPanel();
        const LyricPanelProjection projection =
            wanted ? floatingPanelProjection() : LyricPanelProjection{};
        if (!wanted || !projection.tilted) {
            if (panelRegionApplied_) {
                SetWindowRgn(hwnd, nullptr, FALSE);
                panelRegionApplied_ = false;
            }
            return;
        }
        if (panelRegionApplied_ &&
            std::equal(projection.quad.begin(), projection.quad.end(), panelRegionQuad_.begin(),
                       [](const POINT& a, const POINT& b) { return a.x == b.x && a.y == b.y; }))
            return;
        float centerX = 0.0f;
        float centerY = 0.0f;
        for (const auto& point : projection.quad) {
            centerX += static_cast<float>(point.x) * 0.25f;
            centerY += static_cast<float>(point.y) * 0.25f;
        }
        // 区域向外扩出两像素，倾斜边缘的抗锯齿像素不被硬裁。
        POINT points[4]{};
        for (size_t i = 0; i < 4; ++i) {
            const float dx = static_cast<float>(projection.quad[i].x) - centerX;
            const float dy = static_cast<float>(projection.quad[i].y) - centerY;
            const float length = std::max(1.0f, std::hypot(dx, dy));
            points[i] = POINT{static_cast<LONG>(std::lround(centerX + dx + dx / length * 2.0f)),
                              static_cast<LONG>(std::lround(centerY + dy + dy / length * 2.0f))};
        }
        HRGN region = CreatePolygonRgn(points, 4, WINDING);
        if (!region)
            return;
        if (!SetWindowRgn(hwnd, region, FALSE)) {
            DeleteObject(region);
            return;
        }
        panelRegionApplied_ = true;
        panelRegionQuad_ = projection.quad;
    }

    int floatingToolRects(std::array<D2D1_RECT_F, FloatingController::kToolCount>& rects) const {
        float wDip = 0.0f;
        float hDip = 0.0f;
        if (!floatingContentSizeDip(wDip, hDip))
            return 0;
        return floating_.toolRects(isFloatingView(), wDip, hDip, rects);
    }

    int hitFloatingTool(float clientX, float clientY) const {
        float x = 0.0f;
        float y = 0.0f;
        float wDip = 0.0f;
        float hDip = 0.0f;
        if (!floatingContentSizeDip(wDip, hDip) || !floatingContentPoint(clientX, clientY, x, y))
            return -1;
        return floating_.hitTool(isFloatingView(), x, y, wDip, hDip, scale());
    }

    bool floatingToolZoneContains(float clientX, float clientY) const {
        float x = 0.0f;
        float y = 0.0f;
        float wDip = 0.0f;
        float hDip = 0.0f;
        if (!floatingContentSizeDip(wDip, hDip) || !floatingContentPoint(clientX, clientY, x, y))
            return false;
        return floating_.toolZoneContains(isFloatingView(), x, y, wDip, hDip, scale());
    }

    RECT floatingToolClientRect(int tool) const {
        float wDip = 0.0f;
        float hDip = 0.0f;
        if (!floatingContentSizeDip(wDip, hDip))
            return {};
        return floatingContentRectToClient(
            floating_.toolClientRect(isFloatingView(), tool, wDip, hDip, scale()));
    }

    void activateFloatingTool(int tool) {
        if (!onFloatingTool_)
            return;
        hoverTip_.hide();
        if (tool == FloatingController::kToolSettings) {
            prepareForExternalPopup();
            onFloatingTool_(FloatingToolAction::OpenSettings);
        } else if (tool == FloatingController::kToolLock) {
            onFloatingTool_(FloatingToolAction::ToggleLock);
        }
    }

    void drawFloatingTools(ID2D1DeviceContext* rt) {
        if (!rt || !isFloatingView() || !brushBtn_.Get())
            return;
        if (!floating_.locked() && !mouseOver_ && floating_.toolPressed() < 0)
            return;
        std::array<D2D1_RECT_F, FloatingController::kToolCount> rects{};
        const int count = floatingToolRects(rects);
        if (count <= 0)
            return;
        floatingRenderer_.drawTools({
            .rt = rt,
            .factory = renderer.d2d(),
            .brushBtn = brushBtn_.Get(),
            .brushHover = brushHover_.Get(),
            .rects = std::span<const D2D1_RECT_F>(rects.data(), static_cast<size_t>(count)),
            .locked = floating_.locked(),
            .hoverIndex = floating_.toolHover(),
            .pressedIndex = floating_.toolPressed(),
        });
    }

    // 收起态与展开前半段只绘制外形和一句歌词，内容整体随进度淡出。
    void renderFloatingIsland(float w, float h, const InvalidationSnapshot& invalidation) {
        auto* rt = renderer.renderTarget();
        if (!rt)
            return;
        if (isInvalidated(RenderInvalidation::Text) || isInvalidated(RenderInvalidation::SongInfo))
            buildTextLayouts(0.0f, 0.0f);
        // 翻译/罗马音出现或消失会改变横向折叠态高度；排版在定位之后完成，下一帧再按新高度定位。
        const bool hasSecondary = typesetter_.resources().secondaryLayout_.Get() != nullptr;
        const float targetIslandH =
            floating_.islandHeightDip(lyricHeight_, secondaryHeight_, hasSecondary);
        if (!floatingVerticalCapsule() && !floatingIslandAnimating() &&
            floating_.islandProgress() <= 0.0f &&
            std::abs(targetIslandH - h) * scale() >= 1.0f) {
            requestInvalidation(RenderInvalidation::Layout);
            requestFrame();
        }
        advanceKaraokeFrame();
        if (isLyricDCompActive() || isLyricDCompEndRequested()) {
            renderer.clearTransitionLayers();
            clearLyricDCompState();
        }
        ID2D1PathGeometry* geometry = floatingRenderer_.ensureIslandGeometry(
            renderer.d2d(), w, h, floating_.islandProgress(), floating_.islandDockEdge());
        const float areaX = floating_.islandLyricStart(isFloatingView(), w, h);
        const float areaW = floating_.islandLyricWidth(isFloatingView(), w, h);
        const float contentAlpha = floating_.islandFadeOutAlpha();
        const bool idleScene = scene_ == DisplayScene::Idle;
        ID2D1Brush* primaryBrush =
            idleScene ? static_cast<ID2D1Brush*>(brushText_.Get())
                      : static_cast<ID2D1Brush*>(brushLyric_.Get() ? brushLyric_.Get()
                                                                   : brushText_.Get());
        ID2D1Brush* outline = !idleScene && lyricOutline_ ? brushLyricOutline_.Get() : nullptr;
        ID2D1Brush* glow = !idleScene && lyricGlow_ ? brushLyricGlow_.Get() : nullptr;

        rt->BeginDraw();
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
        if (geometry && brushBg_.Get())
            rt->FillGeometry(geometry, brushBg_.Get());
        floatingRenderer_.fillPanel(rt, brushBackground_.Get(), geometry, nullptr, scale(),
                                    floatingPanelAlpha(), lightTheme_);
        if (geometry && albumGlowActive())
            drawAlbumGlow(rt,
                          D2D1::RoundedRect(D2D1::RectF(0.0f, 0.0f, w, h), h * 0.5f, h * 0.5f),
                          geometry);
        if (geometry && contentAlpha > 0.0f) {
            rt->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), geometry,
                                                 D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                 D2D1::Matrix3x2F::Identity(), contentAlpha),
                          nullptr);
            if (floatingVerticalCapsule()) {
                // 竖向收起态只保留竖排歌词区，沿用侧边任务栏的竖排绘制与转场。
                VerticalLayout lyricOnly;
                lyricOnly.w = w;
                lyricOnly.h = h;
                lyricOnly.lyricY = areaX;
                lyricOnly.lyricBottom = areaX + areaW;
                drawVerticalLyrics(lyricOnly);
                drawIdleMusicNote(rt, 0.0f, areaX, w, areaX + areaW);
            } else {
                drawFloatingIslandLine(h, areaX, areaW, primaryBrush, outline, glow);
                drawIdleMusicNote(rt, areaX, 0.0f, areaX + areaW, h);
            }
            rt->PopLayer();
        }
        drawFloatingTools(rt);
        if (finishTaskbarFrame(rt->EndDraw()))
            renderState_.commitInvalidation(invalidation);
    }

    // 横向折叠态的一句歌词及其翻译/罗马音：保留逐字填充和上下换行转场，固定居中。
    void drawFloatingIslandLine(float h, float areaX, float areaW, ID2D1Brush* primaryBrush,
                                ID2D1Brush* outline, ID2D1Brush* glow) {
        const auto& text = typesetter_.resources();
        const float secondaryGap = text.secondaryLayout_.Get() ? 1.0f : 0.0f;
        const float blockH = lyricHeight_ + secondaryGap + (secondaryGap > 0.0f ? secondaryHeight_ : 0.0f);
        const float lyricY = (h - blockH) * 0.5f;
        const bool karaoke = karaokeFillActive();
        ID2D1Brush* baseBrush =
            karaoke ? static_cast<ID2D1Brush*>(brushLyricDim_.Get()) : primaryBrush;
        ID2D1Brush* karaokeBrush = karaoke ? brushLyric_.Get() : nullptr;
        const float progX = karaoke ? karaokeFillX() : 0.0f;
        if (isLyricTransitionActive() &&
            (text.outgoingLyricLayout_.Get() || transition_.hideOutgoing())) {
            const LyricTransitionSample sample = lyricTransitionSample();
            const float outgoingGap = text.outgoingSecondaryLayout_.Get() ? 1.0f : 0.0f;
            const float outgoingBlockH =
                outgoingLyricHeight_ + outgoingGap + (outgoingGap > 0.0f ? outgoingSecondaryHeight_ : 0.0f);
            const float outgoingY = (h - outgoingBlockH) * 0.5f;
            const float travel = std::max(blockH, outgoingBlockH);
            const float direction = static_cast<float>(transition_.direction());
            const float oldShift = -direction * travel * sample.movement;
            const float newShift =
                transition_.hideOutgoing() ? 0.0f : direction * travel * (1.0f - sample.movement);
            if (!transition_.hideOutgoing() && text.outgoingLyricLayout_.Get()) {
                drawScrollingText(text.outgoingLyricLayout_.Get(), outgoingLyricWidth_,
                                  outgoingLyricHeight_, areaW, areaX, outgoingY + oldShift,
                                  outgoingLyricScrollOffset_, primaryBrush, outline, glow, nullptr,
                                  0.0f, 1.0f - sample.fadeOut, LyricAlignment::Center,
                                  !outgoingLyricDualCopy_);
                if (text.outgoingSecondaryLayout_.Get())
                    drawScrollingText(text.outgoingSecondaryLayout_.Get(), outgoingSecondaryWidth_,
                                      outgoingSecondaryHeight_, areaW, areaX,
                                      outgoingY + outgoingLyricHeight_ + outgoingGap + oldShift,
                                      outgoingSecondaryScrollOffset_, secondaryTextBrush(), nullptr,
                                      nullptr, nullptr, 0.0f, 1.0f - sample.fadeOut,
                                      LyricAlignment::Center, !outgoingSecondaryDualCopy_);
            }
            drawScrollingText(text.lyricLayout_.Get(), lyricWidth_, lyricHeight_, areaW, areaX,
                              lyricY + newShift, scroll_.lyric(), baseBrush, outline, glow,
                              karaokeBrush, progX, sample.fadeIn, LyricAlignment::Center, true);
            if (text.secondaryLayout_.Get())
                drawScrollingText(text.secondaryLayout_.Get(), secondaryWidth_, secondaryHeight_,
                                  areaW, areaX, lyricY + lyricHeight_ + secondaryGap + newShift,
                                  scroll_.secondary(), secondaryTextBrush(), nullptr, nullptr,
                                  nullptr, 0.0f, sample.fadeIn, LyricAlignment::Center, true);
            return;
        }
        drawScrollingText(text.lyricLayout_.Get(), lyricWidth_, lyricHeight_, areaW, areaX, lyricY,
                          scroll_.lyric(), baseBrush, outline, glow, karaokeBrush, progX, 1.0f,
                          LyricAlignment::Center, !scroll_.lyricDualCopy());
        // 翻译/罗马音只作整行附属文本，不参与逐字裁剪、描边或光晕。
        if (text.secondaryLayout_.Get())
            drawScrollingText(text.secondaryLayout_.Get(), secondaryWidth_, secondaryHeight_, areaW,
                              areaX, lyricY + lyricHeight_ + secondaryGap, scroll_.secondary(),
                              secondaryTextBrush(), nullptr, nullptr, nullptr, 0.0f, 1.0f,
                              LyricAlignment::Center, !scroll_.secondaryDualCopy());
    }

    // 歌词面板：内容按投影前的尺寸画在交换链中央，倾斜由根视觉的 3D 变换完成。
    void renderFloatingLyricPanel(const InvalidationSnapshot& invalidation) {
        auto* rt = renderer.renderTarget();
        if (!rt)
            return;
        if (isInvalidated(RenderInvalidation::Text) || isInvalidated(RenderInvalidation::SongInfo))
            buildTextLayouts(0.0f, 0.0f);
        advanceKaraokeFrame();
        if (isLyricDCompActive() || isLyricDCompEndRequested()) {
            renderer.clearTransitionLayers();
            clearLyricDCompState();
        }
        // 焦点行变化时从当前滚动位置缓动到新行；歌词整体替换后直接跳到新焦点行。
        // 滚轮临时浏览期间不覆盖用户位置；点击跳转等待态在进度追上或超时后恢复跟随。
        const ULONGLONG now = monotonicNowMs();
        const int focusLine = displayLyricLine();
        if (panelScrollRevision_ != panelLyricsRevision_) {
            panelScrollRevision_ = panelLyricsRevision_;
            resetPanelBrowseState(false);
        } else if (!panelLyricBrowseAvailable() && panelScroll_.manualActive()) {
            resetPanelBrowseState(false);
        } else if (panelScroll_.syncFocus(focusLine, now, clientAnimations_ && !isMinimalMode())) {
            cancelPanelBrowseTimer();
        }
        const float position = panelScroll_.position(now);
        panelScrollFinalRendered_ = !panelScroll_.animating(now);
        const LyricPanelProjection projection = floatingPanelProjection();
        const auto layout = floatingPanelContentLayout();
        const float w = dip(projection.contentWidth);
        const float h = dip(projection.contentHeight);
        int firstLine = 0;
        int lastLine = -1;
        const bool showLyricRows =
            !lines.empty() && (focusLine >= 0 || panelScroll_.manualActive());
        if (showLyricRows) {
            // 面板高度按含辅助歌词的行高计算；没有辅助歌词的行更矮，同一高度能放下更多行，
            // 前后各排版一整个面板的行数，保证紧凑排列时上下边缘也有歌词。
            const int range = std::clamp(floating_.layout().panelVisibleLines,
                                         kFloatingPanelLinesMin, kFloatingPanelLinesMax) +
                              1;
            firstLine = std::max(0, static_cast<int>(std::floor(position)) - range);
            lastLine = std::min(static_cast<int>(lines.size()) - 1,
                                static_cast<int>(std::ceil(position)) + range);
            const auto& text = typesetter_.resources();
            panelRows_.ensureRows({.factory = renderer.dwrite(),
                                   .lyric = text.fmtLyric_.Get(),
                                   .secondary = text.fmtSecondary_.Get(),
                                   .aiMarker = text.aiMarker_.Get(),
                                   .translation = translationEnabled_,
                                   .romanization = romanizationEnabled_},
                                  lines, firstLine, lastLine);
        }
        ID2D1Effect* coverBlurChain = background_ == TaskbarBackground::CoverBlur && cover_.bitmap()
                                          ? ensureCoverBlurChain(w, h)
                                          : nullptr;

        rt->BeginDraw();
        rt->SetTransform(
            D2D1::Matrix3x2F::Translation(dip(projection.contentX), dip(projection.contentY)));
        drawTaskbarBackground(w, h, w, false, coverBlurChain);
        if (layout.header && isTaskbarMediaScene(scene_))
            drawFloatingPanelHeader(rt, layout);
        drawFloatingPanelLyrics(rt, layout, position, focusLine, firstLine, lastLine);
        drawFloatingTools(rt);
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        renderer.setRootTransform3D(projection.tilted ? &projection.transform : nullptr);
        if (finishTaskbarFrame(rt->EndDraw()))
            renderState_.commitInvalidation(invalidation);
    }

    void drawFloatingPanelHeader(ID2D1DeviceContext* rt,
                                 const taskbar_detail::FloatingPanelContentLayout& layout) {
        if (layout.cover) {
            drawAlbumCover(rt, layout.coverX, layout.coverY, layout.coverSize, 4.0f);
            // 平台图标必须在封面之后绘制，保证它位于专辑封面的最顶层。
            drawPlatformIcon(layout.coverX, layout.coverY, layout.coverSize);
        }
        // 未锁定时鼠标停在歌曲信息区，歌曲信息让位给内嵌播放控件。
        if (panelControlsShown()) {
            drawInlineHoverControls();
            return;
        }
        if (!songInfoVisible_)
            return;
        drawSongInfoColumn(layout.infoX, layout.infoWidth, layout.headerTop, layout.headerHeight);
    }

    // 焦点行居中显示并保留逐字高亮、光晕描边与星尘、逐字浮波；其余行只按距离缩小、淡出。
    void drawFloatingPanelLyrics(ID2D1DeviceContext* rt,
                                 const taskbar_detail::FloatingPanelContentLayout& layout,
                                 float position, int focusLine, int firstLine, int lastLine) {
        const float centerY = layout.lyricTop + layout.lyricHeight * 0.5f;
        const bool idleScene = scene_ == DisplayScene::Idle;
        ID2D1Brush* primaryBrush =
            idleScene ? static_cast<ID2D1Brush*>(brushText_.Get())
                      : static_cast<ID2D1Brush*>(brushLyric_.Get() ? brushLyric_.Get()
                                                                   : brushText_.Get());
        ID2D1Brush* outline = !idleScene && lyricOutline_ ? brushLyricOutline_.Get() : nullptr;
        ID2D1Brush* glow = !idleScene && lyricGlow_ ? brushLyricGlow_.Get() : nullptr;
        // 歌词沿用用户的对齐方式；每日一言在悬浮面板中由有效外观改为跟随歌词对齐。
        const LyricAlignment alignment = activeLyricAlignment();
        // 歌词区四边渐隐：左右在面板内边距内淡出，上下在约大半行内淡出；扇形转出或缩放越界的
        // 文字逐渐消失而不是被硬切。上下边界为光晕与描边留出余量。
        const auto edgeFade = panelRows_.pushEdgeFade(
            rt,
            D2D1::RectF(0.0f, layout.lyricTop - kTextPadding, layout.width,
                        layout.lyricTop + layout.lyricHeight + kTextPadding),
            layout.lyricX,
            std::min(layout.lyricHeight * 0.25f, floating_.panelRowPitchDip() * 0.75f));
        if (lastLine < firstLine) {
            panelRenderedRows_.clear();
            panelLyricHover_ = -1;
            // 前奏、搜索、提示与每日一言只有一行状态文字，纵向固定在面板中央；
            // 长前奏（分段接力）在后半段淡出歌名并切入三点呼吸脉动。
            const auto interlude = currentInterludeState();
            if (!interlude.active || interlude.textOpacity > 0.01f) {
                drawScrollingText(typesetter_.resources().lyricLayout_.Get(), lyricWidth_,
                                  lyricHeight_, layout.lyricWidth, layout.lyricX,
                                  centerY - lyricHeight_ * 0.5f, scroll_.lyric(), primaryBrush,
                                  outline, glow, nullptr, 0.0f,
                                  interlude.active ? interlude.textOpacity : 1.0f, alignment,
                                  !scroll_.lyricDualCopy());
            }
            if (interlude.active) {
                drawInterludeIndicator(rt,
                                       D2D1::RectF(layout.lyricX, centerY - lyricHeight_ * 0.5f,
                                                   layout.lyricX + layout.lyricWidth,
                                                   centerY + lyricHeight_ * 0.5f),
                                       alignment, false, primaryBrush, interlude);
            }
            drawIdleMusicNote(rt, layout.lyricX, layout.lyricTop,
                              layout.lyricX + layout.lyricWidth,
                              layout.lyricTop + layout.lyricHeight);
            panelRows_.popEdgeFade(rt, edgeFade);
            return;
        }
        // 各行按实际高度紧凑排列：没有辅助歌词时行距收紧、可见行数增多，面板高度保持不变。
        const size_t count = static_cast<size_t>(lastLine - firstLine + 1);
        std::vector<float> heights(count);
        for (size_t i = 0; i < count; ++i)
            heights[i] = panelRows_.rowHeight(firstLine + static_cast<int>(i)) +
                         FloatingController::kPanelRowGapDip;
        const bool fan =
            floating_.layout().panelArrangement == FloatingPanelArrangement::Fan;
        const taskbar_detail::LyricPanelLayoutParams panelParams{
            .areaX = layout.lyricX,
            .areaTop = layout.lyricTop,
            .areaWidth = layout.lyricWidth,
            .areaHeight = layout.lyricHeight,
            .alignment = alignment,
            .fan = fan,
            .fanCurvature = floating_.layout().panelFanCurvature,
        };
        panelRenderedRows_.resize(count);
        panelRenderedLayout_ = panelParams;
        panelRenderedRevision_ = panelLyricsRevision_;
        taskbar_detail::layoutLyricPanelRows(heights, firstLine, position, panelParams,
                                             panelRenderedRows_, &panelRenderedFan_);
        // 滚动推进时同步刷新静止光标下的悬停行，保证高亮与起始时间始终跟随指针所在句。
        const int previousHover = panelLyricHover_;
        if (!panelLyricSeekAvailable() || !mouseOver_ || drag_.pressed() || drag_.dragging() ||
            floating_.toolHover() >= 0 || panelInfoHover_) {
            panelLyricHover_ = -1;
        } else if (hwnd) {
            POINT cursor{};
            if (GetCursorPos(&cursor) && ScreenToClient(hwnd, &cursor)) {
                panelLyricHover_ = hitPanelLyricLine(static_cast<float>(cursor.x),
                                                     static_cast<float>(cursor.y));
            }
        }
        if (panelLyricHover_ != previousHover && mouseOver_ && !drag_.dragging() &&
            floating_.toolHover() < 0 && !panelInfoHover_) {
            SetCursor(LoadCursorW(nullptr, panelLyricHover_ >= 0 ? IDC_HAND : IDC_ARROW));
        }
        // 已唱过的行沿用已播放色，未唱的行沿用逐字未播放色，换行时焦点行的颜色不会跳变。
        ID2D1Brush* futureBrush = brushLyricDim_.Get()
                                      ? static_cast<ID2D1Brush*>(brushLyricDim_.Get())
                                      : static_cast<ID2D1Brush*>(brushDim_.Get());
        D2D1_MATRIX_3X2_F panelTransform{};
        rt->GetTransform(&panelTransform);
        const float entryAlpha =
            isLyricTransitionActive() && transition_.hideOutgoing()
                ? lyricTransitionSample().fadeIn
                : 1.0f;
        const bool seekable = panelLyricSeekAvailable();
        const float timeFontSize = std::clamp(11.0f * floating_.panelScale(), 10.0f, 14.0f);
        for (const auto& row : panelRenderedRows_) {
            if (!row.visible)
                continue;
            const int line = row.line;
            auto style = row.style;
            style.opacity *= entryAlpha;
            if (style.opacity <= 0.01f)
                continue;
            if (fan) {
                rt->SetTransform(D2D1::Matrix3x2F::Rotation(row.angleDeg, panelRenderedFan_.pivot) *
                                 panelTransform);
            }
            const bool hovered =
                seekable && (line == panelLyricHover_ || line == panelLyricPressed_);
            const bool pressed = seekable && line == panelLyricPressed_;
            const int64_t lineMs =
                (line >= 0 && static_cast<size_t>(line) < lines.size())
                    ? lines[static_cast<size_t>(line)].ms
                    : -1;
            const float hoverOpacity =
                hovered ? std::min(entryAlpha, style.opacity * 1.25f) : style.opacity;
            if (hovered) {
                panelRows_.drawRowHoverBackground({.rt = rt,
                                                   .areaX = layout.lyricX,
                                                   .centerY = row.rowCenter,
                                                   .areaWidth = layout.lyricWidth,
                                                   .rowHeight = row.height,
                                                   .opacity = hoverOpacity,
                                                   .pressed = pressed,
                                                   .hoverBrush = brushHover_.Get()});
            }
            if (line == focusLine) {
                auto focusStyle = style;
                focusStyle.opacity = hoverOpacity;
                drawFloatingPanelFocusRow(rt, layout, row.rowCenter, focusStyle, alignment,
                                          primaryBrush, outline, glow);
            } else {
                const bool depthBlur =
                    floating_.layout().panelDepthBlur && !isMinimalMode() && !hovered;
                const float blurSigma =
                    depthBlur ? taskbar_detail::lyricPanelBlurSigma(
                                    row.distance, floating_.layout().panelDepthBlurStrength)
                              : 0.0f;
                const float timeReserve =
                    hovered ? panelRows_.timestampReserveDip(timeFontSize, lineMs) : 0.0f;
                const float fitWidth =
                    hovered ? (alignment == LyricAlignment::Center
                                   ? std::max(1.0f, layout.lyricWidth - timeReserve * 2.0f)
                                   : std::max(1.0f, layout.lyricWidth - timeReserve))
                            : layout.lyricWidth;
                panelRows_.drawRow({.rt = rt,
                                    .line = line,
                                    .areaX = layout.lyricX,
                                    .centerY = row.rowCenter,
                                    .areaWidth = layout.lyricWidth,
                                    .fitWidth = fitWidth,
                                    .alignment = alignment,
                                    .scale = style.scale,
                                    .opacity = hoverOpacity,
                                    .blurSigma = blurSigma,
                                    .primaryBrush = line < focusLine ? primaryBrush : futureBrush,
                                    .secondaryBrush = secondaryTextBrush()});
            }
            if (hovered && lineMs >= 0) {
                panelRows_.drawRowTimestamp({.rt = rt,
                                             .factory = renderer.dwrite(),
                                             .areaX = layout.lyricX,
                                             .centerY = row.rowCenter,
                                             .areaWidth = layout.lyricWidth,
                                             .rowHeight = row.height,
                                             .alignment = alignment,
                                             .opacity = hoverOpacity,
                                             .fontSizeDip = timeFontSize,
                                             .timestampMs = lineMs,
                                             .timeBrush = brushDim_.Get()});
            }
            if (fan)
                rt->SetTransform(panelTransform);
        }
        panelRows_.popEdgeFade(rt, edgeFade);
    }

    void drawFloatingPanelFocusRow(ID2D1DeviceContext* rt,
                                   const taskbar_detail::FloatingPanelContentLayout& layout,
                                   float rowCenter, const taskbar_detail::LyricPanelRowStyle& style,
                                   LyricAlignment alignment, ID2D1Brush* primaryBrush,
                                   ID2D1Brush* outline, ID2D1Brush* glow) {
        const auto& text = typesetter_.resources();
        const float secondaryGap = taskbar_detail::LyricPanelRenderer::kSecondaryGapDip;
        const bool hasSecondary = text.secondaryLayout_.Get() != nullptr;
        const float blockH = lyricHeight_ + (hasSecondary ? secondaryGap + secondaryHeight_ : 0.0f);
        const float top = rowCenter - blockH * 0.5f;
        D2D1_MATRIX_3X2_F previous{};
        rt->GetTransform(&previous);
        // 缩放原点与非焦点行一致地落在对齐锚点上，换行缩放时文字贴住同一条边。
        const float anchorX =
            taskbar_detail::lyricPanelAnchorX(layout.lyricX, layout.lyricWidth, alignment);
        rt->SetTransform(
            D2D1::Matrix3x2F::Scale(style.scale, style.scale, D2D1::Point2F(anchorX, rowCenter)) *
            previous);
        const bool karaoke = karaokeFillActive();
        drawScrollingText(text.lyricLayout_.Get(), lyricWidth_, lyricHeight_, layout.lyricWidth,
                          layout.lyricX, top, scroll_.lyric(),
                          karaoke ? static_cast<ID2D1Brush*>(brushLyricDim_.Get()) : primaryBrush,
                          outline, glow, karaoke ? brushLyric_.Get() : nullptr,
                          karaoke ? karaokeFillX() : 0.0f, style.opacity, alignment,
                          !scroll_.lyricDualCopy());
        if (hasSecondary)
            drawScrollingText(text.secondaryLayout_.Get(), secondaryWidth_, secondaryHeight_,
                              layout.lyricWidth, layout.lyricX, top + lyricHeight_ + secondaryGap,
                              scroll_.secondary(), secondaryTextBrush(), nullptr, nullptr, nullptr,
                              0.0f, style.opacity, alignment, !scroll_.secondaryDualCopy());
        rt->SetTransform(previous);
    }

    // 脱离任务栏的视图（Dock 与悬浮）可能尚未移动到目标显示器，DPI 以目标显示器为准，
    // 而不是窗口当前所在位置或任务栏窗口。
    void syncDetachedDpi() {
        UINT dpiX = 0;
        UINT dpiY = 0;
        if (FAILED(GetDpiForMonitor(appBarMonitor(), MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) ||
            dpiX == 0 || dpiX == dpi_)
            return;
        dpi_ = dpiX;
        renderer.setDpi(dpi_);
        requestInvalidation(toMask(RenderInvalidation::Layout) | toMask(RenderInvalidation::Text) |
                            toMask(RenderInvalidation::Cover));
    }

    // 锁定后整窗鼠标穿透；WS_EX_TRANSPARENT 只有配合 WS_EX_LAYERED 才会把命中交给下层窗口。
    // 光标位于按钮区时只撤掉 WS_EX_TRANSPARENT，让锁定与设置按钮可以点击。
    void syncFloatingWindowStyle() {
        if (updateDepth_ != 0) {
            floatingWindowStylePending_ = true;
            return;
        }
        if (!hwnd)
            return;
        const bool locked = isFloatingView() && floating_.locked();
        const bool clickThrough = locked && !floating_.toolHot();
        const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        LONG_PTR next = locked ? (style | WS_EX_LAYERED) : (style & ~WS_EX_LAYERED);
        next = clickThrough ? (next | WS_EX_TRANSPARENT) : (next & ~WS_EX_TRANSPARENT);
        if (next == style)
            return;
        const bool layeredChanged = ((style ^ next) & WS_EX_LAYERED) != 0;
        if (layeredChanged && locked) {
            if (drag_.pressed() || drag_.dragging())
                finishLyricDrag(false);
            hoverTip_.hide();
            mouseOver_ = false;
            trackingLeave_ = false;
            volumeHover_ = false;
            progressHover_ = false;
            inlineControlHover_ = -1;
            volumePopup_.hide();
            hideProgressPopup();
            mediaPopup.onAnchorLeave();
            mediaPopup.hideImmediate();
        }
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, next);
        if (!layeredChanged)
            return;
        if (locked)
            SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        runtime_log::writef(L"[floating] click-through=%d", locked ? 1 : 0);
        requestFrame();
    }

    // 内嵌模式封面与歌词的基准长度；悬浮竖向胶囊与沉浸、Dock 模式不使用此设置。
    float embeddedBaseLengthDip(bool vertical) const {
        if (vertical)
            return taskbar_detail::kVerticalBaseLengthDip *
                   std::clamp(embeddedVerticalLengthPercent_, kEmbeddedVerticalLengthPercentMin,
                              kEmbeddedVerticalLengthPercentMax) /
                   100.0f;
        return kMaxWidthDip *
               std::clamp(embeddedWidthPercent_, kEmbeddedWidthPercentMin,
                          kEmbeddedWidthPercentMax) /
               100.0f;
    }

    // 只改变放置的最大长度：重新走现有定位入口，空间不足时仍按原规则压缩、迁移或隐藏。
    void setEmbeddedLength(int widthPercent, int verticalLengthPercent) {
        if (embeddedWidthPercent_ == widthPercent &&
            embeddedVerticalLengthPercent_ == verticalLengthPercent)
            return;
        embeddedWidthPercent_ = widthPercent;
        embeddedVerticalLengthPercent_ = verticalLengthPercent;
        if (isFloatingView() || isExpandedView())
            return;
        requestInvalidation(RenderInvalidation::Text);
        adjustPosition();
        requestFrameAndFlush();
    }

    void setFloatingLayout(const FloatingLayout& layout) {
        const auto change = floating_.applyLayout(layout, isFloatingView());
        if (!change.changed)
            return;
        syncFloatingIslandDock();
        syncFloatingPollTimer();
        if (!isFloatingView())
            return;
        if (change.invertBackgroundChanged)
            syncEffectiveTheme();
        syncFloatingWindowStyle();
        if (change.lockedChanged) {
            // 解除锁定或刚锁定时都回到完全显示，避免停留在悬停隐藏状态。
            floating_.clearPeekTimer();
            resetImmersivePresence();
            reconcileWindowVisibility(true);
        }
        if (change.topmostChanged)
            ensureFloatingFallbackZOrder(true);
        // 锁定后不再响应悬停，展开的胶囊收回灵动岛。
        if (floatingIslandEnabled() && layout.locked)
            startFloatingIslandAnimation(false);
        // 样式、锁定或面板控件开关变化后重新判定悬停控件与媒体卡片；锁定时恢复歌曲信息。
        if (change.styleChanged || change.lockedChanged ||
            (panelInfoHover_ && !floating_.layout().panelControls)) {
            panelInfoHover_ = false;
            inlineControlHover_ = -1;
            volumeHover_ = false;
            volumePopup_.hide();
            hideProgressPopup();
        }
        if (change.lockedChanged && layout.locked && isFloatingPanel())
            resetPanelBrowseState(true);
        if (change.styleChanged) {
            syncMediaPopupEnabled();
            if (!isFloatingPanel()) {
                resetPanelBrowseState(false);
                panelRows_.invalidate();
                panelRows_.discardDeviceResources();
            }
        }
        if (change.styleChanged || change.barScaleChanged || change.barSecondaryScaleChanged ||
            change.orientationChanged || change.panelScaleChanged) {
            resetLyricTransition();
            clearSongTransitionLayers();
            if (change.orientationChanged) {
                resetRootVisual();
                verticalLyricColumns_ = {};
                scroll_.resetTitle();
                scroll_.resetArtist();
                scroll_.resetLyric();
                requestInvalidation(toMask(RenderInvalidation::Text) |
                                    toMask(RenderInvalidation::Layout));
            }
            recreateFormats();
            syncFloatingTextMetrics();
            requestInvalidation(toMask(RenderInvalidation::SongInfo) |
                                toMask(RenderInvalidation::Geometry) |
                                toMask(RenderInvalidation::Cover));
        }
        if (change.barSecondaryEffectsChanged)
            requestInvalidation(RenderInvalidation::Paint);
        if (change.panelGeometryChanged)
            requestInvalidation(toMask(RenderInvalidation::Geometry) |
                                toMask(RenderInvalidation::Paint));
        if (change.panelBlurChanged) {
            requestInvalidation(RenderInvalidation::Paint);
            // 仅调整景深模糊开关或强度不改变面板几何，直接重绘即可避免重算窗口位置。
            if (!change.styleChanged && !change.orientationChanged && !change.panelScaleChanged &&
                !change.panelGeometryChanged && !change.invertBackgroundChanged &&
                !change.lockedChanged && !change.topmostChanged &&
                !change.barScaleChanged && !change.barSecondaryScaleChanged) {
                requestFrameAndFlush();
                return;
            }
        }
        if (drag_.dragging()) {
            requestFrameAndFlush();
            return;
        }
        cancelSceneWindowResize();
        requestInvalidation(RenderInvalidation::Layout);
        adjustPosition();
        syncAdaptedColors(true);
        requestFrameAndFlush();
    }

    void beginFloatingDrag() {
        WindowPlacement current;
        if (!currentWindowPlacement(current)) {
            drag_.end();
            if (GetCapture() == hwnd)
                ReleaseCapture();
            return;
        }
        const POINT cursor = drag_.cursor();
        floating_.beginDrag(POINT{cursor.x - current.x, cursor.y - current.y});
        drag_.begin(0, -1);
        SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
        cancelSceneWindowResize();
        hoverTip_.hide();
        mouseOver_ = false;
        trackingLeave_ = false;
        volumeHover_ = false;
        progressHover_ = false;
        inlineControlHover_ = -1;
        panelLyricHover_ = -1;
        panelLyricPressed_ = -1;
        panelLyricPressedRevision_ = 0;
        volumePopup_.hide();
        hideProgressPopup();
        mediaPopup.onAnchorLeave();
        mediaPopup.hideImmediate();
        requestFrameAndFlush();
    }

    void moveFloatingDrag() {
        // 窗口随光标移动后，排队中的鼠标消息客户区坐标已按旧位置生成；直接读取屏幕坐标避免抖动。
        POINT cursor{};
        if (!GetCursorPos(&cursor))
            return;
        const POINT offset = floating_.dragOffset();
        SetWindowPos(hwnd, nullptr, cursor.x - offset.x, cursor.y - offset.y, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    // 松手后按窗口中心推导新位置并持久化；胶囊用尺寸时间轴平滑吸附到顶部或底部。
    void finishFloatingDrag(bool commit) {
        drag_.end();
        drag_.clearPreview();
        if (GetCapture() == hwnd)
            ReleaseCapture();
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        trackingLeave_ = false;
        mouseOver_ = false;
        RECT work{};
        WindowPlacement current;
        if (commit && floatingWorkArea(work) && currentWindowPlacement(current)) {
            if (floating_.commitDraggedLayout(work, current)) {
                syncFloatingIslandDock();
                if (onFloatingLayoutChanged_)
                    onFloatingLayoutChanged_(floating_.layout());
            }
        }
        if (!beginSceneWindowResize())
            adjustPosition();
        if (commit)
            sampleUnderlyingBackdrop(true);
        requestFrameAndFlush();
    }

    TaskbarPlacementStatus calculateWindowPlacement(WindowPlacement& placement,
                                                    bool updateStatus = true) {
        auto finishStatus = [&](TaskbarPlacementStatus status) {
            if (!updateStatus)
                return status;
            diagLastPlacement_ = placement;
            updateSpectrumPlacementStatus(status, status);
            const TaskbarPlacementStatus out = setPlacementStatus(status);
            publishDiagnosticsSnapshot();
            return out;
        };
        if (isFloatingView()) {
            if (!hwnd || !calculateFloatingPlacement(placement))
                return finishStatus(TaskbarPlacementStatus::Unavailable);
            return finishStatus(TaskbarPlacementStatus::Safe);
        }
        if (!hwnd || !taskbar_)
            return finishStatus(TaskbarPlacementStatus::Unavailable);

        updateRects();

        const bool vertical = isVerticalTaskbar();
        if (viewMode_ == TaskbarViewMode::Immersive) {
            RECT client{};
            POINT origin{0, 0};
            if (!GetClientRect(taskbar_, &client) || client.right <= client.left ||
                client.bottom <= client.top || !ClientToScreen(taskbar_, &origin))
                return finishStatus(TaskbarPlacementStatus::Unavailable);

            placement.x = origin.x;
            placement.y = origin.y;
            placement.width = client.right - client.left;
            placement.height = client.bottom - client.top;
            placement.availableMajor = vertical ? placement.height : placement.width;
            syncCompactTaskbarLayout(placement.height);
            return finishStatus(TaskbarPlacementStatus::Safe);
        }

        taskbar_detail::PlacementInput input;
        TaskbarPlacementStatus status = TaskbarPlacementStatus::Unavailable;
        WindowPlacement basePlacement{};
        TaskbarPlacementStatus baseStatus = TaskbarPlacementStatus::Unavailable;
        bool petSeat = false;
        bool targetLyricsVisible = false;
        TaskbarPlacementStatus spectrumStatus = TaskbarPlacementStatus::Unavailable;
        bool built = false;
        {
            const PlacementVisibilityScope visibilityScope(*this);
            built = buildEmbeddedPlacementInput(input, anchor_);
            if (built) {
                diagOccupiedIntervals_ = input.occupied;
                status = taskbar_detail::calculatePlacement(input, placement);
                basePlacement = placement;
                baseStatus = status;
                // 宠物座位只追加到最大长度：原有布局放满后仍有余量才显示，否则保持原有宽度并隐藏宠物。
                if (idleMusicNoteOnly() && embeddedPetAllowed()) {
                    // 空闲入口本身已经按宠物宽度收窄，放得下就由宠物代替音符，不再额外加宽。
                    petSeat = placementAvailable(status) && placement.width >= input.maxMajor;
                    if (!petSeat) {
                        taskbar_detail::PlacementInput iconInput = input;
                        const int iconMajor = (int)std::lround(
                            (dip(input.crossPixels) + kQuickStartIconExtraLengthDip) * scale());
                        iconInput.minMajor = iconMajor;
                        iconInput.compressedMinMajor = iconMajor;
                        iconInput.maxMajor = iconMajor;
                        WindowPlacement iconPlacement;
                        const TaskbarPlacementStatus iconStatus =
                            taskbar_detail::calculatePlacement(iconInput, iconPlacement);
                        if (placementAvailable(iconStatus)) {
                            placement = iconPlacement;
                            status = iconStatus;
                        }
                    }
                } else if (embeddedPetAllowed() && placementAvailable(status) &&
                           placement.width >= input.maxMajor) {
                    taskbar_detail::PlacementInput seatInput = input;
                    seatInput.maxMajor += (int)std::lround(kEmbeddedPetSeatW * scale());
                    WindowPlacement seatPlacement;
                    const TaskbarPlacementStatus seatStatus =
                        taskbar_detail::calculatePlacement(seatInput, seatPlacement);
                    if (placementAvailable(seatStatus) &&
                        seatPlacement.width >= seatInput.maxMajor) {
                        placement = seatPlacement;
                        status = seatStatus;
                        petSeat = true;
                    }
                }
                targetLyricsVisible = lyricAreaVisible_;
                if (updateStatus && targetLyricsVisible)
                    spectrumStatus = spectrumPlacementFor(input, status);
            }
        }
        if (!built) {
            diagOccupiedIntervals_.clear();
            setEmbeddedPetSeat(false);
            if (updateStatus && (probeReady_ || allowOverlap_))
                syncAvailableAnchorOptions(input, placement, TaskbarPlacementStatus::Unavailable);
            return finishStatus(TaskbarPlacementStatus::Unavailable);
        }
        setEmbeddedPetSeat(petSeat);
        if (updateStatus && (probeReady_ || allowOverlap_))
            syncAvailableAnchorOptions(input, basePlacement, baseStatus);
        if (!updateStatus)
            return status;
        diagLastPlacement_ = placement;
        // 歌词隐藏时窗口不含频谱，无从判断恢复后能否容纳，保留上一次的判定。
        if (targetLyricsVisible)
            updateSpectrumPlacementStatus(status, spectrumStatus);
        const TaskbarPlacementStatus out = setPlacementStatus(status);
        publishDiagnosticsSnapshot();
        return out;
    }

    static bool placementAvailable(TaskbarPlacementStatus status) {
        return status != TaskbarPlacementStatus::NoSpace &&
               status != TaskbarPlacementStatus::Unavailable;
    }

    // 频谱隐藏时按显示频谱后的宽度重新计算一次，只做几何判定，不改变窗口状态。
    TaskbarPlacementStatus spectrumPlacementFor(taskbar_detail::PlacementInput input,
                                                TaskbarPlacementStatus status) const {
        if (!placementAvailable(status))
            return TaskbarPlacementStatus::Unavailable;
        if (spectrumVisible_ || input.vertical)
            return status;
        const float hiddenDip = spectrumExtraForScene(scene_);
        const float shownDip = spectrumExtraFor(scene_, -1.0f, true);
        const int hiddenPx = hiddenDip > 0.0f ? (int)std::lround(hiddenDip * scale()) : 0;
        const int shownPx = shownDip > 0.0f ? (int)std::lround(shownDip * scale()) : 0;
        const int extra = shownPx - hiddenPx;
        if (extra <= 0)
            return status;
        input.minMajor += extra;
        input.compressedMinMajor += extra;
        input.maxMajor += extra;
        WindowPlacement placement;
        return taskbar_detail::calculatePlacement(input, placement);
    }

    void updateSpectrumPlacementStatus(TaskbarPlacementStatus status,
                                       TaskbarPlacementStatus spectrumStatus) {
        if (!placementAvailable(status))
            spectrumStatus = TaskbarPlacementStatus::Unavailable;
        const bool wasBlocked = spectrumPlacementStatus_ == TaskbarPlacementStatus::NoSpace;
        spectrumPlacementStatus_ = spectrumStatus;
        // 空间增长到可容纳频谱而放置状态不变时，setPlacementStatus 不会通知，
        // 这里补发一次，让应用层恢复因空间不足关闭的频谱。
        if (wasBlocked && placementAvailable(spectrumStatus) && status == placementStatus_ &&
            onPlacementStatusChanged_)
            onPlacementStatusChanged_(status);
    }

    TaskbarPlacementStatus spectrumPlacementStatus() const {
        if (!placementAvailable(placementStatus_))
            return TaskbarPlacementStatus::Unavailable;
        if (spectrumVisible_ || isDetachedView())
            return placementStatus_;
        return spectrumPlacementStatus_;
    }

    bool applyWindowPlacement(const WindowPlacement& placement, bool bringToFront = true,
                              bool noRedraw = false, bool updatePopupAnchor = true) {
        if (!hwnd || placement.width <= 0 || placement.height <= 0)
            return false;

        WindowPlacement current;
        const bool hasCurrent = currentWindowPlacement(current);
        const bool moved = !hasCurrent || current.x != placement.x || current.y != placement.y;
        const bool resized = !hasCurrent || current.width != placement.width ||
                             current.height != placement.height;
        const bool embedded = attachment_.embedded();
        if (!moved && !resized) {
            if (!bringToFront)
                return false;
            if (embedded) {
                if (GetTopWindow(GetParent(hwnd)) == hwnd)
                    return false;
            } else {
                ensureFloatingFallbackZOrder(true);
                return false;
            }
        }

        POINT pt{placement.x, placement.y};
        if (embedded)
            ScreenToClient(taskbar_, &pt);

        // 嵌入模式把窗口提到任务栏子窗口最前面，避免被其他任务栏子窗口盖住；
        // 未嵌入悬浮回退模式不在几何更新里抢全屏 HWND_TOP，改由相对任务栏 Z 序统一维护。
        // 尺寸转场期间保持 Z 序且禁止系统自动重绘，画面由后续 render() 统一提交。
        UINT flags = SWP_NOACTIVATE;
        if (!moved)
            flags |= SWP_NOMOVE;
        if (!resized)
            flags |= SWP_NOSIZE;
        if (!bringToFront || !embedded)
            flags |= SWP_NOZORDER;
        if (noRedraw)
            flags |= SWP_NOREDRAW;
        SetWindowPos(hwnd, (bringToFront && embedded) ? HWND_TOP : nullptr, pt.x, pt.y,
                     placement.width, placement.height, flags);
        if (bringToFront && !embedded)
            ensureFloatingFallbackZOrder(true);
        if (updatePopupAnchor)
            mediaPopup.setAnchor(hwnd);
        diagLastPlacement_ = placement;
        publishDiagnosticsSnapshot();
        if (usesUnderlyingBackdropSampling() && isWindowVisible() &&
            (!hasSampledBackdrop_ || std::abs(placement.x - lastBackdropSampleRect_.left) >= 32 ||
             std::abs(placement.y - lastBackdropSampleRect_.top) >= 32)) {
            sampleUnderlyingBackdrop(false);
        }
        return true;
    }

    // TrafficMonitor 是任务栏的外部子窗口，刷新自身内容时可能重新进入任务栏
    // 子窗口 Z 序的顶部。嵌入模式需要和它互相避让，沉浸模式则必须始终覆盖它；
    // 这里只在发现宿主不在顶部时修正，并明确禁止激活，避免伪装成“跑到前台”。
    void ensureImmersiveZOrder() {
        if (viewMode_ != TaskbarViewMode::Immersive || !hwnd || !taskbar_ ||
            !attachment_.embedded() || GetParent(hwnd) != taskbar_)
            return;
        if (GetTopWindow(taskbar_) == hwnd)
            return;
        SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    }

    // SetParent 无法嵌入任务栏时的顶层悬浮回退 Z 序维护：
    // 任务栏处于置顶层时，把窗口稳固在任务栏正上方且不抢占开始菜单、弹窗及其他置顶窗；
    // 全屏应用导致任务栏退出置顶层时，同步撤销置顶并退回到任务栏正上方，避免遮挡全屏画面。
    // 悬浮模式不跟随任务栏：开启置顶时始终位于置顶层（含全屏应用上方），关闭时退回普通窗口层。
    void ensureFloatingFallbackZOrder(bool bypassCooldown = false) {
        if (updateDepth_ != 0) {
            floatingZOrderPending_ = true;
            return;
        }
        if (isFloatingView() && hwnd && isWindowVisible()) {
            const bool selfTopmost = (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
            constexpr UINT kFlags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
            if (!floating_.topmost()) {
                floating_.setLastForeground(nullptr);
                if (selfTopmost)
                    SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, kFlags);
                return;
            }
            // 同为置顶的全屏播放器激活时会排到置顶层最前；前台窗口变化时重新提到最前，
            // 只比较句柄，不在帧定时器里做窗口枚举。
            // 本进程的菜单、弹窗处于前台时不抢占其上方，只记录前台句柄，待其关闭后再按变化恢复。
            const HWND foreground = GetForegroundWindow();
            DWORD foregroundProcess = 0;
            if (foreground)
                GetWindowThreadProcessId(foreground, &foregroundProcess);
            const bool ownPopupForeground =
                foreground && foreground != hwnd && foregroundProcess == GetCurrentProcessId();
            if (selfTopmost && ownPopupForeground) {
                floating_.setLastForeground(foreground);
                return;
            }
            if (bypassCooldown || !selfTopmost ||
                (foreground != floating_.lastForeground() && foreground != hwnd)) {
                floating_.setLastForeground(foreground);
                SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, kFlags);
            }
            return;
        }
        if (isAppBarView() || attachment_.embedded() || !isWindowVisible() || !hwnd || !taskbar_ ||
            !IsWindow(taskbar_))
            return;

        const bool taskbarTopmost =
            (GetWindowLongPtrW(taskbar_, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
        const bool selfTopmost =
            (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
        const HWND aboveTaskbar = GetWindow(taskbar_, GW_HWNDPREV);
        if (aboveTaskbar == hwnd && selfTopmost == taskbarTopmost) {
            floatingZOrderCooldownUntilMs_ = 0;
            return;
        }

        const ULONGLONG nowMs = monotonicNowMs();
        if (!bypassCooldown && floatingZOrderCooldownUntilMs_ != 0 &&
            nowMs < floatingZOrderCooldownUntilMs_)
            return;

        constexpr UINT kFlags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;

        if (taskbarTopmost) {
            const bool validAboveTopmost =
                aboveTaskbar && aboveTaskbar != hwnd &&
                (GetWindowLongPtrW(aboveTaskbar, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
            bool adjusted = false;
            if (validAboveTopmost &&
                SetWindowPos(hwnd, aboveTaskbar, 0, 0, 0, 0, kFlags) &&
                (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0) {
                adjusted = true;
            }
            if (!adjusted) {
                // 任务栏位于置顶队列最顶端（aboveTaskbar == nullptr）或跨层插入未自动提升时，
                // 必须使用 HWND_TOPMOST 而非 HWND_TOP，确保非置顶窗口越过置顶边界。
                SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, kFlags);
                if (validAboveTopmost)
                    SetWindowPos(hwnd, aboveTaskbar, 0, 0, 0, 0, kFlags);
            }
        } else {
            if (selfTopmost)
                SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, kFlags);
            if (aboveTaskbar && aboveTaskbar != hwnd &&
                (GetWindowLongPtrW(aboveTaskbar, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0) {
                SetWindowPos(hwnd, aboveTaskbar, 0, 0, 0, 0, kFlags);
            } else if (!selfTopmost) {
                SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0, kFlags);
            }
        }

        const bool settledTopmost =
            (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
        const bool settled =
            GetWindow(taskbar_, GW_HWNDPREV) == hwnd && settledTopmost == taskbarTopmost;
        floatingZOrderCooldownUntilMs_ = settled ? 0 : nowMs + kTaskbarAttachRetryMs;
    }

    void adjustPosition() {
        if (updateDepth_ != 0) {
            positionPending_ = true;
            return;
        }
        if (drag_.dragging()) {
            if (isFloatingView())
                return;
            if (refreshDragAnchors()) {
                if (updateDragPreviewPlacement())
                    requestFrameAndFlush();
            } else {
                finishLyricDrag(false);
            }
            return;
        }
        if (isAppBarView()) {
            cancelSceneWindowResize();
            if (appBar_.registered())
                updateAppBarPosition();
            return;
        }
        if (isFloatingView()) {
            syncDetachedDpi();
            // 工作区或 DPI 变化可能让胶囊贴上或离开屏幕边缘。
            syncFloatingIslandDock();
        }
        WindowPlacement placement;
        const TaskbarPlacementStatus status = calculateWindowPlacement(placement);
        // 探测到的按钮变化未影响最终位置时，继续场景尺寸动画，避免中途跳到终点。
        if (status != TaskbarPlacementStatus::Unavailable &&
            status != TaskbarPlacementStatus::NoSpace &&
            sceneTransition_.targets(placement))
            return;
        cancelSceneWindowResize();
        if (status != TaskbarPlacementStatus::Unavailable &&
            status != TaskbarPlacementStatus::NoSpace)
            applyWindowPlacement(placement);
        // 窗口区域依赖面板投影，与窗口尺寸在同一入口更新。
        if (isFloatingView() || panelRegionApplied_)
            syncFloatingPanelRegion();
    }

    TaskbarPlacementStatus refreshPlacement() {
        adjustPosition();
        return placementStatus_;
    }

    bool effectiveWindowPlacement(WindowPlacement& placement) const {
        if (const auto* active = sceneTransition_.resizeCurrent()) {
            placement = *active;
            return true;
        }
        return currentWindowPlacement(placement);
    }

    bool currentWindowPlacement(WindowPlacement& placement) const {
        if (!hwnd || !IsWindow(hwnd))
            return false;
        RECT rect{};
        if (!GetWindowRect(hwnd, &rect) || rect.right <= rect.left || rect.bottom <= rect.top)
            return false;

        placement.x = rect.left;
        placement.y = rect.top;
        placement.width = rect.right - rect.left;
        placement.height = rect.bottom - rect.top;
        return true;
    }

    bool refreshDragAnchors() {
        taskbar_detail::PlacementInput input;
        if (!buildEmbeddedPlacementInput(input, anchor_) || input.vertical != dragVertical_)
            return false;
        const int previous = drag_.candidate();
        const auto preferred = previous >= 0 && previous < static_cast<int>(dragAnchors_.size())
                                   ? dragAnchors_[static_cast<size_t>(previous)].spec
                                   : anchor_;
        auto anchors = taskbar_detail::collectAvailableAnchors(input, drag_.previewMajor());
        if (anchors.empty())
            return false;
        WindowPlacement current;
        currentWindowPlacement(current);
        drag_.setCandidate(
            taskbar_detail::findActiveAnchorIndex(anchors, preferred, current, dragVertical_));
        dragAnchors_ = std::move(anchors);
        return true;
    }

    int dragAnchorIndexAt(POINT cursor) const {
        const int effectiveMajor = (dragVertical_ ? cursor.y : cursor.x) - drag_.grabOffset();
        const int hysteresisPx = std::max(6, (int)std::lround(10.0f * scale()));
        return taskbar_detail::selectDragAnchorIndex(dragAnchors_, effectiveMajor, dragVertical_,
                                                     drag_.candidate(), hysteresisPx);
    }

    bool updateDragPreviewPlacement() {
        const int currentIdx = drag_.candidate();
        const int nextIdx = dragAnchorIndexAt(drag_.cursor());
        if (nextIdx < 0)
            return false;

        drag_.setCandidate(nextIdx);
        const WindowPlacement placement =
            dragAnchors_[static_cast<size_t>(nextIdx)].previewPlacement;
        WindowPlacement current;
        const bool sameBox = currentWindowPlacement(current) && current.x == placement.x &&
                             current.y == placement.y && current.width == placement.width &&
                             current.height == placement.height;
        if (!sameBox)
            applyWindowPlacement(placement, true, true);
        return !sameBox || nextIdx != currentIdx;
    }

    void beginLyricDrag() {
        if (isExpandedView() || drag_.dragging())
            return;
        if (isFloatingView()) {
            beginFloatingDrag();
            return;
        }
        WindowPlacement current;
        const bool hasCurrent = currentWindowPlacement(current);
        const bool vertical = isVerticalTaskbar();
        // 预览表达的是用户此刻看到的整个任务栏歌词宿主，而非单独歌词文本：
        // 当前 HWND 主轴尺寸已包含封面、歌曲信息、歌词区和独立频谱。
        const int preview = hasCurrent ? (vertical ? current.height : current.width) : 0;
        taskbar_detail::PlacementInput input;
        if (!buildEmbeddedPlacementInput(input, anchor_)) {
            drag_.end();
            if (GetCapture() == hwnd)
                ReleaseCapture();
            return;
        }
        dragAnchors_ = taskbar_detail::collectAvailableAnchors(input, preview);
        if (dragAnchors_.empty()) {
            drag_.end();
            if (GetCapture() == hwnd)
                ReleaseCapture();
            return;
        }
        int initialIdx =
            taskbar_detail::findActiveAnchorIndex(dragAnchors_, anchor_, current, vertical);
        if (initialIdx < 0)
            initialIdx = 0;

        int grabOffset = 0;
        if (hasCurrent) {
            const POINT cursor = drag_.cursor();
            const int cursorStartMajor = vertical ? cursor.y : cursor.x;
            const int currentStart = vertical ? current.y : current.x;
            const int currentLen = vertical ? current.height : current.width;
            const int currentCenter = currentStart + currentLen / 2;
            const int limit = std::max(1, preview / 2);
            grabOffset = std::clamp(cursorStartMajor - currentCenter, -limit, limit);
        }

        dragVertical_ = vertical;
        dragPreviewScroll_.reset();
        dragPreviewScrollTickMs_ = monotonicNowMs();
        dragPreviewScrollAnimating_ = false;
        drag_.begin(preview, initialIdx, grabOffset);
        SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
        cancelSceneWindowResize();
        setSongTransitionPending(false);
        resetRootVisual();
        clearSongTransitionLayers();
        renderer.clearTransitionLayers();
        clearLyricDCompState();
        mouseOver_ = false;
        trackingLeave_ = false;
        volumeHover_ = false;
        immersiveControlHover_ = -1;
        inlineControlHover_ = -1;
        volumePopup_.hide();
        hideProgressPopup();
        mediaPopup.onAnchorLeave();
        mediaPopup.hideImmediate();
        updateDragPreviewPlacement();
        requestFrameAndFlush();
    }

    void finishLyricDrag(bool commit) {
        const bool wasDragging = drag_.dragging();
        if (isFloatingView() && wasDragging) {
            finishFloatingDrag(commit);
            return;
        }
        int committedIdx = -1;
        if (commit && wasDragging) {
            detectChanges();
            if (probeReady_)
                pickProbeResult();
            if (refreshDragAnchors()) {
                POINT cursor = drag_.cursor();
                GetCursorPos(&cursor);
                committedIdx = dragAnchorIndexAt(cursor);
            }
        }
        const bool hasCommitted = committedIdx >= 0;
        const TaskbarAnchorSpec committedSpec =
            hasCommitted ? dragAnchors_[static_cast<size_t>(committedIdx)].spec : anchor_;
        dragAnchors_.clear();
        dragPreviewScroll_.reset();
        dragPreviewScrollTickMs_ = 0;
        dragPreviewScrollAnimating_ = false;
        drag_.end();
        refreshFrameTimer();
        if (GetCapture() == hwnd)
            ReleaseCapture();
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));

        if (!wasDragging) {
            POINT cursor{};
            RECT windowRect{};
            const bool inside = hwnd && GetCursorPos(&cursor) && GetWindowRect(hwnd, &windowRect) &&
                                PtInRect(&windowRect, cursor);
            trackingLeave_ = false;
            if (inside) {
                trackMouseLeave();
                if (mouseOver_)
                    requestFrameAndFlush();
            } else if (mouseOver_) {
                mouseOver_ = false;
                resourceHovered_ = false;
                verticalResourceHovered_ = false;
                volumeHover_ = false;
                progressHover_ = false;
                immersiveControlHover_ = -1;
                inlineControlHover_ = -1;
                volumePopup_.onAnchorLeave();
                progressPopup_.onAnchorLeave();
                mediaPopup.onAnchorLeave();
                requestFrameAndFlush();
            }
            return;
        }
        trackingLeave_ = false;
        mouseOver_ = false;
        immersiveControlHover_ = -1;
        if (hasCommitted)
            anchor_ = normalizeAnchor(committedSpec);
        requestInvalidation(RenderInvalidation::Layout);
        adjustPosition();
        if (hasCommitted)
            sampleUnderlyingBackdrop(true);
        requestFrameAndFlush();
        if (hasCommitted && onAnchorChanged_)
            onAnchorChanged_(anchor_);
        drag_.clearPreview();
    }

    bool detectChanges() {
        if (isDetachedView()) {
            const UINT oldDpi = dpi_;
            syncDetachedDpi();
            const bool dpiChanged = dpi_ != oldDpi;
            const bool themeChanged = effectiveLightTheme() != lightTheme_;
            if (themeChanged)
                syncEffectiveTheme();
            return dpiChanged || themeChanged;
        }
        if (!taskbar_ || !IsWindow(taskbar_))
            return false;

        RECT rcTaskbar{}, rcNotify{};
        GetWindowRect(taskbar_, &rcTaskbar);
        if (notifyWindowActive())
            GetWindowRect(notify_, &rcNotify);
        UINT dpi = GetDpiForWindow(taskbar_);
        bool center = isTaskbarCenterAlign();
        bool light = effectiveLightTheme();
        const UINT edge = queryTaskbarEdge(taskbar_, rcTaskbar);
        const bool edgeChanged = edge != taskbarEdge_;
        bool themeChanged = light != lightTheme_;

        RECT rcStart{};
        if (start_)
            GetWindowRect(start_, &rcStart);

        // TrafficMonitor / 酷狗 / UIA 按钮矩形由探测工作线程提供（pickProbeResult），
        // 这里只做非阻塞检查，UI 线程不允许出现阻塞型跨进程调用
        bool changed = dpi != dpi_ || center != centerAlign_ || edgeChanged || themeChanged ||
                       !EqualRect(&rcTaskbar, &rcTaskbar_) || !EqualRect(&rcNotify, &rcNotify_) ||
                       !EqualRect(&rcStart, &rcStart_);
        if (changed) {
            // 封面位图按显示尺寸解码（decodeCover），DPI/任务栏厚度或方向变化时按新尺寸重解码
            const bool crossMetricsChanged =
                dpi != dpi_ || edge != taskbarEdge_ ||
                taskbarCrossPixels(rcTaskbar, edge) != taskbarCrossPixels(rcTaskbar_, taskbarEdge_);
            if (crossMetricsChanged)
                requestInvalidation(RenderInvalidation::Cover);
            dpi_ = dpi;
            centerAlign_ = center;
            taskbarEdge_ = edge;
            if (edgeChanged) {
                resetRootVisual();
                publishOrientation();
            }
            if (edgeChanged) {
                // 左右侧的竖排文字方向相反；任务栏方向变化时必须重建逐字布局，
                // 同时丢弃沿用自另一方向的滚动偏移。
                requestInvalidation(RenderInvalidation::Text);
                requestInvalidation(RenderInvalidation::SongInfo);
                scroll_.resetTitle();
                scroll_.resetArtist();
                scroll_.resetLyric();
            }
            rcTaskbar_ = rcTaskbar;
            rcNotify_ = rcNotify;
            rcStart_ = rcStart;
            renderer.setDpi(dpi_);
            if (crossMetricsChanged)
                recreateResourceFormat();
            requestInvalidation(RenderInvalidation::Layout);
            if (themeChanged)
                syncEffectiveTheme();
        }
        return changed;
    }

    // ---------- 资源 ----------

    void applyThemeBrushColors() {
        if (!brushBg_.Get())
            return;
        if (lightTheme_) {
            brushBg_->SetColor(D2D1::ColorF(0.96f, 0.96f, 0.96f, 0.01f));
            brushHover_->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, kHoverFillAlpha));
            brushText_->SetColor(D2D1::ColorF(0.08f, 0.08f, 0.08f, 0.95f));
            brushDim_->SetColor(D2D1::ColorF(0.30f, 0.30f, 0.30f, 0.75f));
            brushBtn_->SetColor(D2D1::ColorF(0.10f, 0.10f, 0.10f, 0.90f));
            brushBtnDisabled_->SetColor(D2D1::ColorF(0.10f, 0.10f, 0.10f, 0.30f));
            brushIdleWarm_->SetColor(D2D1::ColorF(0.78f, 0.32f, 0.15f, 1.0f));
            brushIdleCool_->SetColor(D2D1::ColorF(0.10f, 0.40f, 0.64f, 1.0f));
            brushIdleAccent_->SetColor(D2D1::ColorF(0.08f, 0.47f, 0.34f, 1.0f));
        } else {
            brushBg_->SetColor(D2D1::ColorF(0.12f, 0.12f, 0.12f, 0.01f));
            brushHover_->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, kHoverFillAlpha));
            brushText_->SetColor(D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.95f));
            brushDim_->SetColor(D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.65f));
            brushBtn_->SetColor(D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.90f));
            brushBtnDisabled_->SetColor(D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.35f));
            brushIdleWarm_->SetColor(D2D1::ColorF(1.00f, 0.56f, 0.24f, 1.0f));
            brushIdleCool_->SetColor(D2D1::ColorF(0.56f, 0.80f, 1.00f, 1.0f));
            brushIdleAccent_->SetColor(D2D1::ColorF(0.38f, 0.95f, 0.70f, 1.0f));
        }
    }

    void createDeviceResources() {
        if (brushBg_.Get()) {
            renderState_.setDeviceResourcePhase(RenderState::DeviceResourcePhase::Ready);
            return;
        }
        renderer.initialize();
        auto* rt = renderer.renderTarget();
        if (!rt)
            return;
        renderer.setDpi(dpi_);

        const D2D1_COLOR_F transparent = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f);
        rt->CreateSolidColorBrush(transparent, brushBg_.ReleaseAndGetAddressOf());
        rt->CreateSolidColorBrush(transparent, brushHover_.ReleaseAndGetAddressOf());
        rt->CreateSolidColorBrush(transparent, brushText_.ReleaseAndGetAddressOf());
        rt->CreateSolidColorBrush(transparent, brushDim_.ReleaseAndGetAddressOf());
        rt->CreateSolidColorBrush(transparent, brushBtn_.ReleaseAndGetAddressOf());
        rt->CreateSolidColorBrush(transparent, brushBtnDisabled_.ReleaseAndGetAddressOf());
        // 歌词画刷与主题无关，单独创建（用户可换色，换色时只重建这四个）
        createLyricBrushes();
        // 进度背景颜色每帧经 SetColor 写入，这里只建空画刷
        rt->CreateSolidColorBrush(transparent, brushProgressBg_.ReleaseAndGetAddressOf());
        // 纯色背景/封面模糊遮罩同样每帧 SetColor
        rt->CreateSolidColorBrush(transparent, brushBackground_.ReleaseAndGetAddressOf());
        rt->CreateSolidColorBrush(transparent, brushIdleWarm_.ReleaseAndGetAddressOf());
        rt->CreateSolidColorBrush(transparent, brushIdleCool_.ReleaseAndGetAddressOf());
        rt->CreateSolidColorBrush(transparent, brushIdleAccent_.ReleaseAndGetAddressOf());
        applyThemeBrushColors();
        rt->CreateLayer(coverLayer_.ReleaseAndGetAddressOf());
        lyricTextRenderer_.createDeviceResources(rt);
        recreateFormats();
        typesetter_.setFactory(renderer.dwrite());
        typesetter_.createDragPreviewFormat();
        dragPreviewLayout_.Reset();
        if (auto* factory = renderer.d2d()) {
            D2D1_STROKE_STYLE_PROPERTIES props{};
            props.startCap = D2D1_CAP_STYLE_FLAT;
            props.endCap = D2D1_CAP_STYLE_FLAT;
            props.dashCap = D2D1_CAP_STYLE_FLAT;
            props.lineJoin = D2D1_LINE_JOIN_ROUND;
            props.miterLimit = 10.0f;
            props.dashStyle = D2D1_DASH_STYLE_DASH;
            props.dashOffset = 0.0f;
            factory->CreateStrokeStyle(props, nullptr, 0,
                                       dragPreviewStroke_.ReleaseAndGetAddressOf());
        }
        renderState_.setDeviceResourcePhase(brushBg_.Get()
                                                ? RenderState::DeviceResourcePhase::Ready
                                                : RenderState::DeviceResourcePhase::Uninitialized);
    }

    // 歌词与黑胶画刷：随用户颜色重建，与主题画刷解耦
    void createLyricBrushes() {
        if (updateDepth_ != 0) {
            brushesPending_ = true;
            return;
        }
        auto* rt = renderer.renderTarget();
        if (!rt)
            return;
        lyricTextRenderer_.invalidate(); // 颜色变化使离屏缓存失效
        if (brushLyric_.Get()) {
            brushLyric_.Reset();
        }
        if (brushLyricDim_.Get()) {
            brushLyricDim_.Reset();
        }
        if (brushLyricGlow_.Get()) {
            brushLyricGlow_.Reset();
        }
        if (brushLyricOutline_.Get()) {
            brushLyricOutline_.Reset();
        }
        brushLyricSecondary_.Reset();
        auto rgb = [](COLORREF c, float a) {
            return D2D1::ColorF(GetRValue(c) / 255.0f, GetGValue(c) / 255.0f, GetBValue(c) / 255.0f,
                                a);
        };
        const D2D1_COLOR_F playedColor = currentLyricColor();
        rt->CreateSolidColorBrush(D2D1::ColorF(playedColor.r, playedColor.g, playedColor.b, 1.00f),
                                  brushLyric_.ReleaseAndGetAddressOf());
        lyricEffectsRenderer_.setContext(lyricEffectsContext(rt));
        lyricEffectsRenderer_.createBrushes();
        rt->CreateSolidColorBrush(rgb(lyricUnplayedColor_, lyricUnplayedAlphaPct_ / 100.0f),
                                  brushLyricDim_.ReleaseAndGetAddressOf());
        rt->CreateSolidColorBrush(rgb(lyricGlowColor_, 0.28f),
                                  brushLyricGlow_.ReleaseAndGetAddressOf());
        rt->CreateSolidColorBrush(rgb(lyricOutlineColor_, 0.50f),
                                  brushLyricOutline_.ReleaseAndGetAddressOf());
        if (lyricSecondaryCustom_)
            rt->CreateSolidColorBrush(rgb(lyricSecondaryColor_, 1.00f),
                                      brushLyricSecondary_.ReleaseAndGetAddressOf());
        // 频谱颜色模式独立于歌词颜色设置：默认跟随已播放色，也可跟随专辑主题色或使用自定义色。
        // 尚未提取到当前专辑主色时，专辑模式沿用歌词模式的当前有效已播放色。
        spectrum_.setContext(spectrumContext(rt));
        spectrum_.createBrushes();
        if (albumCoverEffect_ == AlbumCoverEffect::Vinyl)
            vinylRenderer_.createBrushes(rt);
        else
            vinylRenderer_.releaseResources();
        if (coverEffectUsesRenderer())
            coverEffectRenderer_.createBrushes(rt);
        else
            coverEffectRenderer_.releaseResources();
    }

    void setFontGlowColors(COLORREF glow, COLORREF outline) {
        if (lyricGlowColor_ == glow && lyricOutlineColor_ == outline)
            return;
        lyricGlowColor_ = glow;
        lyricOutlineColor_ = outline;
        createLyricBrushes();
        requestFrameAndFlush();
    }

    D2D1_COLOR_F currentLyricColor() const {
        return lyricColorTransition_.initialized()
                   ? lyricColorTransition_.currentColor()
                   : taskbar_detail::ColorTransition::fromColorRef(lyricColor_);
    }

    COLORREF currentLyricColorRef() const {
        return lyricColorTransition_.initialized() ? lyricColorTransition_.currentColorRef()
                                                   : lyricColor_;
    }

    bool lyricColorAnimating() const { return lyricColorTransition_.active(); }

    bool allowLyricColorAnimation() const {
        return clientAnimations_ && timerRunning_ && !isRenderMode(RenderMode::Low) &&
               !isMinimalMode() && !isStoppedMode() && isWindowVisible();
    }

    void applyAnimatedLyricColor(bool invalidateTextCache) {
        const D2D1_COLOR_F color = currentLyricColor();
        if (brushLyric_)
            brushLyric_->SetColor(D2D1::ColorF(color.r, color.g, color.b, 1.0f));
        if (invalidateTextCache)
            lyricTextRenderer_.invalidate();
        auto* rt = renderer.renderTarget();
        lyricEffectsRenderer_.setContext(lyricEffectsContext(rt));
        lyricEffectsRenderer_.updateColor(color);
        spectrum_.setContext(spectrumContext(rt));
        spectrum_.updatePlayedColor(color);
    }

    // 沉浸模式覆盖整条系统任务栏、Dock 紧贴最大化窗口边界，窗口外缘像素并非其真实底色，
    // 不参与外缘采样；仅内嵌模式（系统任务栏相邻区域）与悬浮模式允许外缘采样。
    bool usesUnderlyingBackdropSampling() const {
        return viewMode_ == TaskbarViewMode::Embedded || isFloatingView();
    }

    graphics::BackdropContrastContext effectiveBackdropContext() const {
        float bgY = lightTheme_ ? 0.72f : 0.045f;
        float spread = 0.15f;
        if (hasSampledBackdrop_ && usesUnderlyingBackdropSampling()) {
            bgY = sampledBackdrop_.luminance;
            spread = sampledBackdrop_.spread;
        }

        auto applyOverlay = [&](const D2D1_COLOR_F& overlay) {
            const float a = std::clamp(overlay.a, 0.0f, 1.0f);
            if (a <= 0.0f)
                return;
            bgY = graphics::blendBackdropLuminance(bgY, overlay);
            spread *= (1.0f - a);
        };

        bool lockPolarity = false;
        std::optional<bool> polarity = lastLyricPreferDark_;

        if (isFloatingView()) {
            // 使用非悬停静态底板透明度，避免鼠标掠过透明歌词条时临时改变歌词主色。
            const float basePanelAlpha = floating_.panelAlpha(true, false, false);
            if (basePanelAlpha > 0.0f) {
                applyOverlay(lightTheme_ ? D2D1::ColorF(0.98f, 0.98f, 0.98f, basePanelAlpha)
                                         : D2D1::ColorF(0.13f, 0.13f, 0.13f, basePanelAlpha));
            }
            // 不透明/高半透明悬浮面板自身底色已主导背景，锁定与主题（含反转）一致的极性；
            // 透明歌词条和低不透明度面板保留外缘采样自适应，以便浮在任意深浅窗口上可读。
            if (basePanelAlpha >= 0.45f) {
                lockPolarity = true;
                polarity = lightTheme_;
            }
        } else if (isExpandedView()) {
            // DockBackdrop 模糊模式（0）仅模糊底层无遮罩；纯色模式（1）按不透明度叠加应用主题纯色。
            const int adjustment = viewMode_ == TaskbarViewMode::Immersive
                                       ? immersiveBackgroundAdjustment_
                                       : dockBackgroundAdjustment_;
            const int percent = viewMode_ == TaskbarViewMode::Immersive
                                    ? immersiveBackgroundBlurPct_
                                    : dockBackgroundBlurPct_;
            bool solidOppositeTheme = false;
            if (adjustment == 1) {
                const bool solidDark = fluent::isWindowsAppDarkMode();
                const COLORREF solidColor = solidDark ? RGB(32, 32, 32) : RGB(243, 243, 243);
                const float alpha = std::clamp(percent / 100.0f, 0.0f, 1.0f);
                applyOverlay(graphics::colorFromRef(solidColor, alpha));
                solidOppositeTheme = (solidDark == lightTheme_) && alpha >= 0.45f;
            }
            if (!solidOppositeTheme) {
                lockPolarity = true;
                polarity = lightTheme_;
            }
        } else {
            // 内嵌模式的图标、歌曲信息与未唱歌词均跟随任务栏主题，锁定极性避免相邻图标误翻极性。
            lockPolarity = true;
            polarity = lightTheme_;
        }

        if (albumGlowActive()) {
            const float glowOpacity =
                isFloatingView() ? floating_.panelAlpha(true, false, false) : 1.0f;
            if (glowOpacity > 0.0f) {
                const auto& pal =
                    media.hasDominantColor ? media.albumPalette : deriveAlbumPalette(fluent::accentColor());
                double sumY = 0.0;
                for (COLORREF c : pal)
                    sumY += graphics::apcaLuminance(c);
                const float avgY =
                    static_cast<float>(sumY / static_cast<double>(std::max<size_t>(1, pal.size())));
                const float baseThemeY = lightTheme_ ? 0.82f : 0.04f;
                const float glowY = baseThemeY * 0.55f + avgY * 0.45f;
                const float baseRoot = std::sqrt(std::clamp(bgY, 0.0f, 1.0f));
                const float glowRoot = std::sqrt(std::clamp(glowY, 0.0f, 1.0f));
                const float blended = baseRoot * (1.0f - glowOpacity) + glowRoot * glowOpacity;
                bgY = std::clamp(blended * blended, 0.0f, 1.0f);
                spread = std::max(spread * (1.0f - glowOpacity * 0.5f), 0.25f);
            }
        } else if (!isExpandedView() && background_ == TaskbarBackground::CoverBlur) {
            if (media.hasDominantColor) {
                const float coverAlpha = std::clamp(coverBackgroundOpacityPct_ / 100.0f, 0.0f, 1.0f);
                applyOverlay(graphics::colorFromRef(media.dominantColor, coverAlpha));
            }
            applyOverlay(lightTheme_ ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.45f)
                                     : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.45f));
            spread = std::max(spread, 0.22f);
        } else if (!isExpandedView() && background_ == TaskbarBackground::Solid) {
            applyOverlay(lightTheme_ ? D2D1::ColorF(0.97f, 0.97f, 0.97f, 0.85f)
                                     : D2D1::ColorF(0.13f, 0.13f, 0.13f, 0.85f));
        }

        if (!isExpandedView() && progressBackgroundActive()) {
            const COLORREF rawProgress =
                media.hasDominantColor ? media.dominantColor : fluent::accentColor();
            const graphics::BackdropContrastContext progressCtx{bgY, spread, false, polarity,
                                                                lockPolarity};
            const D2D1_COLOR_F progressTint =
                media.hasDominantColor
                    ? graphics::adaptColorForBackdrop(rawProgress, progressCtx,
                                                      graphics::ColorContrastRole::SurfaceTint,
                                                      progressBackgroundOpacityPct_ / 100.0f * 0.5f)
                    : graphics::colorFromRef(rawProgress,
                                             progressBackgroundOpacityPct_ / 100.0f * 0.5f);
            applyOverlay(progressTint);
        }

        return {std::clamp(bgY, 0.0f, 1.0f), std::clamp(spread, 0.0f, 1.0f), lyricOutline_,
                polarity, lockPolarity};
    }

    COLORREF resolveAdaptedLyricColor(const graphics::BackdropContrastContext& ctx) const {
        if (!lyricFollowAlbum_ || !lyricAlbumColorAvailable_)
            return rawLyricColor_;
        D2D1_COLOR_F adapted = graphics::adaptColorForBackdrop(
            lyricAlbumColor_, ctx, graphics::ColorContrastRole::LyricPrimary, 1.0f);
        const graphics::Oklch seedLch =
            graphics::oklabToOklch(graphics::srgbToOklab(graphics::colorFromRef(lyricAlbumColor_)));
        if (seedLch.c < 0.015f) {
            // 纯白/纯黑无彩度封面保持纯粹深炭灰或雾白，并确保与未播放歌词拉开足够的推进层次。
            const bool preferDark = graphics::resolvePreferDarkText(ctx);
            const float unplayedAlpha = std::clamp(lyricUnplayedAlphaPct_ / 100.0f, 0.0f, 1.0f);
            const float unplayedY = graphics::blendBackdropLuminance(
                ctx.luminance, graphics::colorFromRef(lyricUnplayedColor_, unplayedAlpha));
            const float playedLc = std::fabs(graphics::apcaContrast(adapted, ctx.luminance));
            const float unplayedLc = std::fabs(graphics::apcaContrast(unplayedY, ctx.luminance));
            if (playedLc - unplayedLc < 16.0f) {
                const float targetL = preferDark ? 0.20f : 0.94f;
                adapted = graphics::oklabToSrgbGamutMapped({targetL, 0.0f, 0.0f}, 1.0f);
            }
        }
        return graphics::colorToRef(adapted);
    }

    void syncAdaptedColors(bool animate) {
        const auto ctx = effectiveBackdropContext();
        lastLyricPreferDark_ = graphics::resolvePreferDarkText(ctx);
        const COLORREF nextPlayed = resolveAdaptedLyricColor(ctx);
        const bool playedChanged = lyricColor_ != nextPlayed;
        if (playedChanged) {
            lyricColor_ = nextPlayed;
            if (!lyricColorTransition_.initialized()) {
                lyricColorTransition_.setTarget(nextPlayed, false, monotonicNowMs());
            } else {
                const bool shouldAnimate = animate && allowLyricColorAnimation();
                lyricColorTransition_.setTarget(nextPlayed, shouldAnimate, monotonicNowMs());
            }
            if (updateDepth_ != 0) {
                brushesPending_ = true;
            } else if (brushLyric_.Get()) {
                applyAnimatedLyricColor(!lyricColorTransition_.active());
                refreshFrameTimer();
                requestFrameAndFlush();
            }
        }
        if (spectrumFollowAlbum_ && !spectrumCustomColor_ && spectrumAlbumColorAvailable_) {
            if (updateDepth_ != 0) {
                brushesPending_ = true;
            } else if (auto* rt = renderer.renderTarget()) {
                spectrum_.setContext(spectrumContext(rt));
                spectrum_.createBrushes();
            }
        }
    }

    // 低频、无闪烁地采样宿主紧邻外缘的桌面或任务栏像素，作为半透明磨砂底板的真实亮度依据。
    void sampleUnderlyingBackdrop(bool force) {
        if (!usesUnderlyingBackdropSampling()) {
            const bool hadSampled = hasSampledBackdrop_;
            hasSampledBackdrop_ = false;
            if (hadSampled || force)
                syncAdaptedColors(false);
            return;
        }
        if (!hwnd || destroying_ || !IsWindow(hwnd))
            return;
        const ULONGLONG now = monotonicNowMs();
        if (!force && lastBackdropSampleMs_ != 0 && now - lastBackdropSampleMs_ < 400)
            return;

        RECT winRect{};
        if (!GetWindowRect(hwnd, &winRect))
            return;
        if (winRect.right <= winRect.left || winRect.bottom <= winRect.top)
            return;

        const LONG desktopLeft = GetSystemMetrics(SM_XVIRTUALSCREEN);
        const LONG desktopTop = GetSystemMetrics(SM_YVIRTUALSCREEN);
        const LONG desktopRight = desktopLeft + GetSystemMetrics(SM_CXVIRTUALSCREEN);
        const LONG desktopBottom = desktopTop + GetSystemMetrics(SM_CYVIRTUALSCREEN);
        RECT bounds{desktopLeft, desktopTop, desktopRight, desktopBottom};
        if (HMONITOR mon = MonitorFromRect(&winRect, MONITOR_DEFAULTTONEAREST)) {
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(mon, &mi))
                bounds = mi.rcMonitor;
        }

        auto intersectRect = [](const RECT& a, const RECT& b) {
            RECT r{std::max(a.left, b.left), std::max(a.top, b.top), std::min(a.right, b.right),
                   std::min(a.bottom, b.bottom)};
            return r;
        };
        auto validRect = [](const RECT& r) {
            return (r.right - r.left) >= 4 && (r.bottom - r.top) >= 4;
        };

        RECT sampleRect{};
        if (viewMode_ == TaskbarViewMode::Embedded && taskbar_ && IsWindow(taskbar_)) {
            RECT rcTaskbar{};
            if (GetWindowRect(taskbar_, &rcTaskbar)) {
                const RECT tbBounds = intersectRect(rcTaskbar, bounds);
                constexpr LONG kStrip = 24;
                constexpr LONG kGap = 4;
                if (isVerticalTaskbar()) {
                    RECT topStrip = intersectRect(
                        {tbBounds.left, winRect.top - kGap - kStrip, tbBounds.right, winRect.top - kGap},
                        tbBounds);
                    RECT botStrip = intersectRect(
                        {tbBounds.left, winRect.bottom + kGap, tbBounds.right, winRect.bottom + kGap + kStrip},
                        tbBounds);
                    sampleRect = validRect(topStrip) ? topStrip : botStrip;
                } else {
                    RECT leftStrip = intersectRect(
                        {winRect.left - kGap - kStrip, tbBounds.top, winRect.left - kGap, tbBounds.bottom},
                        tbBounds);
                    RECT rightStrip = intersectRect(
                        {winRect.right + kGap, tbBounds.top, winRect.right + kGap + kStrip, tbBounds.bottom},
                        tbBounds);
                    sampleRect = validRect(leftStrip) ? leftStrip : rightStrip;
                }
            }
        } else {
            constexpr LONG kStrip = 16;
            constexpr LONG kGap = 4;
            const RECT candidates[4] = {
                intersectRect({winRect.left, winRect.top - kGap - kStrip, winRect.right, winRect.top - kGap},
                              bounds),
                intersectRect({winRect.left, winRect.bottom + kGap, winRect.right, winRect.bottom + kGap + kStrip},
                              bounds),
                intersectRect({winRect.left - kGap - kStrip, winRect.top, winRect.left - kGap, winRect.bottom},
                              bounds),
                intersectRect({winRect.right + kGap, winRect.top, winRect.right + kGap + kStrip, winRect.bottom},
                              bounds),
            };
            for (const RECT& c : candidates) {
                if (validRect(c)) {
                    sampleRect = c;
                    break;
                }
            }
        }

        if (!validRect(sampleRect))
            return;

        const int w = std::min<int>(sampleRect.right - sampleRect.left, 512);
        const int h = std::min<int>(sampleRect.bottom - sampleRect.top, 256);
        HDC screenDc = GetDC(nullptr);
        if (!screenDc)
            return;
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* pixels = nullptr;
        HBITMAP dib = CreateDIBSection(screenDc, &bmi, DIB_RGB_COLORS, &pixels, nullptr, 0);
        HDC memDc = dib ? CreateCompatibleDC(screenDc) : nullptr;
        HGDIOBJ oldBmp = nullptr;
        bool copied = false;
        if (memDc && dib) {
            oldBmp = SelectObject(memDc, dib);
            if (oldBmp && oldBmp != HGDI_ERROR) {
                copied = BitBlt(memDc, 0, 0, w, h, screenDc, sampleRect.left, sampleRect.top,
                                SRCCOPY) != FALSE;
            }
        }
        if (oldBmp && oldBmp != HGDI_ERROR)
            SelectObject(memDc, oldBmp);
        if (memDc)
            DeleteDC(memDc);
        ReleaseDC(nullptr, screenDc);

        if (copied && pixels) {
            sampledBackdrop_ = graphics::sampleBackdropMetrics(pixels, w, h, w);
            hasSampledBackdrop_ = true;
            lastBackdropSampleMs_ = now;
            lastBackdropSampleRect_ = winRect;
        }
        if (dib)
            DeleteObject(dib);

        if (copied)
            syncAdaptedColors(true);
    }

    void setFontColors(COLORREF played, COLORREF unplayed, int unplayedAlphaPct,
                       COLORREF secondary, bool secondaryCustom, bool followAlbum = false,
                       COLORREF albumColor = RGB(49, 194, 124), bool albumColorAvailable = false) {
        const bool firstInit = !lyricColorTransition_.initialized();
        rawLyricColor_ = played;
        lyricFollowAlbum_ = followAlbum;
        lyricAlbumColor_ = albumColor;
        lyricAlbumColorAvailable_ = albumColorAvailable;
        const bool otherColorsChanged = lyricUnplayedColor_ != unplayed ||
                                        lyricUnplayedAlphaPct_ != unplayedAlphaPct ||
                                        lyricSecondaryColor_ != secondary ||
                                        lyricSecondaryCustom_ != secondaryCustom;
        lyricUnplayedColor_ = unplayed;
        lyricUnplayedAlphaPct_ = unplayedAlphaPct;
        lyricSecondaryColor_ = secondary;
        lyricSecondaryCustom_ = secondaryCustom;

        const auto ctx = effectiveBackdropContext();
        lastLyricPreferDark_ = graphics::resolvePreferDarkText(ctx);
        const COLORREF effectivePlayed = resolveAdaptedLyricColor(ctx);
        const bool playedChanged = lyricColor_ != effectivePlayed;
        if (firstInit)
            lyricColorTransition_.setTarget(effectivePlayed, false, monotonicNowMs());
        if (!playedChanged && !otherColorsChanged)
            return;
        lyricColor_ = effectivePlayed;
        if (!firstInit && playedChanged) {
            const bool shouldAnimate = allowLyricColorAnimation();
            lyricColorTransition_.setTarget(effectivePlayed, shouldAnimate, monotonicNowMs());
        }
        if (otherColorsChanged || !brushLyric_.Get()) {
            createLyricBrushes();
        } else {
            applyAnimatedLyricColor(!lyricColorTransition_.active());
        }
        refreshFrameTimer();
        requestFrameAndFlush();
    }

    void setFontGlow(bool on) {
        if (lyricGlow_ == on)
            return;
        lyricGlow_ = on;
        if (compactTaskbarHeight_ > 0.0f)
            recreateFormats();
        else if (isVerticalTaskbar() && (translationEnabled_ || romanizationEnabled_))
            requestInvalidation(RenderInvalidation::Text);
        lyricTextRenderer_.invalidate(); // 效果组合变化，不能复用旧的离屏缓存
        requestFrameAndFlush();
    }

    void setFontOutline(bool on) {
        if (lyricOutline_ == on)
            return;
        lyricOutline_ = on;
        syncAdaptedColors(true);
        if (compactTaskbarHeight_ > 0.0f)
            recreateFormats();
        else if (isVerticalTaskbar() && (translationEnabled_ || romanizationEnabled_))
            requestInvalidation(RenderInvalidation::Text);
        lyricTextRenderer_.invalidate(); // 效果组合变化，不能复用旧的离屏缓存
        requestFrameAndFlush();
    }

    void setSecondaryLyricMode(bool translation, bool romanization) {
        // 调用方保证互斥，这里再收紧一次，避免异常状态绘制三行。
        if (translation && romanization)
            romanization = false;
        if (translationEnabled_ == translation && romanizationEnabled_ == romanization)
            return;
        translationEnabled_ = translation;
        romanizationEnabled_ = romanization;
        resetLyricTransition();
        verticalLyricColumns_ = {};
        panelRows_.invalidate();
        refreshFloatingTextMetrics();
        requestInvalidation(RenderInvalidation::Text);
        requestFrameAndFlush();
    }

    void setDoubleLineLyrics(bool on) {
        if (doubleLineLyricsEnabled_ == on)
            return;
        doubleLineLyricsEnabled_ = on;
        resetLyricTransition();
        refreshFloatingTextMetrics();
        requestInvalidation(RenderInvalidation::Text);
        requestFrameAndFlush();
    }

    // 开启的第二行类型或字号变化后，透明歌词条与歌词面板按新的测量高度重新定位。
    void refreshFloatingTextMetrics() {
        if (!syncFloatingTextMetrics() || !isFloatingView() || !hwnd)
            return;
        requestInvalidation(RenderInvalidation::Layout);
        adjustPosition();
    }

    void rebuildDisplayLyrics() {
        if (simulateWordByWordLyrics_ && !sourceLines_.empty())
            lines = lyric_timing::buildSimulatedKaraokeLines(sourceLines_, media.durationMs);
        else
            lines = sourceLines_;
        panelRows_.invalidate();
        ++panelLyricsRevision_;
    }

    void setSimulateWordByWordLyrics(bool on) {
        if (simulateWordByWordLyrics_ == on)
            return;
        simulateWordByWordLyrics_ = on;
        rebuildDisplayLyrics();
        clearLyricEffectGeometry();
        syncLyricEffectClock(positionMs_, media.playing, true);
        karaoke_.clearGeometry();
        karaoke_.reset();
        if (isLyricDCompActive()) {
            renderer.clearTransitionLayers();
            clearLyricDCompState();
        }
        clearSongTransitionLayers();
        requestInvalidation(RenderInvalidation::Text);
        requestFrameAndFlush();
    }

    void setInterludeIndicator(bool on) {
        if (interludeIndicator_ == on)
            return;
        interludeIndicator_ = on;
        if (!on) {
            interludeWasActive_ = false;
            interludeAudio_.reset();
        }
        requestFrameAndFlush();
    }

    void setInterludeIndicatorStyle(InterludeIndicatorStyle style) {
        if (interludeIndicatorStyle_ == style)
            return;
        interludeIndicatorStyle_ = style;
        interludeAudio_.reset();
        requestFrameAndFlush();
    }

    taskbar_detail::InterludeState currentInterludeState() const {
        if (!interludeIndicator_ || isMinimalMode() || isStoppedMode() ||
            scene_ != DisplayScene::Lyrics || lines.empty())
            return {};
        const SmtcPlayerType sourcePlayer =
            player_source::resolvePlayerType(media.sourceAppUserModelId);
        return taskbar_detail::evaluateInterlude({
            .enabled = interludeIndicator_,
            .animations = clientAnimations_,
            .minimal = isMinimalMode(),
            .playing = media.playing,
            .scene = scene_,
            .lines = lines,
            .currentLine = currentLine,
            .positionMs = positionMs_,
            .showsTrackInfoBeforeLyrics = player_source::showsTrackInfoBeforeLyrics(sourcePlayer),
        });
    }

    bool interludeAnimating() const {
        return media.playing && clientAnimations_ && currentInterludeState().active;
    }

    void drawInterludeIndicator(ID2D1DeviceContext* rt, const D2D1_RECT_F& area,
                                LyricAlignment alignment, bool vertical, ID2D1Brush* activeBrush,
                                const taskbar_detail::InterludeState& state) const {
        ID2D1Brush* dimBrush = brushLyricDim_.Get()
                                   ? static_cast<ID2D1Brush*>(brushLyricDim_.Get())
                                   : static_cast<ID2D1Brush*>(brushDim_.Get());
        taskbar_detail::drawInterludeIndicator({
            .rt = rt,
            .area = area,
            .alignment = alignment,
            .vertical = vertical,
            .fontSize = fontSize_,
            .style = interludeIndicatorStyle_,
            .state = state,
            .activeBrush = activeBrush,
            .dimBrush = dimBrush,
            .animate = clientAnimations_ && !isMinimalMode(),
            .audioLevels = interludeAudio_.levels(),
            .audioPresence = interludeAudio_.signalPresence(),
        });
    }

    void setLyricAlignment(LyricAlignment alignment) {
        if (lyricAlignment_ == alignment)
            return;
        lyricAlignment_ = alignment;
        scroll_.resetLyric();
        scroll_.resetSecondary();
        requestFrameAndFlush();
    }

    void setIdleQuoteAlignment(LyricAlignment alignment) {
        if (idleQuoteAlignment_ == alignment)
            return;
        idleQuoteAlignment_ = alignment;
        scroll_.resetLyric();
        scroll_.resetSecondary();
        requestFrameAndFlush();
    }

    void setIdleQuoteBackground(IdleQuoteBackground background) {
        if (idleQuoteBackground_ == background)
            return;
        idleQuoteBackground_ = background;
        refreshFrameTimer();
        requestFrameAndFlush();
    }

    void setIdleQuoteBackgroundScope(IdleQuoteBackgroundScope scope) {
        if (idleQuoteBackgroundScope_ == scope)
            return;
        idleQuoteBackgroundScope_ = scope;
        refreshFrameTimer();
        requestFrameAndFlush();
    }

    bool isMinimalMode() const { return isRenderMode(RenderMode::Minimal); }

    bool mediaPopupAvailable(bool sessionVisible) const {
        return sessionVisible && !isStoppedMode() && !isMinimalMode();
    }

    static bool isTaskbarMediaScene(DisplayScene scene) {
        return taskbar_detail::SceneTransition::isMediaScene(scene);
    }

    static bool isTaskbarSceneTransition(DisplayScene from, DisplayScene to) {
        return taskbar_detail::SceneTransition::switchesPage(from, to);
    }

    bool mediaPopupEnabledForScene() const {
        if (isExpandedView() || isMinimalMode() || isStoppedMode())
            return false;
        if (scene_ == DisplayScene::Idle)
            return isSessionVisible() && mediaIdleHasContent();
        // 歌词面板只承载内嵌控件，不展开媒体卡片；空闲内容卡片照常展开。
        if (hoverControlStyle_ == HoverControlStyle::Popup && !isFloatingPanel())
            return controlsOnHover_;
        return isSessionVisible() && mediaIdleHasContent();
    }

    // 媒体卡片是否按内嵌控件样式只展示空闲内容；歌词面板始终如此。
    bool popupUsesInlineStyle() const {
        return isFloatingPanel() || hoverControlStyle_ == HoverControlStyle::Inline;
    }

    void syncMediaPopupEnabled() {
        const bool enabled = mediaPopupEnabledForScene();
        const bool wasEnabled = mediaPopupEnabled_;
        mediaPopupEnabled_ = enabled;
        mediaPopup.setEnabled(enabled);
        if (enabled && !wasEnabled) {
            // 弹窗样式可能在媒体会话已经存在时才开启；补送当前完整快照，
            // 让弹窗的可用状态和展示类别不依赖下一次 SMTC 事件。
            const bool available = mediaPopupAvailable(isSessionVisible());
            mediaPopup.beginPresentationUpdate();
            mediaPopup.setIdleContent(mediaIdlePresentation(idle), available);
            mediaPopup.setPresentationMode(scene_, available,
                                           popupUsesInlineStyle());
            mediaPopup.setMedia(media, available);
            mediaPopup.endPresentationUpdate();
        } else if (enabled) {
            const bool available = mediaPopupAvailable(isSessionVisible());
            mediaPopup.beginPresentationUpdate();
            mediaPopup.setPresentationMode(scene_, available,
                                           popupUsesInlineStyle());
            mediaPopup.endPresentationUpdate();
        }
        mediaPopup.setTriggerOnHover(floatingCardTrigger_ == MediaPopupTrigger::Hover);
        if (isFloatingView() && enabled && mouseOver_) {
            POINT cursor{};
            const bool cursorKnown = hwnd && GetCursorPos(&cursor) && ScreenToClient(hwnd, &cursor);
            if (!cursorKnown || mediaPopupBlockedAt(static_cast<float>(cursor.x),
                                                    static_cast<float>(cursor.y)))
                mediaPopup.onAnchorLeave();
            else
                mediaPopup.onAnchorEnter();
        } else if (!enabled) {
            if (activeCard_ == PopupCard::Media)
                closeUnifiedCardAnimated();
            mediaPopup.onAnchorLeave();
        } else if (mouseOver_) {
            ensureUnifiedTimer();
        }
    }

    // 指针位于此处时不展开媒体卡片：悬浮锁定态、悬浮快捷按钮区、常驻控件区与折叠态灵动岛。
    // 悬停路径与帧同步路径共用此判定。
    bool mediaPopupBlockedAt(float clientX, float clientY) const {
        if (isFloatingView() && (floating_.locked() || hitFloatingTool(clientX, clientY) >= 0))
            return true;
        return pointInPinnedControlsZone(clientX, clientY) || floatingIslandShrunk();
    }

    void releaseCoverBackgroundResources() { cover_.releaseBackground(); }

    void setControlsOnHover(bool on) {
        if (controlsOnHover_ == on)
            return;
        controlsOnHover_ = on;
        inlineControlHover_ = -1;
        volumeHover_ = false;
        volumePopup_.hide();
        hideProgressPopup();
        syncMediaPopupEnabled();
        requestInvalidation(toMask(RenderInvalidation::Layout) | toMask(RenderInvalidation::Paint));
        adjustPosition();
        requestFrameAndFlush();
    }

    void setHoverControlStyle(HoverControlStyle style) {
        if (hoverControlStyle_ == style)
            return;
        hoverControlStyle_ = style;
        inlineControlHover_ = -1;
        volumeHover_ = false;
        volumePopup_.hide();
        hideProgressPopup();
        syncMediaPopupEnabled();
        requestInvalidation(toMask(RenderInvalidation::Layout) | toMask(RenderInvalidation::Paint));
        adjustPosition();
        requestFrameAndFlush();
    }

    void setInlineControlDisplayMode(InlineControlDisplayMode mode) {
        if (inlineControlDisplayMode_ == mode)
            return;
        inlineControlDisplayMode_ = mode;
        inlineControlHover_ = -1;
        volumeHover_ = false;
        volumePopup_.hide();
        hideProgressPopup();
        syncMediaPopupEnabled();
        requestInvalidation(toMask(RenderInvalidation::Layout) | toMask(RenderInvalidation::Paint));
        adjustPosition();
        requestFrameAndFlush();
    }

    void setFloatingCardTrigger(MediaPopupTrigger trigger) {
        if (floatingCardTrigger_ == trigger)
            return;
        floatingCardTrigger_ = trigger;
        syncMediaPopupEnabled();
    }

    void setFloatingCardBackground(MediaPopupBackground mode) {
        mediaPopup.setBackgroundMode(mode);
    }

    void setFloatingCardBackgroundColor(COLORREF color, bool customized) {
        mediaPopup.setBackgroundColor(color, customized);
    }

    void setFloatingCardFollowAlbum(bool on) { mediaPopup.setFollowAlbumBackground(on); }

    void setFloatingCardAutoTextContrast(bool on) { mediaPopup.setAutoTextContrast(on); }

    bool backgroundWaveEnabled() const {
        spectrum_.setContext(spectrumContext());
        return spectrum_.backgroundWaveEnabled();
    }

    bool integratedSpectrum() const {
        spectrum_.setContext(spectrumContext());
        return spectrum_.integratedSpectrum();
    }

    void resetSpectrumVisuals() {
        spectrum_.setContext(spectrumContext(drawTarget()));
        spectrum_.resetSpectrumVisuals();
        if (spectrum_.consumeRedraw())
            requestFrame();
    }

    void resetSpectrumEffectHistory() {
        spectrum_.setContext(spectrumContext(drawTarget()));
        spectrum_.resetSpectrumEffectHistory();
        if (spectrum_.consumeRedraw())
            requestFrame();
    }

    void releaseSpectrumEffectResources() {
        spectrum_.setContext(spectrumContext(drawTarget()));
        spectrum_.releaseSpectrumEffectResources();
        if (spectrum_.consumeRedraw())
            requestFrame();
    }

    void setSpectrumEffects(uint32_t effects) {
        effects &= kSpectrumEffectsMask;
        if (spectrumEffects_ == effects)
            return;
        spectrumEffects_ = effects;
        releaseSpectrumEffectResources();
        requestFrameAndFlush();
    }

    bool spectrumEffectsAnimating() const {
        spectrum_.setContext(spectrumContext());
        return spectrum_.spectrumEffectsAnimating();
    }

    void updateSpectrumEffects(ULONGLONG now) {
        spectrum_.setContext(spectrumContext(drawTarget()));
        spectrum_.updateSpectrumEffects(now);
        if (spectrum_.consumeRedraw())
            requestFrame();
    }

    bool spectrumVisualsAnimating() const {
        spectrum_.setContext(spectrumContext());
        return spectrum_.spectrumVisualsAnimating();
    }

    void updateSpectrumVisuals(ULONGLONG now) {
        spectrum_.setContext(spectrumContext(drawTarget()));
        spectrum_.updateSpectrumVisuals(now);
        if (spectrum_.consumeRedraw())
            requestFrame();
    }

    bool backgroundWaveAnimating() const {
        spectrum_.setContext(spectrumContext());
        return spectrum_.backgroundWaveAnimating();
    }

    void advanceSpectrumWavePhase(ULONGLONG now) {
        spectrum_.setContext(spectrumContext());
        spectrum_.advanceWavePhase(now);
    }

    void setSpectrumStyle(SpectrumStyle style) {
        if (spectrumStyle_ == style)
            return;
        spectrumStyle_ = style;
        resetSpectrumVisuals();
        if (spectrumVisible_)
            adjustPosition();
        requestFrameAndFlush();
    }

    void setSpectrumColor(COLORREF color, bool customized, bool followAlbum) {
        if (spectrumColor_ == color && spectrumCustomColor_ == customized &&
            spectrumFollowAlbum_ == followAlbum)
            return;
        spectrumColor_ = color;
        spectrumCustomColor_ = customized;
        spectrumFollowAlbum_ = followAlbum && !customized;
        resetSpectrumEffectHistory();
        createLyricBrushes();
        requestFrameAndFlush();
    }

    void setSpectrumAlbumColor(COLORREF color, bool available) {
        if (spectrumAlbumColor_ == color && spectrumAlbumColorAvailable_ == available)
            return;
        spectrumAlbumColor_ = color;
        spectrumAlbumColorAvailable_ = available;
        if (spectrumFollowAlbum_ && !spectrumCustomColor_) {
            resetSpectrumEffectHistory();
            createLyricBrushes();
        }
        requestFrameAndFlush();
    }

    void setSpectrumGradient(bool on) {
        if (spectrumGradient_ == on)
            return;
        spectrumGradient_ = on;
        resetSpectrumEffectHistory();
        requestFrameAndFlush();
    }

    void setSpectrumBackground(bool on) {
        if (spectrumBackground_ == on)
            return;
        const bool wasBackground = backgroundWaveEnabled();
        spectrumBackground_ = on;
        resetSpectrumEffectHistory();
        if (spectrumVisible_ && wasBackground != backgroundWaveEnabled())
            adjustPosition();
        requestFrameAndFlush();
    }

    void setSpectrumOpacity(int percent) {
        const int next = std::clamp(percent, 0, 100);
        if (spectrumOpacityPct_ == next)
            return;
        spectrumOpacityPct_ = next;
        resetSpectrumEffectHistory();
        if (backgroundWaveEnabled())
            requestFrameAndFlush();
    }

    // 进度背景实际生效条件：用户开启 && 背景波浪未占用背景（频谱未显示时不占用）&& 当前歌曲有时长
    bool progressBackgroundActive() const {
        return progressBackground_ && !(spectrumVisible_ && backgroundWaveEnabled()) &&
               media.durationMs > 0;
    }

    void setProgressBackground(bool on) {
        if (progressBackground_ == on)
            return;
        progressBackground_ = on;
        syncAdaptedColors(true);
        requestFrameAndFlush();
    }

    void setProgressBackgroundOpacity(int percent) {
        const int next = std::clamp(percent, 0, 100);
        if (progressBackgroundOpacityPct_ == next)
            return;
        progressBackgroundOpacityPct_ = next;
        if (progressBackgroundActive()) {
            syncAdaptedColors(true);
            requestFrameAndFlush();
        }
    }

    void setBackground(TaskbarBackground mode) {
        if (background_ == mode)
            return;
        background_ = mode;
        if (mode != TaskbarBackground::CoverBlur)
            releaseCoverBackgroundResources();
        if (mode != TaskbarBackground::AlbumGlow)
            albumGlow_.discardDeviceResources();
        syncAdaptedColors(true);
        requestFrameAndFlush();
    }

    bool albumGlowActive() const { return background_ == TaskbarBackground::AlbumGlow; }

    // 播放时缓慢流动、暂停即停住；低渲染模式、系统节电模式或系统关闭动画时保持静态渐变。
    bool albumGlowFlowing() const {
        return albumGlowActive() && media.playing && clientAnimations_ &&
               !isRenderMode(RenderMode::Low) && !powerSaving_;
    }

    bool albumGlowAnimating() const {
        return albumGlowActive() && (albumGlowFlowing() || albumGlow_.fading());
    }

    void drawAlbumGlow(ID2D1DeviceContext* rt, const D2D1_ROUNDED_RECT& bg,
                       ID2D1Geometry* clip) {
        if (!albumGlow_.hasPalette())
            albumGlow_.setPalette(deriveAlbumPalette(fluent::accentColor()), false);
        // 沉浸与 Dock 模式下完全覆盖 Composition 模糊层，对应的背景调节在设置中停用。
        const float opacity = isFloatingView() ? floatingPanelAlpha() : 1.0f;
        albumGlow_.draw(rt, {.rounded = bg, .geometry = clip},
                        {.lightTheme = lightTheme_, .opacity = opacity, .strokeDip = 1.0f});
    }

    void setCoverBackgroundOpacity(int percent) {
        const int next = std::clamp(percent, 0, 100);
        if (coverBackgroundOpacityPct_ == next)
            return;
        coverBackgroundOpacityPct_ = next;
        if (background_ == TaskbarBackground::CoverBlur) {
            syncAdaptedColors(true);
            requestFrameAndFlush();
        }
    }

    void setViewMode(TaskbarViewMode mode) {
        const auto lifetime = shared_from_this();
        if (viewMode_ == mode)
            return;

        const TaskbarViewMode previousMode = viewMode_;
        if (hwnd && IsWindowVisible(hwnd))
            ShowWindow(hwnd, SW_HIDE);
        resetImmersivePresence();
        const bool hadImmersivePress = immersiveControlPressed_ >= 0;
        const bool hadToolPress = floating_.consumeToolPressed() >= 0;
        if (drag_.pressed() || drag_.dragging())
            finishLyricDrag(false);
        immersiveControlPressed_ = -1;
        if ((hadImmersivePress || hadToolPress) && GetCapture() == hwnd)
            ReleaseCapture();
        resetRootVisual();
        clearSongTransitionLayers();
        if (previousMode == TaskbarViewMode::AppBar)
            unregisterAppBar();
        if (destroying_)
            return;
        stopResourceMonitoring();
        viewMode_ = mode;
        // 背景颜色反转只作用于悬浮窗口，进出悬浮模式时按新的深浅色重建画刷。
        syncEffectiveTheme();
        bool immersiveBackdropPrepared = false;
        if (mode == TaskbarViewMode::Immersive && !dockBackdrop_.available()) {
            if (!attachment_.embedded() || detachFromTaskbar())
                initializeBackdropForCurrentViewMode();
            else
                backgroundBlurSupported_ = false;
            immersiveBackdropPrepared = true;
        }
        dockPet_.setMode(DockPetMode::Hidden, monotonicNowMs());
        resourcePanel_.resetPage();
        volumeHover_ = false;
        immersiveControlHover_ = -1;
        inlineControlHover_ = -1;
        volumePopup_.hide();
        hideProgressPopup();
        mediaPopup.onAnchorLeave();
        mediaPopup.hideImmediate();
        syncMediaPopupEnabled();
        cancelSceneWindowResize();
        if (isDetachedView()) {
            detachFromTaskbar();
            renderState_.setVisibilitySuppressed(false);
            stopPlacementTimer();
            setPlacementStatus(TaskbarPlacementStatus::Safe);
        } else {
            findTaskbar();
            if (!attachment_.embedded())
                attachment_.reset();
            if (!attachToTaskbar(hwnd))
                scheduleTaskbarAttachRetry();
            if ((previousMode == TaskbarViewMode::Floating ||
                 previousMode == TaskbarViewMode::AppBar) &&
                !probeReady_) {
                if (!allowOverlap_)
                    renderState_.setVisibilitySuppressed(true);
                placementProbe_.setFast(true);
                startProbe();
            }
        }
        floating_.resetRuntime();
        if (!isFloatingPanel()) {
            resetPanelBrowseState(false);
            panelRows_.invalidate();
            panelRows_.discardDeviceResources();
        }
        syncFloatingWindowStyle();
        syncFloatingIslandDock();
        syncFloatingPollTimer();
        if (!isStoppedMode() && resourceMonitoringEnabled())
            startResourceMonitoring();
        if (!immersiveBackdropPrepared)
            initializeBackdropForCurrentViewMode();
        // 沉浸模式仍需要完成首次真实探测，才能解除创建阶段的显示抑制；
        // 探测完成且窗口已可见后才停止避让定时器。否则重启时会一直隐藏。
        if (mode == TaskbarViewMode::Immersive && probeReady_ &&
            !renderState_.visibilitySuppressed())
            stopPlacementTimer();
        else if (!isDetachedView() && !isStoppedMode())
            startPlacementTimer();
        // 透明歌词条与歌词面板使用放大的歌词字号，进出悬浮模式时重建歌词排版格式。
        if (previousMode == TaskbarViewMode::Floating || mode == TaskbarViewMode::Floating) {
            recreateFormats();
            syncFloatingTextMetrics();
        } else {
            recreateResourceFormat();
        }
        requestInvalidation(toMask(RenderInvalidation::Layout) | toMask(RenderInvalidation::Paint) |
                            toMask(RenderInvalidation::Text));
        // 暂停收起只作用于内嵌模式，切换模式后先更新各项内容的显示再定位。
        syncContentVisibility();
        adjustPosition();
        syncFloatingPanelRegion();
        reconcileWindowVisibility();
        hasSampledBackdrop_ = false;
        sampleUnderlyingBackdrop(true);
        requestFrameAndFlush();
    }

    void setAppBarEdge(AppBarEdge edge) {
        if (appBarEdge_ == edge)
            return;
        appBarEdge_ = edge;
        if (isAppBarView() && appBar_.registered())
            updateAppBarPosition();
        requestInvalidation(RenderInvalidation::Layout);
        requestFrameAndFlush();
    }

    void setImmersiveBackgroundBlur(int percent) {
        const int nextBlur = std::clamp(percent, 0, 100);
        if (immersiveBackgroundBlurPct_ == nextBlur)
            return;
        immersiveBackgroundBlurPct_ = nextBlur;
        if (viewMode_ == TaskbarViewMode::Immersive) {
            dockBackdrop_.setBlurPercent(immersiveBackgroundBlurPct_);
            if (!dockBackdrop_.available())
                backgroundBlurSupported_ = false;
            if (immersiveBackgroundAdjustment_ == 1)
                syncAdaptedColors(true);
            requestFrame();
        }
    }

    void setDockBackgroundBlur(int percent) {
        const int nextBlur = std::clamp(percent, 0, 100);
        if (dockBackgroundBlurPct_ == nextBlur)
            return;
        dockBackgroundBlurPct_ = nextBlur;
        if (viewMode_ == TaskbarViewMode::AppBar) {
            dockBackdrop_.setBlurPercent(dockBackgroundBlurPct_);
            if (!dockBackdrop_.available())
                backgroundBlurSupported_ = false;
            if (dockBackgroundAdjustment_ == 1)
                syncAdaptedColors(true);
            requestFrame();
        }
    }

    void setImmersiveBackgroundAdjustment(int mode) {
        const int nextMode = std::clamp(mode, 0, 1);
        if (immersiveBackgroundAdjustment_ == nextMode)
            return;
        immersiveBackgroundAdjustment_ = nextMode;
        if (viewMode_ == TaskbarViewMode::Immersive) {
            updateBackdropSolidColor();
            dockBackdrop_.setAdjustmentMode(immersiveBackgroundAdjustment_);
            if (!dockBackdrop_.available())
                backgroundBlurSupported_ = false;
            syncAdaptedColors(true);
            requestFrameAndFlush();
        }
    }

    void setDockBackgroundAdjustment(int mode) {
        const int nextMode = std::clamp(mode, 0, 1);
        if (dockBackgroundAdjustment_ == nextMode)
            return;
        dockBackgroundAdjustment_ = nextMode;
        if (viewMode_ == TaskbarViewMode::AppBar) {
            updateBackdropSolidColor();
            dockBackdrop_.setAdjustmentMode(dockBackgroundAdjustment_);
            if (!dockBackdrop_.available())
                backgroundBlurSupported_ = false;
            syncAdaptedColors(true);
            requestFrameAndFlush();
        }
    }

    bool backgroundBlurAvailable() const { return backgroundBlurSupported_; }

    void updateBackdropSolidColor() {
        if (viewMode_ == TaskbarViewMode::Embedded || isFloatingView())
            return;
        const COLORREF color =
            fluent::isWindowsAppDarkMode() ? RGB(32, 32, 32) : RGB(243, 243, 243);
        dockBackdrop_.setSolidColor(color);
        if (!dockBackdrop_.available())
            backgroundBlurSupported_ = false;
    }

    void initializeBackdropForCurrentViewMode() {
        // 悬浮模式自行绘制圆角面板，不使用铺满窗口的合成模糊层。
        if (viewMode_ == TaskbarViewMode::Embedded || isFloatingView()) {
            dockBackdrop_.setVisible(false);
            backgroundBlurSupported_ = true;
            return;
        }

        if (dockBackdrop_.available()) {
            backgroundBlurSupported_ = true;
            runtime_log::writef(L"[dock-backdrop] init result=reused view=%s hwnd=%p",
                                viewMode_ == TaskbarViewMode::Immersive ? L"immersive" : L"dock",
                                hwnd);
        } else {
            backgroundBlurSupported_ = dockBackdrop_.initialize(hwnd);
        }
        updateBackdropSolidColor();
        dockBackdrop_.setAdjustmentMode(viewMode_ == TaskbarViewMode::Immersive
                                            ? immersiveBackgroundAdjustment_
                                            : dockBackgroundAdjustment_);
        dockBackdrop_.setBlurPercent(viewMode_ == TaskbarViewMode::Immersive
                                         ? immersiveBackgroundBlurPct_
                                         : dockBackgroundBlurPct_);
        dockBackdrop_.setVisible(true);
        if (!dockBackdrop_.available())
            backgroundBlurSupported_ = false;
    }

    void setResourceHardwareSelection(const ResourceHardwareSelection& selection) {
        resourceHardwareSelection_ = selection;
        resourcePanel_.setHardwareSelection(selection);
        syncResourcePopupData();
        requestFrameAndFlush();
    }

    void setResourcePublicNetworkProbe(bool enabled) {
        resourcePublicNetworkProbe_ = enabled;
        resourcePanel_.setPublicNetworkProbe(enabled);
        syncResourcePopupData();
    }

    void syncResourcePopupData() {
        const auto& snapshot = resourcePanel_.snapshot();
        resourceHoverPanel_.setResourceData(snapshot, resourceHardwareSelection_);
        resourceDetailPopup_.setData(snapshot, resourceHardwareSelection_);
    }

    void publishResourceHardwareCatalog() {
        const auto& snapshot = resourcePanel_.snapshot();
        ResourceHardwareCatalog catalog;
        for (const auto& gpu : snapshot.gpus)
            catalog.gpus.push_back({gpu.id, gpu.name.empty() ? gpu.id : gpu.name});
        for (const auto& adapter : snapshot.networks) {
            // 选项显示真实描述名（如 Intel(R) Wi-Fi 7 BE200 320MHz），别名不同时附在括号里。
            std::wstring name = !adapter.description.empty() ? adapter.description : adapter.name;
            if (!adapter.description.empty() && !adapter.name.empty() &&
                adapter.name != adapter.description) {
                name += L" (";
                name += adapter.name;
                name += L")";
            }
            if (name.empty())
                name = adapter.id;
            catalog.networks.push_back({adapter.id, std::move(name)});
        }
        for (const auto& disk : snapshot.disks)
            catalog.disks.push_back({disk.id, resource_ui::diskDisplayName(disk)});
        // 电池菜单固定提供“电脑电池”，其后为当前连接的电池外设。
        catalog.batteries.push_back({kSystemBatteryOptionId, L"电脑电池"});
        for (const auto& battery : snapshot.batteries) {
            if (battery.kind == system_monitor::BatteryDeviceKind::System)
                continue;
            std::wstring name = resource_ui::batteryOptionLabel(battery);
            if (name.empty())
                name = battery.id;
            catalog.batteries.push_back({battery.id, std::move(name)});
        }
        if (hasPublishedResourceCatalog_ && catalog == lastPublishedResourceCatalog_)
            return;
        lastPublishedResourceCatalog_ = std::move(catalog);
        hasPublishedResourceCatalog_ = true;
        if (onResourceHardwareCatalog)
            onResourceHardwareCatalog(lastPublishedResourceCatalog_);
    }

    std::optional<ResourcePanel::ResourceMetricHit> resourceMetricAt(float clientX,
                                                                     float clientY) const {
        if (!resourceMonitoringEnabled())
            return std::nullopt;
        float logicalX = 0.0f;
        float logicalY = 0.0f;
        clientPointToLogicalDip(clientX, clientY, logicalX, logicalY);
        return resourcePanel_.metricAt(logicalX, logicalY);
    }

    RECT resourceZoneScreenRect() const {
        if (!hwnd)
            return RECT{};
        float left = 0.0f;
        float top = 0.0f;
        float right = 0.0f;
        float bottom = 0.0f;
        if (isVerticalTaskbar()) {
            const auto area = verticalLayout(false).resources;
            left = area.left;
            top = area.top;
            right = area.right;
            bottom = area.bottom;
        } else {
            int pxW = 0;
            int pxH = 0;
            logicalClientPixelSize(pxW, pxH);
            const auto area = horizontalResourceRect(dip(pxW), dip(pxH));
            left = area.left;
            top = area.top;
            right = area.right;
            bottom = area.bottom;
        }
        POINT p1 = logicalDipToClientPoint(left, top);
        POINT p2 = logicalDipToClientPoint(right, bottom);
        ClientToScreen(hwnd, &p1);
        ClientToScreen(hwnd, &p2);
        return RECT{p1.x, p1.y, p2.x, p2.y};
    }

    bool resourceHoverPopupEligible() const {
        // 资源区悬停与歌词区悬停解绑：资源监控开启即可显示，不再被媒体会话压制。
        // 极简/停止模式不显示附加悬停浮窗；未固定的详情弹窗打开期间与资源悬停浮窗互斥。
        if (resourceDetailPopup_.isVisible() && !resourceDetailPopup_.isPinned())
            return false;
        return resourceMonitoringEnabled() && !isStoppedMode() && !isMinimalMode();
    }

    IdlePresentation mediaIdlePresentation(IdlePresentation content) const {
        // 快捷启动统一由资源区统一浮窗的 QuickStart 页承载；
        // 媒体弹窗的空闲卡片只保留每日一言与今日待办，不再作为快捷启动的第二入口。
        content.quickStartEnabled = false;
        return content;
    }

    bool mediaIdleHasContent() const { return idle.showText || idle.todayTasksEnabled; }

    // 统一居中卡片浮层的锚点：任务栏宿主窗口居中（媒体卡片、快捷启动、资源监视与详情共用）。
    RECT cardAnchorScreenRect() const {
        RECT r{};
        if (hwnd)
            GetWindowRect(hwnd, &r);
        return r;
    }

    // 触发瞬间的光标屏幕坐标：统一卡片与详情弹窗以此为中心弹出，取不到时退回宿主中心。
    POINT cursorScreenPoint() const {
        POINT point{};
        if (GetCursorPos(&point))
            return point;
        const RECT host = cardAnchorScreenRect();
        return POINT{(host.left + host.right) / 2, (host.top + host.bottom) / 2};
    }

    bool unifiedCardsSuppressed() const {
        if (contextMenuActive_)
            return true;
        if (isStoppedMode() || isMinimalMode())
            return true;
        // 未固定的详情弹窗打开期间不弹出悬停卡片，避免与详情叠在一起。
        if (resourceDetailPopup_.isVisible() && !resourceDetailPopup_.isPinned())
            return true;
        return false;
    }

    bool popupCardAvailable(PopupCard card) const {
        switch (card) {
        case PopupCard::Media:
            return mediaPopupEnabledForScene();
        case PopupCard::QuickStart:
            return resourceHoverPopupEligible() && idle.quickStartEnabled;
        case PopupCard::Resource:
            return resourceHoverPopupEligible();
        default:
            return false;
        }
    }

    // 任务栏是否仍有歌词显示区域：仅资源监视占满宿主（空闲且无状态文字）时没有歌词区。
    bool lyricZoneVisible() const { return !embeddedResourceOnly() && !verticalResourceOnly(); }

    taskbar_popup::CardAvailability cardAvailability() const {
        taskbar_popup::CardAvailability availability;
        availability.media = popupCardAvailable(PopupCard::Media);
        availability.quickStart = popupCardAvailable(PopupCard::QuickStart);
        availability.resource = popupCardAvailable(PopupCard::Resource);
        availability.lyricZone = lyricZoneVisible();
        return availability;
    }

    PopupCard nextPopupCardFrom(PopupCard current) const {
        return taskbar_popup::nextCard(cardAvailability(), current);
    }

    std::wstring resourcePanelSwitchLabel() const {
        const PopupCard current =
            resourceHoverPanel_.page() == ResourceHoverPanel::Page::QuickStart
                ? PopupCard::QuickStart
                : PopupCard::Resource;
        switch (nextPopupCardFrom(current)) {
        case PopupCard::Media:
            return L"媒体卡片";
        case PopupCard::QuickStart:
            return L"快捷启动";
        case PopupCard::Resource:
            return L"资源监视";
        default:
            return {};
        }
    }

    // 悬停区域对应的卡片：歌词区域显示媒体卡片（不可用或没有歌词区时回退资源组），
    // 资源监视区域显示上次记住的快捷启动/资源监视卡片（首次默认快捷启动）。
    PopupCard cardForZone(bool resourceZone) const {
        return taskbar_popup::cardForZone(cardAvailability(), resourceZone,
                                          rememberedResourceCard_);
    }

    bool mediaPopupHoldsCursor(POINT cursor) const {
        const HWND popup = FindWindowW(L"QQMusicLyricMediaPopup", nullptr);
        RECT bounds{};
        return popup && IsWindowVisible(popup) && GetWindowRect(popup, &bounds) &&
               PtInRect(&bounds, cursor);
    }

    void ensureUnifiedTimer() {
        if (!hwnd || unifiedTimerRunning_)
            return;
        unifiedTimerRunning_ = SetTimer(hwnd, kPinnedCardTimerId, 100, nullptr) != 0;
    }

    void stopUnifiedTimer() {
        if (hwnd)
            KillTimer(hwnd, kPinnedCardTimerId);
        unifiedTimerRunning_ = false;
        hoverStartMs_ = 0;
        outsideSinceMs_ = 0;
    }

    void showUnifiedCard(PopupCard card) {
        if (card == PopupCard::None || !hwnd)
            return;
        const POINT anchorPoint = cursorScreenPoint();
        unifiedAnchorPoint_ = anchorPoint;
        unifiedAnchorSet_ = true;
        if (card == PopupCard::Media) {
            if (resourceHoverPanel_.isVisible())
                resourceHoverPanel_.hide();
            mediaPopup.showNow(anchorPoint);
        } else {
            rememberedResourceCard_ = card;
            mediaPopup.hideAnimatedNow();
            resourceHoverPanel_.setQuickStartEnabled(idle.quickStartEnabled);
            resourceHoverPanel_.setQuickStartApps(idle.apps);
            syncResourcePopupData();
            resourceHoverPanel_.setPage(card == PopupCard::QuickStart
                                            ? ResourceHoverPanel::Page::QuickStart
                                            : ResourceHoverPanel::Page::Resources);
            resourceHoverPanel_.onAnchorEnter();
            resourceHoverPanel_.showNow(anchorPoint, isVerticalTaskbar(), verticalPopupOnRight());
        }
        activeCard_ = card;
        hoverStartMs_ = 0;
        outsideSinceMs_ = 0;
        ensureUnifiedTimer();
    }

    void hideUnifiedCardNow() {
        if (activeCard_ == PopupCard::Media)
            mediaPopup.hideImmediate();
        else if (activeCard_ != PopupCard::None)
            resourceHoverPanel_.hideNow();
        activeCard_ = PopupCard::None;
        unifiedAnchorSet_ = false;
        hoverStartMs_ = 0;
        outsideSinceMs_ = 0;
        pinnedCursorResting_ = false;
        stopUnifiedTimer();
    }

    void closeUnifiedCardAnimated() {
        if (activeCard_ == PopupCard::Media) {
            mediaPopup.onAnchorLeave();
            mediaPopup.hideAnimatedNow();
        } else if (activeCard_ != PopupCard::None) {
            resourceHoverPanel_.onAnchorLeave();
            resourceHoverPanel_.hide();
        }
        activeCard_ = PopupCard::None;
        unifiedAnchorSet_ = false;
        hoverStartMs_ = 0;
        outsideSinceMs_ = 0;
        pinnedCursorResting_ = false;
    }

    // 快捷启动 ↔ 资源监视互切：宿主立即记录目标卡片，面板内部先播退出动画，
    // 结束后切页并播新卡片的进入动画。
    void onResourcePanelSwitchCard() {
        const PopupCard current =
            resourceHoverPanel_.page() == ResourceHoverPanel::Page::QuickStart
                ? PopupCard::QuickStart
                : PopupCard::Resource;
        const PopupCard next = nextPopupCardFrom(current);
        if (next == current)
            return;
        rememberedResourceCard_ = next;
        pinnedCursorResting_ = GetCursorPos(&pinnedCursor_) != FALSE;
        resourceHoverPanel_.setQuickStartEnabled(idle.quickStartEnabled);
        resourceHoverPanel_.setQuickStartApps(idle.apps);
        activeCard_ = next;
        outsideSinceMs_ = 0;
        hoverStartMs_ = 0;
        ensureUnifiedTimer();
        resourceHoverPanel_.switchPageAnimated(next == PopupCard::QuickStart
                                                  ? ResourceHoverPanel::Page::QuickStart
                                                  : ResourceHoverPanel::Page::Resources);
    }

    // 菜单窗口已关闭时解除外部弹窗抑制，允许下一次悬停重新显示卡片。
    // 菜单由主线程异步创建，抑制开启后的短暂保护期内不因尚未看到菜单窗口而误解除。
    void clearClosedContextMenuState() {
        if (!contextMenuActive_)
            return;
        if (FindWindowW(L"QQMusicLyricFluentMenu", nullptr))
            return;
        if (GetTickCount64() - contextMenuSetMs_ < 350)
            return;
        contextMenuActive_ = false;
    }

    void notePointerOverHost() {
        clearClosedContextMenuState();
        if (unifiedCardsSuppressed())
            return;
        ensureUnifiedTimer();
    }

    // 统一轮询：根据光标是否位于任务栏宿主/当前卡片/点击停留位置决定首次展开、保持或收起。
    void updateUnifiedCards() {
        if (!hwnd)
            return;
        clearClosedContextMenuState();
        if (contextMenuActive_)
            return;
        if (isFloatingView()) {
            stopUnifiedTimer();
            return;
        }
        if (unifiedCardsSuppressed()) {
            if (activeCard_ != PopupCard::None)
                hideUnifiedCardNow();
            stopUnifiedTimer();
            return;
        }
        POINT cursor{};
        if (!GetCursorPos(&cursor))
            return;
        RECT hostRect{};
        const bool inHost = GetWindowRect(hwnd, &hostRect) && PtInRect(&hostRect, cursor);
        bool inResourceZone = false;
        if (inHost) {
            if (!lyricZoneVisible()) {
                // 任务栏只剩资源监视区域时整块宿主都按资源区处理。
                inResourceZone = true;
            } else {
                POINT client = cursor;
                ScreenToClient(hwnd, &client);
                inResourceZone = pointInResourceArea(static_cast<float>(client.x),
                                                     static_cast<float>(client.y));
            }
        }
        const bool inCard =
            activeCard_ == PopupCard::Media
                ? mediaPopupHoldsCursor(cursor)
                : (activeCard_ != PopupCard::None && resourceHoverPanel_.holdsPointer(cursor));
        if (pinnedCursorResting_ &&
            (std::abs(cursor.x - pinnedCursor_.x) > 3 ||
             std::abs(cursor.y - pinnedCursor_.y) > 3)) {
            pinnedCursorResting_ = false;
        }
        const bool resting = pinnedCursorResting_;
        const uint64_t now = GetTickCount64();
        if (inHost || inCard || resting) {
            outsideSinceMs_ = 0;
            if (activeCard_ == PopupCard::None) {
                if (!inHost && !inCard)
                    return;
                if (hoverStartMs_ == 0)
                    hoverStartMs_ = now;
                if (now - hoverStartMs_ < 180)
                    return;
                const PopupCard card = cardForZone(inResourceZone);
                if (card == PopupCard::None) {
                    stopUnifiedTimer();
                    return;
                }
                showUnifiedCard(card);
                return;
            }
            // 光标在宿主内跨到另一区域时自动切换到该区域对应的卡片：
            // 歌词区域 → 媒体卡片；资源监视区域 → 记住的快捷启动/资源监视卡片。
            if (inHost) {
                const PopupCard wanted = cardForZone(inResourceZone);
                if (wanted != PopupCard::None && wanted != activeCard_) {
                    showUnifiedCard(wanted);
                    return;
                }
            }
            // 卡片显示期间持续保活，真实收起由光标离开宿主与卡片后触发。
            if (activeCard_ == PopupCard::Media)
                mediaPopup.onAnchorEnter();
            else
                resourceHoverPanel_.onAnchorEnter();
            return;
        }
        hoverStartMs_ = 0;
        if (activeCard_ != PopupCard::None) {
            if (outsideSinceMs_ == 0)
                outsideSinceMs_ = now;
            if (now - outsideSinceMs_ >= 220)
                closeUnifiedCardAnimated();
        }
        if (activeCard_ == PopupCard::None && !inHost)
            stopUnifiedTimer();
    }

    void cancelPendingResourceDetail() {
        pendingResourceDetailId_.clear();
        if (!resourceDetailPending_)
            return;
        resourceDetailPending_ = false;
        if (hwnd)
            KillTimer(hwnd, kResourceDetailTimerId);
    }

    void openResourceDetail(DockResourceMetric metric, POINT anchorPoint,
                            const std::wstring& preferredDeviceId = {}) {
        cancelPendingResourceDetail();
        hideUnifiedCardNow();
        resourceHoverPanel_.onAnchorLeave();
        resourceHoverPanel_.hide();
        if (metric == DockResourceMetric::Upload || metric == DockResourceMetric::Download)
            resourcePanel_.requestNetworkWifiDetails();
        syncResourcePopupData();
        resourceDetailPopup_.openForMetric(metric, cardAnchorScreenRect(), anchorPoint,
                                           isVerticalTaskbar(), verticalPopupOnRight(),
                                           preferredDeviceId);
    }

    void setDockResourceVisibility(const DockResourceVisibility& visibility) {
        if (resourcePanel_.visibility() == visibility)
            return;
        const bool wasMonitoring = resourceMonitoringEnabled();
        const bool fontChanged = resourcePanel_.visibility().smallFont != visibility.smallFont;
        const bool labelStyleChanged =
            resourcePanel_.visibility().labelStyle != visibility.labelStyle;
        const bool placementChanged = resourcePanel_.visibility().placement != visibility.placement;
        resourcePanel_.setVisibility(visibility);
        const bool nowMonitoring = resourceMonitoringEnabled();
        if (visibility.hideLabels() && nowMonitoring)
            resourcePanel_.triggerTransientLabels(monotonicNowMs());
        if (placementChanged) {
            resetLyricTransition();
            clearSongTransitionLayers();
        }
        if (fontChanged || labelStyleChanged || isVerticalTaskbar())
            recreateResourceFormat(); // 字号、标签显示或竖向窄栏拟合依赖已启用指标，必须清缓存重建
        else
            updateResourceColumnWidths();
        if (wasMonitoring != nowMonitoring && hwnd) {
            if (nowMonitoring && !isStoppedMode())
                startResourceMonitoring();
            else
                stopResourceMonitoring();
        }
        if (!nowMonitoring) {
            if (activeCard_ == PopupCard::QuickStart || activeCard_ == PopupCard::Resource)
                hideUnifiedCardNow();
            resourceHoverPanel_.onAnchorLeave();
            resourceHoverPanel_.hide();
            if (resourceDetailPopup_.isVisible() && !resourceDetailPopup_.isPinned())
                resourceDetailPopup_.close();
        } else if (activeCard_ == PopupCard::QuickStart ||
                   activeCard_ == PopupCard::Resource) {
            resourceHoverPanel_.setQuickStartEnabled(idle.quickStartEnabled);
            const POINT anchorPoint =
                unifiedAnchorSet_ ? unifiedAnchorPoint_ : cursorScreenPoint();
            resourceHoverPanel_.showNow(anchorPoint, isVerticalTaskbar(),
                                        verticalPopupOnRight());
        }
        resourcePanel_.resetPage();
        requestInvalidation(toMask(RenderInvalidation::Layout) | toMask(RenderInvalidation::Paint) |
                            toMask(RenderInvalidation::Text));
        if (isAppBarView() || viewMode_ == TaskbarViewMode::Embedded)
            adjustPosition();
        requestFrameAndFlush();
    }

    void setSpectrumVisible(bool on) {
        if (spectrumVisible_ == on) {
            if (!on)
                spectrum_.clearBands();
            return;
        }
        spectrumVisible_ = on;
        resetSpectrumVisuals();
        if (!on)
            spectrum_.clearBands();
        // 先改窗口宽度再渲染：若在 render 内经 Layout 失效改大小，
        // render 结尾的 present 会用旧尺寸位图把窗口尺寸拽回去（与 setAnchor 同序）
        adjustPosition();
        requestFrameAndFlush();
    }

    void setSongInfoVisible(bool on) {
        if (songInfoEnabled_ == on)
            return;
        songInfoEnabled_ = on;
        if (!syncContentVisibility())
            return;
        adjustPosition();
        requestFrameAndFlush();
    }

    void setSongInfoLayout(SongInfoContent content, SongInfoPosition position,
                           SongInfoAlignment alignment) {
        if (songInfoContent_ == content && songInfoPosition_ == position &&
            songInfoAlignment_ == alignment)
            return;
        const bool positionChanged = songInfoPosition_ != position;
        songInfoContent_ = content;
        songInfoPosition_ = position;
        songInfoAlignment_ = alignment;
        scroll_.resetTitle();
        scroll_.resetArtist();
        requestInvalidation(RenderInvalidation::SongInfo);
        if (positionChanged) {
            resetLyricTransition();
            requestInvalidation(toMask(RenderInvalidation::Text) |
                                toMask(RenderInvalidation::Layout));
        }
        adjustPosition();
        requestFrameAndFlush();
    }

    // 副标题按内容设置拼接：仅歌名时为空，显示专辑时附在歌手之后。
    std::wstring songInfoSubtitle() const {
        if (songInfoContent_ == SongInfoContent::Title)
            return {};
        if (songInfoContent_ == SongInfoContent::TitleArtist || media.album.empty())
            return media.artist;
        return mediaArtistAlbumText(media);
    }

    taskbar_detail::VerticalSongInfoColumns verticalSongInfoColumns(float widthDip) const {
        const auto& text = typesetter_.resources();
        const float lyricSize = text.fmtLyric_ ? text.fmtLyric_->GetFontSize() : 0.0f;
        const float infoSize = text.fmtArtist_ ? text.fmtArtist_->GetFontSize() : 0.0f;
        const float effectPad = lyricGlow_ ? 4.8f : lyricOutline_ ? 2.4f : 0.0f;
        return taskbar_detail::verticalSongInfoColumns(widthDip, lyricSize, effectPad, infoSize);
    }

    // 「歌词上方」是否实际生效：小任务栏没有叠放空间，竖向任务栏宽度放不下两列时
    // 均退回分栏；生效期间暂不显示翻译、罗马音、双行歌词与星尘，用户偏好保持不变。
    bool songInfoAboveActive(float verticalWidthDip) const {
        // 歌词隐藏后没有可依附的歌词行，歌曲信息退回独立分栏。
        if (!songInfoVisible_ || !lyricAreaVisible_ ||
            songInfoPosition_ != SongInfoPosition::AboveLyrics || compactTaskbarHeight_ > 0.0f)
            return false;
        return !isVerticalTaskbar() || verticalSongInfoColumns(verticalWidthDip).active();
    }

    bool songInfoAboveActive() const {
        if (!isVerticalTaskbar())
            return songInfoAboveActive(0.0f);
        int width = 0;
        int height = 0;
        clientPixelSize(width, height);
        return songInfoAboveActive(dip(width));
    }

    // 歌曲信息占用封面右侧的独立分栏（横向）或封面下方的分段（竖向）。
    bool songInfoColumnShown() const { return songInfoVisible_ && !songInfoAboveActive(); }

    // 横向歌词上方的歌曲信息行在当前场景是否绘制；每日一言不显示歌曲信息。
    bool songInfoAboveLineShown(DisplayScene scene) const {
        return scene != DisplayScene::Idle && !isVerticalTaskbar() && titleHeight_ > 0.0f &&
               songInfoAboveActive();
    }

    // 竖向歌词旁的歌曲信息列只在播放场景占用左侧；每日一言与无播放状态文案仍用整列宽度。
    bool verticalSongInfoColumnShown(DisplayScene scene) const {
        return isVerticalTaskbar() && scene != DisplayScene::Idle &&
               scene != DisplayScene::NoPlayback && songInfoAboveActive();
    }

    // 歌曲信息行与主歌词作为整体垂直居中；行高取主歌词字号的标准行高，换行时位置不变。
    float songInfoAboveY(float h) const {
        const float lyricH = lyricReferenceHeight_ > 0.0f ? lyricReferenceHeight_ : lyricHeight_;
        return std::max(0.0f,
                        (h - titleHeight_ - taskbar_detail::kSongInfoLineGap - lyricH) * 0.5f);
    }

    // 横向歌词块的垂直中心：歌词上方模式下移到歌曲信息行下方的歌词带中。
    float lyricCenterY(DisplayScene scene, float h) const {
        if (!songInfoAboveLineShown(scene))
            return h * 0.5f;
        const float lyricH = lyricReferenceHeight_ > 0.0f ? lyricReferenceHeight_ : lyricHeight_;
        return songInfoAboveY(h) + titleHeight_ + taskbar_detail::kSongInfoLineGap +
               lyricH * 0.5f;
    }

    LyricAlignment songInfoTextAlignment() const {
        switch (songInfoAlignment_) {
        case SongInfoAlignment::FollowLyric:
            return isExpandedView() ? LyricAlignment::Center : lyricAlignment_;
        case SongInfoAlignment::Left:
            return LyricAlignment::Left;
        case SongInfoAlignment::Right:
            return LyricAlignment::Right;
        case SongInfoAlignment::Center:
        default:
            return LyricAlignment::Center;
        }
    }

    // 歌词面板顶部按封面与歌曲信息开关留出头部区域，任一显示即保留；高度变化需要重建面板几何。
    void syncFloatingPanelHeader() {
        if (floating_.setPanelHeaderVisible(songInfoVisible_ || albumCoverVisible_) &&
            isFloatingPanel())
            requestInvalidation(toMask(RenderInvalidation::Geometry) |
                                toMask(RenderInvalidation::Paint));
    }

    void setAlbumCoverVisible(bool on) {
        if (albumCoverEnabled_ == on)
            return;
        albumCoverEnabled_ = on;
        if (!syncContentVisibility())
            return;
        adjustPosition();
        requestFrameAndFlush();
    }

    void setPlatformIconVisible(bool on) {
        if (platformIconVisible_ == on)
            return;
        platformIconVisible_ = on;
        requestInvalidation(RenderInvalidation::PlatformIcon);
        requestFrameAndFlush();
    }

    void setAlbumCoverEffect(AlbumCoverEffect effect) {
        if (albumCoverEffect_ == effect)
            return;
        albumCoverEffect_ = effect;
        vinyl_.resetDisc();
        vinyl_.resetClock(monotonicNowMs());
        coverEffect_.stopShuffle();
        requestInvalidation(RenderInvalidation::Geometry);
        if (effect == AlbumCoverEffect::Vinyl)
            vinylRenderer_.createBrushes(renderer.renderTarget());
        else
            vinylRenderer_.releaseResources();
        if (coverEffectUsesRenderer())
            coverEffectRenderer_.createBrushes(renderer.renderTarget());
        else
            coverEffectRenderer_.releaseResources();
        updateVinylRotation();
        requestFrameAndFlush();
    }

    bool coverEffectUsesRenderer() const {
        return albumCoverEffect_ == AlbumCoverEffect::Glow ||
               albumCoverEffect_ == AlbumCoverEffect::Stack ||
               albumCoverEffect_ == AlbumCoverEffect::Progress;
    }

    void setSpectrumBands(const std::array<float, TaskbarHost::kSpectrumBands>& bands) {
        spectrum_.setBands(bands);
    }

    void acceptPlaybackPatch(const PlaybackPatch& patch) {
        if (patch.frameRevision != frameRevision_ || patch.requestGeneration != requestGeneration_)
            return;
        playbackAnchor_ = patch;
        applyPlaybackPatch(currentPlaybackPatch());
    }

    void advancePlaybackClock() {
        if (!playbackAnchor_.playing || !media.playing || !isSessionVisible())
            return;
        applyPlaybackPatch(currentPlaybackPatch());
    }

    // 主线程提交的是采样时刻的播放位置；播放中按采样后经过的时间推进到当前。
    // 宿主线程等待 GPU 提交时补丁会排队迟到，不能以收到的时刻为准，否则进度和当前行会回退。
    static void advanceSampledPosition(int64_t& actualMs, int64_t& lineSelectionMs,
                                       uint64_t& sampledAtMs, int64_t durationMs) {
        const ULONGLONG now = monotonicNowMs();
        if (sampledAtMs == 0 || now <= sampledAtMs)
            return;
        const auto elapsed = static_cast<int64_t>(now - sampledAtMs);
        sampledAtMs = now;
        actualMs += elapsed;
        lineSelectionMs += elapsed;
        if (durationMs > 0)
            actualMs = std::min(actualMs, durationMs);
    }

    PlaybackPatch currentPlaybackPatch() const {
        PlaybackPatch patch = playbackAnchor_;
        if (!patch.playing)
            return patch;
        advanceSampledPosition(patch.actualPositionMs, patch.lineSelectionPositionMs,
                               patch.positionSampledAtMs, media.durationMs);
        patch.currentLine = LyricProvider::findLine(lines, patch.lineSelectionPositionMs);
        return patch;
    }

    void advanceFrameToNow(PresentationFrame& frame) const {
        if (!frame.media.playing)
            return;
        advanceSampledPosition(frame.actualPositionMs, frame.lineSelectionPositionMs,
                               frame.positionSampledAtMs, frame.media.durationMs);
        frame.currentLine = LyricProvider::findLine(frame.lyrics, frame.lineSelectionPositionMs);
    }

    void syncKaraokePlayback(int64_t position, bool playing) {
        if (playing != media.playing) {
            if (playing)
                karaoke_.invalidateProgress();
            else
                karaoke_.holdProgress();
        } else if (!playing && position != positionMs_) {
            // 已暂停时收到的位置变化属于暂停中的跳转。
            karaoke_.invalidateProgress();
        }
    }

    void applyPlaybackPatch(const PlaybackPatch& patch) {
        // 高频补丁必须属于当前已经应用的完整帧；旧曲目或旧帧的位置不能回写。
        if (patch.frameRevision != frameRevision_ || patch.requestGeneration != requestGeneration_)
            return;

        syncLyricEffectClock(patch.actualPositionMs, patch.playing);
        syncKaraokePlayback(patch.actualPositionMs, patch.playing);
        positionMs_ = patch.actualPositionMs;
        syncProgressPopup();
        const bool playingChanged = media.playing != patch.playing;
        if (playingChanged) {
            media.playing = patch.playing;
            vinyl_.resetClock(monotonicNowMs());
            updateVinylRotation();
            mediaPopup.beginPresentationUpdate();
            mediaPopup.setProgress(patch.actualPositionMs, patch.currentLine);
            mediaPopup.setMedia(media, mediaPopupAvailable(isSessionVisible()));
            mediaPopup.setPresentationMode(scene_, mediaPopupAvailable(isSessionVisible()),
                                           popupUsesInlineStyle());
            mediaPopup.endPresentationUpdate();
        } else {
            mediaPopup.setProgress(patch.actualPositionMs, patch.currentLine);
        }
        if (playingChanged) {
            // 悬浮控制按钮的播放/暂停图标随状态变化，直接提交一帧；弹窗自身
            // 的完整展示帧已在上面的批量更新中提交。
            // 这里仅保留宿主歌词的刷新，不再重复触发弹窗绘制。
            syncPausedContent();
            requestFrameAndFlush();
        }

        if (patch.currentLine == currentLine)
            return;

        if (transition_.kind() == LyricTransitionKind::Scene && isLyricTransitionInProgress()) {
            // 场景翻页期间不重排目标层，先记下最新歌词行，待翻页完成后
            // 统一提交，避免目标层重建把上下翻页打断成瞬移。
            currentLine = patch.currentLine;
            sceneTransition_.setNeedsRelayout(true);
            transition_.setRevision(frameRevision_);
            return;
        }

        onLyricLineTargetChanged(patch.currentLine, patch.actualPositionMs, frameRevision_, true);
    }

    void applySpectrumPatch(const SpectrumPatch& patch) {
        if (patch.frameRevision != frameRevision_ || patch.requestGeneration != requestGeneration_)
            return;
        spectrum_.setBands(patch.bands);
    }

    void applyPresentationFrame(const PresentationFrame& frame) {
        // 完整帧只允许按版本向前提交；高频播放补丁不改变这个版本边界。
        if (frame.frameRevision < frameRevision_ ||
            (frame.frameRevision == frameRevision_ && frame.frameRevision != 0 &&
             frame.trackKey != trackKey_))
            return;

        if (frame.scene != scene_ || frame.media.sourceAppUserModelId != media.sourceAppUserModelId)
            hoverTip_.hide();
        const UpdateScope update(*this);
        const bool trackChanged = frame.trackKey != trackKey_;
        playbackAnchor_ = {frame.frameRevision, frame.requestGeneration, frame.actualPositionMs,
                           frame.lineSelectionPositionMs, frame.currentLine, frame.media.playing,
                           frame.positionSampledAtMs};
        syncLyricEffectClock(frame.actualPositionMs, frame.media.playing, trackChanged);
        if (trackChanged) {
            resetSpectrumVisuals();
            interludeAudio_.reset();
        }
        const int64_t previousDurationMs = media.durationMs;
        const bool lyricsChanged = !sameLyrics(sourceLines_, frame.lyrics);
        const bool lineChanged = frame.currentLine != currentLine;
        const bool statusChanged = frame.statusText != statusText ||
                                   frame.statusTextIsTrackInfo != statusTextIsTrackInfo;
        const bool statusOneShotChanged = frame.statusTextOneShot != scroll_.oneShot();
        const DisplayScene previousScene = scene_;
        const bool sceneChanged = frame.scene != scene_;
        const SmtcPlayerType incomingPlayer =
            player_source::resolvePlayerType(frame.media.sourceAppUserModelId);
        const bool inlineControlsShown =
            !pinnedInlineControlsLayoutForScene(scene_, lastLogicalPxW_, lastLogicalPxH_).active() &&
            inlineControlsRequested() && !isExpandedView();
        const bool loadedLyricsFromPrelude = !trackChanged && lyricsChanged && sourceLines_.empty() &&
            !inlineControlsShown &&
            player_source::showsTrackInfoBeforeLyrics(incomingPlayer) &&
            isTaskbarMediaScene(scene_) && frame.scene == DisplayScene::Lyrics &&
            frame.currentLine >= 0 && frame.media.playing && frame.animateTransition &&
            !statusText.empty() && lastLyric_ == statusText;
        if (sceneChanged)
            resetSpectrumEffectHistory();
        const bool sceneWidthChanged = sceneWidthPolicyDiffers(scene_, frame.scene);
        const bool idleChanged =
            frame.idle.sentence != idle.sentence || frame.idle.source != idle.source ||
            frame.idle.loading != idle.loading || frame.idle.showText != idle.showText ||
            frame.idle.showQuote != idle.showQuote || frame.idle.copyEnabled != idle.copyEnabled ||
            frame.idle.quickStartEnabled != idle.quickStartEnabled ||
            frame.idle.todayTasksEnabled != idle.todayTasksEnabled ||
            frame.idle.apps.size() != idle.apps.size();
        const bool shouldAnimateScene = isWindowVisible() && frame.visible && clientAnimations_ &&
                                        !isMinimalMode() && !isStoppedMode() &&
                                        !isFloatingPanel() && lyricAreaVisible_ &&
                                        (isTaskbarSceneTransition(scene_, frame.scene) ||
                                         loadedLyricsFromPrelude) &&
                                        typesetter_.resources().lyricLayout_.Get();
        const bool continueSceneTransition =
            sceneChanged && transition_.kind() == LyricTransitionKind::Scene &&
            isLyricTransitionInProgress() && isTaskbarMediaScene(scene_) &&
            isTaskbarMediaScene(frame.scene);
        const bool mediaIdentityChanged =
            frame.media.title != media.title || frame.media.artist != media.artist ||
            frame.media.album != media.album ||
            frame.media.sourceAppUserModelId != media.sourceAppUserModelId ||
            frame.media.thumbnail != media.thumbnail;
        // 播放控制器已区分时长补齐和 Soda 的同曲时长修正；即使同批补齐了
        // 封面或专辑字段，也不能把这次元数据更新再次当作切歌播放整卡动画。
        const bool durationOnlyMediaUpdate = trackChanged && frame.durationOnlyUpdate;
        const bool confirmedDurationChange = media.durationMs > 0 && frame.media.durationMs > 0 &&
                                             media.durationMs != frame.media.durationMs;
        const bool songChanged = trackChanged && !trackKey_.empty() && !frame.trackKey.empty() &&
                                 !durationOnlyMediaUpdate &&
                                 (mediaIdentityChanged || confirmedDurationChange);
        if (trackChanged || lyricsChanged)
            karaoke_.invalidateProgress();
        else
            syncKaraokePlayback(frame.actualPositionMs, frame.media.playing);
        const bool mediaChanged = updateMediaInfo(frame.media, trackChanged && !durationOnlyMediaUpdate);
        const bool popupAvailable = mediaPopupAvailable(frame.visible);
        mediaPopup.beginPresentationUpdate();
        mediaPopup.setIdleContent(mediaIdlePresentation(frame.idle), popupAvailable);
        mediaPopup.setMedia(frame.media, popupAvailable, songChanged);
        // 先同步完整媒体数据，再建立页面转场层，避免 Idle → Media 时目标层
        // 先绘制旧歌曲、随后才收到本帧最新标题/歌手而在转场结束时跳变。
        mediaPopup.setPresentationMode(frame.scene, popupAvailable,
                                       popupUsesInlineStyle());
        mediaPopup.setProgress(frame.actualPositionMs, frame.currentLine);
        // 歌词面板数据放在进度之后提交，卡片按本帧当前行重置列表位置。
        if (lyricsChanged || statusChanged)
            mediaPopup.setLyrics(mediaPopupLyrics(frame.lyrics), mediaPopupLyricPlaceholder(frame));
        mediaPopup.endPresentationUpdate();

        frameRevision_ = frame.frameRevision;
        requestGeneration_ = frame.requestGeneration;
        trackKey_ = frame.trackKey;
        if (trackChanged || lyricsChanged || previousDurationMs != media.durationMs ||
            frame.petChoreography != petChoreography_) {
            petChoreography_ = frame.petChoreography;
            petTimelineDirty_ = true;
        }
        if (trackChanged) {
            petPlayCount_ = 1;
            endPetSpeech(monotonicNowMs(), true);
        }
        if (trackChanged || lyricsChanged || previousDurationMs != media.durationMs ||
            frame.petRemarks != petRemarks_) {
            petRemarks_ = frame.petRemarks;
            petRemarkScheduleDirty_ = true;
        }
        if (sceneChanged || (loadedLyricsFromPrelude && shouldAnimateScene)) {
            // 类别切换拥有最高优先级：先结束可能正在进行的歌词行转场，
            // 再把旧场景布局交给新的内容块上下翻页。
            if (continueSceneTransition) {
                // Searching/Spectrum/Message 都属于播放侧内容。歌词加载完成时
                // 继续同一页翻转，不能把中间场景当成一次新的类别切换。
                sceneTransition_.setNeedsRelayout(true);
                transition_.setRevision(frame.frameRevision);
            } else {
                resetLyricTransition();
                if (shouldAnimateScene) {
                    sceneTransition_.beginContent(scene_, lastLogicalPxW_, lastLogicalPxH_);
                    transition_.setOutgoingDoubleLine(lyricLayoutDoubleLine_);
                    transition_.setKind(LyricTransitionKind::Scene);
                    transition_.setDirection(frame.scene == DisplayScene::Lyrics ? 1 : -1);
                    setLyricTransitionPending();
                    transition_.setRevision(frame.frameRevision);
                }
            }
        }
        const bool resourceOnlyChanged =
            (embeddedResourceVisible() || verticalResourceVisible()) &&
            ((previousScene == DisplayScene::Idle && statusText.empty()) !=
             (frame.scene == DisplayScene::Idle && frame.statusText.empty()));
        const bool wasIdleMusicNoteOnly = idleMusicNoteOnly();
        const bool idleMusicNoteChanged = idleMusicNote_ != frame.idleMusicNote;
        scene_ = frame.scene;
        // 窗口目标宽度依赖空闲文案是否为空，必须用新帧的状态计算转场终点。
        statusText = frame.statusText;
        statusTextIsTrackInfo = frame.statusTextIsTrackInfo;
        idleMusicNote_ = frame.idleMusicNote;
        const bool pauseContentChanged = syncContentVisibility(!sceneChanged);
        const bool idleMusicNoteOnlyChanged = idleMusicNoteOnly() != wasIdleMusicNoteOnly;
        // 音符图标没有可参与翻页的文字布局，进入或离开时直接定位，不做宽度动画。
        if (idleMusicNoteOnlyChanged)
            cancelSceneWindowResize();
        if (pauseContentChanged && !sceneChanged) {
            relayoutPausedContent();
        } else if (sceneWidthChanged || pauseContentChanged) {
            if (shouldAnimateScene && !embeddedResourceOnly() && !verticalResourceOnly() &&
                !idleMusicNoteOnlyChanged) {
                // 与内容转场使用同一段平滑时间曲线，窗口宽度/锚点连续变化，避免
                // 在转场开始或结束时一次性收窄/撑开并触发位图重绑闪烁。
                if (beginSceneWindowResize()) {
                    // 窗口尺寸动画接管本次场景宽度变化，不再标记 Layout；render() 在动画
                    // 期间不执行一次性的 adjustPosition，期间其他来源追加的 Layout 失效
                    // 不进入提交快照，留到动画结束后的首帧重新定位。
                } else {
                    requestInvalidation(RenderInvalidation::Layout);
                }
            } else {
                cancelSceneWindowResize();
                requestInvalidation(RenderInvalidation::Layout);
            }
        }
        idle = frame.idle;
        resourceHoverPanel_.setQuickStartEnabled(idle.quickStartEnabled);
        resourceHoverPanel_.setQuickStartApps(idle.apps);
        // 统一卡片浮层不再按媒体会话压制快捷启动/资源卡片；三张卡片通过按钮轮询切换。
        resourceHoverSuppressedByMedia_ = false;
        positionMs_ = frame.actualPositionMs;
        if (statusOneShotChanged || (statusChanged && frame.statusTextOneShot)) {
            scroll_.setOneShot(frame.statusTextOneShot, monotonicNowMs());
            scroll_.resetLyric();
            scroll_.resetClock();
        }
        if (resourceOnlyChanged || idleMusicNoteOnlyChanged)
            requestInvalidation(RenderInvalidation::Layout);
        if (drag_.dragging() &&
            (sceneWidthChanged || resourceOnlyChanged || idleMusicNoteOnlyChanged))
            adjustPosition();

        // 只对已有曲目之间的切换做入场动画；首次显示、同曲刷新和会话关闭保持即时提交。
        // 悬浮窗口切歌直接替换内容，不做入场动画。
        setSongTransitionPending(songChanged && frame.visible && !isMinimalMode() &&
                                 !isStoppedMode() && clientAnimations_ && !isFloatingView() &&
                                 (!appearance_ || appearance_->songTransitionEnabled));
        // 叠放卡片只在封面槽内换卡；沉浸整卡转场使用合成层快照、封面翻转由覆盖层
        // 承载新封面，这两种情况都不再单独换卡。
        if (songChanged && frame.visible && albumCoverEffect_ == AlbumCoverEffect::Stack &&
            albumCoverVisible_ && clientAnimations_ && !isStoppedMode() &&
            !(isSongTransitionPending() &&
              (usesSongContentTransition() ||
               songTransitionStyle() == SongTransitionStyle::CoverFlip))) {
            coverEffect_.startShuffle(monotonicNowMs());
            requestFrame();
        }

        const bool sceneTransitionInProgress =
            transition_.kind() == LyricTransitionKind::Scene && isLyricTransitionInProgress();
        if (trackChanged || lyricsChanged) {
            sourceLines_ = frame.lyrics;
            rebuildDisplayLyrics();
            currentLine = frame.currentLine;
            interludeWasActive_ = false;
            interludeAudio_.reset();
            if (!sceneTransitionInProgress) {
                resetLyricTransition();
                typesetter_.clearNextContent();
                nextLyricWidth_ = 0.0f;
                nextLyricHeight_ = 0.0f;
                requestInvalidation(RenderInvalidation::Text);
            } else if (!sceneChanged || continueSceneTransition) {
                sceneTransition_.setNeedsRelayout(true);
                transition_.setRevision(frame.frameRevision);
            }
        } else {
            if (simulateWordByWordLyrics_ && previousDurationMs != media.durationMs &&
                !sourceLines_.empty() && sourceLines_.back().chars.empty()) {
                lines.back().chars = lyric_timing::synthesizeSimulatedKaraokeChars(
                    sourceLines_, sourceLines_.size() - 1, media.durationMs);
                const int displayLine = displayLyricLine();
                if (!lineChanged && displayLine == static_cast<int>(lines.size()) - 1) {
                    clearLyricEffectGeometry();
                    if (!isMinimalMode() && typesetter_.resources().lyricLayout_.Get())
                        karaoke_.build(lines, displayLine,
                                       typesetter_.resources().lyricLayout_.Get());
                    requestFrame();
                }
            }
            if (lineChanged) {
                if (sceneTransitionInProgress) {
                    currentLine = frame.currentLine;
                    sceneTransition_.setNeedsRelayout(true);
                    transition_.setRevision(frame.frameRevision);
                } else {
                    onLyricLineTargetChanged(frame.currentLine, frame.actualPositionMs,
                                             frame.frameRevision, frame.animateTransition);
                }
            } else if (isLyricTransitionInProgress()) {
                // 同一目标行的低频媒体/场景更新不应打断动画，但动画版本要跟随最新完整帧。
                transition_.setRevision(frame.frameRevision);
            }
        }
        if (statusChanged || statusOneShotChanged || sceneChanged) {
            if (sceneTransitionInProgress && (!sceneChanged || continueSceneTransition)) {
                sceneTransition_.setNeedsRelayout(true);
                transition_.setRevision(frame.frameRevision);
            } else {
                requestInvalidation(RenderInvalidation::Text);
            }
        }

        renderState_.setSessionVisible(frame.visible);
        // 无媒体且没有任何待机内容时会停止定位定时器；重新显示时也要恢复
        // 首次探测和暂不可用状态的处理，否则显示抑制可能一直无法解除。
        if (isSessionVisible() &&
            (renderState_.visibilitySuppressed() ||
             placementStatus_ == TaskbarPlacementStatus::NoSpace ||
             placementStatus_ == TaskbarPlacementStatus::Unavailable))
            startPlacementTimer();
        else if (!isSessionVisible())
            stopPlacementTimer();
        // 本帧处于批量更新作用域，显窗延后到提交阶段；由隐藏转为显示时在原生窗口
        // 仍隐藏的阶段先绘制本帧，避免显窗瞬间露出交换链里的旧画面。
        reconcileWindowVisibility(true);
        syncMediaPopupEnabled();
        syncProgressPopup();

        if (isWindowVisible() &&
            (trackChanged || mediaChanged || lyricsChanged || lineChanged || statusChanged ||
             statusOneShotChanged || sceneChanged || idleChanged || idleMusicNoteChanged ||
             idleMusicNoteOnlyChanged || pauseContentChanged))
            requestFrameAndFlush();
    }

    // 频谱簇总宽（含柱间间隙）
    float spectrumClusterW() const {
        spectrum_.setContext(spectrumContext());
        return spectrum_.spectrumClusterW();
    }

    float spectrumVisualClusterW(int barCount) const {
        spectrum_.setContext(spectrumContext());
        return spectrum_.spectrumVisualClusterW(barCount);
    }

    bool horizontalImmersiveMode() const { return isExpandedView() && !isVerticalTaskbar(); }

    // 沉浸模式把频谱提升为右侧固定视觉区，长任务栏自动给它更多空间。
    float immersiveSpectrumZoneW(float hostW) const {
        if (!horizontalImmersiveMode() || hostW <= 0.0f)
            return 0.0f;
        return taskbar_detail::expandedSpectrumWidth(hostW);
    }

    float immersiveClockZoneW(float hostW) const {
        if (!horizontalImmersiveMode() || hostW <= 0.0f)
            return 0.0f;
        return taskbar_detail::expandedClockWidth(hostW);
    }

    bool dockResourceExtrasVisible() const { return dockResourcePageCount() > 1; }

    size_t dockResourcePageCount() const { return resourcePanel_.pageCount(); }

    float dockResourceZoneW(float hostW) const {
        if (!isAppBarView() || !resourcePanel_.visibility().hasAnyMetric() || hostW <= 0.0f)
            return 0.0f;
        return std::min(resourceZoneWidth(), std::max(1.0f, hostW - kDockResourceRightPadding));
    }

    D2D1_RECT_F horizontalResourceRect(float hostW, float hostH) const {
        if (hostW <= 0.0f || hostH <= 0.0f)
            return {};
        if (embeddedResourceOnly()) {
            const float resourceW =
                std::min(resourceZoneWidth(), std::max(1.0f, hostW - 2.0f * kTextPadding));
            return D2D1::RectF(kTextPadding, 0.0f, kTextPadding + resourceW, hostH);
        }
        const float resourceW =
            embeddedResourceVisible()
                ? std::min(resourceZoneWidth(), std::max(1.0f, hostW - kDockResourceRightPadding))
                : dockResourceZoneW(hostW);
        const float resourceX = embeddedResourceAtStart()
                                    ? kDockResourceRightPadding
                                    : hostW - resourceW - kDockResourceRightPadding -
                                          embeddedPetSeatW();
        return D2D1::RectF(resourceX, 0.0f, resourceX + resourceW, hostH);
    }

    bool pointInResourceArea(float clientX, float clientY) const {
        if (!resourceMonitoringEnabled())
            return false;

        float x = 0.0f;
        float y = 0.0f;
        clientPointToLogicalDip(clientX, clientY, x, y);
        if (isVerticalTaskbar()) {
            // 歌词隐藏时控件展开状态不随资源区悬停变化，命中区域与实际绘制保持一致。
            const auto area =
                (lyricAreaVisible_ ? verticalLayout(false) : verticalLayout()).resources;
            return x >= area.left && x < area.right && y >= area.top && y < area.bottom;
        }
        int pxW = 0;
        int pxH = 0;
        logicalClientPixelSize(pxW, pxH);
        const auto area = horizontalResourceRect(dip(pxW), dip(pxH));
        return x >= area.left && x <= area.right && y >= area.top && y <= area.bottom;
    }

    // 双击资源监视区域启动指定应用：自行按系统双击间隔与矩形判定，
    // 这样不必给任务栏窗口类加 CS_DBLCLKS（避免影响其它子区域的点击语义）。
    bool tryLaunchResourceAppOnDoubleClick(float mx, float my) {
        if (!resourceLaunchEnabled_ || resourceLaunchApp_.empty())
            return false;
        if (!pointInResourceArea(mx, my))
            return false;

        const DWORD now = static_cast<DWORD>(GetMessageTime());
        const int toleranceX = std::max(4, GetSystemMetrics(SM_CXDOUBLECLK) / 2);
        const int toleranceY = std::max(4, GetSystemMetrics(SM_CYDOUBLECLK) / 2);
        const bool withinTime =
            lastResourceClickTime_ != 0 &&
            now - lastResourceClickTime_ <= static_cast<DWORD>(GetDoubleClickTime());
        const bool withinRect =
            std::abs(static_cast<int>(mx) - lastResourceClickPos_.x) <= toleranceX &&
            std::abs(static_cast<int>(my) - lastResourceClickPos_.y) <= toleranceY;

        lastResourceClickTime_ = now;
        lastResourceClickPos_ = POINT{static_cast<LONG>(mx), static_cast<LONG>(my)};
        if (!withinTime || !withinRect)
            return false;

        lastResourceClickTime_ = 0;
        launchResourceApp();
        return true;
    }

    void launchResourceApp() const {
        const DWORD attributes = GetFileAttributesW(resourceLaunchApp_.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY))
            return;
        ShellExecuteW(nullptr, L"open", resourceLaunchApp_.c_str(), nullptr, nullptr,
                      SW_SHOWNORMAL);
    }

    bool hitDockResourceArea(float clientX, float clientY) const {
        return dockResourceExtrasVisible() && pointInResourceArea(clientX, clientY);
    }

    void advanceDockResourcePage(int steps) {
        if (!resourcePanel_.advancePage(steps))
            return;
        requestInvalidation(toMask(RenderInvalidation::Paint) | toMask(RenderInvalidation::Text));
        requestFrameAndFlush();
    }

    int immersiveSpectrumBarCount(float visualW) const {
        spectrum_.setContext(spectrumContext());
        return spectrum_.immersiveSpectrumBarCount(visualW);
    }

    float spectrumContentWForScene(DisplayScene scene, float hostW) const {
        return spectrumContentW(scene, hostW, spectrumVisible_);
    }

    float spectrumContentW(DisplayScene scene, float hostW, bool visible) const {
        if (scene == DisplayScene::Idle || !visible || !lyricAreaVisible_ ||
            backgroundWaveEnabled() || integratedSpectrum())
            return 0.0f;
        return horizontalImmersiveMode() ? immersiveSpectrumZoneW(hostW) : spectrumClusterW();
    }

    // 嵌入模式按开关预留独立频谱和资源区；沉浸模式始终保留右侧
    // “频谱 + 时钟/资源状态”固定区，避免开关频谱时歌词安全区发生变化。
    float spectrumExtraForScene(DisplayScene scene, float hostW = -1.0f) const {
        return spectrumExtraFor(scene, hostW, spectrumVisible_);
    }

    float spectrumExtraFor(DisplayScene scene, float hostW, bool visible) const {
        if (hostW <= 0.0f) {
            int pxW = 0;
            int pxH = 0;
            logicalClientPixelSize(pxW, pxH);
            hostW = dip(pxW);
        }
        // 沉浸模式的最右侧始终保留给频谱和时钟；关闭频谱只隐藏其可视内容，
        // 不让歌词安全区或居中效果跟着变化。
        if (horizontalImmersiveMode()) {
            const float dockResW = dockResourceZoneW(hostW);
            const float rightPadding =
                (isAppBarView() && dockResW > 0.0f) ? kDockResourceRightPadding : kTextPadding;
            float extra = immersiveSpectrumZoneW(hostW) + rightPadding;
            if (isAppBarView() && dockResW > 0.0f)
                extra += dockResW + kDockResourceZoneGap;
            return extra;
        }
        if (scene == DisplayScene::Idle || !visible || !lyricAreaVisible_ ||
            backgroundWaveEnabled() || integratedSpectrum())
            return embeddedResourceExtra() + floatingToolsWidthDip();
        return spectrumContentW(scene, hostW, visible) + kTextPadding + embeddedResourceExtra() +
               floatingToolsWidthDip();
    }

    float rightSideExtraForScene(DisplayScene scene, float hostW = -1.0f) const {
        return trailingExtraForScene(scene, hostW) - embeddedResourceLeftOffset();
    }

    // 布局使用的右侧固定区：在频谱与资源区之外再加上内嵌宠物座位；定位长度不含座位。
    float trailingExtraForScene(DisplayScene scene, float hostW = -1.0f) const {
        return spectrumExtraForScene(scene, hostW) + embeddedPetSeatW();
    }

    bool sceneUsesCompactWidth(DisplayScene scene) const {
        return !songInfoColumnShown() && scene != DisplayScene::Idle;
    }

    bool sceneWidthPolicyDiffers(DisplayScene from, DisplayScene to) const {
        if (isVerticalTaskbar())
            return songInfoColumnShown() && isTaskbarMediaScene(from) != isTaskbarMediaScene(to);
        if (isExpandedView())
            return false;
        return sceneUsesCompactWidth(from) != sceneUsesCompactWidth(to) ||
               pinnedInlineControlsForScene(from) != pinnedInlineControlsForScene(to) ||
               spectrumExtraForScene(from) != spectrumExtraForScene(to);
    }

    void cancelSceneWindowResize() {
        const bool hadResize = sceneTransition_.resizing();
        sceneTransition_.cancelResize();
        commitPendingContentVisibility();
        if (hadResize)
            requestInvalidation(RenderInvalidation::Layout);
    }

    bool beginSceneWindowResize() {
        if (isExpandedView() || drag_.dragging())
            return false;
        WindowPlacement from;
        WindowPlacement to;
        if (!effectiveWindowPlacement(from))
            return false;
        const TaskbarPlacementStatus placementStatus = calculateWindowPlacement(to);
        if (placementStatus == TaskbarPlacementStatus::Unavailable ||
            placementStatus == TaskbarPlacementStatus::NoSpace)
            return false;
        return sceneTransition_.beginResize(from, to, monotonicNowMs());
    }

    bool updateSceneWindowResize(ULONGLONG now) {
        if (!isSceneResizeActive())
            return false;
        const WindowPlacement finalTarget = *sceneTransition_.resizeTarget();
        sceneTransition_.advanceResize(now);
        if (const auto* canvas = sceneTransition_.resizeCanvas()) {
            // 动画期间只把窗口固定在起止并集矩形上，避免每帧 SetWindowPos + ResizeBuffers
            // 与 DWM 合成竞态导致的抖动和伴听宠物残影。
            applyWindowPlacement(*canvas, false, true);
            sceneTransition_.markResizeCanvasApplied();
        } else {
            commitPendingContentVisibility();
            applyWindowPlacement(finalTarget, false, true);
        }
        return true;
    }

    // 新增样式：普通柱状图，柱底贴近歌词窗口下边缘，电平只向上增长。

    void drawBottomSpectrum(float x, float h, float width) {
        spectrum_.setContext(spectrumContext(drawTarget()));
        spectrum_.drawBottomSpectrum(x, h, width);
        if (spectrum_.consumeRedraw())
            requestFrame();
    }

    // 填充波浪：以 baseY 为底边，width 可覆盖独立频谱区或歌曲内容背景区。

    void drawBackgroundWaveSpectrum(float x, float h, float width) {
        spectrum_.setContext(spectrumContext(drawTarget()));
        spectrum_.drawBackgroundWaveSpectrum(x, h, width);
        if (spectrum_.consumeRedraw())
            requestFrame();
    }

    // 默认保留原有的中线对称频谱效果；柱状图样式从窗口下边缘向上增长。
    // 沉浸模式中，柱状频谱在右侧宽频谱区内居中，梦幻波浪则铺满整个区域。
    void drawSpectrum(float x, float h, float width) {
        spectrum_.setContext(spectrumContext(drawTarget()));
        spectrum_.drawSpectrum(x, h, width);
        if (spectrum_.consumeRedraw())
            requestFrame();
    }

    bool refreshImmersiveClockText() {
        if (!horizontalImmersiveMode())
            return false;

        SYSTEMTIME now{};
        GetLocalTime(&now);
        const uint64_t dateKey = (static_cast<uint64_t>(now.wYear) * 10000ULL) +
                                 (static_cast<uint64_t>(now.wMonth) * 100ULL) + now.wDay;
        const uint64_t minuteKey =
            (dateKey * 10000ULL) + (static_cast<uint64_t>(now.wHour) * 100ULL) + now.wMinute;
        if (clockMinuteKey_ == minuteKey && !clockTimeText_.empty() && !clockDateText_.empty())
            return false;

        wchar_t timeText[64]{};
        wchar_t dateText[64]{};
        if (!GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &now, nullptr, timeText,
                             static_cast<int>(_countof(timeText))))
            swprintf_s(timeText, L"%02u:%02u", now.wHour, now.wMinute);
        if (!GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &now, nullptr, dateText,
                             static_cast<int>(_countof(dateText)), nullptr))
            swprintf_s(dateText, L"%04u/%02u/%02u", now.wYear, now.wMonth, now.wDay);

        const bool changed = clockTimeText_ != timeText || clockDateText_ != dateText;
        clockTimeText_ = timeText;
        clockDateText_ = dateText;
        clockMinuteKey_ = minuteKey;
        return changed;
    }

    void startResourceMonitoring() {
        if (displaySuspended_)
            return;
        resourcePanel_.start();
    }

    void stopResourceMonitoring() { resourcePanel_.stop(); }

    bool refreshResourceSnapshot() {
        if (!resourceMonitoringEnabled())
            return false;
        const uint64_t layoutRevision = resourcePanel_.cellLayoutRevision();
        if (!resourcePanel_.refresh())
            return false;
        syncResourcePopupData();
        publishResourceHardwareCatalog();
        if (resourcePanel_.cellLayoutRevision() != layoutRevision) {
            // 电池多选/断开导致任务栏资源格子数量或标签变化：重测列宽并触发布局重排。
            updateResourceColumnWidths();
            requestInvalidation(toMask(RenderInvalidation::Layout) |
                                toMask(RenderInvalidation::Paint) |
                                toMask(RenderInvalidation::Text));
        }
        return true;
    }

    void drawImmersiveClock(float x, float h, float width) {
        auto* rt = renderer.renderTarget();
        if (!rt || width <= 0.0f || !typesetter_.resources().fmtClockTime_.Get() ||
            !typesetter_.resources().fmtClockDate_.Get() || !brushText_.Get() || !brushDim_.Get())
            return;
        typesetter_.resources().fmtClockTime_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);

        const float blockH = std::min(35.0f, std::max(1.0f, h - 2.0f));
        const float top = std::max(0.0f, (h - blockH) * 0.5f);
        const float timeH = blockH * 0.56f;
        rt->DrawTextW(clockTimeText_.c_str(), static_cast<UINT32>(clockTimeText_.size()),
                      typesetter_.resources().fmtClockTime_.Get(),
                      D2D1::RectF(x, top, x + width, top + timeH), brushText_.Get(),
                      D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
        rt->DrawTextW(clockDateText_.c_str(), static_cast<UINT32>(clockDateText_.size()),
                      typesetter_.resources().fmtClockDate_.Get(),
                      D2D1::RectF(x, top + timeH, x + width, top + blockH), brushDim_.Get(),
                      D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
    }

    void drawDockResourceStatus(float x, float h, float width) {
        if (resourceMonitoringEnabled() && ensureResourceFormat())
            resourcePanel_.draw(renderer.renderTarget(), typesetter_.resources().fmtResource_.Get(),
                                brushText_.Get(), x, h, width);
    }

    bool dockPetHostActive() const {
        return horizontalImmersiveMode() || embeddedPetSeatW() > 0.0f;
    }

    DockPetMode dockPetMode() const {
        // 伴听宠物在本分支默认关闭（设置默认值）；关闭时不绘制，也不占用歌词安全区。
        if (!petVisible_ || !dockPetHostActive() || !isSessionVisible() || isMinimalMode() ||
            isStoppedMode())
            return DockPetMode::Hidden;
        if (scene_ == DisplayScene::Idle)
            return DockPetMode::Roaming;
        return media.playing ? DockPetMode::Listening : DockPetMode::Paused;
    }

    void setPetVisible(bool on) {
        if (petVisible_ == on)
            return;
        petVisible_ = on;
        if (!on) {
            dockPet_.setMode(DockPetMode::Hidden, monotonicNowMs());
            dockPetTrack_.clear();
        }
        requestInvalidation(toMask(RenderInvalidation::Layout) | toMask(RenderInvalidation::Text) |
                            toMask(RenderInvalidation::Paint));
        if (viewMode_ == TaskbarViewMode::Embedded && petEmbeddedVisible_)
            adjustPosition();
        requestFrameAndFlush();
    }

    void setPetEmbeddedVisible(bool on) {
        if (petEmbeddedVisible_ == on)
            return;
        petEmbeddedVisible_ = on;
        if (viewMode_ != TaskbarViewMode::Embedded)
            return;
        if (!on) {
            dockPet_.setMode(DockPetMode::Hidden, monotonicNowMs());
            dockPetTrack_.clear();
        }
        requestInvalidation(toMask(RenderInvalidation::Layout) | toMask(RenderInvalidation::Text) |
                            toMask(RenderInvalidation::Paint));
        adjustPosition();
        requestFrameAndFlush();
    }

    void drawDockPet(float w, float h, float leftW) {
        const ULONGLONG now = frameNowMs_ != 0 ? frameNowMs_ : monotonicNowMs();
        const DockPetMode mode = dockPetMode();
        if (mode == DockPetMode::Hidden) {
            dockPet_.setMode(mode, now);
            endPetSpeech(now, true);
            return;
        }

        if (horizontalImmersiveMode()) {
            // Dock 右侧为“频谱 + 资源区”，沉浸模式为“频谱 + 时钟”，统一按右侧固定区起点收束。
            const float spectrumX = w - spectrumExtraForScene(scene_, w);
            const float start = songInfoColumnShown() && scene_ != DisplayScene::Idle
                                    ? kSongInfoLyricGap
                                    : kTextPadding;
            const float laneLeft = leftW + start + immersiveControlsWidth(h);
            const float laneRight =
                mode == DockPetMode::Roaming
                    ? spectrumX - kTextPadding
                    : std::min(spectrumX - kTextPadding, laneLeft + kDockPetSeatW);
            const float minLaneWidth = mode == DockPetMode::Roaming ? kPetLaneMinWidthDip : 28.0f;
            if (laneRight <= laneLeft + minLaneWidth) {
                dockPet_.setMode(DockPetMode::Hidden, now);
                endPetSpeech(now, true);
                return;
            }
            dockPet_.setLane(laneLeft, laneRight, h);
            dockPet_.setSpriteHeightLimit(0.0f);
        } else {
            // 内嵌窗口低于沉浸任务栏，座位只容纳原地动作，角色按窗口高度缩放。
            dockPet_.setLane(w - embeddedPetSeatW(), w, h);
            dockPet_.setSpriteHeightLimit(h * 0.92f);
        }
        dockPet_.setMode(mode, now);
        dockPet_.setLightTheme(lightTheme_);
        // 播放中切歌（曲目变化但始终处于 Listening）时补一次雀跃；
        // 暂停/恢复与开始播放的雀跃由 DockPet::setMode 内部处理。
        if (mode == DockPetMode::Listening) {
            const std::wstring track = media.title + L"|" + mediaArtistAlbumText(media);
            if (track != dockPetTrack_) {
                if (!dockPetTrack_.empty())
                    dockPet_.hop(now);
                dockPetTrack_ = track;
            }
        }
        syncDockPetChoreography(mode, now);
        syncPetRemarks(mode, now, h);
        dockPet_.draw(drawTarget());
    }

    // 按当前播放位置取编排姿态；正常播放越过关键行时播放一次点缀动作，跳转后不补播。
    void syncDockPetChoreography(DockPetMode mode, ULONGLONG now) {
        if (mode != DockPetMode::Listening || !petChoreography_.valid) {
            dockPet_.setPose({}, now);
            petLastPositionMs_ = -1;
            return;
        }
        if (petTimelineDirty_) {
            petTimeline_ = taskbar_detail::buildPetTimeline(
                petChoreography_, sourceLines_, media.durationMs,
                taskbar_detail::petTimelineSeed(trackKey_));
            petTimelineDirty_ = false;
            petLastPositionMs_ = -1;
        }
        const int64_t position = positionMs_;
        dockPet_.setPose(petTimeline_.poseAt(position), now);
        // 说话期间不插入点缀动作，跨过的触发点不补播。
        if (now >= petSpeakingUntilMs_ && petLastPositionMs_ >= 0 && position > petLastPositionMs_ &&
            position - petLastPositionMs_ <= taskbar_detail::kPetCueMaxStepMs) {
            if (const taskbar_detail::PetCue* cue =
                    petTimeline_.cueBetween(petLastPositionMs_, position))
                dockPet_.playAction(cue->action, cue->particle, now);
        }
        petLastPositionMs_ = position;
    }

    // 单曲循环从结尾回到开头时计为再次播放，重新挑选要说的话；正常播放越过安排的时刻时说话。
    void syncPetRemarks(DockPetMode mode, ULONGLONG now, float h) {
        if (petSpeakingUntilMs_ != 0 && (now >= petSpeakingUntilMs_ || !petBubble_.isVisible()))
            endPetSpeech(now, false);
        if (mode != DockPetMode::Listening) {
            petRemarkLastPositionMs_ = -1;
            return;
        }
        const int64_t position = positionMs_;
        const int64_t last = petRemarkLastPositionMs_;
        constexpr int64_t kReplayTailMs = 15000;
        constexpr int64_t kReplayHeadMs = 10000;
        if (last >= 0 && media.durationMs > kReplayTailMs + kReplayHeadMs &&
            last >= media.durationMs - kReplayTailMs && position < kReplayHeadMs) {
            ++petPlayCount_;
            petRemarkScheduleDirty_ = true;
        }
        if (!petRemarks_.valid) {
            petRemarkLastPositionMs_ = position;
            return;
        }
        if (petRemarkScheduleDirty_) {
            const uint64_t seed = taskbar_detail::petTimelineSeed(trackKey_) ^
                                  (static_cast<uint64_t>(petPlayCount_) * 0x9E3779B97F4A7C15ull);
            petRemarkSchedule_ = taskbar_detail::buildPetRemarkSchedule(
                petRemarks_, sourceLines_, media.durationMs, petRemarkFrequency_, petPlayCount_,
                seed);
            petRemarkScheduleDirty_ = false;
            petRemarkLastPositionMs_ = position;
            return;
        }
        if (last >= 0 && position > last && position - last <= taskbar_detail::kPetRemarkMaxStepMs) {
            if (const taskbar_detail::PetRemarkCue* cue =
                    taskbar_detail::petRemarkBetween(petRemarkSchedule_, last, position))
                speakPetRemark(*cue, now, h);
        }
        petRemarkLastPositionMs_ = position;
    }

    void speakPetRemark(const taskbar_detail::PetRemarkCue& cue, ULONGLONG now, float h) {
        if (!hwnd)
            return;
        const float x = dockPet_.anchorX();
        POINT topLeft = logicalDipToClientPoint(x - 16.0f, 0.0f);
        POINT bottomRight = logicalDipToClientPoint(x + 16.0f, h);
        ClientToScreen(hwnd, &topLeft);
        ClientToScreen(hwnd, &bottomRight);
        const RECT anchor{std::min(topLeft.x, bottomRight.x), std::min(topLeft.y, bottomRight.y),
                          std::max(topLeft.x, bottomRight.x), std::max(topLeft.y, bottomRight.y)};
        petBubble_.show(cue.text, anchor, static_cast<UINT>(std::lround(scale() * 96.0f)),
                        clientAnimations_, cue.durationMs);
        if (!petBubble_.isVisible())
            return;
        petSpeakingUntilMs_ = now + cue.durationMs;
        applyPetRemarkFace(cue.face, now);
    }

    void applyPetRemarkFace(PetRemarkFace face, ULONGLONG now) {
        using taskbar_detail::PetAction;
        using taskbar_detail::PetEyes;
        using taskbar_detail::PetParticle;
        using taskbar_detail::PetPose;
        auto front = [&](PetEyes eyes) {
            taskbar_detail::PetPoseState pose;
            pose.pose = PetPose::FrontSway;
            pose.eyes = eyes;
            dockPet_.setSpeechPose(pose, now, petSpeakingUntilMs_);
        };
        switch (face) {
        case PetRemarkFace::Smile:
            front(PetEyes::Crescent);
            break;
        case PetRemarkFace::Cross:
            front(PetEyes::Cross);
            break;
        case PetRemarkFace::Star:
            front(PetEyes::Star);
            break;
        case PetRemarkFace::Teary:
            front(PetEyes::Teary);
            break;
        case PetRemarkFace::Chin: {
            taskbar_detail::PetPoseState pose;
            pose.pose = PetPose::Chin;
            dockPet_.setSpeechPose(pose, now, petSpeakingUntilMs_);
            break;
        }
        case PetRemarkFace::Sigh:
            dockPet_.playAction(PetAction::Sigh, PetParticle::None, now);
            break;
        case PetRemarkFace::Cheer:
            dockPet_.playAction(PetAction::FistCheer, PetParticle::None, now);
            break;
        case PetRemarkFace::Laugh:
            dockPet_.playAction(PetAction::Laugh, PetParticle::None, now);
            break;
        case PetRemarkFace::Heart:
            dockPet_.playAction(PetAction::Heart, PetParticle::Heart, now);
            break;
        case PetRemarkFace::Surprised:
            dockPet_.playAction(PetAction::Surprised, PetParticle::Exclaim, now);
            break;
        case PetRemarkFace::None:
            break;
        }
    }

    // 结束说话：撤下说话姿态；hideBubble 为 true 时同时收起气泡（切歌或宠物隐藏）。
    void endPetSpeech(ULONGLONG now, bool hideBubble) {
        if (hideBubble)
            petBubble_.hide(clientAnimations_);
        if (petSpeakingUntilMs_ == 0)
            return;
        petSpeakingUntilMs_ = 0;
        dockPet_.setSpeechPose({}, now, 0);
    }

    void drawImmersiveRightSide(float w, float h, bool showSpectrum) {
        if (!horizontalImmersiveMode())
            return;

        const bool dock = isAppBarView();
        const auto side = taskbar_detail::expandedSideLayout(w, dock, dockResourceZoneW(w));
        const float zoneW = side.zoneWidth;
        const float zoneX = side.zoneX;
        const float resourceW = side.resourceWidth;
        const float resourceX = side.resourceX;
        const float clockW = side.clockWidth;
        const float clockX = side.clockX;
        const float spectrumRight = side.spectrumRight;
        const float spectrumW = side.spectrumWidth;
        if (showSpectrum && spectrumW > 0.0f) {
            if (spectrumStyle_ == SpectrumStyle::DreamyWave) {
                drawSpectrum(zoneX, h, spectrumW);
            } else {
                // 先按原始频谱区确定柱数；Dock 贴右对齐，普通沉浸模式仍按原逻辑居中。
                const int availableCount =
                    std::max(1, static_cast<int>(std::floor((spectrumW + kSpectrumGap) /
                                                            (kSpectrumBarW + kSpectrumGap))));
                const int visualCount = std::min(immersiveSpectrumBarCount(zoneW), availableCount);
                const float clusterW = spectrumVisualClusterW(visualCount);
                const float naturalX = zoneX + std::max(0.0f, (zoneW - clusterW) * 0.5f);
                // Dock 模式将频谱簇贴到右边界，保证它与资源区之间只保留
                // kDockResourceZoneGap；普通沉浸模式继续保持原有居中位置。
                const float clusterX =
                    dock ? std::max(zoneX, spectrumRight - clusterW)
                         : std::max(zoneX, std::min(naturalX, spectrumRight - clusterW));
                spectrum_.setContext(spectrumContext(drawTarget()));
                spectrum_.drawCluster(clusterX, h, clusterW, visualCount);
                if (spectrum_.consumeRedraw())
                    requestFrame();
            }
        }
        if (dock)
            drawDockResourceStatus(resourceX, h, resourceW);
        else
            drawImmersiveClock(clockX, h, clockW);
    }

    float backgroundWaveRight(float w) const {
        if (!horizontalImmersiveMode())
            return w - kTextPadding - embeddedTrailingExtra();
        if (isAppBarView()) {
            const float dockResW = dockResourceZoneW(w);
            return dockResW > 0.0f
                       ? w - dockResW - kDockResourceRightPadding - kDockResourceZoneGap
                       : w - kTextPadding;
        }
        return w - immersiveClockZoneW(w) - kImmersiveSpectrumClockGap - kTextPadding;
    }

    taskbar_detail::DynamicBackgroundRegions taskbarDynamicBackgroundRegions(float w,
                                                                           float h) const {
        if (scene_ == DisplayScene::NoPlayback ||
            idleQuoteBackground_ == IdleQuoteBackground::None ||
            idleQuoteBackgroundScope_ == IdleQuoteBackgroundScope::None || isMinimalMode())
            return {};
        if (idleQuoteBackgroundScope_ == IdleQuoteBackgroundScope::All)
            return taskbar_detail::dynamicBackgroundRegions(w, h, idleQuoteBackgroundScope_, {}, {});
        // 歌词面板不按封面、歌曲信息与歌词分栏排布，任一作用范围都覆盖整个面板。
        if (isFloatingPanel())
            return taskbar_detail::dynamicBackgroundRegions(w, h, IdleQuoteBackgroundScope::All,
                                                            {}, {});

        std::array<D2D1_RECT_F, 5> playback{};
        std::array<D2D1_RECT_F, 2> idleRegions{};
        const bool idleScene = scene_ == DisplayScene::Idle;
        const bool showQuote = idleScene && idle.showText && idle.showQuote && !statusText.empty();
        if (isVerticalTaskbar()) {
            const auto layout = verticalLayout();
            if (!idleScene && layout.coverSize > 0.0f)
                playback[0] = D2D1::RectF(0.0f, std::max(0.0f, layout.coverY - kCoverPadding), w,
                                          layout.coverY + layout.coverSize);
            playback[1] = layout.songInfo;
            const auto text = D2D1::RectF(0.0f, layout.lyricY, w, layout.lyricBottom);
            if (scene_ == DisplayScene::Lyrics && !layout.showControls && lyricAreaVisible_)
                playback[2] = text;
            if (showQuote)
                idleRegions[0] = text;
            if (layout.resources.bottom > layout.resources.top)
                idleRegions[1] = layout.resources;
        } else {
            const int pxW = static_cast<int>(std::lround(w * scale()));
            const int pxH = static_cast<int>(std::lround(h * scale()));
            const auto layout = layoutMetricsForScene(scene_, pxW, pxH);
            const auto lyric = lyricAreaForScene(scene_, pxW, pxH);
            const auto text = D2D1::RectF(lyric.x, 0.0f, lyric.x + lyric.w, h);
            const auto pinned = pinnedInlineControlsLayoutForScene(scene_, pxW, pxH);
            const bool showControls = !pinned.active() && inlineControlsRequested() &&
                                      !idleScene && !isExpandedView() &&
                                      !(transition_.kind() == LyricTransitionKind::Scene &&
                                        isLyricTransitionActive() &&
                                        isTaskbarSceneTransition(sceneTransition_.outgoingScene(),
                                                                 scene_));
            if (!idleScene && albumCoverVisible_)
                playback[0] = D2D1::RectF(embeddedResourceLeftOffset(), 0.0f, infoStartX(), h);
            if (!idleScene && songInfoColumnShown())
                playback[1] = D2D1::RectF(infoStartX(), 0.0f, layout.leftW, h);
            if (!idleScene && pinned.active())
                playback[4] = D2D1::RectF(layout.leftW, 0.0f, lyric.x, h);
            if (scene_ == DisplayScene::Lyrics && !showControls && lyricAreaVisible_)
                playback[2] = text;
            if (!idleScene && spectrumVisible_ && lyricAreaVisible_) {
                if (backgroundWaveEnabled()) {
                    playback[3] = D2D1::RectF(infoStartX(), 0.0f, backgroundWaveRight(w), h);
                } else if (!showControls && integratedSpectrum()) {
                    playback[3] = text;
                } else if (!showControls && horizontalImmersiveMode()) {
                    const auto side = taskbar_detail::expandedSideLayout(
                        w, isAppBarView(), dockResourceZoneW(w));
                    playback[3] = D2D1::RectF(side.zoneX, 0.0f, side.spectrumRight, h);
                } else if (!showControls) {
                    const float spectrumW = spectrumContentWForScene(scene_, w);
                    const float right = w - embeddedTrailingExtra() - kTextPadding;
                    playback[3] = D2D1::RectF(right - spectrumW, 0.0f, right, h);
                }
            }
            if (showQuote)
                idleRegions[0] = text;
            // 资源区独立于播放场景，播放期间也遵守“待机内容”范围选择。
            if (resourceMonitoringEnabled())
                idleRegions[1] = horizontalResourceRect(w, h);
        }
        return taskbar_detail::dynamicBackgroundRegions(w, h, idleQuoteBackgroundScope_, playback,
                                                        idleRegions);
    }

    bool taskbarDynamicBackgroundVisible() const {
        int pxW = 0;
        int pxH = 0;
        logicalClientPixelSize(pxW, pxH);
        return taskbarDynamicBackgroundRegions(dip(pxW), dip(pxH)).count != 0;
    }

    bool taskbarDynamicBackgroundAnimating() const {
        return !powerSaving_ && taskbarDynamicBackgroundVisible() && clientAnimations_;
    }

    // 音符图标在给定区域内居中，颜色与空闲文字一致。
    void drawIdleMusicNote(ID2D1DeviceContext* rt, float left, float top, float right,
                           float bottom) const {
        if (!rt || !idleMusicNoteVisible())
            return;
        const float size = std::min(kQuickStartIconMaxSizeDip,
                                    std::min(right - left, bottom - top) * 0.55f);
        media_control::drawMusicNote(
            rt, controlGeometry, D2D1::Point2F((left + right) * 0.5f, (top + bottom) * 0.5f), size,
            brushText_.Get());
    }

    void drawFallbackCover(ID2D1DeviceContext* rt, const D2D1_RECT_F& rect, float radius) const {
        if (!rt || !brushDim_.Get())
            return;
        const float side = std::min(rect.right - rect.left, rect.bottom - rect.top);
        if (side <= 0.0f)
            return;

        const D2D1_COLOR_F saved = brushDim_->GetColor();
        brushDim_->SetColor(lightTheme_ ? D2D1::ColorF(0.08f, 0.10f, 0.15f, 0.10f)
                                        : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.11f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), brushDim_.Get());

        brushDim_->SetColor(lightTheme_ ? D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.10f)
                                        : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.15f));
        rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(rect.left + 0.4f, rect.top + 0.4f, rect.right - 0.4f,
                                          rect.bottom - 0.4f),
                              std::max(0.5f, radius - 0.3f), std::max(0.5f, radius - 0.3f)),
            brushDim_.Get(), 0.75f);

        brushDim_->SetColor(lightTheme_ ? D2D1::ColorF(0.18f, 0.21f, 0.26f, 0.78f)
                                        : D2D1::ColorF(0.92f, 0.94f, 0.97f, 0.80f));
        const D2D1_POINT_2F center{(rect.left + rect.right) * 0.5f,
                                   (rect.top + rect.bottom) * 0.5f};
        media_control::drawMusicNote(rt, controlGeometry, center, side * 0.52f, brushDim_.Get());
        brushDim_->SetColor(saved);
    }

    void drawVinylCover(float coverX, float coverY, float s) {
        vinylRenderer_.draw({
            .rt = drawTarget(),
            .coverBitmap = cover_.bitmap(),
            .coverLayer = coverLayer_.Get(),
            .fallbackDimBrush = brushDim_.Get(),
            .coverX = coverX,
            .coverY = coverY,
            .coverSize = s,
            .discAngle = vinyl_.angle(),
            .armAngle = vinyl_.armAngle(),
            .lightTheme = lightTheme_,
            .hasDominantColor = media.hasDominantColor,
            .dominantColor = media.dominantColor,
        });
    }

    // 封面图按封面槽尺寸的圆角裁剪缩放到 size；没有封面时画占位图。
    void drawCoverImage(ID2D1DeviceContext* rt, float x, float y, float size, float slotSize,
                        float radius, float opacity) {
        const D2D1_RECT_F rect = D2D1::RectF(x, y, x + size, y + size);
        if (cover_.bitmap() && coverClip_.Get() && coverLayer_.Get()) {
            const float scale = slotSize > 0.0f ? size / slotSize : 1.0f;
            rt->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), coverClip_.Get(),
                                                 D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                 D2D1::Matrix3x2F::Scale(scale, scale) *
                                                     D2D1::Matrix3x2F::Translation(x, y),
                                                 opacity),
                          coverLayer_.Get());
            rt->DrawBitmap(cover_.bitmap(), rect, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            rt->PopLayer();
        } else {
            drawFallbackCover(rt, rect, radius);
        }
    }

    void drawAlbumCover(ID2D1DeviceContext* rt, float coverX, float coverY, float s,
                        float radius) {
        const COLORREF effectColor =
            media.hasDominantColor
                ? graphics::adaptColorRefForBackdrop(media.dominantColor,
                                                     effectiveBackdropContext(),
                                                     graphics::ColorContrastRole::GraphicAccent)
                : currentLyricColorRef();
        switch (albumCoverEffect_) {
        case AlbumCoverEffect::Vinyl:
            drawVinylCover(coverX, coverY, s);
            return;
        case AlbumCoverEffect::Glow:
            coverEffectRenderer_.drawGlow(rt, D2D1::RectF(coverX, coverY, coverX + s, coverY + s),
                                          radius, coverEffect_.glowLevel(), effectColor,
                                          lightTheme_);
            drawCoverImage(rt, coverX, coverY, s, s, radius, 1.0f);
            return;
        case AlbumCoverEffect::Stack: {
            const auto stack = taskbar_detail::coverStackLayout(coverX, coverY, s,
                                                                coverEffect_.shuffleProgress());
            const float cardRadius = s > 0.0f ? radius * stack.frontSize / s : radius;
            coverEffectRenderer_.drawStackBackCards(rt, stack, cardRadius, effectColor,
                                                    lightTheme_);
            drawCoverImage(rt, stack.cards[0].left, stack.cards[0].top, stack.frontSize, s,
                           cardRadius, stack.frontOpacity);
            return;
        }
        case AlbumCoverEffect::Progress:
            if (progressRingAvailable(s))
                coverEffectRenderer_.drawProgressRing(
                    rt, D2D1::RectF(coverX, coverY, coverX + s, coverY + s), radius,
                    coverProgressFraction(), scale(), effectColor, lightTheme_);
            break;
        case AlbumCoverEffect::Default:
            break;
        }
        drawCoverImage(rt, coverX, coverY, s, s, radius, 1.0f);
    }

    // 较小的封面和灵动岛折叠/变形期间退回普通封面；时长未知时没有可显示的进度。
    bool progressRingAvailable(float coverSizeDip) const {
        return media.durationMs > 0 && coverSizeDip >= kProgressRingMinCoverDip &&
               !floatingIslandShrunk();
    }

    float coverProgressFraction() const {
        if (media.durationMs <= 0)
            return 0.0f;
        return static_cast<float>(std::clamp(
            static_cast<double>(positionMs_) / static_cast<double>(media.durationMs), 0.0, 1.0));
    }

    void drawPlatformIcon(float coverX, float coverY, float s) {
        auto* rt = drawTarget();
        if (!rt || !albumCoverVisible_ || !platformIconVisible_ || !platformIconBmp.Get() ||
            s <= 0.0f)
            return;

        const float iconSize = std::max(1.0f, std::min(s * 0.50f, 13.0f));
        const float inset = std::min(1.5f, s * 0.06f);
        D2D1_RECT_F iconRect =
            D2D1::RectF(coverX + s - iconSize - inset, coverY + s - iconSize - inset,
                        coverX + s - inset, coverY + s - inset);
        rt->DrawBitmap(platformIconBmp.Get(), iconRect, 1.0f,
                       D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }

    void setAnchor(TaskbarAnchorSpec anchor) {
        anchor = normalizeAnchor(anchor);
        if (anchor_ == anchor)
            return;
        anchor_ = anchor;
        adjustPosition();
        requestFrameAndFlush();
    }

    // Explorer 重启后由托盘主窗口调用（TaskbarCreated 广播只发给顶层窗口）。
    // 作为 Shell_TrayWnd 的子窗口，歌词窗在 explorer 退出时会随任务栏一起被销毁，
    // 此时只剩野句柄，必须整体重建；若幸存（崩溃非正常退出）则重新附着即可。
    // 歌词/媒体/字体等状态都保存在 Impl 成员里，重建窗口后原样恢复
    void onTaskbarCreated() {
        diagnostics::self_healing::record(
            diagnostics::HealingCategory::TaskbarReattach,
            diagnostics::HealingOutcome::Recovered, "taskbar_created_reattach",
            "monitor=" + text_encoding::toUtf8(targetMonitorDeviceName_) +
                " alive=" + std::string((hwnd && IsWindow(hwnd)) ? "1" : "0"));
        runtime_log::writef(L"[taskbar] TaskbarCreated: hwnd=%p alive=%d visible=%d timer=%d", hwnd,
                            (hwnd && IsWindow(hwnd)) ? 1 : 0, isWindowVisible() ? 1 : 0,
                            timerRunning_ ? 1 : 0);
        if (hwnd && IsWindow(hwnd)) {
            if (findTaskbar()) {
                const bool immersiveBackdropPrepared =
                    viewMode_ == TaskbarViewMode::Immersive && !dockBackdrop_.available();
                if (immersiveBackdropPrepared) {
                    if (!attachment_.embedded() || detachFromTaskbar())
                        initializeBackdropForCurrentViewMode();
                    else
                        backgroundBlurSupported_ = false;
                }
                if (isAppBarView()) {
                    // Explorer 重启后 Shell 的 AppBar 注册表已丢失，本地标记不再可信。
                    appBar_.forget();
                    cancelTaskbarAttachRetry();
                    if (isSessionVisible() && !isStoppedMode())
                        registerAppBar();
                } else if (isFloatingView()) {
                    // 悬浮窗口是顶层窗口，Explorer 重启不影响它，只需按新任务栏刷新 Z 序。
                    cancelTaskbarAttachRetry();
                } else {
                    attachment_.reset();
                    if (!attachToTaskbar(hwnd))
                        scheduleTaskbarAttachRetry();
                    else
                        cancelTaskbarAttachRetry();
                }
                if (!immersiveBackdropPrepared)
                    initializeBackdropForCurrentViewMode();
                adjustPosition();
                reconcileWindowVisibility();
                requestFrameAndFlush();
            } else {
                attachment_.reset();
                if (!isDetachedView())
                    scheduleTaskbarAttachRetry();
            }
            return;
        }
        // 旧窗口未收到 WM_DESTROY 时也要停止旧探测，避免迟到结果进入新窗口。
        stopProbe();
        dockBackdrop_.reset();
        runtime_log::removeTaskbarFrameRate(reinterpret_cast<uintptr_t>(hwnd));
        hwnd = nullptr;
        hoverTip_.reset();
        pressedCoverSource_.clear();
        resetImmersivePresence();
        attachment_.reset();
        floatingZOrderCooldownUntilMs_ = 0;
        floating_.resetRuntime();
        // Explorer 强制退出时旧窗口可能没有走 WM_DESTROY，Shell 侧与本地的
        // AppBar 注册状态都必须按已失效处理，避免重建窗口跳过 ABM_NEW。
        appBar_.forget();
        // 旧窗口被系统侧销毁时不一定投递 WM_DESTROY（Explorer 被强杀），
        // timerRunning_ 可能残留为 true，但定时器已随旧窗口消失；重建时同样
        // 等待新任务栏的首个探测结果，避免按旧矩形先显示一帧。
        frameScheduler_.stop();
        timerRunning_ = false;
        timerMs_ = 0;
        renderState_.setVisibilitySuppressed(true);
        renderState_.setWindowPhase(RenderState::WindowPhase::Hidden);
        probeReady_ = false;
        placementProbe_.clearResult();
        dragAnchors_.clear();
        dragPreviewScroll_.reset();
        dragPreviewScrollTickMs_ = 0;
        dragPreviewScrollAnimating_ = false;
        drag_.end();
        refreshFrameTimer();
        drag_.clearPreview();
        publishedAnchorOptions_.clear();
        if (createWindow(inst, targetMonitorDeviceName_, viewMode_)) {
            if (isDetachedView()) {
                renderState_.setVisibilitySuppressed(false);
                setPlacementStatus(TaskbarPlacementStatus::Safe);
            }
            reconcileWindowVisibility();
            if (isWindowVisible())
                requestFrameAndFlush();
        }
    }

    void recreateClockFormats() {
        typesetter_.setFactory(renderer.dwrite());
        typesetter_.recreateClockFormats(
            fontFamily_, fontStyle_, fontWeight_,
            fitCompactFontSize(fluent::font_sizes::taskbar::clock,
                               (compactTaskbarHeight_ - 2.0f) * 0.56f,
                               DWRITE_FONT_WEIGHT_SEMI_BOLD),
            fitCompactFontSize(fluent::font_sizes::taskbar::date,
                               (compactTaskbarHeight_ - 2.0f) * 0.44f));
    }

    int taskbarCrossMarginPixels() const {
        const float taskbarHeight = dip(rcTaskbar_.bottom - rcTaskbar_.top);
        const float marginDip = !isVerticalTaskbar() && taskbarHeight >= kCompactTaskbarHeightDip
                                    ? kNativeTaskbarCrossMarginDip
                                    : kTaskbarCrossMarginDip;
        return std::max(2, (int)std::lround(marginDip * scale()));
    }

    float verticalResourceWidthDip() const {
        if (!isVerticalTaskbar())
            return 0.0f;
        const int taskbarCross = taskbarCrossPixels(rcTaskbar_, taskbarEdge_);
        if (taskbarCross > 0) {
            const int crossMargin = taskbarCrossMarginPixels();
            int crossPx = taskbarCross - crossMargin * 2;
            if (crossPx < 16)
                crossPx = taskbarCross;
            if (crossPx > 0)
                return dip(crossPx);
        }
        int width = 0;
        int height = 0;
        clientPixelSize(width, height);
        return width > 1 ? dip(width) : 0.0f;
    }

    bool ensureResourceFormat() {
        if (!renderer.dwrite())
            renderer.initialize();
        typesetter_.setFactory(renderer.dwrite());
        if (typesetter_.resources().fmtResource_)
            return true;
        const float requested = resourcePanel_.visibility().smallFont
                                    ? 12.0f
                                    : fluent::font_sizes::taskbar::resource;
        const float fitted = fitCompactFontSize(requested, compactTaskbarHeight_ - 2.0f);
        if (!typesetter_.ensureResourceFormat(fontFamily_, fontStyle_, fontWeight_, fitted))
            return false;
        const float verticalAvailable =
            ResourcePanel::verticalAvailableWidth(verticalResourceWidthDip());
        if (verticalAvailable > 0.0f) {
            const float needed = resourcePanel_.measureVerticalStackedWidth(
                renderer.dwrite(), typesetter_.resources().fmtResource_.Get());
            if (needed > verticalAvailable) {
                const float shrunk = std::clamp(
                    fitted * (verticalAvailable / needed),
                    fluent::font_sizes::taskbar::minimum, fitted);
                if (shrunk + 0.05f < fitted) {
                    typesetter_.resetResourceFormat();
                    if (!typesetter_.ensureResourceFormat(fontFamily_, fontStyle_, fontWeight_,
                                                          shrunk))
                        return false;
                }
            }
        }
        return true;
    }

    bool updateResourceColumnWidths() {
        return ensureResourceFormat() &&
               resourcePanel_.updateColumnWidths(renderer.dwrite(),
                                                 typesetter_.resources().fmtResource_.Get());
    }

    void recreateResourceFormat() {
        typesetter_.resetResourceFormat();
        if (updateResourceColumnWidths())
            requestInvalidation(RenderInvalidation::Layout);
    }

    float fitCompactFontSize(float requested, float budget,
                             DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL) {
        if (compactTaskbarHeight_ <= 0.0f)
            return requested;
        auto* dwrite = renderer.dwrite();
        if (!dwrite)
            return requested;
        IDWriteTextFormat* format = nullptr;
        if (FAILED(dwrite->CreateTextFormat(
                fontFamily_.c_str(), nullptr,
                dwriteWeightOf(shiftFontWeight(static_cast<int>(weight), fontWeight_)),
                dwriteStyleOf(fontStyle_), DWRITE_FONT_STRETCH_NORMAL, requested, L"zh-cn",
                &format)))
            return requested;
        fluent::applyUiFontFallback(format);
        IDWriteTextLayout* sample = nullptr;
        float fitted = requested;
        if (SUCCEEDED(dwrite->CreateTextLayout(L"永Ag", 3, format, 4096.0f, 4096.0f, &sample))) {
            DWRITE_TEXT_METRICS metrics{};
            if (SUCCEEDED(sample->GetMetrics(&metrics)) && metrics.height > 0.0f)
                fitted *= std::min(1.0f, std::max(1.0f, budget) / metrics.height);
            sample->Release();
        }
        format->Release();
        return fitted;
    }

    void syncCompactTaskbarLayout(int heightPixels) {
        const float height = dip(heightPixels);
        const float taskbarHeight = dip(rcTaskbar_.bottom - rcTaskbar_.top);
        const bool vertical = isVerticalTaskbar();
        const float compactHeight =
            !vertical && !isDetachedView() && taskbarHeight > 0.0f &&
                    taskbarHeight < kCompactTaskbarHeightDip && height > 0.0f
                ? height
                : 0.0f;
        resourcePanel_.setLayout(compactHeight > 0.0f, vertical);
        if (compactHeight == compactTaskbarHeight_)
            return;
        compactTaskbarHeight_ = compactHeight;
        publishOrientation();
        resetLyricTransition();
        clearSongTransitionLayers();
        releaseSpectrumEffectResources();
        recreateFormats();
        requestInvalidation(
            toMask(RenderInvalidation::Text) | toMask(RenderInvalidation::SongInfo) |
            toMask(RenderInvalidation::Layout) | toMask(RenderInvalidation::Geometry) |
            toMask(RenderInvalidation::Cover));
    }

    void recreateFormats() {
        if (updateDepth_ != 0) {
            formatsPending_ = true;
            return;
        }
        recreateResourceFormat();
        IDWriteFactory* dwrite = renderer.dwrite();
        if (!dwrite)
            return;
        recreateClockFormats();
        const float lyricPad = lyricGlow_ ? 6.0f : lyricOutline_ ? 4.0f : 2.0f;
        const float lyricScale = floating_.lyricFontScale(isFloatingView());
        const float secondaryScale = floating_.secondaryFontScale(isFloatingView());
        LyricFontSizes sizes;
        sizes.title = fitCompactFontSize(fluent::font_sizes::taskbar::base * 1.05f,
                                         (compactTaskbarHeight_ - 6.0f) * 1.05f / 1.97f,
                                         DWRITE_FONT_WEIGHT_SEMI_BOLD);
        sizes.artist = fitCompactFontSize(fluent::font_sizes::taskbar::base * 0.92f,
                                          (compactTaskbarHeight_ - 6.0f) * 0.92f / 1.97f);
        sizes.lyric =
            fitCompactFontSize(fontSize_ * fluent::font_sizes::taskbar::mainScale * lyricScale,
                               compactTaskbarHeight_ - lyricPad);
        sizes.next =
            fontSize_ * fluent::font_sizes::taskbar::previewScale * lyricScale * secondaryScale;
        sizes.secondary = fontSize_ * kSecondaryLyricScale * lyricScale * secondaryScale;
        typesetter_.setFactory(dwrite);
        typesetter_.recreateLyricFormats(fontFamily_, fontStyle_, fontWeight_, sizes);
        lyricReferenceHeight_ = lyricLineHeight(sizes.lyric);
        panelRows_.invalidate();
        requestInvalidation(RenderInvalidation::Text);
        requestInvalidation(RenderInvalidation::SongInfo);
    }

    void changeFont(float delta) {
        setFont(fontFamily_, fontSize_ + delta, fontStyle_, fontWeight_);
    }

    // 透明歌词条第二行放大后，歌词条按放大前后的行高差增高，只按开启的第二行类型与字号计算。
    // 歌词面板高度按「显示行数 × 含辅助歌词的行高」计算，开关翻译/罗马音不改变面板高度；
    // 实际排布按各行高度紧凑排列，没有辅助歌词时可见行数随之增多。
    // 返回测量结果是否变化，调用方负责重新定位。
    bool syncFloatingTextMetrics() {
        bool panelChanged = false;
        if (isFloatingPanel()) {
            const float lyricScale = floating_.lyricFontScale(true);
            const float pitch =
                lyricLineHeight(fontSize_ * fluent::font_sizes::taskbar::mainScale * lyricScale) +
                taskbar_detail::LyricPanelRenderer::kSecondaryGapDip +
                lyricLineHeight(fontSize_ * kSecondaryLyricScale * lyricScale) +
                FloatingController::kPanelRowGapDip;
            panelChanged = floating_.setPanelRowPitchDip(pitch);
        }
        const float secondaryScale = floating_.secondaryFontScale(isFloatingView());
        const bool secondary = translationEnabled_ || romanizationEnabled_;
        float extra = 0.0f;
        if (secondaryScale > 1.0f && (secondary || doubleLineLyricsEnabled_)) {
            const float ratio =
                doubleLineLyricsEnabled_ ? fluent::font_sizes::taskbar::previewScale
                                         : kSecondaryLyricScale;
            const float baseSize = fontSize_ * ratio * floating_.lyricFontScale(isFloatingView());
            extra = lyricLineHeight(baseSize) * (secondaryScale - 1.0f);
        }
        const bool barChanged = floating_.setBarSecondaryExtraDip(extra);
        return barChanged || panelChanged;
    }

    float lyricLineHeight(float size) const {
        if (size <= 0.0f)
            return 0.0f;
        // 外观可能早于设备资源到达；此时取共享 DWrite 工厂测量，不提前创建绘制设备。
        Microsoft::WRL::ComPtr<IDWriteFactory> dwrite = renderer.dwrite();
        if (!dwrite &&
            FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown**>(dwrite.GetAddressOf()))))
            return 0.0f;
        Microsoft::WRL::ComPtr<IDWriteTextFormat> format;
        if (FAILED(dwrite->CreateTextFormat(fontFamily_.c_str(), nullptr, dwriteWeightOf(fontWeight_),
                                            dwriteStyleOf(fontStyle_), DWRITE_FONT_STRETCH_NORMAL,
                                            size, L"zh-cn", format.GetAddressOf())))
            return 0.0f;
        fluent::applyUiFontFallback(format.Get());
        Microsoft::WRL::ComPtr<IDWriteTextLayout> sample;
        if (FAILED(dwrite->CreateTextLayout(L"永Ag", 3, format.Get(), 4096.0f, 4096.0f,
                                            sample.GetAddressOf())))
            return 0.0f;
        DWRITE_TEXT_METRICS metrics{};
        return SUCCEEDED(sample->GetMetrics(&metrics)) ? metrics.height : 0.0f;
    }

    float lyricPreviewScale() const {
        return kLyricPreviewScale * floating_.secondaryFontScale(isFloatingView());
    }

    // 翻译/罗马音的文字画刷：未自定义颜色时沿用主题弱化色。
    ID2D1Brush* secondaryTextBrush() const {
        if (lyricSecondaryCustom_ && brushLyricSecondary_.Get())
            return brushLyricSecondary_.Get();
        return brushDim_.Get();
    }

    // 透明歌词条开启第二行字体效果时，翻译/罗马音与双行第二行沿用主行的光晕或描边画刷。
    ID2D1Brush* secondLineEffect(ID2D1Brush* mainEffect) const {
        return floating_.secondaryEffects(isFloatingView()) ? mainEffect : nullptr;
    }

    LyricFontSizeContext fontSizeContext() const {
        LyricFontSizeContext context;
        context.minSize = fluent::font_sizes::taskbar::minimum;
        context.maxSize = fluent::font_sizes::taskbar::maximum;
        RECT client{};
        if (!hwnd || !GetClientRect(hwnd, &client))
            return context;
        const bool vertical = isVerticalTaskbar();
        const float crossAxis =
            static_cast<float>(vertical ? client.right - client.left : client.bottom - client.top) /
            scale();
        const float effectPad = lyricGlow_ ? 4.8f : lyricOutline_ ? 2.4f : 0.0f;
        context.availableDip = std::max(0.0f, crossAxis - 4.0f - effectPad);
        context.mainScale = fluent::font_sizes::taskbar::mainScale;
        if (compactTaskbarHeight_ > 0.0f && typesetter_.resources().fmtLyric_.Get() &&
            fontSize_ > 0.0f)
            context.mainScale = typesetter_.resources().fmtLyric_->GetFontSize() / fontSize_;
        if (!vertical && songInfoAboveActive()) {
            // 歌曲信息行使用固定字号，只按其实际行高占用歌词上方的空间。
            context.gapDip = titleHeight_ + taskbar_detail::kSongInfoLineGap;
        } else if (!vertical && compactTaskbarHeight_ <= 0.0f && doubleLineLyricsEnabled_) {
            context.extraScale = fluent::font_sizes::taskbar::previewScale;
            context.gapDip = kLyricPreviewGap;
        } else if (!vertical && compactTaskbarHeight_ <= 0.0f &&
                   (translationEnabled_ || romanizationEnabled_)) {
            context.extraScale = kSecondaryLyricScale;
            context.gapDip = 1.0f;
        }
        if (isFloatingBar()) {
            const float barLyricScale = floating_.lyricFontScale(isFloatingView());
            context.mainScale *= barLyricScale;
            context.extraScale *= barLyricScale * floating_.secondaryFontScale(isFloatingView());
        }
        context.star = lyricStarEnabled(lyricEffectLayoutLine_);
        return context;
    }

    void setResourceLaunchTarget(bool enabled, const std::wstring& appPath) {
        resourceLaunchEnabled_ = enabled;
        resourceLaunchApp_ = appPath;
        lastResourceClickTime_ = 0;
    }

    void setEmbeddedWidthPolicy(bool autoWidth, int maxWidthDip) {
        const int clamped = clampEmbeddedMaxWidth(maxWidthDip);
        if (embeddedAutoWidth_ == autoWidth && embeddedMaxWidthDip_ == clamped)
            return;
        embeddedAutoWidth_ = autoWidth;
        embeddedMaxWidthDip_ = clamped;
        adjustPosition();
        requestInvalidation(RenderInvalidation::Layout);
        requestFrameAndFlush();
    }

    void setFont(const std::wstring& family, float size, LyricFontStyle style, int weight) {
        fontFamily_ = family;
        fontSize_ = std::clamp(size, fluent::font_sizes::taskbar::minimum,
                             fluent::font_sizes::taskbar::maximum);
        fontStyle_ = style;
        fontWeight_ = clampFontWeight(weight);
        recreateFormats();
        const bool floatingHeightChanged = syncFloatingTextMetrics() && isFloatingView();
        requestInvalidation(RenderInvalidation::Layout);
        if (hwnd && (isAppBarView() || embeddedResourceVisible() ||
                     pinnedInlineControlsConfigured() || floatingHeightChanged))
            adjustPosition();
        requestFrameAndFlush();
    }

    void releaseDeviceResources() {
        floatingRenderer_.discardDeviceResources();
        panelRows_.discardDeviceResources();
        albumGlow_.discardDeviceResources();
        lyricEffectsRenderer_.discardDeviceResources();
        spectrum_.discardDeviceResources();
        cancelSceneWindowResize();
        typesetter_.discardDeviceResources();
        brushBg_.Reset();
        brushHover_.Reset();
        brushText_.Reset();
        brushDim_.Reset();
        brushBtn_.Reset();
        brushBtnDisabled_.Reset();
        brushLyric_.Reset();
        brushLyricDim_.Reset();
        brushLyricGlow_.Reset();
        brushLyricOutline_.Reset();
        brushLyricSecondary_.Reset();
        vinylRenderer_.releaseResources();
        coverEffectRenderer_.releaseResources();
        brushProgressBg_.Reset();
        brushBackground_.Reset();
        brushIdleWarm_.Reset();
        brushIdleCool_.Reset();
        brushIdleAccent_.Reset();
        dockPet_.discardDeviceResources();
        dragPreviewStroke_.Reset();
        dragPreviewLayout_.Reset();
        cover_.discardDeviceResources();
        lyricTextRenderer_.discardDeviceResources();
        karaoke_.clearGeometry();
        coverClip_.Reset();
        coverLayer_.Reset();
        songInfoDividerBrush_.Reset();
        media_control::release(controlGeometry);
        if (platformIconBmp.Get()) {
            platformIconBmp.Reset();
        }
        drawTargetOverride_ = nullptr;
        renderState_.setDeviceResourcePhase(RenderState::DeviceResourcePhase::Uninitialized);
        songContentTransition_.reset();
        songOverlay_.discard();
        songRootAnimationInstalled_ = false;
        clearLyricDCompState();
        requestInvalidation(
            toMask(RenderInvalidation::Text) | toMask(RenderInvalidation::SongInfo) |
            toMask(RenderInvalidation::Geometry) | toMask(RenderInvalidation::Layout) |
            toMask(RenderInvalidation::Cover) | toMask(RenderInvalidation::PlatformIcon));
    }

    void discardDeviceResources() {
        releaseDeviceResources();
        renderer.discard();
        deviceGeneration_ = 0;
    }

    // 后端切换后主动换代：释放旧设备并重绘，并通知媒体卡片与附着浮窗重置设备。
    void resetRenderDevice() {
        discardDeviceResources();
        volumePopup_.resetRenderDevice();
        progressPopup_.resetRenderDevice();
        petBubble_.resetRenderDevice();
        requestInvalidation(RenderInvalidation::Paint);
        requestFrameAndFlush();
        mediaPopup.resetRenderDevice();
    }

    bool bindRenderer(int width, int height) {
        if (!renderer.bind(hwnd, width, height, nullptr, targetMonitor_))
            return false;
        if (deviceGeneration_ != renderer.deviceGeneration()) {
            // 其他窗口也可能使共享设备失效，不能只依赖本窗口的 Present 失败路径。
            if (deviceGeneration_ != 0)
                releaseDeviceResources();
            deviceGeneration_ = renderer.deviceGeneration();
            publishDiagnosticsSnapshot();
            if (viewMode_ == TaskbarViewMode::Immersive || isFloatingView()) {
                const ULONGLONG now = GetTickCount64();
                const float opacity = immersivePresenceOpacity(now);
                renderer.setRootOpacity(opacity);
                if (presence_.startMs() != 0 && (presence_.phase() == ImmersivePresence::Hiding ||
                                                 presence_.phase() == ImmersivePresence::Showing)) {
                    const bool hiding = presence_.phase() == ImmersivePresence::Hiding;
                    const UINT duration = hiding ? kImmersiveHideMs : kImmersiveShowMs;
                    const ULONGLONG elapsed = now - presence_.startMs();
                    if (elapsed < duration)
                        renderer.animateRoot(0.0f, 0.0f, 0.0f, 0.0f, opacity, hiding ? 0.0f : 1.0f,
                                             static_cast<float>(duration - elapsed) / 1000.0f);
                }
            }
        }
        renderer.setDpi(dpi_);
        createDeviceResources();
        return renderState_.deviceResourcePhase() == RenderState::DeviceResourcePhase::Ready;
    }

    void refreshTheme() {
        app_icon::applyTaskbarIcon(hwnd);
        updateBackdropSolidColor();
        syncEffectiveTheme();
        sampleUnderlyingBackdrop(true);
        // 媒体卡片属于普通悬浮窗，使用 Window 主题，而不是任务栏主题。
        mediaPopup.refreshTheme();
        if (isWindowVisible())
            requestFrameAndFlush();
    }

    void releaseAll() {
        discardDeviceResources();
        renderer.releaseAll();
    }

    // ---------- 避让探测工作线程 ----------

    // 正常每 3 秒探测一次：TrafficMonitor、酷狗窗口矩形 + UIA 任务栏按钮矩形；
    // 空间不足隐藏时缩短到 1 秒，尽快发现可恢复空间。UIA 属性查询由 explorer
    // 的 UI 线程执行，不能跟随歌词帧率高频调用。
    // 每次循环都重新发布结果（即使没变化），变化比较在 UI 线程拾取时做

    void startProbe() {
        if (displaySuspended_)
            return;
        placementProbe_.start();
    }

    void stopProbe() { placementProbe_.stop(); }

    // UI 线程慢速分支：拾取探测结果，与缓存比较有变化才更新。返回是否有变化
    bool pickProbeResult() {
        auto p = placementProbe_.take();
        if (!p)
            return false;
        const bool firstProbe = !probeReady_;
        probeReady_ = true;
        bool changed = !EqualRect(&p->rcTm, &rcTrafficMonitor_);
        if (!changed) {
            if (p->buttons.size() != uiaButtons_.size()) {
                changed = true;
            } else {
                for (size_t i = 0; i < p->buttons.size(); ++i) {
                    if (!EqualRect(&p->buttons[i], &uiaButtons_[i])) {
                        changed = true;
                        break;
                    }
                }
            }
        }
        if (!changed) {
            if (p->kugouWindows.size() != kugouTaskbarWindows_.size()) {
                changed = true;
            } else {
                for (size_t i = 0; i < p->kugouWindows.size(); ++i) {
                    if (!EqualRect(&p->kugouWindows[i], &kugouTaskbarWindows_[i])) {
                        changed = true;
                        break;
                    }
                }
            }
        }
        if (changed) {
            rcTrafficMonitor_ = p->rcTm;
            uiaButtons_ = std::move(p->buttons);
            kugouTaskbarWindows_ = std::move(p->kugouWindows);
        }
        return changed || firstProbe;
    }

    // ---------- 封面解码 ----------

    void decodeCover() {
        cover_.decode(renderer.renderTarget(), media.thumbnail.get(), dpi_,
                      std::max(1u, static_cast<UINT>(std::ceil(coverSize() * scale()))));
    }

    // 封面模糊链：GaussianBlur → Scale 铺满全窗。效果与设备同生命周期，
    // 封面更换或设备重建后经 coverBlurInput_ 惰性重绑；窗口尺寸每帧可能变化，
    // Scale 参数便宜，直接按帧写入
    ID2D1Effect* ensureCoverBlurChain(float w, float h) {
        return cover_.blurred(renderer.renderTarget(), w, h);
    }

    void decodePlatformIcon() {
        if (platformIconBmp.Get()) {
            platformIconBmp.Reset();
        }
        if (!albumCoverVisible_ || !platformIconVisible_ || media.sourceAppUserModelId.empty())
            return;

        std::vector<BYTE> pixels;
        UINT width = 0;
        UINT height = 0;
        if (!platform_icon::readSourceIconPixels(media.sourceAppUserModelId, pixels, width, height))
            return;

        auto* rt = renderer.renderTarget();
        if (!rt)
            return;
        D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            static_cast<float>(dpi_), static_cast<float>(dpi_));
        ID2D1Bitmap1* decoded = nullptr;
        rt->CreateBitmap(D2D1::SizeU(width, height), pixels.data(), width * 4, &props, &decoded);
        platformIconBmp.Attach(decoded);
    }

    int displayLyricLine() const {
        if (scene_ == DisplayScene::NoPlayback || scene_ == DisplayScene::Idle ||
            scene_ == DisplayScene::Searching || scene_ == DisplayScene::Message)
            return -1;
        if (currentLine >= 0 && (size_t)currentLine < lines.size())
            return currentLine;
        // 支持前奏文案的来源在首句未开始时使用歌曲信息。
        const SmtcPlayerType sourcePlayer =
            player_source::resolvePlayerType(media.sourceAppUserModelId);
        if (player_source::showsTrackInfoBeforeLyrics(sourcePlayer))
            return -1;
        return lines.empty() ? -1 : 0;
    }

    std::wstring_view selectedSecondary(const LyricLine& line) const {
        if (compactTaskbarHeight_ > 0.0f)
            return {};
        if (translationEnabled_)
            return line.translation;
        if (romanizationEnabled_)
            return line.romanization;
        return {};
    }

    bool selectedSecondaryFromAi(const LyricLine& line) const {
        if (compactTaskbarHeight_ > 0.0f)
            return false;
        if (translationEnabled_)
            return line.translationAi;
        if (romanizationEnabled_)
            return line.romanizationAi;
        return false;
    }

    bool useDoubleLineLyricsForLine(int lineIndex) const {
        return compactTaskbarHeight_ <= 0.0f && doubleLineLyricsEnabled_ &&
               !songInfoAboveActive() && lineIndex >= 0 &&
               static_cast<size_t>(lineIndex) < lines.size() &&
               selectedSecondary(lines[static_cast<size_t>(lineIndex)]).empty();
    }

    bool useDoubleLineLyrics() const {
        if (isLyricTransitionActive() && typesetter_.resources().lyricLayout_.Get())
            return lyricLayoutDoubleLine_;
        return useDoubleLineLyricsForLine(displayLyricLine());
    }

    // ---------- 行过渡状态 ----------

    void releaseOutgoingLyricLayouts() {
        outgoingLyricEffectLine_ = -1;
        typesetter_.releaseOutgoing();
        outgoingLyricWidth_ = 0.0f;
        outgoingLyricHeight_ = 0.0f;
        outgoingVerticalLyricWidth_ = 0.0f;
        outgoingVerticalLyricHeight_ = 0.0f;
        outgoingVerticalLyricRotated_ = false;
        outgoingVerticalLyricColumns_ = {};
        outgoingSecondaryWidth_ = 0.0f;
        outgoingSecondaryHeight_ = 0.0f;
        outgoingLyricBlockHeight_ = 0.0f;
        outgoingLyricScrollOffset_ = 0.0f;
        outgoingLyricDualCopy_ = false;
        outgoingSecondaryScrollOffset_ = 0.0f;
        outgoingSecondaryDualCopy_ = false;
        outgoingNextLyricWidth_ = 0.0f;
        outgoingNextLyricHeight_ = 0.0f;
    }

    // 丢弃当前行过渡：清空待启动/进行中状态并释放旧布局，下一次排版直接提交最终行。
    void resetLyricTransition() {
        if (sceneTransition_.resizeFollowsContent()) {
            cancelSceneWindowResize();
            requestInvalidation(RenderInvalidation::Layout);
        }
        clearLyricTransitionPhase();
        transition_.setKind(LyricTransitionKind::None);
        sceneTransition_.resetContent();
        transition_.setOutgoingDoubleLine(false);
        transition_.setHideOutgoing(false);
        transition_.setStartMs(0);
        transition_.setRevision(0);
        transition_.clearTarget();
        transition_.clearPending();
        requestLyricDCompEnd();
        releaseOutgoingLyricLayouts();
        karaoke_.cancelEntry();
    }

    // 行目标变化统一入口：动画进行中只记录最新目标（不重启当前动画），
    // 待启动的过渡直接改打最新目标，空闲时发起新过渡；不允许动画时立即提交最终状态。
    void onLyricLineTargetChanged(int newLine, int64_t actualPositionMs, uint64_t revision,
                                  bool allowAnimate) {
        const int previous = currentLine;
        const bool leavingInterlude = interludeWasActive_ || currentInterludeState().active;
        const SmtcPlayerType sourcePlayer =
            previous == -1 && newLine == 0
                ? player_source::resolvePlayerType(media.sourceAppUserModelId)
                : SmtcPlayerType::Unknown;
        const bool fromPrelude = !leavingInterlude &&
                                 player_source::showsTrackInfoBeforeLyrics(sourcePlayer) &&
                                 scene_ == DisplayScene::Lyrics && media.playing &&
                                 !statusText.empty() && lastLyric_ == statusText &&
                                 typesetter_.resources().lyricLayout_.Get();
        currentLine = newLine;
        // 歌词面板由自身的滚动时间轴表现换行，仅在长前奏首句入场时复用渐显过渡；
        // 离开长前奏/长间奏时通过 hideOutgoing 隐藏早已淡出的旧行，只保留新行自然渐显
        // （双行模式下由第二行预览平滑上移接班）。
        const bool animateTarget =
            allowAnimate && clientAnimations_ &&
            (!isFloatingPanel() || (leavingInterlude && previous == -1 && newLine == 0));
        const auto decision = transition_.request(previous, newLine, actualPositionMs, revision,
                                                  animateTarget, fromPrelude, leavingInterlude);
        if (leavingInterlude)
            interludeWasActive_ = currentInterludeState().active;
        if (decision == LyricTransition::Decision::Reset)
            resetLyricTransition();
        if (decision != LyricTransition::Decision::Queued)
            requestInvalidation(RenderInvalidation::Text);
    }

    // 行过渡收尾：先冻结动画再交换状态。释放旧布局、消费动画期间记录的最新目标；
    // 自然转场中的新行保留逐字追赶过程，避免收尾时又跳到真实位置。
    void finalizeLyricTransition(ULONGLONG now) {
        const bool sceneTransition = transition_.kind() == LyricTransitionKind::Scene;
        const bool sceneNeedsRelayout = sceneTransition_.needsRelayout();
        requestLyricDCompEnd();
        releaseOutgoingLyricLayouts();
        clearLyricTransitionPhase();
        transition_.setStartMs(0);

        if (sceneTransition) {
            // 类别转场不消费歌词行的 pendingTarget；场景稳定后用最新完整帧
            // 再做一次排版，避免把转场期间收到的歌词行状态写回旧布局。
            transition_.setKind(LyricTransitionKind::None);
            sceneTransition_.resetContent();
            transition_.setOutgoingDoubleLine(false);
            transition_.setHideOutgoing(false);
            transition_.clearTarget();
            transition_.clearPending();
            transition_.setRevision(0);
            if (sceneNeedsRelayout)
                requestInvalidation(RenderInvalidation::Text);
            return;
        }

        if (transition_.advancePending(frameRevision_)) {
            // 动画期间收到了更新的目标行：当前布局仍是旧目标，以它为旧行立即
            // 发起向最新目标的过渡，不经过稳定的中间帧。
            requestInvalidation(RenderInvalidation::Text);
            // 布局尚未对应新行：解绑逐字平滑状态，排版完成后直接对齐真实目标。
            karaoke_.retarget(now);
            return;
        }
        transition_.clearTarget();
        transition_.setRevision(0);

        karaoke_.finishTransition(currentLine, typesetter_.resources().lyricLayout_.Get(),
                                  positionMs_, karaokeLine() != nullptr, now);
        clearLyricTransitionPhase();
        transition_.setKind(LyricTransitionKind::None);
        sceneTransition_.resetContent();
        transition_.setOutgoingDoubleLine(false);
        transition_.setHideOutgoing(false);
    }

    // ---------- 排版 ----------

    // 把一行歌词拆成逐字换行的布局。中文和符号按 Unicode 码点处理，
    // 常见括号转换为竖排字形；避免 UTF-16 代理项被拆开后出现半个字符。
    // 纯拉丁文本走整句旋转布局。


    void buildTextLayouts(float leftW, float rightW) {
        // 文本布局以超宽无换行创建，度量与区域宽度无关，leftW/rightW 仅保留签名兼容
        (void)leftW;
        (void)rightW;
        IDWriteFactory* dwrite = renderer.dwrite();
        if (!dwrite || !typesetter_.resources().fmtTitle_.Get() ||
            !typesetter_.resources().fmtArtist_.Get() || !typesetter_.resources().fmtLyric_.Get())
            return;

        // 歌曲信息（标题/歌手）独立重建：换行只走下面的歌词分支，
        // 歌曲信息变化也不触碰歌词布局与行过渡状态
        if (isInvalidated(RenderInvalidation::SongInfo)) {
            typesetter_.setFactory(dwrite);
            const bool singleLine = songInfoAboveActive();
            float columnWidth = 0.0f;
            if (isVerticalTaskbar() && singleLine) {
                int width = 0, height = 0;
                clientPixelSize(width, height);
                columnWidth = verticalSongInfoColumns(dip(width)).infoWidth;
            } else if (isVerticalTaskbar()) {
                columnWidth =
                    std::max(1.0f, (dip(lastPxW_) - taskbar_detail::kSongInfoLineGap) * 0.5f);
            }
            const std::wstring subtitle = songInfoSubtitle();
            const auto metrics = typesetter_.buildSongInfo(media.title, subtitle, songInfoVisible_,
                                                           columnWidth, singleLine);
            titleWidth_ = metrics.titleWidth;
            titleHeight_ = metrics.titleHeight;
            artistWidth_ = metrics.artistWidth;
            artistHeight_ = metrics.artistHeight;
            const bool titleChanged = media.title != lastTitle_;
            const bool artistChanged = subtitle != lastArtist_;
            if (titleChanged) {
                scroll_.resetTitle();
                lastTitle_ = media.title;
            }
            if (artistChanged) {
                // 歌词上方模式的合成行沿用歌名的滚动偏移，副标题变化时一并从头开始。
                if (singleLine)
                    scroll_.resetTitle();
                scroll_.resetArtist();
                lastArtist_ = subtitle;
            }
            if (titleChanged || artistChanged)
                scroll_.resetClock();
        }
        if (!isInvalidated(RenderInvalidation::Text))
            return;
        lyricTextRenderer_.invalidate(); // 布局指针重建，离屏缓存全部失效
        clearLyricEffectGeometry();
        karaoke_.clearGeometry();

        const bool doubleLineLyrics = useDoubleLineLyricsForLine(displayLyricLine());
        // 准备阶段：先把当前布局移交为旧行，目标行布局构建完成后才记录动画起点，
        // 避免“新布局已替换但动画初始位置还没准备好”导致的文字瞬移。
        bool preparedTransition = false;
        if (isLyricTransitionPending() &&
            (typesetter_.resources().lyricLayout_.Get() || transition_.hideOutgoing())) {
            if (typesetter_.resources().lyricLayout_.Get()) {
                // 保留旧行离场前的滚动位置。新布局后面会把 scroll_.lyric() 重置为 0，
                // 不能让旧的超长歌词因此在转场第一帧跳回开头。
                const float outgoingLyricOffset = scroll_.lyric();
                const bool outgoingLyricDualCopy = scroll_.lyricDualCopy();
                const float outgoingSecondaryOffset = scroll_.secondary();
                const bool outgoingSecondaryDualCopy = scroll_.secondaryDualCopy();
                const bool outgoingDoubleLine = lyricLayoutDoubleLine_;
                typesetter_.retainCurrentForTransition(outgoingDoubleLine);
                outgoingLyricEffectLine_ = lyricEffectLayoutLine_;
                outgoingLyricWidth_ = lyricWidth_;
                outgoingLyricHeight_ = lyricHeight_;
                outgoingVerticalLyricWidth_ = verticalLyricWidth_;
                outgoingVerticalLyricHeight_ = verticalLyricHeight_;
                outgoingVerticalLyricRotated_ = verticalLyricRotated_;
                outgoingVerticalLyricColumns_ = verticalLyricColumns_;
                outgoingLyricScrollOffset_ = outgoingLyricOffset;
                outgoingLyricDualCopy_ = outgoingLyricDualCopy;
                transition_.setOutgoingDoubleLine(outgoingDoubleLine);
                outgoingSecondaryWidth_ = outgoingDoubleLine ? 0.0f : secondaryWidth_;
                outgoingSecondaryHeight_ = outgoingDoubleLine ? 0.0f : secondaryHeight_;
                outgoingNextLyricWidth_ = outgoingDoubleLine ? nextLyricWidth_ : 0.0f;
                outgoingNextLyricHeight_ = outgoingDoubleLine ? nextLyricHeight_ : 0.0f;
                if (!outgoingDoubleLine) {
                    outgoingSecondaryScrollOffset_ = outgoingSecondaryOffset;
                    outgoingSecondaryDualCopy_ = outgoingSecondaryDualCopy;
                }
                const float outgoingPreviewH =
                    outgoingDoubleLine ? typesetter_.resources().outgoingNextLyricLayout_.Get()
                                             ? kLyricPreviewGap + outgoingNextLyricHeight_
                                             : 0.0f
                    : typesetter_.resources().outgoingSecondaryLayout_.Get()
                        ? 1.0f + outgoingSecondaryHeight_
                        : 0.0f;
                outgoingLyricBlockHeight_ = outgoingLyricHeight_ + outgoingPreviewH;
            } else {
                releaseOutgoingLyricLayouts();
                transition_.setOutgoingDoubleLine(false);
                typesetter_.clearCurrentContent();
            }
            preparedTransition = true;
        } else {
            resetLyricTransition();
            typesetter_.clearCurrentContent();
        }
        // 排版已接管待启动转场；成功构建目标布局后会转换为 Running。

        typesetter_.clearNextContent();
        nextLyricWidth_ = 0.0f;
        nextLyricHeight_ = 0.0f;

        int displayLine = displayLyricLine();
        const int previousDisplayLine = lyricEffectLayoutLine_;
        const float previousVerticalSecondaryHeight = verticalLyricColumns_.secondaryHeight;
        lyricEffectLayoutLine_ = displayLine;
        // 歌词上方模式由歌曲信息占用第二行（竖向为旁边一列），暂不显示翻译与罗马音。
        const bool songInfoAbove = songInfoAboveActive();
        std::wstring lyric;
        std::wstring secondary;
        bool secondaryAiMarker = false;
        if (displayLine >= 0) {
            lyric = lines[(size_t)displayLine].text;
            if (!songInfoAbove) {
                secondary = selectedSecondary(lines[(size_t)displayLine]);
                secondaryAiMarker = selectedSecondaryFromAi(lines[(size_t)displayLine]);
            }
        } else {
            lyric = statusText;
        }
        LyricTextInput input;
        input.lyric = lyric;
        input.secondary = secondary;
        input.secondaryAiMarker = secondaryAiMarker;
        input.doubleLine = doubleLineLyrics;
        input.vertical = isVerticalTaskbar();
        taskbar_detail::VerticalSongInfoColumns verticalInfo;
        if (input.vertical) {
            // 竖排整行跑马灯向上滚动，与阅读方向一致；逐字行改为跟随演唱进度向上回收，
            // 偏移含义不同，仍走原有路径。
            const bool karaokeDisplayLine =
                displayLine >= 0 && !isMinimalMode() &&
                !lines[static_cast<size_t>(displayLine)].chars.empty();
            input.verticalPrimaryScrollUp = !karaokeDisplayLine;
            int width = 0, height = 0;
            clientPixelSize(width, height);
            input.verticalWidth = dip(width);
            if (verticalSongInfoColumnShown(scene_)) {
                verticalInfo = verticalSongInfoColumns(input.verticalWidth);
                if (verticalInfo.active())
                    input.verticalWidth = verticalInfo.lyricWidth;
            }
            if (verticalLyricColumns_.hasSecondary() &&
                std::abs(verticalLyricColumns_.primaryX + verticalLyricColumns_.primaryWidth +
                             verticalLyricColumns_.secondaryX - input.verticalWidth) < 0.5f)
                input.preferredVerticalSecondaryWidth = verticalLyricColumns_.secondaryWidth;
            input.verticalPrimaryEffectPadding = lyricGlow_ ? 4.8f : lyricOutline_ ? 2.4f : 0.0f;
        }
        if (doubleLineLyrics && displayLine >= 0 &&
            static_cast<size_t>(displayLine + 1) < lines.size())
            input.next = lines[static_cast<size_t>(displayLine + 1)].text;
        typesetter_.setFactory(dwrite);
        const auto metrics = typesetter_.buildContent(input);
        lyricWidth_ = metrics.width;
        lyricHeight_ = metrics.height;
        verticalLyricWidth_ = metrics.verticalWidth;
        verticalLyricHeight_ = metrics.verticalHeight;
        verticalLyricRotated_ = metrics.verticalRotated;
        verticalLyricColumns_ = metrics.verticalColumns;
        if (verticalInfo.active())
            verticalLyricColumns_.primaryX += verticalInfo.lyricX;
        secondaryWidth_ = metrics.secondaryWidth;
        secondaryHeight_ = metrics.secondaryHeight;
        nextLyricWidth_ = metrics.nextWidth;
        nextLyricHeight_ = metrics.nextHeight;
        if (isMinimalMode()) {
            // 极简只改变显示策略；歌词行和逐字时间轴仍由上游完整读取，
            // 这里只不创建供逐字绘制使用的几何缓存。
            karaoke_.clearGeometry();
        } else {
            karaoke_.build(lines, displayLine, typesetter_.resources().lyricLayout_.Get());
        }
        lyricLayoutDoubleLine_ = doubleLineLyrics;
        if (preparedTransition) {
            if (typesetter_.resources().lyricLayout_.Get()) {
                // 目标布局就绪后才启动动画计时：准备布局的这一帧不消耗过渡时长。
                const auto startMs = monotonicNowMs();
                transition_.setStartMs(startMs);
                if (transition_.kind() == LyricTransitionKind::Scene)
                    sceneTransition_.synchronizeResizeStart(startMs);
                setLyricTransitionActive();
                transition_.setRevision(frameRevision_);
            } else {
                // 目标行没有可绘制布局：放弃过渡，直接回到稳定状态。
                resetLyricTransition();
            }
        }
        const float extent =
            isVerticalTaskbar() && verticalLyricHeight_ > 0.0f ? verticalLyricHeight_ : lyricWidth_;
        scroll_.setLineTiming(lines, currentLine, extent,
                              isVerticalTaskbar() ? kVerticalLyricGap : kTextPadding * 2.0f);
        const bool lineSwitched = preparedTransition || displayLine != previousDisplayLine;
        const bool lyricChanged = lyric != lastLyric_ || lineSwitched;
        const bool verticalSecondaryChanged =
            input.vertical && (lineSwitched ||
                               previousVerticalSecondaryHeight !=
                                   verticalLyricColumns_.secondaryHeight);
        const bool secondaryChanged =
            secondary != lastSecondary_ || lineSwitched || verticalSecondaryChanged;
        if (lyricChanged) {
            scroll_.resetLyric();
            lastLyric_ = lyric;
        }
        if (secondaryChanged) {
            scroll_.resetSecondary();
            lastSecondary_ = secondary;
        }
        if (lyricChanged || secondaryChanged) {
            scroll_.resetClock();
        }
    }

    float coverSize() const {
        if (!hwnd)
            return 24.0f;
        if (isFloatingPanel())
            return FloatingController::kPanelCoverDip;
        int pxW = 0;
        int pxH = 0;
        logicalClientPixelSize(pxW, pxH);
        const float h = dip(isVerticalTaskbar() ? pxW : pxH);
        return h - kCoverPadding * 2.0f;
    }

    float coverSlotWidth(float heightDip) const {
        return albumCoverVisible_ ? heightDip - kCoverPadding : 0.0f;
    }

    bool hitAlbumCover(float clientX, float clientY, RECT* bounds = nullptr) const {
        if (!albumCoverVisible_ || !isSessionVisible() || isStoppedMode() || !onSourceOpen ||
            media.sourceAppUserModelId.empty() || scene_ == DisplayScene::Idle ||
            scene_ == DisplayScene::NoPlayback || drag_.dragging() || floatingIslandShrunk())
            return false;
        if (isFloatingPanel()) {
            const auto layout = floatingPanelContentLayout();
            float x = 0.0f;
            float y = 0.0f;
            if (!layout.cover || !floatingContentPoint(clientX, clientY, x, y))
                return false;
            const RECT content{static_cast<LONG>(std::ceil(layout.coverX * scale())),
                               static_cast<LONG>(std::ceil(layout.coverY * scale())),
                               static_cast<LONG>(std::floor((layout.coverX + layout.coverSize) *
                                                            scale())),
                               static_cast<LONG>(std::floor((layout.coverY + layout.coverSize) *
                                                            scale()))};
            if (bounds)
                *bounds = floatingContentRectToClient(content);
            return x >= content.left && x < content.right && y >= content.top &&
                   y < content.bottom;
        }
        float x = embeddedResourceLeftOffset() + kCoverPadding;
        float y = kCoverPadding;
        float size = coverSize();
        if (isVerticalTaskbar()) {
            const auto layout = verticalLayout();
            x = layout.coverX;
            y = layout.coverY;
            size = layout.coverSize;
        }
        const RECT rect{static_cast<LONG>(std::ceil(x * scale())),
                        static_cast<LONG>(std::ceil(y * scale())),
                        static_cast<LONG>(std::floor((x + size) * scale())),
                        static_cast<LONG>(std::floor((y + size) * scale()))};
        if (bounds)
            *bounds = rect;
        return size > 0.0f && clientX >= rect.left && clientX < rect.right &&
               clientY >= rect.top && clientY < rect.bottom;
    }

    float infoStartX() const {
        return embeddedResourceLeftOffset() +
               taskbar_detail::songInfoStart(albumCoverVisible_,
                                             albumCoverVisible_ ? coverSize() : 0.0f);
    }

    float lyricStartPadding() const {
        return songInfoColumnShown() && scene_ != DisplayScene::Idle ? kSongInfoLyricGap
                                                                     : kTextPadding;
    }

    float immersiveControlRadius(float heightDip) const {
        return std::clamp(heightDip * kImmersiveControlRadiusFactor, kImmersiveControlMinRadius,
                          kImmersiveControlMaxRadius);
    }

    float immersiveControlsWidth(float heightDip) const {
        const float radius = immersiveControlRadius(heightDip);
        const float pitch = radius * kImmersiveControlPitchFactor;
        const float groupWidth =
            pitch * static_cast<float>(expandedControlCount() - 1) + radius * 2.0f;
        return groupWidth + kTextPadding * 2.0f;
    }

    VerticalLayout verticalLayout() const {
        return verticalLayout(lyricAreaVisible_ ? mouseOver_ && !verticalResourceHovered_
                                                : pausedControlsExpanded_);
    }

    VerticalLayout verticalLayout(bool hovered) const {
        int width = 0;
        int height = 0;
        logicalClientPixelSize(width, height);
        const float widthDip = dip(width);
        // 竖向胶囊底端留给锁定与设置按钮，内容布局只使用其上方的长度。
        // 独立尺寸动画收起或展开时按较长的一端排布，避免各区域随窗口长度逐帧移动或提前消失。
        const auto* settled = sceneTransition_.independentResizeTarget();
        const auto* origin =
            pendingContentVisibility_ ? sceneTransition_.independentResizeOrigin() : nullptr;
        const int referenceHeight =
            settled ? std::max(settled->height, origin ? origin->height : 0) : 0;
        const int layoutHeight = referenceHeight > 0 ? std::max(height, referenceHeight) : height;
        const float heightDip = std::max(0.0f, dip(layoutHeight) - floatingToolsWidthDip());
        const float resourceHeight =
            resourceMonitoringEnabled() ? resourcePanel_.verticalHeight(widthDip) : 0.0f;
        return taskbar_detail::verticalLayout(
            widthDip, heightDip, scene_, albumCoverVisible_,
            hovered && controlsOnHover_ && hoverControlStyle_ == HoverControlStyle::Inline,
            media.canSwitchSource, resourceHeight, songInfoColumnShown(),
            resourcePanel_.visibility().placement, verticalResourceOnly(),
            inlineProgressAvailable(),
            isFloatingView()    ? taskbar_detail::kVerticalBaseLengthDip
            : lyricAreaVisible_ ? embeddedBaseLengthDip(true)
                                : verticalPausedBaseLength(widthDip),
            lyricAreaVisible_);
    }

    bool pinnedInlineControlsConfigured() const {
        // 歌词面板不承载内嵌播放控件；悬停控件为媒体卡片样式时照常展开卡片。
        return !isExpandedView() && !isVerticalTaskbar() && !isFloatingPanel() &&
               controlsOnHover_ && hoverControlStyle_ == HoverControlStyle::Inline &&
               inlineControlDisplayMode_ == InlineControlDisplayMode::Always;
    }

    bool pinnedInlineControlsForScene(DisplayScene scene) const {
        return pinnedInlineControlsConfigured() && scene != DisplayScene::Idle &&
               scene != DisplayScene::NoPlayback && !embeddedResourceOnly();
    }

    float pinnedInlineLyricFontSize() const {
        if (auto* fmt = typesetter_.resources().fmtLyric_.Get())
            return fmt->GetFontSize();
        return fontSize_ * fluent::font_sizes::taskbar::mainScale;
    }

    taskbar_detail::PinnedInlineControlsLayout
    pinnedInlineControlsLayoutForScene(DisplayScene scene, int pxW, int pxH) const {
        if (!pinnedInlineControlsForScene(scene) || pxW <= 0 || pxH <= 0)
            return {};
        const float width = dip(pxW);
        const float height = dip(pxH);
        return taskbar_detail::planPinnedInlineControls(
            {width, height, scene, songInfoColumnShown(), albumCoverVisible_, media.canRepeat,
             trailingExtraForScene(scene, width), coverSlotWidth(height),
             pinnedInlineLyricFontSize(), media.canSwitchSource, embeddedResourceLeftOffset(),
             inlineProgressAvailable(), pausedLayoutLeadingWidth(scene, width, height),
             layoutSettledWidthDip(), lyricAreaVisible_});
    }

    taskbar_detail::PinnedInlineControlsLayout pinnedInlineControlsLayout() const {
        int pxW = 0;
        int pxH = 0;
        logicalClientPixelSize(pxW, pxH);
        return pinnedInlineControlsLayoutForScene(scene_, pxW, pxH);
    }

    LayoutMetrics layoutMetricsForScene(DisplayScene scene, int pxW, int pxH) const {
        const float width = dip(pxW);
        const float height = dip(pxH);
        const bool expandedControls = isExpandedView() && !isVerticalTaskbar();
        float controlsW = expandedControls ? immersiveControlsWidth(height) : 0.0f;
        bool hasSlotControls = expandedControls;
        if (!expandedControls && pinnedInlineControlsForScene(scene)) {
            const auto pinned = pinnedInlineControlsLayoutForScene(scene, pxW, pxH);
            if (pinned.active()) {
                controlsW = pinned.slotWidth;
                hasSlotControls = true;
            }
        }
        const bool songInfoColumn = songInfoColumnShown();
        return taskbar_detail::horizontalLayout(
            {width, height, scene, isExpandedView(), hasSlotControls, songInfoColumn,
             albumCoverVisible_, controlsW, trailingExtraForScene(scene, width),
             isExpandedView() && songInfoColumn && albumCoverVisible_ ? coverSize() : 0.0f,
             coverSlotWidth(height), embeddedResourceLeftOffset(),
             pausedLayoutLeadingWidth(scene, width, height), layoutSettledWidthDip()});
    }

    LayoutMetrics layoutMetrics(int pxW, int pxH) const {
        return layoutMetricsForScene(scene_, pxW, pxH);
    }

    struct LyricArea {
        float x = 0.0f;
        float w = 0.0f;
    };

    LyricArea lyricAreaForScene(DisplayScene scene, int pxW, int pxH) const {
        const LayoutMetrics layout = layoutMetricsForScene(scene, pxW, pxH);
        const float start =
            songInfoColumnShown() && scene != DisplayScene::Idle ? kSongInfoLyricGap : kTextPadding;
        // 这里返回的是“可绘制安全区”，不再把它当作歌词的居中基准。
        // 右边界统一落在频谱之前，左边界统一落在封面/歌曲信息/沉浸控件之后。
        float left = layout.leftW + start + layout.immersiveControlsW;
        if (petVisible_ && horizontalImmersiveMode() && scene != DisplayScene::Idle &&
            isSessionVisible() && !isMinimalMode() && !isStoppedMode())
            left += kDockPetSeatW;
        const float right = layout.w - rightSideExtraForScene(scene, layout.w) - kTextPadding;
        return {left, std::max(1.0f, right - left)};
    }

    // 沉浸模式始终以整条任务栏的几何中心作为歌词锚点。封面、歌曲信息、
    // 操作控件、频谱及时钟只参与安全区和裁剪；当空间不足时由绘制路径
    // 把文字约束在安全区内，不能反过来改变正常歌词的中心位置。
    float immersiveLyricCenterX() const {
        if (!isExpandedView() || isVerticalTaskbar())
            return -1.0f;
        int pxW = 0;
        int pxH = 0;
        logicalClientPixelSize(pxW, pxH);
        const LayoutMetrics layout = layoutMetrics(pxW, pxH);
        if (layout.w <= 0.0f || layout.h <= 0.0f)
            return -1.0f;
        return layout.w * 0.5f;
    }

    // 当前行有逐字时间轴且歌词布局对应该行时返回该行；极简模式强制使用普通横向滚动。
    const LyricLine* karaokeLine() const {
        if (isMinimalMode())
            return nullptr;
        if (currentLine < 0 || (size_t)currentLine >= lines.size())
            return nullptr;
        const LyricLine* line = &lines[(size_t)currentLine];
        if (line->chars.empty() || !typesetter_.resources().lyricLayout_.Get() ||
            line->text != lastLyric_)
            return nullptr;
        return line;
    }


    // 逐字填充目标进度 x（布局像素坐标）：已唱边界 + 当前 token 按时长比例推进；
    // durOut 输出当前 token 时长（ms），供平滑时间常数使用。X 坐标在排版时缓存，
    // 播放过程中只做时间定位，不再每帧调用 DirectWrite 命中测试。

    // 平滑步进：过渡时间常数取当前字时长的 1/4（40~200ms），指数趋近目标，
    // 每个字的过渡快慢随其时长自然变化，且同步误差有界（约 τ）。
    // SMTC 锚点校正造成的目标抖动经低通后不再闪烁；非自然切换或大幅 seek 直接对齐，
    // 自然转场中的新行则从首字平滑追赶真实位置。暂停时保留已绘制的高亮。
    // 每帧只在排版完成后推进一次，同一帧内的多次绘制（含合成层快照）读取同一结果。
    void advanceKaraokeFrame() {
        if (!karaokeLine())
            return;
        karaoke_.advance(currentLine, typesetter_.resources().lyricLayout_.Get(), positionMs_,
                         clientAnimations_ && media.playing, isLyricTransitionActive(),
                         monotonicNowMs());
    }

    // 当前行按逐字双色绘制的条件；进度取本帧 advanceKaraokeFrame 的结果。
    bool karaokeFillActive() const {
        return karaokeLine() && brushLyric_.Get() && brushLyricDim_.Get();
    }

    float karaokeFillX() const { return karaoke_.progressForLine(currentLine); }

    // ---------- 图标几何 ----------

    void ensureGeometry() {
        if (!isInvalidated(RenderInvalidation::Geometry))
            return;
        ID2D1Factory* d2d = renderer.d2d();
        if (!d2d)
            return;

        if (coverClip_.Get()) {
            coverClip_.Reset();
        }
        vinylRenderer_.releaseClipGeometry();
        media_control::release(controlGeometry);

        float s = coverSize();
        D2D1_ROUNDED_RECT rr{D2D1::RectF(0, 0, s, s), 4.0f, 4.0f};
        d2d->CreateRoundedRectangleGeometry(rr, coverClip_.ReleaseAndGetAddressOf());
        if (albumCoverEffect_ == AlbumCoverEffect::Vinyl)
            vinylRenderer_.createClipGeometry(d2d, s);

        if (!media_control::create(d2d, controlGeometry))
            requestInvalidation(RenderInvalidation::Geometry);
    }

    // ---------- 渲染 ----------

    // ---------- 内嵌悬浮控件布局 ----------

    bool inlineControlsLayout(float (&centers)[kInlineControlCount], float& cy, float& r) const {
        if (isFloatingPanel()) {
            // 歌词面板：鼠标停在歌曲信息区时，控件按面板内容坐标排布在歌曲信息的位置。
            if (!panelControlsShown())
                return false;
            const auto panel = floatingPanelContentLayout();
            taskbar_detail::layoutInlineHoverControls(panel.infoX, panel.infoWidth,
                                                      panel.headerHeight, media.canRepeat,
                                                      media.canSwitchSource, centers, cy, r,
                                                      inlineProgressAvailable());
            cy += panel.headerTop;
            return r > 0.0f;
        }
        if (isExpandedView() || isVerticalTaskbar() || isFloatingPanel() ||
            scene_ == DisplayScene::Idle || scene_ == DisplayScene::NoPlayback)
            return false;
        if (!inlineControlsRequested())
            return false;
        int pxW = 0;
        int pxH = 0;
        logicalClientPixelSize(pxW, pxH);
        if (pinnedInlineControlsLayoutForScene(scene_, pxW, pxH).active())
            return false;
        LayoutMetrics layout = layoutMetrics(pxW, pxH);
        if (layout.w <= 0.0f || layout.h <= 0.0f)
            return false;
        // 窗口展开期间按终点宽度排布，按钮随窗口露出而不是逐帧放大。
        const float controlsW =
            std::max(1.0f, std::max(layout.w, settledWidthDip()) - layout.leftW -
                               embeddedTrailingExtra() - floatingToolsWidthDip());
        taskbar_detail::layoutInlineHoverControls(layout.leftW, controlsW, layout.h, media.canRepeat,
                                                  media.canSwitchSource, centers, cy, r,
                                                  inlineProgressAvailable());
        // 内容增减前控件已经显示时，从原位置连续移动到终点，不在首帧跳走。
        if (inlineControlsSliding()) {
            const float from = inlineControlsSlide_->windowWidth;
            const float progress =
                std::clamp((layout.w - from) / (settledWidthDip() - from), 0.0f, 1.0f);
            const float shift =
                (inlineControlsSlide_->firstCenter - centers[0]) * (1.0f - progress);
            for (float& center : centers)
                center += shift;
        }
        return r > 0.0f;
    }

    bool inlineControlsSliding() const {
        const float settled = settledWidthDip();
        return inlineControlsSlide_ && settled > 0.0f &&
               std::fabs(settled - inlineControlsSlide_->windowWidth) > 0.5f;
    }

    // 控件移动期间左侧封面与歌曲信息的可见右边界，内容随控件移开逐步露出，避免与按钮重叠。
    std::optional<float> slidingControlsLeft() const {
        float centers[kInlineControlCount]{};
        float cy = 0.0f;
        float radius = 0.0f;
        if (!inlineControlsSliding() || !inlineControlsLayout(centers, cy, radius))
            return std::nullopt;
        return std::max(0.0f, centers[0] - radius - taskbar_detail::kInlineHoverMargin);
    }

    // 歌词面板自己的播放控件开关：只承载内嵌控件，锁定时不显示，需要面板头部与播放场景。
    bool panelControlsAvailable() const {
        return isFloatingPanel() && floating_.layout().panelControls && !floating_.locked() &&
               !isStoppedMode() && isTaskbarMediaScene(scene_) && isSessionVisible() &&
               floatingPanelContentLayout().header;
    }

    bool panelControlsShown() const { return panelInfoHover_ && panelControlsAvailable(); }

    // 客户区坐标是否位于歌词面板的歌曲信息区（内容坐标判定，含倾斜还原）。
    bool pointInPanelInfo(float clientX, float clientY) const {
        if (!panelControlsAvailable())
            return false;
        float x = 0.0f;
        float y = 0.0f;
        clientPointToLogicalDip(clientX, clientY, x, y);
        const auto panel = floatingPanelContentLayout();
        return x >= panel.infoX && x <= panel.infoX + panel.infoWidth && y >= panel.headerTop &&
               y <= panel.headerTop + panel.headerHeight;
    }

    // 鼠标移动时更新歌曲信息区悬停：进入显示控件、离开恢复歌曲信息，返回是否变化。
    bool updatePanelInfoHover(float clientX, float clientY) {
        const bool hover = pointInPanelInfo(clientX, clientY);
        if (hover == panelInfoHover_)
            return false;
        panelInfoHover_ = hover;
        if (!hover)
            inlineControlHover_ = -1;
        return true;
    }

    // 沉浸模式专属控件：始终显示在歌曲信息分隔线右侧，不受普通任务栏歌词
    // 的悬浮控件开关和样式设置影响。控件组的几何区域也会从歌词区预先扣除。
    bool immersiveControlsLayout(D2D1_POINT_2F centers[kExpandedControlCount], float& cy,
                                 float& r) const {
        if (!isExpandedView() || isVerticalTaskbar())
            return false;

        int pxW = 0;
        int pxH = 0;
        logicalClientPixelSize(pxW, pxH);
        const LayoutMetrics layout = layoutMetrics(pxW, pxH);
        if (layout.w <= 0.0f || layout.h <= 0.0f || layout.immersiveControlsW <= 0.0f)
            return false;

        const float start =
            songInfoColumnShown() && scene_ != DisplayScene::Idle ? kSongInfoLyricGap : kTextPadding;
        r = immersiveControlRadius(layout.h);
        const float pitch = r * kImmersiveControlPitchFactor;
        const float groupW = pitch * static_cast<float>(expandedControlCount() - 1) + r * 2.0f;
        const float groupLeft =
            layout.leftW + start + std::max(0.0f, (layout.immersiveControlsW - groupW) * 0.5f);
        cy = layout.h * 0.5f;
        constexpr int order[kExpandedControlCount] = {
            kImmersiveControlPrevious, kImmersiveControlPlayPause, kImmersiveControlNext,
            kImmersiveControlRepeat,   kImmersiveControlProgress,  kImmersiveControlVolume,
            kInlineSourceControl,      kImmersiveControlExit,      kDockControlQuickApps,
            kImmersiveControlMenu};
        int visibleIndex = 0;
        for (int slot : order) {
            if (!expandedControlVisible(slot))
                continue;
            centers[slot] = D2D1::Point2F(groupLeft + r + visibleIndex * pitch, cy);
            ++visibleIndex;
        }
        return true;
    }

    int hitImmersiveControl(float x, float y) const {
        D2D1_POINT_2F centers[kExpandedControlCount]{};
        float cy = 0.0f;
        float r = 0.0f;
        if (!immersiveControlsLayout(centers, cy, r))
            return -1;

        float logicalX = 0.0f;
        float logicalY = 0.0f;
        clientPointToLogicalDip(x, y, logicalX, logicalY);
        for (int i = 0; i < kExpandedControlCount; ++i) {
            if (!expandedControlVisible(i))
                continue;
            bool enabled = true;
            switch (i) {
            case kImmersiveControlPrevious:
                enabled = media.canPrev;
                break;
            case kImmersiveControlPlayPause:
                enabled = media.canPlayPause;
                break;
            case kImmersiveControlNext:
                enabled = media.canNext;
                break;
            case kImmersiveControlRepeat:
                enabled = media.canRepeat;
                break;
            case kImmersiveControlProgress:
                enabled = inlineProgressAvailable();
                break;
            case kDockControlQuickApps:
                enabled = idle.quickStartEnabled && static_cast<bool>(onDockQuickApps);
                break;
            case kImmersiveControlMenu:
                enabled = static_cast<bool>(onImmersiveMenu);
                break;
            default:
                break;
            }
            if (!enabled)
                continue;
            if (std::hypot(logicalX - centers[i].x, logicalY - centers[i].y) <=
                r + kImmersiveControlHitSlopDip)
                return i;
        }
        return -1;
    }

    void drawExitImmersiveButton(const D2D1_POINT_2F& center, float radius) {
        auto* rt = renderer.renderTarget();
        if (!rt || !brushBtn_.Get())
            return;

        // 视图边框配合两支向内收起的箭头，明确表达“退出沉浸模式”，
        // 同时避开托盘“退出程序”所使用的门与外向箭头语义。
        const float frame = radius * 0.74f;
        const float start = radius * 0.50f;
        const float end = radius * 0.08f;
        const float head = radius * 0.22f;
        const float stroke = std::clamp(radius * 0.14f, 1.1f, 1.7f);

        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(center.x - frame, center.y - frame,
                                                               center.x + frame, center.y + frame),
                                                   radius * 0.15f, radius * 0.15f),
                                 brushBtn_.Get(), stroke);

        const auto topLeftEnd = D2D1::Point2F(center.x - end, center.y - end);
        rt->DrawLine(D2D1::Point2F(center.x - start, center.y - start), topLeftEnd, brushBtn_.Get(),
                     stroke);
        rt->DrawLine(topLeftEnd, D2D1::Point2F(topLeftEnd.x - head, topLeftEnd.y), brushBtn_.Get(),
                     stroke);
        rt->DrawLine(topLeftEnd, D2D1::Point2F(topLeftEnd.x, topLeftEnd.y - head), brushBtn_.Get(),
                     stroke);

        const auto bottomRightEnd = D2D1::Point2F(center.x + end, center.y + end);
        rt->DrawLine(D2D1::Point2F(center.x + start, center.y + start), bottomRightEnd,
                     brushBtn_.Get(), stroke);
        rt->DrawLine(bottomRightEnd, D2D1::Point2F(bottomRightEnd.x + head, bottomRightEnd.y),
                     brushBtn_.Get(), stroke);
        rt->DrawLine(bottomRightEnd, D2D1::Point2F(bottomRightEnd.x, bottomRightEnd.y + head),
                     brushBtn_.Get(), stroke);
    }

    void drawImmersiveControls(float leftW, float h) {
        auto* rt = renderer.renderTarget();
        if (!rt)
            return;

        if (songInfoColumnShown())
            drawSongInfoDivider(leftW, h);

        D2D1_POINT_2F centers[kExpandedControlCount]{};
        float cy = 0.0f;
        float r = 0.0f;
        if (!immersiveControlsLayout(centers, cy, r))
            return;

        if (brushHover_.Get()) {
            for (int i = 0; i < kExpandedControlCount; ++i) {
                if (expandedControlVisible(i) && immersiveControlHover_ == i) {
                    const auto color = brushHover_->GetColor();
                    auto fill = color;
                    if (immersiveControlPressed_ == i)
                        fill.a = std::min(1.0f, color.a * kPressedFillAlphaScale);
                    brushHover_->SetColor(fill);
                    const float half = r + 4.0f;
                    const float corner = std::min(6.0f, half * 0.4f);
                    rt->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(centers[i].x - half, centers[i].y - half,
                                                      centers[i].x + half, centers[i].y + half),
                                          corner, corner),
                        brushHover_.Get());
                    brushHover_->SetColor(color);
                }
            }
        }
        drawButton(kImmersiveControlPrevious, centers[kImmersiveControlPrevious], r);
        drawButton(kImmersiveControlPlayPause, centers[kImmersiveControlPlayPause], r);
        drawButton(kImmersiveControlNext, centers[kImmersiveControlNext], r);
        if (expandedControlVisible(kImmersiveControlRepeat))
            drawRepeatButton(centers[kImmersiveControlRepeat], r);
        if (expandedControlVisible(kImmersiveControlProgress))
            drawProgressButton(centers[kImmersiveControlProgress], r);
        drawVolumeButton(centers[kImmersiveControlVolume], r);
        if (media.canSwitchSource)
            drawSwitchSourceButton(centers[kInlineSourceControl], r);
        drawExitImmersiveButton(centers[kImmersiveControlExit], r);
        if (expandedControlVisible(kDockControlQuickApps)) {
            settings_icon::draw(rt, settings_icon::Kind::QuickLaunch,
                                D2D1::RectF(centers[kDockControlQuickApps].x - r * 0.82f,
                                            centers[kDockControlQuickApps].y - r * 0.82f,
                                            centers[kDockControlQuickApps].x + r * 0.82f,
                                            centers[kDockControlQuickApps].y + r * 0.82f),
                                onDockQuickApps && idle.quickStartEnabled
                                    ? brushBtn_.Get() : brushBtnDisabled_.Get(), 1.45f);
        }
        if (brushBtn_.Get()) {
            const float dotRadius = std::clamp(r * 0.13f, 1.0f, 1.6f);
            const float dotPitch = r * 0.48f;
            for (int i = -1; i <= 1; ++i) {
                rt->FillEllipse(
                    D2D1::Ellipse(D2D1::Point2F(centers[kImmersiveControlMenu].x + i * dotPitch,
                                                centers[kImmersiveControlMenu].y),
                                  dotRadius, dotRadius),
                    brushBtn_.Get());
            }
        }
    }

    void drawInlineControlBackground(int index, const D2D1_POINT_2F& center, float radius,
                                     bool enabled) {
        auto* rt = drawTarget();
        if (!rt || !brushHover_.Get() || !enabled || isExpandedView() || !mouseOver_ ||
            inlineControlHover_ != index)
            return;
        const bool pressed = drag_.pressed() && !drag_.dragging() && GetCapture() == hwnd;
        const auto color = brushHover_->GetColor();
        auto fill = color;
        if (pressed)
            fill.a = std::min(1.0f, color.a * kPressedFillAlphaScale);
        brushHover_->SetColor(fill);
        const float half = radius + 2.0f;
        const float corner = std::min(6.0f, half * 0.4f);
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(center.x - half, center.y - half,
                                                               center.x + half, center.y + half),
                                                   corner, corner),
                                 brushHover_.Get());
        brushHover_->SetColor(color);
    }

    // 内嵌控件的循环按钮：三档（顺序/单曲/随机）各自一个字形，不靠颜色区分。
    void drawRepeatButton(const D2D1_POINT_2F& c, float r) {
        auto* rt = drawTarget();
        if (!rt)
            return;
        drawInlineControlBackground(3, c, r, true);
        media_control::drawRepeat(rt, controlGeometry, c, r * 0.80f, brushBtn_.Get(),
                                  media.repeatMode);
    }

    // ---------- 点击循环后的模式提示 ----------

    static const wchar_t* repeatModeName(int mode) {
        switch (mode) {
        case 2: return L"单曲循环";
        case 3: return L"随机播放";
        case 1: return L"列表循环";
        default: return L"顺序播放";
        }
    }

    // 点击后先等一小拍再出提示词：此时图标已被本地值切到目标模式，两者一致。
    void armRepeatHint(int targetMode) {
        repeatHintTarget_ = targetMode;
        repeatHintUntil_ = 0;
        if (hwnd)
            SetTimer(hwnd, kRepeatHintTimerId, 350, nullptr);
    }

    void onRepeatHintTimer() {
        if (repeatHintTarget_ >= 0) {
            repeatHintText_ = repeatModeName(repeatHintTarget_);
            repeatHintTarget_ = -1;
            repeatHintUntil_ = GetTickCount64() + kRepeatHintMs;
            if (hwnd)
                SetTimer(hwnd, kRepeatHintTimerId, kRepeatHintMs, nullptr);
            requestFrameAndFlush();
            return;
        }
        if (hwnd)
            KillTimer(hwnd, kRepeatHintTimerId);
        repeatHintUntil_ = 0;
        requestFrameAndFlush();
    }

    bool repeatHintActive() const {
        return repeatHintUntil_ != 0 && GetTickCount64() < repeatHintUntil_;
    }

    void drawRepeatHint(ID2D1RenderTarget* rt, const D2D1_RECT_F& area, ID2D1Brush* brush) {
        auto* format = typesetter_.resources().fmtRepeatHint_.Get();
        if (!rt || !brush || !format || repeatHintText_.empty() || !repeatHintActive())
            return;
        rt->DrawTextW(repeatHintText_.c_str(), static_cast<UINT32>(repeatHintText_.size()),
                      format, area, brush);
    }

    void drawSongInfoSubtitle(float infoX, float infoW, float subtitleY) {
        if (repeatHintActive()) {
            // 副标题行临时改为播放模式提示，省掉额外浮层，也不挤占按钮区。
            const D2D1_RECT_F hintRect =
                D2D1::RectF(infoX, subtitleY, infoX + infoW, subtitleY + artistHeight_);
            drawRepeatHint(drawTarget(), hintRect, brushText_.Get());
        } else {
            drawScrollingText(typesetter_.resources().artistLayout_.Get(), artistWidth_,
                              artistHeight_, infoW, infoX, subtitleY, scroll_.artist(),
                              brushDim_.Get(), nullptr, nullptr, nullptr, 0.0f, 1.0f,
                              songInfoTextAlignment(), !scroll_.artistDualCopy(), kTextPadding,
                              kTextPadding);
        }
    }

    // 分栏的歌曲信息：歌名在上、副标题在下，整体在 [top, top + height] 内垂直居中；
    // 没有副标题时只画歌名一行，播放模式提示改占歌名所在行。
    void drawSongInfoColumn(float infoX, float infoW, float top, float height) {
        const bool subtitle = artistHeight_ > 0.0f;
        const float infoGap = subtitle ? taskbar_detail::kSongInfoLineGap : 0.0f;
        const float infoY = top + (height - titleHeight_ - infoGap - artistHeight_) * 0.5f;
        if (!subtitle && repeatHintActive()) {
            drawRepeatHint(drawTarget(),
                           D2D1::RectF(infoX, infoY, infoX + infoW, infoY + titleHeight_),
                           brushText_.Get());
            return;
        }
        drawScrollingText(typesetter_.resources().titleLayout_.Get(), titleWidth_, titleHeight_,
                          infoW, infoX, infoY, scroll_.title(), brushText_.Get(), nullptr, nullptr,
                          nullptr, 0.0f, 1.0f, songInfoTextAlignment(), !scroll_.titleDualCopy(),
                          kTextPadding, kTextPadding);
        if (subtitle)
            drawSongInfoSubtitle(infoX, infoW, infoY + titleHeight_ + infoGap);
    }

    // 歌词上方的歌曲信息行，横向范围与歌词区一致；播放模式提示临时占用这一行。
    void drawSongInfoAboveLine(float areaX, float areaW, float h) {
        const float y = songInfoAboveY(h);
        if (repeatHintActive()) {
            drawRepeatHint(drawTarget(), D2D1::RectF(areaX, y, areaX + areaW, y + titleHeight_),
                           brushText_.Get());
            return;
        }
        drawScrollingText(typesetter_.resources().titleLayout_.Get(), titleWidth_, titleHeight_,
                          areaW, areaX, y, scroll_.title(), brushText_.Get(), nullptr, nullptr,
                          nullptr, 0.0f, 1.0f, songInfoTextAlignment(), !scroll_.titleDualCopy(),
                          kTextPadding, kTextPadding, immersiveLyricCenterX());
    }

    void drawVolumeButton(const D2D1_POINT_2F& c, float r) {
        auto* rt = drawTarget();
        if (!rt)
            return;
        const bool enabled = volumeControlAvailable();
        drawInlineControlBackground(4, c, r, enabled);
        ID2D1SolidColorBrush* brush = enabled ? brushBtn_.Get() : brushBtnDisabled_.Get();
        // 只有其他应用可控时显示普通音量图标，避免被误读为当前播放器已静音。
        const int level = !appVolume_.available ? (enabled ? 3 : 0)
                          : appVolume_.muted                        ? 0
                          : appVolume_.percent == 0                 ? 1
                          : appVolume_.percent < 50                 ? 2
                                                                    : 3;
        media_control::drawVolume(rt, c, r * 0.8f, brush, level);
    }

    void drawProgressButton(const D2D1_POINT_2F& c, float r) {
        auto* rt = drawTarget();
        if (!rt)
            return;
        const bool enabled = inlineProgressAvailable();
        drawInlineControlBackground(kInlineProgressControl, c, r, enabled);
        ID2D1SolidColorBrush* brush = enabled ? brushBtn_.Get() : brushBtnDisabled_.Get();
        media_control::drawProgress(rt, c, r * 0.8f, brush);
    }

    void drawPinnedInlineControls(const taskbar_detail::PinnedInlineControlsLayout& pinned) {
        if (!pinned.active())
            return;
        for (int i = 0; i < 3; ++i) {
            if (pinned.visible[i])
                drawButton(i, D2D1::Point2F(pinned.centerX[i], pinned.centerY), pinned.radius);
        }
        if (pinned.visible[3] && media.canRepeat)
            drawRepeatButton(D2D1::Point2F(pinned.centerX[3], pinned.centerY), pinned.radius);
        if (pinned.visible[kInlineProgressControl] && inlineProgressAvailable())
            drawProgressButton(D2D1::Point2F(pinned.centerX[kInlineProgressControl], pinned.centerY),
                               pinned.radius);
        if (pinned.visible[4])
            drawVolumeButton(D2D1::Point2F(pinned.centerX[4], pinned.centerY), pinned.radius);
        if (pinned.visible[kInlineSourceControl])
            drawSwitchSourceButton(
                D2D1::Point2F(pinned.centerX[kInlineSourceControl], pinned.centerY), pinned.radius);
    }

    void drawSwitchSourceButton(const D2D1_POINT_2F& center, float radius) {
        drawInlineControlBackground(kInlineSourceControl, center, radius, true);
        settings_icon::draw(drawTarget(), settings_icon::Kind::Sync,
                            D2D1::RectF(center.x - radius, center.y - radius,
                                        center.x + radius, center.y + radius),
                            brushBtn_.Get(), 1.6f);
    }

    void drawInlineHoverControls() {
        float centers[kInlineControlCount]{};
        float cy = 0.0f;
        float radius = 0.0f;
        if (!inlineControlsLayout(centers, cy, radius))
            return;
        for (int i = 0; i < 3; ++i)
            drawButton(i, D2D1::Point2F(centers[i], cy), radius);
        if (media.canRepeat)
            drawRepeatButton(D2D1::Point2F(centers[3], cy), radius);
        if (inlineProgressAvailable())
            drawProgressButton(D2D1::Point2F(centers[kInlineProgressControl], cy), radius);
        drawVolumeButton(D2D1::Point2F(centers[4], cy), radius);
        if (media.canSwitchSource)
            drawSwitchSourceButton(D2D1::Point2F(centers[kInlineSourceControl], cy), radius);
    }

    bool pointInPinnedControlsZone(float clientX, float clientY) const {
        if (floatingIslandShrunk())
            return false;
        const auto pinned = pinnedInlineControlsLayout();
        if (!pinned.active())
            return false;
        int pxW = 0;
        int pxH = 0;
        logicalClientPixelSize(pxW, pxH);
        if (pxW <= 0 || pxH <= 0)
            return false;
        float logicalX = 0.0f;
        float logicalY = 0.0f;
        clientPointToLogicalDip(clientX, clientY, logicalX, logicalY);
        const float h = dip(pxH);
        return logicalX >= pinned.boundsLeft && logicalX <= pinned.boundsRight &&
               logicalY >= 0.0f && logicalY <= h;
    }

    int hitPinnedInlineControl(float clientX, float clientY, bool includeDisabled = false) const {
        const auto pinned = pinnedInlineControlsLayout();
        if (!pinned.active())
            return -1;
        float logicalX = 0.0f;
        float logicalY = 0.0f;
        clientPointToLogicalDip(clientX, clientY, logicalX, logicalY);
        const float hitRadius = pinned.radius + 3.5f;
        int bestIndex = -1;
        float bestDist = hitRadius;
        for (int i = 0; i < kInlineControlCount; ++i) {
            if (!pinned.visible[i])
                continue;
            bool enabled = true;
            switch (i) {
            case 0:
                enabled = media.canPrev;
                break;
            case 1:
                enabled = media.canPlayPause;
                break;
            case 2:
                enabled = media.canNext;
                break;
            case 3:
                enabled = media.canRepeat;
                break;
            case kInlineProgressControl:
                enabled = inlineProgressAvailable();
                break;
            default:
                break;
            }
            if (!enabled && !includeDisabled)
                continue;
            const float dist =
                std::hypot(logicalX - pinned.centerX[i], logicalY - pinned.centerY);
            if (dist <= bestDist) {
                bestDist = dist;
                bestIndex = i;
            }
        }
        return bestIndex;
    }

    bool hitVolumeButton(float x, float y) const {
        if (isExpandedView())
            return hitImmersiveControl(x, y) == kImmersiveControlVolume;
        return hitInlineControl(x, y) == kImmersiveControlVolume;
    }

    bool hitProgressButton(float x, float y) const {
        if (isExpandedView())
            return hitImmersiveControl(x, y) == kImmersiveControlProgress;
        return hitInlineControl(x, y) == kInlineProgressControl;
    }

    // 进度按钮的屏幕坐标矩形（进度滑块浮窗的锚点）
    RECT progressButtonScreenRect() const {
        if (isExpandedView()) {
            D2D1_POINT_2F centers[kExpandedControlCount]{};
            float cy = 0.0f;
            float r = 0.0f;
            if (immersiveControlsLayout(centers, cy, r)) {
                const float s = scale();
                POINT pt = logicalDipToClientPoint(centers[kImmersiveControlProgress].x,
                                                   centers[kImmersiveControlProgress].y);
                ClientToScreen(hwnd, &pt);
                const int half = static_cast<int>(std::lround((r + 6.0f) * s));
                return RECT{pt.x - half, pt.y - half, pt.x + half, pt.y + half};
            }
        }
        if (isVerticalTaskbar()) {
            const VerticalLayout layout = verticalLayout();
            if (layout.showControls && layout.showProgressControl) {
                const float s = scale();
                POINT pt =
                    logicalDipToClientPoint(layout.controlCenters[5].x, layout.controlCenters[5].y);
                ClientToScreen(hwnd, &pt);
                const int half = static_cast<int>(std::lround((layout.controlRadius + 6.0f) * s));
                return RECT{pt.x - half, pt.y - half, pt.x + half, pt.y + half};
            }
        }
        if (const auto pinned = pinnedInlineControlsLayout();
            pinned.active() && pinned.visible[kInlineProgressControl]) {
            const float s = scale();
            POINT pt =
                logicalDipToClientPoint(pinned.centerX[kInlineProgressControl], pinned.centerY);
            ClientToScreen(hwnd, &pt);
            const int half = static_cast<int>(std::lround((pinned.radius + 5.0f) * s));
            return RECT{pt.x - half, pt.y - half, pt.x + half, pt.y + half};
        }
        float centers[kInlineControlCount]{};
        float cy = 0.0f;
        float r = 0.0f;
        if (!inlineControlsLayout(centers, cy, r)) {
            RECT rc{};
            GetWindowRect(hwnd, &rc);
            return rc;
        }
        const float s = scale();
        POINT pt = logicalDipToClientPoint(centers[kInlineProgressControl], cy);
        ClientToScreen(hwnd, &pt);
        const int half = static_cast<int>(std::lround((r + 6.0f) * s));
        return RECT{pt.x - half, pt.y - half, pt.x + half, pt.y + half};
    }

    // 音量按钮的屏幕坐标矩形（音量滑块浮窗的锚点）
    RECT volumeButtonScreenRect() const {
        if (isExpandedView()) {
            D2D1_POINT_2F centers[kExpandedControlCount]{};
            float cy = 0.0f;
            float r = 0.0f;
            if (immersiveControlsLayout(centers, cy, r)) {
                const float s = scale();
                POINT pt = logicalDipToClientPoint(centers[kImmersiveControlVolume].x,
                                                   centers[kImmersiveControlVolume].y);
                ClientToScreen(hwnd, &pt);
                const int half = static_cast<int>(std::lround((r + 6.0f) * s));
                return RECT{pt.x - half, pt.y - half, pt.x + half, pt.y + half};
            }
        }
        if (isVerticalTaskbar()) {
            const VerticalLayout layout = verticalLayout();
            if (layout.showControls) {
                const float s = scale();
                POINT pt =
                    logicalDipToClientPoint(layout.controlCenters[3].x, layout.controlCenters[3].y);
                ClientToScreen(hwnd, &pt);
                const int half = static_cast<int>(std::lround((layout.controlRadius + 6.0f) * s));
                return RECT{pt.x - half, pt.y - half, pt.x + half, pt.y + half};
            }
        }
        if (const auto pinned = pinnedInlineControlsLayout(); pinned.active() && pinned.visible[4]) {
            const float s = scale();
            POINT pt = logicalDipToClientPoint(pinned.centerX[4], pinned.centerY);
            ClientToScreen(hwnd, &pt);
            const int half = static_cast<int>(std::lround((pinned.radius + 5.0f) * s));
            return RECT{pt.x - half, pt.y - half, pt.x + half, pt.y + half};
        }
        float centers[kInlineControlCount]{};
        float cy = 0.0f;
        float r = 0.0f;
        if (!inlineControlsLayout(centers, cy, r)) {
            RECT rc{};
            GetWindowRect(hwnd, &rc);
            return rc;
        }
        const float s = scale();
        POINT pt = logicalDipToClientPoint(centers[4], cy);
        ClientToScreen(hwnd, &pt);
        const int half = static_cast<int>(std::lround((r + 6.0f) * s));
        return RECT{pt.x - half, pt.y - half, pt.x + half, pt.y + half};
    }

    void prepareForExternalPopup() {
        cancelImmersiveYield();
        hoverTip_.hide();
        volumeHover_ = false;
        immersiveControlHover_ = -1;
        volumePopup_.onAnchorLeave();
        volumePopup_.hide();
        hideProgressPopup();
        cancelPendingResourceDetail();
        contextMenuActive_ = true;
        contextMenuSetMs_ = GetTickCount64();
        hideUnifiedCardNow();
        resourceHoverPanel_.onAnchorLeave();
        resourceHoverPanel_.hide();
        resourceDetailPopup_.notifyAnchorHover(false);
        if (!resourceDetailPopup_.isPinned())
            resourceDetailPopup_.closeNow();
        mediaPopup.onAnchorLeave();
        mediaPopup.hideImmediate();
        requestFrameAndFlush();
    }

    void openTaskbarMenu(POINT screenPoint) {
        if (!onContextMenu)
            return;
        // 右键菜单优先级高于任何浮窗：先收起所有悬停卡片并暂停悬停弹出，
        // 再请求主线程弹出菜单，避免卡片在菜单之后再次置顶盖住菜单。
        contextMenuActive_ = true;
        contextMenuSetMs_ = GetTickCount64();
        stopUnifiedTimer();
        hideUnifiedCardNow();
        onContextMenu({screenPoint, isVerticalTaskbar(), isVerticalSystemTaskbar()});
        prepareForExternalPopup();
    }

    void openImmersiveMenu(POINT screenPoint) {
        if (!onImmersiveMenu)
            return;
        contextMenuActive_ = true;
        contextMenuSetMs_ = GetTickCount64();
        stopUnifiedTimer();
        hideUnifiedCardNow();
        onImmersiveMenu(screenPoint);
        prepareForExternalPopup();
    }

    // ---------- 沉浸模式让出任务栏 ----------
    bool immersiveYieldAvailable() const {
        return viewMode_ == TaskbarViewMode::Immersive && hwnd && taskbar_ && isWindowVisible();
    }

    // 与 CompositionRenderer::animateRoot 的 smoothstep 曲线一致，用于中途反向时取当前透明度。
    float immersivePresenceOpacity(ULONGLONG now) const { return presence_.opacity(now); }

    // 内容（DComp 根视觉）与模糊背景（Windows.UI.Composition 层）同步淡入淡出。
    void animateImmersivePresence(float from, float to, UINT durationMs) {
        if (!renderer.animateRoot(0.0f, 0.0f, 0.0f, 0.0f, from, to,
                                  static_cast<float>(durationMs) / 1000.0f))
            renderer.setRootOpacity(to);
        renderer.commit();
        dockBackdrop_.animatePresence(from, to, durationMs);
    }

    void startImmersivePresenceTimer() {
        if (immersivePresenceTimerRunning_ || !hwnd || displaySuspended_)
            return;
        if (SetTimer(hwnd, kImmersivePresenceTimerId, kImmersivePresencePollMs, nullptr))
            immersivePresenceTimerRunning_ = true;
    }

    void stopImmersivePresenceTimer() {
        if (immersivePresenceTimerRunning_ && hwnd)
            KillTimer(hwnd, kImmersivePresenceTimerId);
        immersivePresenceTimerRunning_ = false;
    }

    void cancelImmersiveYield() {
        if (immersiveYieldArmed_ && hwnd)
            KillTimer(hwnd, kImmersiveYieldTimerId);
        immersiveYieldArmed_ = false;
    }

    bool immersiveYieldAllowedState() const {
        return presence_.phase() == ImmersivePresence::Shown ||
               presence_.phase() == ImmersivePresence::Showing;
    }

    // 让出判定的控件区：整组播放控件的横向范围（含按钮之间的间隙，暂不可用的按钮也算）
    // 与可点击的专辑封面。停在这些区域不会让出任务栏。
    bool immersiveYieldExemptAt(float clientX, float clientY) const {
        if (hitAlbumCover(clientX, clientY))
            return true;
        D2D1_POINT_2F centers[kExpandedControlCount]{};
        float cy = 0.0f;
        float r = 0.0f;
        if (!immersiveControlsLayout(centers, cy, r))
            return false;
        bool found = false;
        float left = 0.0f;
        float right = 0.0f;
        for (int i = 0; i < kExpandedControlCount; ++i) {
            if (!expandedControlVisible(i))
                continue;
            const float controlLeft = centers[i].x - r - kImmersiveControlHitSlopDip;
            const float controlRight = centers[i].x + r + kImmersiveControlHitSlopDip;
            left = found ? std::min(left, controlLeft) : controlLeft;
            right = found ? std::max(right, controlRight) : controlRight;
            found = true;
        }
        float logicalX = 0.0f;
        float logicalY = 0.0f;
        clientPointToLogicalDip(clientX, clientY, logicalX, logicalY);
        return found && logicalX >= left && logicalX <= right;
    }

    // 按住播放控件或专辑封面期间不让出任务栏。
    bool immersiveYieldPressActive() const {
        return immersiveControlPressed_ >= 0 || !pressedCoverSource_.empty();
    }

    // 鼠标移动时更新让出判定：只有停在控件区以外的区域才开始计时，
    // 划过控件之间的空隙去点按钮不会误触发。
    void updateImmersiveYield(bool overControls) {
        if (immersiveYieldAvailable() && (overControls || immersiveYieldPressActive()))
            cancelImmersiveHide();
        if (!immersiveYieldAvailable() || !immersiveYieldAllowedState() || overControls ||
            immersiveYieldPressActive()) {
            cancelImmersiveYield();
            return;
        }
        if (!immersiveYieldArmed_ &&
            SetTimer(hwnd, kImmersiveYieldTimerId, kImmersiveYieldDelayMs, nullptr))
            immersiveYieldArmed_ = true;
    }

    void onImmersiveYieldTimer() {
        cancelImmersiveYield();
        if (!immersiveYieldAvailable() || !immersiveYieldAllowedState() ||
            immersiveYieldPressActive())
            return;
        POINT cursor{};
        RECT windowRect{};
        if (!GetCursorPos(&cursor) || !GetWindowRect(hwnd, &windowRect) ||
            !PtInRect(&windowRect, cursor))
            return;
        POINT client = cursor;
        ScreenToClient(hwnd, &client);
        if (immersiveYieldExemptAt(static_cast<float>(client.x), static_cast<float>(client.y)))
            return;
        beginImmersiveHide();
    }

    void beginImmersiveHide() {
        const ULONGLONG now = GetTickCount64();
        const float from = immersivePresenceOpacity(now);
        presence_.beginHide(now, from);
        volumeHover_ = false;
        immersiveControlHover_ = -1;
        volumePopup_.onAnchorLeave();
        volumePopup_.hide();
        hideProgressPopup();
        animateImmersivePresence(from, 0.0f, kImmersiveHideMs);
        startImmersivePresenceTimer();
        requestFrameAndFlush();
    }

    void cancelImmersiveHide() {
        cancelImmersiveYield();
        if (presence_.phase() != ImmersivePresence::Hiding)
            return;
        const ULONGLONG now = GetTickCount64();
        const float from = immersivePresenceOpacity(now);
        presence_.beginShow(now, from);
        animateImmersivePresence(from, 1.0f, kImmersiveShowMs);
        startImmersivePresenceTimer();
    }

    void finishImmersiveHide() {
        presence_.hide();
        const bool hadPress = immersiveControlPressed_ >= 0;
        immersiveControlPressed_ = -1;
        if (hadPress && GetCapture() == hwnd)
            ReleaseCapture();
        mouseOver_ = false;
        trackingLeave_ = false;
        immersiveControlHover_ = -1;
        volumeHover_ = false;
        volumePopup_.onAnchorLeave();
        volumePopup_.hide();
        hideProgressPopup();
        reconcileWindowVisibility();
    }

    void beginImmersiveShow() {
        presence_.prepareShow();
        // 先以透明状态完成首帧并显示窗口，再启动淡入，避免隐藏期间的旧帧闪现。
        renderer.setRootOpacity(0.0f);
        dockBackdrop_.animatePresence(0.0f, 0.0f, 0);
        requestInvalidation(RenderInvalidation::Paint);
        reconcileWindowVisibility(true);
        if (!isWindowVisible()) {
            // 停止模式、会话不可见等其他原因仍要求隐藏：直接回到常态，交由原有可见性逻辑。
            resetImmersivePresence();
            return;
        }
        presence_.startShow(GetTickCount64());
        animateImmersivePresence(0.0f, 1.0f, kImmersiveShowMs);
        startImmersivePresenceTimer();
    }

    // 鼠标离开任务栏（悬浮模式为窗口原位置）且没有按住按键（例如正往下方拖放文件）时才恢复。
    bool presenceCursorAway() const {
        POINT cursor{};
        if (!GetCursorPos(&cursor))
            return false;
        if (isFloatingView()) {
            if (floatingWindowContainsScreenPoint(cursor))
                return false;
        } else {
            RECT anchorRect{};
            if (taskbar_ && GetWindowRect(taskbar_, &anchorRect) && PtInRect(&anchorRect, cursor))
                return false;
        }
        for (const int button : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON}) {
            if ((GetAsyncKeyState(button) & 0x8000) != 0)
                return false;
        }
        return true;
    }

    void onImmersivePresenceTimer() {
        if (viewMode_ != TaskbarViewMode::Immersive && !floatingPeekAvailable()) {
            resetImmersivePresence();
            return;
        }
        const bool away =
            presence_.phase() == ImmersivePresence::Hidden && presenceCursorAway();
        switch (presence_.advance(GetTickCount64(), away)) {
        case TaskbarPresence::Action::Hide:
            finishImmersiveHide();
            break;
        case TaskbarPresence::Action::Show:
            beginImmersiveShow();
            break;
        case TaskbarPresence::Action::StopTimer:
            stopImmersivePresenceTimer();
            break;
        case TaskbarPresence::Action::None:
            break;
        }
    }

    // 切换展示模式、窗口销毁等场景立即回到常态（不透明、不让出）。
    void resetImmersivePresence() {
        cancelImmersiveYield();
        stopImmersivePresenceTimer();
        const bool wasShown = presence_.phase() == ImmersivePresence::Shown;
        presence_.reset();
        if (!wasShown) {
            renderer.setRootOpacity(1.0f);
            renderer.commit();
            dockBackdrop_.animatePresence(1.0f, 1.0f, 0);
        }
    }

    void openDockQuickApps(POINT screenPoint) {
        if (!isAppBarView() || !onDockQuickApps || !idle.quickStartEnabled)
            return;
        onDockQuickApps(screenPoint);
        prepareForExternalPopup();
    }

    void activateImmersiveControl(int index) {
        switch (index) {
        case kImmersiveControlPrevious:
        case kImmersiveControlPlayPause:
        case kImmersiveControlNext:
        case kImmersiveControlRepeat:
        case kInlineSourceControl:
            if (index == kImmersiveControlRepeat)
                armRepeatHint(SmtcSnapshot::nextPlayMode(media.repeatMode));
            if (onControl)
                onControl(static_cast<MediaControl>(index), media.sessionGeneration, 0);
            break;
        case kImmersiveControlProgress:
            if (inlineProgressAvailable()) {
                volumeHover_ = false;
                volumePopup_.onAnchorLeave();
                volumePopup_.hide();
                syncProgressPopup();
                trackMouseLeave();
                progressHover_ = true;
                progressPopup_.onAnchorEnter();
                progressPopup_.showNear(progressButtonScreenRect(), false, taskbarEdge_ == ABE_LEFT);
            }
            break;
        case kImmersiveControlVolume:
            if (volumeControlAvailable()) {
                hideProgressPopup();
                trackMouseLeave();
                volumeHover_ = true;
                volumePopup_.onAnchorEnter();
                volumePopup_.showNear(volumeButtonScreenRect(), false, taskbarEdge_ == ABE_LEFT);
            }
            break;
        case kImmersiveControlExit:
            if (onImmersiveExit)
                onImmersiveExit();
            break;
        case kDockControlQuickApps: {
            POINT pt{};
            if (!GetCursorPos(&pt)) {
                RECT rc{};
                GetWindowRect(hwnd, &rc);
                pt = POINT{(rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2};
            }
            openDockQuickApps(pt);
            break;
        }
        case kImmersiveControlMenu: {
            POINT pt{};
            if (!GetCursorPos(&pt)) {
                RECT rc{};
                GetWindowRect(hwnd, &rc);
                pt = POINT{(rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2};
            }
            // 菜单按钮是完整托盘菜单的固定入口，不受“右键显示
            // 任务栏歌词菜单”开关影响，也不复用任务栏歌词的精简菜单。
            openImmersiveMenu(pt);
            break;
        }
        default:
            break;
        }
    }

    void drawButton(int idx, const D2D1_POINT_2F& c, float r) {
        auto* rt = drawTarget();
        if (!rt)
            return;
        bool enabled = idx == 0 ? media.canPrev : idx == 1 ? media.canPlayPause : media.canNext;
        drawInlineControlBackground(idx, c, r, enabled);
        ID2D1SolidColorBrush* brush = enabled ? brushBtn_.Get() : brushBtnDisabled_.Get();

        media_control::draw(rt, controlGeometry, idx, media.playing, c, r, brush);
    }

    int hitInlineControl(float x, float y) const {
        if (isExpandedView() || floatingIslandShrunk())
            return -1;
        if (!isVerticalTaskbar() && pinnedInlineControlsLayout().active())
            return hitPinnedInlineControl(x, y);
        // 歌词面板不受媒体控件页的设置影响，是否显示由 inlineControlsLayout 按面板开关判断。
        if (!isFloatingPanel() && !inlineControlsRequested())
            return -1;
        float logicalX = 0.0f;
        float logicalY = 0.0f;
        clientPointToLogicalDip(x, y, logicalX, logicalY);
        const bool enabled[kInlineControlCount] = {
            media.canPrev, media.canPlayPause, media.canNext, media.canRepeat, true,
            media.canSwitchSource, inlineProgressAvailable()};
        int hit = -1;
        if (isVerticalTaskbar()) {
            const VerticalLayout layout = verticalLayout();
            if (!layout.showControls)
                return -1;
            constexpr int slots[] = {0, 1, 2, kImmersiveControlVolume, kInlineSourceControl,
                                     kInlineProgressControl};
            float nearest = layout.controlRadius + 4.0f;
            for (size_t i = 0; i < std::size(slots); ++i) {
                if (slots[i] == kInlineProgressControl && !layout.showProgressControl)
                    continue;
                const auto& center = layout.controlCenters[i];
                const float distance = std::hypot(logicalX - center.x, logicalY - center.y);
                if (enabled[slots[i]] && distance <= nearest) {
                    nearest = distance;
                    hit = slots[i];
                }
            }
            return hit;
        }
        float centers[kInlineControlCount]{};
        float cy = 0.0f;
        float r = 0.0f;
        if (!inlineControlsLayout(centers, cy, r))
            return -1;
        float nearest = r + 4.0f;
        for (int i = 0; i < kInlineControlCount; ++i) {
            const float distance = std::hypot(logicalX - centers[i], logicalY - cy);
            if (enabled[i] && distance <= nearest) {
                nearest = distance;
                hit = i;
            }
        }
        return hit;
    }

    bool hitSourceWheelArea(float x, float y) const {
        if (!media.canSwitchSource || !onControl || isExpandedView() || drag_.pressed() ||
            scene_ == DisplayScene::Idle || scene_ == DisplayScene::NoPlayback ||
            floatingIslandShrunk() || isFloatingPanel())
            return false;
        const bool cardStyle = hoverControlStyle_ == HoverControlStyle::Popup &&
                               mediaPopupEnabledForScene();
        const auto pinned = pinnedInlineControlsLayout();
        if (!cardStyle && !pinned.active())
            return false;

        float logicalX = 0.0f;
        float logicalY = 0.0f;
        clientPointToLogicalDip(x, y, logicalX, logicalY);
        if (isVerticalTaskbar()) {
            const auto layout = verticalLayout();
            return logicalX >= 0.0f && logicalX < layout.w &&
                   logicalY >= layout.lyricY && logicalY < layout.lyricBottom;
        }

        int width = 0;
        int height = 0;
        logicalClientPixelSize(width, height);
        if (logicalY < 0.0f || logicalY >= dip(height))
            return false;
        const auto area = lyricAreaForScene(scene_, width, height);
        if (logicalX >= area.x && logicalX < area.x + area.w)
            return true;

        const float hostWidth = dip(width);
        if (spectrumVisible_ && backgroundWaveEnabled()) {
            const bool overPinnedControls = pinned.active() &&
                logicalX >= pinned.boundsLeft && logicalX < pinned.boundsRight;
            return !overPinnedControls && logicalX >= infoStartX() &&
                   logicalX < backgroundWaveRight(hostWidth);
        }
        const float spectrumWidth = spectrumContentWForScene(scene_, hostWidth);
        const float spectrumRight = hostWidth - embeddedTrailingExtra() - kTextPadding;
        return spectrumWidth > 0.0f && logicalX >= spectrumRight - spectrumWidth &&
               logicalX < spectrumRight;
    }

    struct LyricTransitionSample {
        float progress = 1.0f;
        float movement = 1.0f;
        float fadeOut = 1.0f;
        float fadeIn = 1.0f;
    };

    static float smoothStep(float t) {
        t = std::clamp(t, 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    }

    void resetRootVisual() {
        renderer.resetRoot();
        songRootAnimationInstalled_ = false;
    }

    void cancelSongTransition() {
        setSongTransitionPending(false);
        if (!songRootAnimationInstalled_ && !songContentTransition_ && !songOverlay_.active())
            return;
        clearSongOverlayTransition();
        if (songRootAnimationInstalled_)
            resetRootVisual();
        if (immersiveSongContentLayerActive())
            songContentTransition_->finishRequested = true;
        else
            songContentTransition_.reset();
        requestFrameAndFlush();
    }

    void beginImmersiveSongContentTransition() {
        if (!usesSongContentTransition() || isMinimalMode() || !isSongTransitionPending() ||
            songContentTransition_)
            return;
        songContentTransition_ = SongContentTransition{monotonicNowMs()};
    }

    void clearImmersiveSongContentTransition() {
        if (songContentTransition_ && songContentTransition_->compositorLayer)
            renderer.clearTransitionLayers();
        songContentTransition_.reset();
    }

    // 覆盖层撤除随下一次 present 提交；封面翻转被打断时需要补一帧带封面的根内容。
    void clearSongOverlayTransition() {
        if (songOverlay_.clear(renderer))
            requestFrame();
    }

    // 模式、尺寸、字体等变化时撤下所有切歌转场层，内容直接显示最终状态。
    void clearSongTransitionLayers() {
        clearImmersiveSongContentTransition();
        clearSongOverlayTransition();
    }

    // 绘制新一帧之前保存上一帧画面；截取失败时本次切歌直接替换内容。
    void prepareSongOverlayTransition() {
        if (!isSongTransitionPending() || isMinimalMode() || isFloatingView())
            return;
        songOverlay_.prepare(renderer, songTransitionStyle());
    }

    void recordSongFlipCover(float x, float y, float size, float radius) {
        songOverlay_.recordCover(D2D1::RectF(x, y, x + size, y + size), radius);
    }

    // 新帧绘制完成、Present 之前挂载覆盖层，使旧画面与新内容随同一次提交生效；
    // 封面翻转的入场封面由宿主绘制到渲染器提供的翻转层。
    void installSongOverlayTransition() {
        bool flipInReady = false;
        if (const auto cover = songOverlay_.flipCover()) {
            if (ID2D1DeviceContext* coverRt = renderer.beginOutgoingFlipInDraw()) {
                ID2D1DeviceContext* previousTarget = std::exchange(drawTargetOverride_, coverRt);
                const float size = cover->rect.right - cover->rect.left;
                drawAlbumCover(coverRt, cover->rect.left, cover->rect.top, size, cover->radius);
                drawPlatformIcon(cover->rect.left, cover->rect.top, size);
                drawTargetOverride_ = previousTarget;
                flipInReady = renderer.endOutgoingFlipInDraw(coverRt);
            }
        }
        if (songOverlay_.install(renderer, isVerticalTaskbar(), scale(), flipInReady,
                                 monotonicNowMs()))
            requestFrame();
    }

    void finishSongOverlayTransitionIfNeeded() {
        if (songOverlay_.advance(renderer, monotonicNowMs()))
            requestFrame();
    }

    void finishImmersiveSongContentTransitionIfNeeded() {
        if (!immersiveSongContentLayerActive() || songContentTransition_->finishRequested)
            return;
        const ULONGLONG now = monotonicNowMs();
        if (now < songContentTransition_->startMs ||
            now - songContentTransition_->startMs <
                static_cast<ULONGLONG>(std::ceil(songTransitionDurationMs())))
            return;
        renderer.clearTransitionLayers();
        songContentTransition_.reset();
        // 下一帧恢复到交换链绘制最新歌曲内容，并与合成层的结束点衔接。
        requestFrame();
    }

    // D2D 回退路径：沉浸模式的遮罩、控件和频谱保持静止，只把封面、歌曲信息
    // 和歌词作为一组内容在 D2D 坐标系内滑入或缩放入场。
    bool applyImmersiveSongContentTransform(ID2D1DeviceContext* rt, float w, float h) {
        if (!rt || !usesSongContentTransition() || !songContentTransition_ ||
            songContentTransition_->compositorLayer)
            return false;

        ULONGLONG now = monotonicNowMs();
        if (now < songContentTransition_->startMs)
            now = songContentTransition_->startMs;
        const float progress = std::clamp(
            static_cast<float>(now - songContentTransition_->startMs) /
                songTransitionDurationMs(),
            0.0f, 1.0f);
        if (progress >= 1.0f) {
            songContentTransition_.reset();
            return false;
        }

        D2D1_MATRIX_3X2_F previous{};
        rt->GetTransform(&previous);
        if (songTransitionStyle() == SongTransitionStyle::Zoom) {
            const float remaining = 1.0f - progress;
            const float eased = 1.0f - remaining * remaining * remaining;
            const float zoom =
                song_transition::kZoomFromScale + (1.0f - song_transition::kZoomFromScale) * eased;
            const float centerX =
                (embeddedResourceLeftOffset() + w - embeddedTrailingExtra()) * 0.5f;
            rt->SetTransform(
                D2D1::Matrix3x2F::Scale(zoom, zoom, D2D1::Point2F(centerX, h * 0.5f)) * previous);
            return true;
        }
        const float offset = kSongTransitionTravelDip * (1.0f - smoothStep(progress));
        rt->SetTransform(D2D1::Matrix3x2F::Translation(offset, 0.0f) * previous);
        return true;
    }

    static float rangedSmoothStep(float t, float start, float end) {
        if (end <= start)
            return t >= end ? 1.0f : 0.0f;
        return smoothStep((t - start) / (end - start));
    }

    float lyricTransitionDurationMs() const {
        return transition_.kind() == LyricTransitionKind::Scene ? kSceneTransitionMs
                                                                : kLyricTransitionMs;
    }

    LyricTransitionSample lyricTransitionSample() const {
        LyricTransitionSample sample;
        if (!isLyricTransitionActive() || transition_.startMs() == 0)
            return sample;

        // applyPresentationFrame() 可以在定时器之外直接触发 render()。此时
        // frameNowMs_ 仍可能早于刚设置的起点，不能用 ULONGLONG 直接相减。
        ULONGLONG now = frameNowMs_;
        if (now < transition_.startMs())
            now = monotonicNowMs();
        if (now < transition_.startMs())
            now = transition_.startMs();
        sample.progress = std::clamp(static_cast<float>(now - transition_.startMs()) /
                                         lyricTransitionDurationMs(),
                                     0.0f, 1.0f);
        sample.movement = smoothStep(sample.progress);
        sample.fadeOut = rangedSmoothStep(sample.progress, 0.08f, 0.90f);
        sample.fadeIn = transition_.hideOutgoing()
                            ? smoothStep(sample.progress)
                            : rangedSmoothStep(sample.progress, 0.14f, 1.0f);
        return sample;
    }

    // 绘制可滚动文本：容得下则按 alignment 对齐，容不下则向左无缝滚动。
    // outline/glow 非空时先画 8 方向光晕层和深色描边层，再画主文字。
    // karaokeBrush 非空时启用逐字高亮：整行先用 brush（未播放色）画一遍，
    // 再按像素裁剪出 [文本起点, karaokeX] 区域用 karaokeBrush（已播放色）画第二遍，
    // 实现字内平滑填充（裁剪基于像素，不受滚动偏移影响）
    // 将 glow+outline+本体三层合成到离屏位图（独立的兼容渲染目标，不嵌套主 BeginDraw）。
    // 成功返回可绘制位图（调用方负责 Release），失败返回 nullptr 走直接绘制兜底。
    // 必须在画刷透明度被修改之前调用，缓存内容始终是自然透明度。
    ID2D1Bitmap* textFxBitmap(IDWriteTextLayout* layout, float textW, float textH,
                              ID2D1Brush* brush, ID2D1Brush* outline, ID2D1Brush* glow) {
        return lyricTextRenderer_.textFxBitmap(lyricTextContext(nullptr), layout, textW, textH,
                                               brush, outline, glow);
    }

    // 滚动文本左缘渐隐画笔：固定两停止点（透明 → 不透明），创建一次终身复用，
    // 几何完全由每帧移动渐变轴实现

    ID2D1LinearGradientBrush* ensureSongInfoDividerBrush() {
        if (songInfoDividerBrush_.Get())
            return songInfoDividerBrush_.Get();
        auto* rt = drawTarget();
        if (!rt)
            return nullptr;

        const D2D1_COLOR_F base = brushDim_.Get()
                                      ? brushDim_->GetColor()
                                      : (lightTheme_ ? D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.75f)
                                                     : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.65f));
        const float peakAlpha = std::clamp(base.a * 0.72f, 0.0f, 1.0f);
        const D2D1_GRADIENT_STOP stops[] = {
            {0.0f, D2D1::ColorF(base.r, base.g, base.b, 0.0f)},
            {0.18f, D2D1::ColorF(base.r, base.g, base.b, peakAlpha * 0.42f)},
            {0.50f, D2D1::ColorF(base.r, base.g, base.b, peakAlpha)},
            {0.82f, D2D1::ColorF(base.r, base.g, base.b, peakAlpha * 0.42f)},
            {1.0f, D2D1::ColorF(base.r, base.g, base.b, 0.0f)},
        };
        ID2D1GradientStopCollection* stopCollection = nullptr;
        if (FAILED(rt->CreateGradientStopCollection(stops, _countof(stops), &stopCollection)) ||
            !stopCollection)
            return nullptr;

        const HRESULT hr =
            rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(
                                              D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(0.0f, 1.0f)),
                                          D2D1::BrushProperties(), stopCollection,
                                          songInfoDividerBrush_.ReleaseAndGetAddressOf());
        stopCollection->Release();
        return FAILED(hr) ? nullptr : songInfoDividerBrush_.Get();
    }

    void drawSongInfoDivider(float dividerStartX, float h, float gapWidth = kSongInfoLyricGap,
                             bool vertical = false) {
        auto* rt = drawTarget();
        if (!rt || scene_ == DisplayScene::Idle || h <= 2.0f || gapWidth <= kSongInfoDividerWidth)
            return;

        const float top = std::min(kSongInfoDividerInset, h * 0.25f);
        const float bottom = std::max(top + kSongInfoDividerWidth, h - top);
        if (bottom <= top)
            return;
        auto* brush = ensureSongInfoDividerBrush();
        if (!brush)
            return;

        brush->SetStartPoint(vertical ? D2D1::Point2F(top, 0.0f) : D2D1::Point2F(0.0f, top));
        brush->SetEndPoint(vertical ? D2D1::Point2F(bottom, 0.0f) : D2D1::Point2F(0.0f, bottom));
        const float x = dividerStartX + (gapWidth - kSongInfoDividerWidth) * 0.5f;
        const auto rect = vertical ? D2D1::RectF(top, x, bottom, x + kSongInfoDividerWidth)
                                   : D2D1::RectF(x, top, x + kSongInfoDividerWidth, bottom);
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(rect, kSongInfoDividerWidth * 0.5f, kSongInfoDividerWidth * 0.5f),
            brush);
    }

    // 区域内左缘渐隐：渐隐带宽度随滚出量从 0 长到 fadeW，且左缘处透明度恒为 0。
    // 若让整个渐隐带按滚出量淡入，则滚出不足 fadeW 时左缘仍有残余不透明度，
    // 半截字符会在边界硬裁剪处留下一条竖线

    // 右缘渐隐带画笔：渐隐带完全位于可视区右缘之外（rightEdge 起 extend 宽），
    // 可读区域内文字始终全不透明，只有越过边界的部分向外渐隐


    // 竖排滚动文本的两侧渐隐几何。竖排跑马灯向下滚动（offset > 0）：内容从底部
    // 滚出、顶部滚入；逐字跟随向上回收（offset < 0）：从顶部滚出、底部滚入。
    // 与横向同一套语义：滚出侧在区域内渐隐（带宽随滚出量从 0 建立；每日一言这类
    // 内容确定的无限循环跑马灯恒定保持，避免绕回时渐隐消失再出现），滚入侧借位
    // 到可视区外渐隐，可读区域内文字始终全不透明


    // 竖排滚出侧渐隐画笔：复用横向左缘画笔（停止点 0=透明 1=不透明），
    // 每帧改设竖向渐变轴；边界处透明度恒为 0，半截字符不会在边界留下亮线

    // 竖排滚入侧借位渐隐画笔：复用横向右缘画笔（停止点 0=不透明 1=透明），
    // 渐隐带完全位于可视区之外（edgeY 起向外 extend 宽）

    bool lyricEffectEnabled(LyricEffect effect) const {
        lyricEffectsRenderer_.setContext(lyricEffectsContext());
        return lyricEffectsRenderer_.lyricEffectEnabled(effect);
    }

    bool lyricStarEnabled(int lineIndex) const {
        lyricEffectsRenderer_.setContext(lyricEffectsContext());
        return lyricEffectsRenderer_.lyricStarEnabled(lineIndex);
    }

    float lyricStarRadius() const { return LyricEffectsRenderer::starRadius(fontSize_); }

    float lyricStarTextShift(IDWriteTextLayout* layout) const {
        // 歌词面板的焦点行上方留有相邻行的位置，不需要为星尘下沉文字。
        if (isFloatingPanel())
            return 0.0f;
        const bool outgoing = layout == typesetter_.resources().outgoingLyricLayout_.Get() ||
                              layout == typesetter_.resources().outgoingSecondaryLayout_.Get();
        const bool current = layout == typesetter_.resources().lyricLayout_.Get() ||
                             layout == typesetter_.resources().secondaryLayout_.Get();
        const int line = outgoing  ? outgoingLyricEffectLine_
                         : current ? lyricEffectLayoutLine_
                                   : -1;
        if (!lyricStarEnabled(line))
            return 0.0f;
        const float blockH =
            outgoing
                ? outgoingLyricHeight_ + (typesetter_.resources().outgoingSecondaryLayout_.Get()
                                              ? 1.0f + outgoingSecondaryHeight_
                                              : 0.0f)
                : lyricHeight_ + (typesetter_.resources().secondaryLayout_.Get()
                                      ? 1.0f + secondaryHeight_
                                      : 0.0f);
        const float h = lastPxH_ / scale();
        return std::min(8.0f, std::max(0.0f, (h - blockH) * 0.5f - 2.0f));
    }

    void syncLyricEffectClock(int64_t position, bool playing, bool reset = false) {
        lyricEffectsRenderer_.setContext(lyricEffectsContext(drawTarget()));
        lyricEffectsRenderer_.syncLyricEffectClock(position, playing, reset);
        if (lyricEffectsRenderer_.consumeRedraw())
            requestFrame();
    }

    void setLyricEffects(uint32_t effects) {
        effects &= kLyricEffectsMask;
        if (lyricEffects_ == effects)
            return;
        lyricEffects_ = effects;
        clearLyricEffectGeometry();
        syncLyricEffectClock(positionMs_, media.playing, true);
        if (isLyricDCompActive()) {
            renderer.clearTransitionLayers();
            clearLyricDCompState();
        }
        clearSongTransitionLayers();
        requestFrameAndFlush();
    }

    void setLyricEasterEggs(bool on) {
        if (lyricEasterEggs_ == on)
            return;
        lyricEasterEggs_ = on;
        clearLyricEffectGeometry();
        syncLyricEffectClock(positionMs_, media.playing, true);
        requestFrameAndFlush();
    }

    bool lyricEffectsAnimating() const {
        lyricEffectsRenderer_.setContext(lyricEffectsContext());
        return lyricEffectsRenderer_.lyricEffectsAnimating();
    }

    void clearLyricEffectGeometry() {
        lyricEffectsRenderer_.setContext(lyricEffectsContext(drawTarget()));
        lyricEffectsRenderer_.clearLyricEffectGeometry();
        if (lyricEffectsRenderer_.consumeRedraw())
            requestFrame();
    }

    float lyricEffectProgress(int lineIndex) {
        lyricEffectsRenderer_.setContext(lyricEffectsContext(drawTarget()));
        return lyricEffectsRenderer_.lyricEffectProgress(lineIndex);
    }

    // 所有坐标均在实际文字布局的局部空间，复用调用方的缩放、旋转和渐隐裁剪。
    // rangeStart/rangeSize 把中英混排竖栏的每一段映射回同一句时间轴。
    void drawLyricOverlay(IDWriteTextLayout* layout, int lineIndex, float x, float y, float width,
                          float height, bool vertical, float opacity, float progress,
                          bool foreground, float rangeStart = 0.0f, float rangeSize = 1.0f) {
        lyricEffectsRenderer_.setContext(lyricEffectsContext(drawTarget()));
        lyricEffectsRenderer_.drawLyricOverlay(layout, lineIndex, x, y, width, height, vertical,
                                               opacity, progress, foreground, rangeStart,
                                               rangeSize);
        if (lyricEffectsRenderer_.consumeRedraw())
            requestFrame();
    }

    LyricTextDrawContext lyricTextContext(IDWriteTextLayout* layout) {
        const bool liquidFill =
            scene_ == DisplayScene::Lyrics && !isMinimalMode() &&
            (lyricEffects_ & lyricEffectBit(LyricEffect::LiquidFill)) != 0;
        const float liquidPhase =
            clientAnimations_ ? static_cast<float>(positionMs_ % 60000LL) * 0.001f : 0.0f;
        return {drawTarget(),
                &typesetter_.resources(),
                lyricEffectsRenderer_,
                dpi_,
                fontSize_,
                lastPxW_ / scale(),
                layout ? lyricStarTextShift(layout) : 0.0f,
                lyricEffectLayoutLine_,
                outgoingLyricEffectLine_,
                lyricEffects_,
                scene_ == DisplayScene::Lyrics && appearance_ && appearance_->lyricPlayedGradient,
                currentLyricColor(),
                lyricColorAnimating(),
                brushLyric_.Get(),
                liquidFill,
                liquidPhase,
                effectiveBackdropContext()};
    }

    void drawScrollingText(IDWriteTextLayout* layout, float textW, float textH, float areaW,
                           float x, float y, float offset, ID2D1Brush* brush,
                           ID2D1Brush* outline = nullptr, ID2D1Brush* glow = nullptr,
                           ID2D1Brush* karaokeBrush = nullptr, float karaokeX = 0.0f,
                           float opacity = 1.0f, LyricAlignment alignment = LyricAlignment::Center,
                           bool singleCopy = false, float rightExtend = 0.0f,
                           float leftFadeDip = 0.0f, float centerAnchor = -1.0f) {
        const auto context = lyricTextContext(layout);
        lyricEffectsRenderer_.setContext(lyricEffectsContext(drawTarget()));
        lyricTextRenderer_.drawScrollingText(context, layout, textW, textH, areaW, x, y, offset,
                                             brush, outline, glow, karaokeBrush, karaokeX, opacity,
                                             alignment, singleCopy, rightExtend, leftFadeDip,
                                             centerAnchor);
        if (lyricEffectsRenderer_.consumeRedraw())
            requestFrame();
    }

    void drawVerticalScrollingText(
        IDWriteTextLayout* layout, float textW, float textH, float areaH, float x, float y,
        float offset, ID2D1Brush* brush, ID2D1Brush* outline = nullptr, ID2D1Brush* glow = nullptr,
        ID2D1Brush* karaokeBrush = nullptr, float karaokeX = 0.0f, float opacity = 1.0f,
        LyricAlignment alignment = LyricAlignment::Center, bool singleCopy = false,
        bool rotated = false, float topExtend = 0.0f, float bottomExtend = 0.0f,
        bool skipSlotClip = false, float slotY = -1.0f, int effectLine = -1,
        float effectRangeStart = 0.0f, float effectRangeSize = 1.0f, float effectProgress = -1.0f,
        bool scrollUp = false) {
        const auto context = lyricTextContext(layout);
        lyricEffectsRenderer_.setContext(lyricEffectsContext(drawTarget()));
        lyricTextRenderer_.drawVerticalScrollingText(
            context, layout, textW, textH, areaH, x, y, offset, brush, outline, glow, karaokeBrush,
            karaokeX, opacity, alignment, singleCopy, rotated, topExtend, bottomExtend,
            skipSlotClip, slotY, effectLine, effectRangeStart, effectRangeSize, effectProgress,
            scrollUp);
        if (lyricEffectsRenderer_.consumeRedraw())
            requestFrame();
    }

    void drawVerticalLyricParts(const std::vector<VerticalLyricPart>& parts, float blockH,
                                float areaH, float railW, float y, float offset, ID2D1Brush* brush,
                                ID2D1Brush* outline = nullptr, ID2D1Brush* glow = nullptr,
                                ID2D1Brush* karaokeBrush = nullptr, float karaokeProgress = 0.0f,
                                float opacity = 1.0f, bool singleCopy = false,
                                float topExtend = 0.0f, float bottomExtend = 0.0f,
                                float slotY = -1.0f, float railX = 0.0f, bool scrollUp = false) {
        const auto context = lyricTextContext(nullptr);
        lyricEffectsRenderer_.setContext(lyricEffectsContext(drawTarget()));
        lyricTextRenderer_.drawVerticalLyricParts(
            context, parts, blockH, areaH, railW, y, offset, brush, outline, glow, karaokeBrush,
            karaokeProgress, opacity, singleCopy, topExtend, bottomExtend, slotY, railX, scrollUp);
        if (lyricEffectsRenderer_.consumeRedraw())
            requestFrame();
    }

    void drawVerticalLyrics(const VerticalLayout& layout) {
        auto* rt = drawTarget();
        if (!rt || !lyricAreaVisible_ || layout.lyricBottom <= layout.lyricY)
            return;

        const float areaH = layout.lyricBottom - layout.lyricY;
        const bool idleScene = scene_ == DisplayScene::Idle;
        ID2D1Brush* primaryBrush =
            idleScene ? static_cast<ID2D1Brush*>(brushText_.Get())
                      : static_cast<ID2D1Brush*>(brushLyric_.Get() ? brushLyric_.Get()
                                                                   : brushText_.Get());
        const bool outgoingIdleScene = sceneTransition_.outgoingScene() == DisplayScene::Idle;
        ID2D1Brush* outgoingBrush =
            outgoingIdleScene ? static_cast<ID2D1Brush*>(brushText_.Get()) : primaryBrush;
        ID2D1Brush* effectOutline = !idleScene && lyricOutline_
                                        ? static_cast<ID2D1Brush*>(brushLyricOutline_.Get())
                                        : nullptr;
        ID2D1Brush* effectGlow =
            !idleScene && lyricGlow_ ? static_cast<ID2D1Brush*>(brushLyricGlow_.Get()) : nullptr;
        ID2D1Brush* outgoingOutline = !outgoingIdleScene && lyricOutline_
                                          ? static_cast<ID2D1Brush*>(brushLyricOutline_.Get())
                                          : nullptr;
        ID2D1Brush* outgoingGlow = !outgoingIdleScene && lyricGlow_
                                       ? static_cast<ID2D1Brush*>(brushLyricGlow_.Get())
                                       : nullptr;
        const LyricAlignment alignment = LyricAlignment::Center;

        auto drawLine = [&](IDWriteTextLayout* textLayout,
                            const std::vector<VerticalLyricPart>* parts, float textW, float textH,
                            const VerticalLyricColumns& columns, float y, float offset,
                            ID2D1Brush* brush, float opacity, bool singleCopy, bool rotated,
                            ID2D1Brush* outline, ID2D1Brush* glow, ID2D1Brush* karaokeBrush,
                            float karaokeProgress) {
            // 滚入侧借位宽度：与竖排各区间距一致（封面与歌词间、歌词与底部/控件间
            // 均为 6 dip 或窗口边缘内边距），渐隐带不外溢到封面/控件上。
            // slotY 始终传歌词槽顶：转场期间 y 随动画移动，但裁剪/渐隐锚定歌词槽
            // 翻译列或歌曲信息列占用左侧时，主歌词只使用右侧的列宽。
            const float railW = columns.hasSecondary() || columns.primaryX > 0.0f
                                    ? columns.primaryWidth
                                    : layout.w;
            if (parts && !parts->empty()) {
                drawVerticalLyricParts(*parts, textH, areaH, railW, y, offset, brush, outline,
                                       glow, karaokeBrush, karaokeProgress, opacity, singleCopy,
                                       kVerticalLyricGap, kVerticalLyricGap, layout.lyricY,
                                       columns.primaryX, columns.primaryScrollUp);
                return;
            }
            // 旋转英文的实际横向宽度通常小于任务栏槽宽，单独居中，避免整句贴在
            // 侧边栏外沿；中文逐字布局本身已经使用完整槽宽。
            const float textX = columns.primaryX + (rotated ? (railW - textW) * 0.5f : 0.0f);
            drawVerticalScrollingText(textLayout, textW, textH, areaH, textX, y, offset, brush,
                                      outline, glow, karaokeBrush, karaokeProgress, opacity,
                                      alignment, singleCopy, rotated, kVerticalLyricGap,
                                      kVerticalLyricGap, false, layout.lyricY);
        };

        const auto drawSecondary = [&](const std::vector<VerticalLyricPart>& parts,
                                       const VerticalLyricColumns& columns, float y, float offset,
                                       float opacity, bool singleCopy) {
            if (parts.empty())
                return;
            drawVerticalLyricParts(parts, columns.secondaryHeight, areaH, columns.secondaryWidth,
                                   y, offset, secondaryTextBrush(), nullptr, nullptr, nullptr,
                                   0.0f, opacity, singleCopy, kVerticalLyricGap, kVerticalLyricGap,
                                   layout.lyricY, columns.secondaryX, true);
        };

        auto verticalKaraokeProgress = [&](float karaokeX) {
            return lyricWidth_ > 0.0f ? std::clamp(karaokeX / lyricWidth_, 0.0f, 1.0f) : 0.0f;
        };

        // 不再使用整段统一裁剪：各绘制路径自带裁剪/渐隐图层，滚入侧借位内容
        // 需要画出可视槽之外才能形成渐隐带
        if (isLyricTransitionActive() &&
            (transition_.hideOutgoing() ||
             typesetter_.resources().outgoingVerticalLyricLayout_.Get() ||
             !typesetter_.resources().outgoingVerticalLyricParts_.empty())) {
            const LyricTransitionSample transition = lyricTransitionSample();
            const float travel = std::clamp(areaH * 0.24f, 18.0f, 48.0f);
            const float direction = transition_.direction() >= 0 ? 1.0f : -1.0f;
            const float oldY = layout.lyricY - direction * travel * transition.movement;
            const float newY =
                transition_.hideOutgoing()
                    ? layout.lyricY
                    : layout.lyricY + direction * travel * (1.0f - transition.movement);
            if (!transition_.hideOutgoing()) {
                drawLine(typesetter_.resources().outgoingVerticalLyricLayout_.Get(),
                         &typesetter_.resources().outgoingVerticalLyricParts_,
                         outgoingVerticalLyricWidth_, outgoingVerticalLyricHeight_,
                         outgoingVerticalLyricColumns_, oldY, outgoingLyricScrollOffset_,
                         outgoingBrush, 1.0f - transition.fadeOut, !outgoingLyricDualCopy_,
                         outgoingVerticalLyricRotated_, outgoingOutline, outgoingGlow, nullptr,
                         0.0f);
                drawSecondary(typesetter_.resources().outgoingVerticalSecondaryParts_,
                              outgoingVerticalLyricColumns_, oldY, outgoingSecondaryScrollOffset_,
                              1.0f - transition.fadeOut, !outgoingSecondaryDualCopy_);
            }

            const bool incomingKaraoke = !idleScene && karaokeFillActive();
            const float incomingKaraokeX = incomingKaraoke ? karaokeFillX() : 0.0f;
            drawLine(typesetter_.resources().verticalLyricLayout_.Get(),
                     &typesetter_.resources().verticalLyricParts_, verticalLyricWidth_,
                     verticalLyricHeight_, verticalLyricColumns_, newY, scroll_.lyric(),
                     incomingKaraoke ? static_cast<ID2D1Brush*>(brushLyricDim_.Get())
                                     : primaryBrush,
                     transition.fadeIn, true, verticalLyricRotated_, effectOutline, effectGlow,
                     incomingKaraoke ? static_cast<ID2D1Brush*>(brushLyric_.Get()) : nullptr,
                     verticalKaraokeProgress(incomingKaraokeX));
            drawSecondary(typesetter_.resources().verticalSecondaryParts_, verticalLyricColumns_,
                          newY, scroll_.secondary(), transition.fadeIn, true);
        } else if (typesetter_.resources().verticalLyricLayout_.Get() ||
                   !typesetter_.resources().verticalLyricParts_.empty()) {
            const auto interlude = currentInterludeState();
            const bool karaoke = !idleScene && karaokeFillActive();
            const float karaokeX = karaoke ? karaokeFillX() : 0.0f;
            if (!interlude.active || interlude.textOpacity > 0.01f) {
                const float textAlpha = interlude.active ? interlude.textOpacity : 1.0f;
                drawLine(typesetter_.resources().verticalLyricLayout_.Get(),
                         &typesetter_.resources().verticalLyricParts_, verticalLyricWidth_,
                         verticalLyricHeight_, verticalLyricColumns_, layout.lyricY, scroll_.lyric(),
                         karaoke ? static_cast<ID2D1Brush*>(brushLyricDim_.Get()) : primaryBrush,
                         textAlpha, !scroll_.lyricDualCopy(), verticalLyricRotated_, effectOutline,
                         effectGlow,
                         karaoke ? static_cast<ID2D1Brush*>(brushLyric_.Get()) : nullptr,
                         verticalKaraokeProgress(karaokeX));
                drawSecondary(typesetter_.resources().verticalSecondaryParts_, verticalLyricColumns_,
                              layout.lyricY, scroll_.secondary(), textAlpha,
                              !scroll_.secondaryDualCopy());
            }
            if (interlude.active) {
                const float railW = verticalLyricColumns_.hasSecondary() ||
                                            verticalLyricColumns_.primaryX > 0.0f
                                        ? verticalLyricColumns_.primaryWidth
                                        : layout.w;
                drawInterludeIndicator(
                    rt,
                    D2D1::RectF(verticalLyricColumns_.primaryX, layout.lyricY,
                                verticalLyricColumns_.primaryX + railW, layout.lyricBottom),
                    LyricAlignment::Center, true, primaryBrush, interlude);
            }
        }
    }

    LyricAlignment activeLyricAlignment() const {
        if (scene_ == DisplayScene::Idle)
            return idleQuoteAlignment_;
        return isExpandedView() ? LyricAlignment::Center : lyricAlignment_;
    }

    LyricAlignment lyricAlignmentForScene(DisplayScene scene) const {
        if (scene == DisplayScene::Idle)
            return idleQuoteAlignment_;
        return isExpandedView() ? LyricAlignment::Center : lyricAlignment_;
    }

    void drawLyricScrollingTextAligned(IDWriteTextLayout* layout, float textW, float textH,
                                       float areaW, float x, float y, float offset,
                                       ID2D1Brush* brush, ID2D1Brush* outline, ID2D1Brush* glow,
                                       ID2D1Brush* karaokeBrush, float karaokeX, float opacity,
                                       LyricAlignment alignment, bool singleCopy = false) {
        // 左缘渐隐宽度分场景：歌曲信息可见时用与分隔间距一致的 8 dip，且渐隐始终
        // 在歌词区域内，文字不会画进信息区；信息区隐藏时用默认宽度
        const float leftFadeDip =
            (songInfoColumnShown() || pinnedInlineControlsForScene(scene_)) &&
                    scene_ != DisplayScene::Idle
                ? kTextPadding
                : 0.0f;
        const float centerAnchor = immersiveLyricCenterX();
        const auto& resources = typesetter_.resources();
        bool layoutDualCopy = false;
        if (!singleCopy) {
            if (layout == resources.lyricLayout_.Get())
                layoutDualCopy = scroll_.lyricDualCopy();
            else if (layout == resources.secondaryLayout_.Get())
                layoutDualCopy = scroll_.secondaryDualCopy();
            else if (layout == resources.outgoingLyricLayout_.Get())
                layoutDualCopy = outgoingLyricDualCopy_;
            else if (layout == resources.outgoingSecondaryLayout_.Get())
                layoutDualCopy = outgoingSecondaryDualCopy_;
        }
        drawScrollingText(layout, textW, textH, areaW, x, y, offset, brush, outline, glow,
                          karaokeBrush, karaokeX, opacity, alignment, !layoutDualCopy, kTextPadding,
                          leftFadeDip, centerAnchor);
    }

    void drawLyricScrollingText(IDWriteTextLayout* layout, float textW, float textH, float areaW,
                                float x, float y, float offset, ID2D1Brush* brush,
                                ID2D1Brush* outline = nullptr, ID2D1Brush* glow = nullptr,
                                ID2D1Brush* karaokeBrush = nullptr, float karaokeX = 0.0f,
                                float opacity = 1.0f, bool singleCopy = false) {
        drawLyricScrollingTextAligned(layout, textW, textH, areaW, x, y, offset, brush, outline,
                                      glow, karaokeBrush, karaokeX, opacity, activeLyricAlignment(),
                                      singleCopy);
    }

    void drawScaledScrollingText(IDWriteTextLayout* layout, float textW, float textH, float areaW,
                                 float x, float y, float offset, ID2D1Brush* brush, float opacity,
                                 float scale, ID2D1Brush* outline = nullptr,
                                 ID2D1Brush* glow = nullptr, ID2D1Brush* karaokeBrush = nullptr,
                                 float karaokeX = 0.0f, bool singleCopy = false,
                                 float visibleW = 0.0f) {
        auto* rt = drawTarget();
        if (!rt || !layout || areaW <= 0.0f)
            return;
        if (scale >= 0.999f) {
            drawLyricScrollingText(layout, textW, textH, areaW, x, y, offset, brush, outline, glow,
                                   karaokeBrush, karaokeX, opacity, singleCopy);
            return;
        }

        float anchorX = x + areaW * 0.5f;
        if (activeLyricAlignment() == LyricAlignment::Left)
            anchorX = x;
        else if (activeLyricAlignment() == LyricAlignment::Right)
            anchorX = x + areaW;
        else if (const float centerAnchor = immersiveLyricCenterX(); centerAnchor >= 0.0f)
            anchorX = centerAnchor;
        const D2D1_POINT_2F anchor = D2D1::Point2F(anchorX, y + textH * 0.5f);
        // 外层裁剪先在最终窗口坐标中固定下来，再缩放文字。否则裁剪矩形会和文字
        // 一起围绕任务栏中心缩放；沉浸 / Dock 的歌词安全区左右不对称时，右边界
        // 会短暂移入频谱、时钟和控件区域，转场结束恢复普通裁剪时形成闪烁。
        const int effectLine = layout == typesetter_.resources().lyricLayout_.Get()
                                   ? lyricEffectLayoutLine_
                               : layout == typesetter_.resources().outgoingLyricLayout_.Get()
                                   ? outgoingLyricEffectLine_
                                   : -1;
        const float starPad =
            lyricStarEnabled(effectLine) ? lyricStarRadius() * 2.0f + 10.0f : 0.0f;
        const float textShift = lyricStarTextShift(layout);
        lyricEffectsRenderer_.setContext(lyricEffectsContext(rt));
        const float wavePad = lyricEffectsRenderer_.wordWaveEnabled(effectLine) ? 2.0f : 0.0f;
        const D2D1_RECT_F safeClip =
            D2D1::RectF(x, y - starPad - wavePad, x + areaW + kTextPadding,
                         y + textH + textShift + wavePad);
        rt->PushAxisAlignedClip(safeClip, D2D1_ANTIALIAS_MODE_ALIASED);
        // visibleW 是转场期间可见的文本坐标宽度；缩放轴与歌词的实际居中锚点
        // 保持一致，避免新旧两句在入场时发生横向漂移。
        const float drawW = visibleW > 0.0f ? visibleW : areaW;
        D2D1_MATRIX_3X2_F previous{};
        rt->GetTransform(&previous);
        rt->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale, anchor) * previous);
        drawLyricScrollingText(layout, textW, textH, drawW, x, y, offset, brush, outline, glow,
                               karaokeBrush, karaokeX, opacity, singleCopy);
        rt->SetTransform(previous);
        rt->PopAxisAlignedClip();
    }

    void drawDoubleLineLyrics(float lyricAreaX, float lyricAreaW, float h,
                              ID2D1Brush* primaryBrush) {
        if (!typesetter_.resources().lyricLayout_.Get())
            return;

        const float lyricBlockH = lyricHeight_ + (typesetter_.resources().nextLyricLayout_.Get()
                                                      ? kLyricPreviewGap + nextLyricHeight_
                                                      : 0.0f);
        const float coreY = h * 0.5f - lyricBlockH * 0.5f;
        ID2D1Brush* coreBrush = primaryBrush        ? primaryBrush
                                : brushLyric_.Get() ? static_cast<ID2D1Brush*>(brushLyric_.Get())
                                                    : static_cast<ID2D1Brush*>(brushText_.Get());
        ID2D1Brush* previewBrush = brushLyricDim_.Get()
                                       ? static_cast<ID2D1Brush*>(brushLyricDim_.Get())
                                       : static_cast<ID2D1Brush*>(brushDim_.Get());
        ID2D1Brush* effectOutline = scene_ != DisplayScene::Idle && lyricOutline_
                                        ? static_cast<ID2D1Brush*>(brushLyricOutline_.Get())
                                        : nullptr;
        ID2D1Brush* effectGlow = scene_ != DisplayScene::Idle && lyricGlow_
                                     ? static_cast<ID2D1Brush*>(brushLyricGlow_.Get())
                                     : nullptr;
        if (isLyricTransitionActive() &&
            (typesetter_.resources().outgoingLyricLayout_.Get() || transition_.hideOutgoing())) {
            const LyricTransitionSample transition = lyricTransitionSample();
            bool incomingKaraoke = karaokeFillActive();
            ID2D1Brush* incomingBrush =
                incomingKaraoke ? static_cast<ID2D1Brush*>(brushLyricDim_.Get()) : coreBrush;
            float incomingProgX = incomingKaraoke ? karaokeFillX() : 0.0f;
            // 长前奏进入双行或从间奏反向跳转时，目标行之前并未显示在第二行预览区，
            // 直接在目标位置整组平滑渐显，避免从半透明预览态突兀跳入。
            if (transition_.hideOutgoing() &&
                (!transition_.outgoingDoubleLine() || transition_.direction() <= 0)) {
                drawLyricScrollingText(
                    typesetter_.resources().lyricLayout_.Get(), lyricWidth_, lyricHeight_,
                    lyricAreaW, lyricAreaX, coreY, scroll_.lyric(), incomingBrush, effectOutline,
                    effectGlow,
                    incomingKaraoke ? static_cast<ID2D1Brush*>(brushLyric_.Get()) : nullptr,
                    incomingProgX, transition.fadeIn, true);
                if (typesetter_.resources().nextLyricLayout_.Get()) {
                    float nextY = coreY + lyricHeight_ + kLyricPreviewGap;
                    drawLyricScrollingText(
                        typesetter_.resources().nextLyricLayout_.Get(), nextLyricWidth_,
                        nextLyricHeight_, lyricAreaW, lyricAreaX, nextY, 0.0f, previewBrush,
                        secondLineEffect(effectOutline), secondLineEffect(effectGlow), nullptr,
                        0.0f, kLyricPreviewOpacity * transition.fadeIn);
                }
                return;
            }
            const float movementT = transition.movement;
            const float outgoingBlockH =
                outgoingLyricBlockHeight_ > 0.0f ? outgoingLyricBlockHeight_ : outgoingLyricHeight_;
            const float outgoingY = h * 0.5f - outgoingBlockH * 0.5f;
            const float direction = transition_.direction() >= 0 ? 1.0f : -1.0f;
            // 仅当前一句本来是双行预览模式且正向切行时，下一句才位于下方预览位可平滑上移接班；
            // 前一句是带翻译双行、单行或反向切行时，走与普通两行切换一致的整块上下翻页，
            // 避免新句高不透明度叠在前一句翻译上、位移偏短或新预览行延迟闪现。
            const bool promotePreview =
                transition_.outgoingDoubleLine() && transition_.direction() > 0;
            if (!promotePreview) {
                const float travel = std::max(lyricBlockH, outgoingBlockH);
                const float oldShift = -direction * travel * movementT;
                const float newShift = direction * travel * (1.0f - movementT);
                if (!transition_.hideOutgoing() &&
                    typesetter_.resources().outgoingLyricLayout_.Get()) {
                    drawLyricScrollingText(typesetter_.resources().outgoingLyricLayout_.Get(),
                                           outgoingLyricWidth_, outgoingLyricHeight_, lyricAreaW,
                                           lyricAreaX, outgoingY + oldShift,
                                           outgoingLyricScrollOffset_, coreBrush, effectOutline,
                                           effectGlow, nullptr, 0.0f, 1.0f - transition.fadeOut);
                    if (transition_.outgoingDoubleLine() &&
                        typesetter_.resources().outgoingNextLyricLayout_.Get()) {
                        drawLyricScrollingText(
                            typesetter_.resources().outgoingNextLyricLayout_.Get(),
                            outgoingNextLyricWidth_, outgoingNextLyricHeight_, lyricAreaW,
                            lyricAreaX,
                            outgoingY + outgoingLyricHeight_ + kLyricPreviewGap + oldShift, 0.0f,
                            previewBrush, secondLineEffect(effectOutline),
                            secondLineEffect(effectGlow), nullptr, 0.0f,
                            kLyricPreviewOpacity * (1.0f - transition.fadeOut));
                    } else if (typesetter_.resources().outgoingSecondaryLayout_.Get()) {
                        drawLyricScrollingText(typesetter_.resources().outgoingSecondaryLayout_.Get(),
                                               outgoingSecondaryWidth_, outgoingSecondaryHeight_,
                                               lyricAreaW, lyricAreaX,
                                               outgoingY + outgoingLyricHeight_ + 1.0f + oldShift,
                                               outgoingSecondaryScrollOffset_, secondaryTextBrush(),
                                               secondLineEffect(effectOutline),
                                               secondLineEffect(effectGlow), nullptr, 0.0f,
                                               1.0f - transition.fadeOut);
                    }
                }
                drawLyricScrollingText(
                    typesetter_.resources().lyricLayout_.Get(), lyricWidth_, lyricHeight_,
                    lyricAreaW, lyricAreaX, coreY + newShift, scroll_.lyric(), incomingBrush,
                    effectOutline, effectGlow,
                    incomingKaraoke ? static_cast<ID2D1Brush*>(brushLyric_.Get()) : nullptr,
                    incomingProgX, transition.fadeIn, true);
                if (typesetter_.resources().nextLyricLayout_.Get()) {
                    const float nextY = coreY + lyricHeight_ + kLyricPreviewGap + newShift;
                    drawLyricScrollingText(
                        typesetter_.resources().nextLyricLayout_.Get(), nextLyricWidth_,
                        nextLyricHeight_, lyricAreaW, lyricAreaX, nextY, 0.0f, previewBrush,
                        secondLineEffect(effectOutline), secondLineEffect(effectGlow), nullptr,
                        0.0f, kLyricPreviewOpacity * transition.fadeIn, true);
                }
                return;
            }
            const float travel = std::max(outgoingLyricHeight_, lyricHeight_) + kLyricPreviewGap;
            const float oldShift = -direction * travel * movementT;
            const float incomingStartY = outgoingY + outgoingLyricHeight_ + kLyricPreviewGap;
            const float incomingY = incomingStartY + (coreY - incomingStartY) * movementT;
            const float previewScale = lyricPreviewScale();
            const float incomingScale = previewScale + (1.0f - previewScale) * movementT;
            // y 是主字号布局的位置；缩小时校正半个缩放差，使视觉中心跟随位移而不跳动。
            const float scaledIncomingY = incomingY - lyricHeight_ * (1.0f - incomingScale) * 0.5f;

            // 超出部分的消失与第二行上移同步：转场起点取预览期实际可见的右边界
            // （预览放得下=整行可见；放不下=预览渐隐位置，均换算到核心行文本坐标），
            // 随转场进度收敛到核心行可视宽，避免动画第一帧尾部瞬间消失。
            float incomingVisibleW = 0.0f;
            if (lyricWidth_ > lyricAreaW) {
                // 当前缩放比例下恰好覆盖歌词安全区所需的文本坐标宽度。
                // 使用实时比例而不是对两个宽度线性插值，避免中间帧的可见宽度
                // 反而大于安全区，并由外层固定裁剪保证不会侵入右侧固定内容。
                incomingVisibleW = std::min(lyricWidth_, lyricAreaW / incomingScale);
            }

            // 下一行在转场前已经位于核心行下方；转场从这个位置接入核心，避免跳变。
            if (!transition_.hideOutgoing() && typesetter_.resources().outgoingLyricLayout_.Get()) {
                drawLyricScrollingText(typesetter_.resources().outgoingLyricLayout_.Get(),
                                       outgoingLyricWidth_, outgoingLyricHeight_, lyricAreaW,
                                       lyricAreaX, outgoingY + oldShift, outgoingLyricScrollOffset_,
                                       coreBrush, effectOutline, effectGlow, nullptr, 0.0f,
                                       1.0f - transition.fadeOut);
            }
            drawScaledScrollingText(
                typesetter_.resources().lyricLayout_.Get(), lyricWidth_, lyricHeight_, lyricAreaW,
                lyricAreaX, scaledIncomingY, scroll_.lyric(), incomingBrush,
                kLyricPreviewOpacity + (1.0f - kLyricPreviewOpacity) * transition.fadeIn,
                incomingScale, effectOutline, effectGlow,
                incomingKaraoke ? static_cast<ID2D1Brush*>(brushLyric_.Get()) : nullptr,
                incomingProgX, true, incomingVisibleW);
            return;
        }

        // 核心行仍保留原有逐字高亮；长间奏期间主行平滑切入三点呼吸脉动，第二行继续保留下一句预览。
        const auto interlude = currentInterludeState();
        bool karaoke = karaokeFillActive();
        float progX = karaoke ? karaokeFillX() : 0.0f;
        if (!interlude.active || interlude.textOpacity > 0.01f) {
            drawLyricScrollingText(
                typesetter_.resources().lyricLayout_.Get(), lyricWidth_, lyricHeight_, lyricAreaW,
                lyricAreaX, coreY, scroll_.lyric(),
                karaoke ? static_cast<ID2D1Brush*>(brushLyricDim_.Get()) : coreBrush, effectOutline,
                effectGlow, karaoke ? static_cast<ID2D1Brush*>(brushLyric_.Get()) : nullptr, progX,
                interlude.active ? interlude.textOpacity : 1.0f);
        }
        if (interlude.active) {
            drawInterludeIndicator(drawTarget(),
                                   D2D1::RectF(lyricAreaX, coreY, lyricAreaX + lyricAreaW,
                                               coreY + lyricHeight_),
                                   activeLyricAlignment(), false, coreBrush, interlude);
        }

        if (typesetter_.resources().nextLyricLayout_.Get()) {
            float nextY = coreY + lyricHeight_ + kLyricPreviewGap;
            drawLyricScrollingText(typesetter_.resources().nextLyricLayout_.Get(), nextLyricWidth_,
                                   nextLyricHeight_, lyricAreaW, lyricAreaX, nextY, 0.0f,
                                   previewBrush, secondLineEffect(effectOutline),
                                   secondLineEffect(effectGlow), nullptr, 0.0f,
                                   kLyricPreviewOpacity);
        }
    }

    // 每日一言与歌词属于任务栏的两个展示场景。场景切换时内容层与外层尺寸
    // 使用同一段转场时序，旧内容仍按切换前的内容区绘制，避免水平布局跳变。
    void drawSceneTransition(float w, float lyricAreaX, float lyricAreaW, float h,
                             float lyricBlockH) {
        auto* rt = drawTarget();
        if (!rt || !typesetter_.resources().lyricLayout_.Get() ||
            !typesetter_.resources().outgoingLyricLayout_.Get() || lastPxW_ <= 0 || lastPxH_ <= 0)
            return;

        const int outgoingPxW =
            sceneTransition_.fromWidth() > 0 ? sceneTransition_.fromWidth() : lastLogicalPxW_;
        const int outgoingPxH =
            sceneTransition_.fromHeight() > 0 ? sceneTransition_.fromHeight() : lastLogicalPxH_;
        const LyricArea outgoingArea =
            lyricAreaForScene(sceneTransition_.outgoingScene(), outgoingPxW, outgoingPxH);
        const LyricTransitionSample transition = lyricTransitionSample();
        const float movementT = transition.movement;
        const float direction = transition_.direction() >= 0 ? 1.0f : -1.0f;
        const bool incomingDoubleLine =
            useDoubleLineLyrics() && typesetter_.resources().nextLyricLayout_.Get();
        const float incomingBlockH =
            incomingDoubleLine ? lyricHeight_ + kLyricPreviewGap + nextLyricHeight_ : lyricBlockH;
        const float outgoingPreviewH =
            transition_.outgoingDoubleLine() &&
                    typesetter_.resources().outgoingNextLyricLayout_.Get()
                ? kLyricPreviewGap + outgoingNextLyricHeight_
            : typesetter_.resources().outgoingSecondaryLayout_.Get()
                ? 1.0f + outgoingSecondaryHeight_
                : 0.0f;
        const float outgoingBlockH = outgoingLyricBlockHeight_ > 0.0f
                                         ? outgoingLyricBlockHeight_
                                         : outgoingLyricHeight_ + outgoingPreviewH;
        const float outgoingY =
            lyricCenterY(sceneTransition_.outgoingScene(), h) - outgoingBlockH * 0.5f;
        const float incomingY = lyricCenterY(scene_, h) - incomingBlockH * 0.5f;
        const float travel = std::max(incomingBlockH, outgoingBlockH);
        const float oldShift = -direction * travel * movementT;
        const float newShift = direction * travel * (1.0f - movementT);

        auto primaryBrushForScene = [this](DisplayScene scene) -> ID2D1Brush* {
            if (scene == DisplayScene::Idle)
                return brushText_.Get();
            return brushLyric_.Get() ? static_cast<ID2D1Brush*>(brushLyric_.Get())
                                     : static_cast<ID2D1Brush*>(brushText_.Get());
        };
        const bool outgoingEffects = sceneTransition_.outgoingScene() != DisplayScene::Idle;
        const bool incomingEffects = scene_ != DisplayScene::Idle;
        ID2D1Brush* outgoingBrush = primaryBrushForScene(sceneTransition_.outgoingScene());
        ID2D1Brush* incomingBrush = primaryBrushForScene(scene_);
        ID2D1Brush* outgoingOutline =
            outgoingEffects && lyricOutline_ ? brushLyricOutline_.Get() : nullptr;
        ID2D1Brush* outgoingGlow = outgoingEffects && lyricGlow_ ? brushLyricGlow_.Get() : nullptr;
        ID2D1Brush* incomingOutline =
            incomingEffects && lyricOutline_ ? brushLyricOutline_.Get() : nullptr;
        ID2D1Brush* incomingGlow = incomingEffects && lyricGlow_ ? brushLyricGlow_.Get() : nullptr;

        const bool incomingKaraoke = scene_ == DisplayScene::Lyrics && karaokeFillActive();
        if (incomingKaraoke)
            incomingBrush = brushLyricDim_.Get();
        const float incomingProgX = incomingKaraoke ? karaokeFillX() : 0.0f;

        rt->PushAxisAlignedClip(D2D1::RectF(0.0f, 0.0f, w, h), D2D1_ANTIALIAS_MODE_ALIASED);
        drawLyricScrollingTextAligned(
            typesetter_.resources().outgoingLyricLayout_.Get(), outgoingLyricWidth_,
            outgoingLyricHeight_, outgoingArea.w, outgoingArea.x, outgoingY + oldShift,
            outgoingLyricScrollOffset_, outgoingBrush, outgoingOutline, outgoingGlow, nullptr, 0.0f,
            1.0f - transition.fadeOut, lyricAlignmentForScene(sceneTransition_.outgoingScene()));
        if (transition_.outgoingDoubleLine() &&
            typesetter_.resources().outgoingNextLyricLayout_.Get()) {
            ID2D1Brush* previewBrush = brushLyricDim_.Get()
                                           ? static_cast<ID2D1Brush*>(brushLyricDim_.Get())
                                           : static_cast<ID2D1Brush*>(brushDim_.Get());
            drawLyricScrollingTextAligned(
                typesetter_.resources().outgoingNextLyricLayout_.Get(), outgoingNextLyricWidth_,
                outgoingNextLyricHeight_, outgoingArea.w, outgoingArea.x,
                outgoingY + outgoingLyricHeight_ + kLyricPreviewGap + oldShift, 0.0f, previewBrush,
                secondLineEffect(outgoingOutline), secondLineEffect(outgoingGlow), nullptr, 0.0f,
                kLyricPreviewOpacity * (1.0f - transition.fadeOut),
                lyricAlignmentForScene(sceneTransition_.outgoingScene()), true);
        } else if (typesetter_.resources().outgoingSecondaryLayout_.Get()) {
            drawLyricScrollingTextAligned(
                typesetter_.resources().outgoingSecondaryLayout_.Get(), outgoingSecondaryWidth_,
                outgoingSecondaryHeight_, outgoingArea.w, outgoingArea.x,
                outgoingY + outgoingLyricHeight_ + 1.0f + oldShift, outgoingSecondaryScrollOffset_,
                secondaryTextBrush(), secondLineEffect(outgoingOutline),
                secondLineEffect(outgoingGlow), nullptr, 0.0f, 1.0f - transition.fadeOut,
                lyricAlignmentForScene(sceneTransition_.outgoingScene()));
        }

        drawLyricScrollingTextAligned(
            typesetter_.resources().lyricLayout_.Get(), lyricWidth_, lyricHeight_, lyricAreaW,
            lyricAreaX, incomingY + newShift, scroll_.lyric(), incomingBrush, incomingOutline,
            incomingGlow, incomingKaraoke ? static_cast<ID2D1Brush*>(brushLyric_.Get()) : nullptr,
            incomingProgX, transition.fadeIn, lyricAlignmentForScene(scene_), true);
        if (incomingDoubleLine) {
            ID2D1Brush* previewBrush = brushLyricDim_.Get()
                                           ? static_cast<ID2D1Brush*>(brushLyricDim_.Get())
                                           : static_cast<ID2D1Brush*>(brushDim_.Get());
            drawLyricScrollingTextAligned(
                typesetter_.resources().nextLyricLayout_.Get(), nextLyricWidth_, nextLyricHeight_,
                lyricAreaW, lyricAreaX, incomingY + lyricHeight_ + kLyricPreviewGap + newShift,
                0.0f, previewBrush, secondLineEffect(incomingOutline),
                secondLineEffect(incomingGlow), nullptr, 0.0f,
                kLyricPreviewOpacity * transition.fadeIn, lyricAlignmentForScene(scene_), true);
        } else if (typesetter_.resources().secondaryLayout_.Get()) {
            drawLyricScrollingTextAligned(
                typesetter_.resources().secondaryLayout_.Get(), secondaryWidth_, secondaryHeight_,
                lyricAreaW, lyricAreaX, incomingY + lyricHeight_ + 1.0f + newShift,
                scroll_.secondary(), secondaryTextBrush(), secondLineEffect(incomingOutline),
                secondLineEffect(incomingGlow), nullptr, 0.0f, transition.fadeIn,
                lyricAlignmentForScene(scene_), true);
        }
        rt->PopAxisAlignedClip();
    }

    void drawTransitionTextTo(ID2D1DeviceContext* rt, IDWriteTextLayout* layout, float textW,
                              float textH, float areaW, float x, float y, float offset,
                              ID2D1Brush* brush, ID2D1Brush* outline = nullptr,
                              ID2D1Brush* glow = nullptr, ID2D1Brush* karaokeBrush = nullptr,
                              float karaokeX = 0.0f, bool singleCopy = false) {
        if (!rt || !layout || !brush || areaW <= 0.0f)
            return;
        y += lyricStarTextShift(layout);
        D2D1_RECT_F clip{x, y, x + areaW, y + textH};
        rt->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_ALIASED);
        float bases[2];
        int n = 0;
        const float centerAnchor = immersiveLyricCenterX();
        auto alignedBase = [&]() {
            float freeW = std::max(0.0f, areaW - textW);
            switch (activeLyricAlignment()) {
            case LyricAlignment::Left:
                return x;
            case LyricAlignment::Right:
                return x + freeW;
            case LyricAlignment::Center:
            default:
                if (centerAnchor >= 0.0f)
                    return std::clamp(centerAnchor - textW * 0.5f, x, x + freeW);
                return x + freeW * 0.5f;
            }
        };
        if (karaokeBrush || singleCopy) {
            bases[n++] = (textW <= areaW) ? alignedBase() : x - offset;
        } else if (textW <= areaW) {
            bases[n++] = alignedBase();
        } else {
            float loopW = textW + kTextPadding * 2.0f;
            bases[n++] = x - offset;
            bases[n++] = x - offset + loopW;
        }
        static constexpr float kDirs[8][2] = {
            {1.0f, 0.0f},  {0.7071f, 0.7071f},   {0.0f, 1.0f},  {-0.7071f, 0.7071f},
            {-1.0f, 0.0f}, {-0.7071f, -0.7071f}, {0.0f, -1.0f}, {0.7071f, -0.7071f}};
        for (int i = 0; i < n; ++i) {
            if (glow) {
                for (auto& d : kDirs)
                    rt->DrawTextLayout(D2D1::Point2F(bases[i] + d[0] * 2.4f, y + d[1] * 2.4f),
                                       layout, glow);
            }
            if (outline) {
                for (auto& d : kDirs)
                    rt->DrawTextLayout(D2D1::Point2F(bases[i] + d[0] * 1.2f, y + d[1] * 1.2f),
                                       layout, outline);
            }
        }
        for (int i = 0; i < n; ++i)
            rt->DrawTextLayout(D2D1::Point2F(bases[i], y), layout, brush);
        if (karaokeBrush && karaokeX > 0.0f) {
            rt->PushAxisAlignedClip(D2D1::RectF(bases[0], y, bases[0] + karaokeX, y + textH),
                                    D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            rt->DrawTextLayout(D2D1::Point2F(bases[0], y), layout, karaokeBrush);
            rt->PopAxisAlignedClip();
        }
        rt->PopAxisAlignedClip();
    }

    void drawLyricBlockSnapshot(ID2D1DeviceContext* dc, bool outgoing, float lyricAreaX,
                                float lyricAreaW, float h) {
        IDWriteTextLayout* main = outgoing ? typesetter_.resources().outgoingLyricLayout_.Get()
                                           : typesetter_.resources().lyricLayout_.Get();
        IDWriteTextLayout* secondary = outgoing
                                           ? typesetter_.resources().outgoingSecondaryLayout_.Get()
                                           : typesetter_.resources().secondaryLayout_.Get();
        if (!main)
            return;
        const float mainW = outgoing ? outgoingLyricWidth_ : lyricWidth_;
        const float mainH = outgoing ? outgoingLyricHeight_ : lyricHeight_;
        const float secondaryW = outgoing ? outgoingSecondaryWidth_ : secondaryWidth_;
        const float secondaryH = outgoing ? outgoingSecondaryHeight_ : secondaryHeight_;
        const float gap = secondary ? 1.0f : 0.0f;
        const float blockH = mainH + gap + secondaryH;
        const float y = h * 0.5f - blockH * 0.5f;
        ID2D1Brush* mainBrush = scene_ == DisplayScene::Idle
                                    ? static_cast<ID2D1Brush*>(brushText_.Get())
                                    : static_cast<ID2D1Brush*>(
                                          brushLyric_.Get() ? brushLyric_.Get() : brushText_.Get());
        float mainOffset = 0.0f;
        float secondaryOffset = 0.0f;
        ID2D1Brush* karaokeBrush = nullptr;
        float karaokeX = 0.0f;
        if (!outgoing) {
            const bool incomingKaraoke = karaokeFillActive();
            mainBrush =
                incomingKaraoke ? static_cast<ID2D1Brush*>(brushLyricDim_.Get()) : mainBrush;
            if (incomingKaraoke) {
                karaokeBrush = brushLyric_.Get();
                karaokeX = karaokeFillX();
            }
            mainOffset = scroll_.lyric();
            secondaryOffset = scroll_.secondary();
        } else {
            mainOffset = outgoingLyricScrollOffset_;
            secondaryOffset = outgoingSecondaryScrollOffset_;
        }
        ID2D1Brush* effectOutline = scene_ != DisplayScene::Idle && lyricOutline_
                                        ? static_cast<ID2D1Brush*>(brushLyricOutline_.Get())
                                        : nullptr;
        ID2D1Brush* effectGlow = scene_ != DisplayScene::Idle && lyricGlow_
                                     ? static_cast<ID2D1Brush*>(brushLyricGlow_.Get())
                                     : nullptr;
        drawTransitionTextTo(dc, main, mainW, mainH, lyricAreaW, lyricAreaX, y, mainOffset,
                             mainBrush, effectOutline, effectGlow, karaokeBrush, karaokeX,
                             !outgoing);
        if (secondary)
            drawTransitionTextTo(dc, secondary, secondaryW, secondaryH, lyricAreaW, lyricAreaX,
                                 y + mainH + gap, secondaryOffset, secondaryTextBrush(),
                                 secondLineEffect(effectOutline), secondLineEffect(effectGlow),
                                 nullptr, 0.0f, !outgoing);
    }

    bool prepareLyricTransitionDComp(float lyricAreaX, float lyricAreaW, float h,
                                     float lyricBlockH) {
        // 歌词上方模式需要把换行动画裁剪在歌曲信息行之下，合成层快照无法裁剪，改走 D2D 路径。
        if (isVerticalTaskbar() || useDoubleLineLyrics() || transition_.outgoingDoubleLine() ||
            transition_.hideOutgoing() || songInfoAboveLineShown(scene_) ||
            !isLyricTransitionActive() || !typesetter_.resources().outgoingLyricLayout_.Get() ||
            !typesetter_.resources().lyricLayout_.Get() || lastPxW_ <= 0 || lastPxH_ <= 0)
            return false;
        if (!renderer.ensureTransitionLayers(lastPxW_, lastPxH_, lastPxW_, lastPxH_))
            return false;

        if (ID2D1DeviceContext* dc = renderer.beginTransitionLayerDraw(0)) {
            drawLyricBlockSnapshot(dc, true, lyricAreaX, lyricAreaW, h);
            if (!renderer.endTransitionLayerDraw(0, dc))
                return false;
        } else {
            return false;
        }
        if (ID2D1DeviceContext* dc = renderer.beginTransitionLayerDraw(1)) {
            drawLyricBlockSnapshot(dc, false, lyricAreaX, lyricAreaW, h);
            if (!renderer.endTransitionLayerDraw(1, dc))
                return false;
        } else {
            return false;
        }

        const float outgoingGap =
            typesetter_.resources().outgoingSecondaryLayout_.Get() ? 1.0f : 0.0f;
        const float outgoingBlockH = outgoingLyricHeight_ + outgoingGap + outgoingSecondaryHeight_;
        const float travel = std::max(lyricBlockH, outgoingBlockH) * scale();
        const float direction = transition_.direction() >= 0 ? 1.0f : -1.0f;
        const float durationSec = kLyricTransitionMs / 1000.0f;
        if (!renderer.animateTransitionLayer(0, 0.0f, -direction * travel, 1.0f, 0.0f, durationSec))
            return false;
        if (!renderer.animateTransitionLayer(1, direction * travel, 0.0f, 0.0f, 1.0f, durationSec))
            return false;
        // 不在此单独 Commit：图层上线随 render() 末尾 present() 的 Commit 与底层新帧
        // 同批生效，避免「图层已上屏、底层旧歌词未撤」的双画帧。动画以提交时刻为起点，
        // 延迟到 present 提交仅差一次绘制耗时，不影响时长。
        renderState_.setDCompTransitionPhase(RenderState::DCompTransitionPhase::Active);
        return true;
    }

    void syncLyricTransitionDComp(bool showControls, float lyricAreaX, float lyricAreaW, float h,
                                  float lyricBlockH) {
        // 图层增删不单独 Commit：改动挂起到 render() 末尾 present() 的 Commit，与承载
        // 歌词的底层新帧同批上屏，避免「图层已撤、底层新帧未上屏」的空窗闪烁。
        // 沉浸切歌期间整组歌曲内容占用同一套合成层；歌词行转场不能再抢占
        // transitionLayers_，否则会把正在滑入的歌曲快照替换掉。
        if (songContentTransition_ && songContentTransition_->compositorLayer)
            return;
        // 灵动岛变形或窗口画布尺寸动画期间，合成层快照无法跟随视口变换，改走 D2D 路径。
        if (floatingIslandShrunk() || isResizeViewportActive()) {
            if (isLyricDCompActive() || isLyricDCompEndRequested()) {
                renderer.clearTransitionLayers();
                clearLyricDCompState();
            }
            return;
        }
        if ((isVerticalTaskbar() && isLyricDCompActive()) || isLyricDCompEndRequested() ||
            (showControls && isLyricDCompActive()) || (isLyricDCompActive() && karaokeLine())) {
            renderer.clearTransitionLayers();
            clearLyricDCompState();
        }
        if (showControls)
            return;
        // 逐字高亮需要每帧跟随真实播放位置；DComp 快照是静态位图，不能在入场期间
        // 更新填充边界，因此逐字歌词转场保留 D2D 路径，普通歌词仍使用合成器动画。
        if (transition_.kind() != LyricTransitionKind::Scene && !isLyricDCompActive() &&
            isLyricTransitionActive() && !useDoubleLineLyrics() &&
            !transition_.outgoingDoubleLine() && !transition_.hideOutgoing() && !karaokeLine() &&
            typesetter_.resources().outgoingLyricLayout_.Get() &&
            typesetter_.resources().lyricLayout_.Get()) {
            if (!prepareLyricTransitionDComp(lyricAreaX, lyricAreaW, h, lyricBlockH)) {
                renderer.clearTransitionLayers();
                clearLyricDCompState();
            }
        }
    }

    void drawHorizontalSongContent(ID2D1DeviceContext* contentRt, float w, float h, float leftW,
                                   float lyricAreaX, float lyricAreaW, float lyricBlockH,
                                   ID2D1Brush* primaryBrush, bool idleScene,
                                   bool lyricEffectsEnabled, bool showControls, bool showSpectrum,
                                   const taskbar_detail::PinnedInlineControlsLayout& pinnedControls) {
        if (!contentRt)
            return;

        ID2D1DeviceContext* previousTarget = drawTargetOverride_;
        drawTargetOverride_ = contentRt;

        // 左侧封面
        const float s = coverSize();
        const float coverX = embeddedResourceLeftOffset() + kCoverPadding;
        const float coverY = (h - s) * 0.5f;
        if (albumCoverVisible_ && !idleScene) {
            drawAlbumCover(contentRt, coverX, coverY, s, 4.0f);
            // 平台图标必须在封面之后绘制，保证它位于专辑封面的最顶层。
            drawPlatformIcon(coverX, coverY, s);
        }

        const float songInfoX = infoStartX();
        const float songInfoW = leftW - songInfoX - kTextPadding;
        // 压缩宽度下封面右侧可能已没有歌曲信息区，此时不绘制，避免文字越过分隔线进入歌词区。
        const bool songInfoColumn = songInfoColumnShown();
        if (songInfoColumn && !idleScene && songInfoW > 0.0f) {
            // 左侧歌曲信息（封面显示时位于封面右侧，整体垂直居中，超长自动滚动）
            // 左右边缘都保留渐隐，右缘在分隔线前收束，避免标题/歌手撞到歌词区
            drawSongInfoColumn(songInfoX, songInfoW, 0.0f, h);
        }
        if (!idleScene) {
            drawPinnedInlineControls(pinnedControls);
            if (!isExpandedView() && (lyricAreaVisible_ || showControls) &&
                (songInfoColumn || pinnedControls.active())) {
                const float dividerStartX =
                    pinnedControls.active() ? pinnedControls.boundsRight : leftW;
                const float dividerGap = songInfoColumn ? kSongInfoLyricGap : kTextPadding;
                drawSongInfoDivider(dividerStartX, h, dividerGap);
            }
        }

        if (showControls) {
            drawInlineHoverControls();
        } else if (lyricAreaVisible_) {
            if (showSpectrum && !isExpandedView()) {
                const float spectrumW = spectrumContentWForScene(scene_, w);
                drawSpectrum(w - embeddedTrailingExtra() - spectrumW - kTextPadding, h,
                             spectrumW);
            }
            lyricEffectsRenderer_.setContext(lyricEffectsContext(drawTarget()));
            lyricEffectsRenderer_.drawEasterEggs(
                D2D1::RectF(lyricAreaX, 0.0f, lyricAreaX + lyricAreaW, h));
            // 歌词上方模式：先画歌曲信息行，再把歌词与换行动画裁剪在这一行之下。
            const bool songInfoAbove = songInfoAboveLineShown(scene_);
            const float lyricCenter = lyricCenterY(scene_, h);
            if (songInfoAbove) {
                drawSongInfoAboveLine(lyricAreaX, lyricAreaW, h);
                contentRt->PushAxisAlignedClip(
                    D2D1::RectF(0.0f, songInfoAboveY(h) + titleHeight_, w, h),
                    D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            }
            if (transition_.kind() == LyricTransitionKind::Scene && isLyricTransitionActive() &&
                typesetter_.resources().outgoingLyricLayout_.Get()) {
                drawSceneTransition(w, lyricAreaX, lyricAreaW, h, lyricBlockH);
            } else if (useDoubleLineLyrics()) {
                drawDoubleLineLyrics(lyricAreaX, lyricAreaW, h, primaryBrush);
            } else if (!isLyricDCompActive()) {
                ID2D1Brush* secondOutline = secondLineEffect(
                    lyricEffectsEnabled && lyricOutline_ ? brushLyricOutline_.Get() : nullptr);
                ID2D1Brush* secondGlow = secondLineEffect(
                    lyricEffectsEnabled && lyricGlow_ ? brushLyricGlow_.Get() : nullptr);
                if (isLyricTransitionActive() &&
                    (typesetter_.resources().outgoingLyricLayout_.Get() ||
                     transition_.hideOutgoing())) {
                    // 位移使用平滑的 ease-in-out，避免一开始就冲得太快。
                    const LyricTransitionSample transition = lyricTransitionSample();
                    const float movementT = transition.movement;
                    const bool incomingKaraoke = karaokeFillActive();
                    ID2D1Brush* incomingBrush = incomingKaraoke
                                                    ? static_cast<ID2D1Brush*>(brushLyricDim_.Get())
                                                    : primaryBrush;
                    const float incomingProgX = incomingKaraoke ? karaokeFillX() : 0.0f;
                    const float outgoingPreviewH =
                        transition_.outgoingDoubleLine() &&
                                typesetter_.resources().outgoingNextLyricLayout_.Get()
                            ? kLyricPreviewGap + outgoingNextLyricHeight_
                        : typesetter_.resources().outgoingSecondaryLayout_.Get()
                            ? 1.0f + outgoingSecondaryHeight_
                            : 0.0f;
                    const float outgoingGap =
                        transition_.outgoingDoubleLine() &&
                                typesetter_.resources().outgoingNextLyricLayout_.Get()
                            ? kLyricPreviewGap
                        : typesetter_.resources().outgoingSecondaryLayout_.Get() ? 1.0f
                                                                                 : 0.0f;
                    const float outgoingBlockH = outgoingLyricBlockHeight_ > 0.0f
                                                     ? outgoingLyricBlockHeight_
                                                     : outgoingLyricHeight_ + outgoingPreviewH;
                    const float outgoingY = lyricCenter - outgoingBlockH * 0.5f;
                    const float travel = std::max(lyricBlockH, outgoingBlockH);
                    const float oldShift =
                        -static_cast<float>(transition_.direction()) * travel * movementT;
                    const float newShift = transition_.hideOutgoing()
                                               ? 0.0f
                                               : static_cast<float>(transition_.direction()) *
                                                     travel * (1.0f - movementT);
                    if (!transition_.hideOutgoing() &&
                        typesetter_.resources().outgoingLyricLayout_.Get()) {
                        drawLyricScrollingText(
                            typesetter_.resources().outgoingLyricLayout_.Get(), outgoingLyricWidth_,
                            outgoingLyricHeight_, lyricAreaW, lyricAreaX, outgoingY + oldShift,
                            outgoingLyricScrollOffset_, primaryBrush,
                            lyricEffectsEnabled && lyricOutline_ ? brushLyricOutline_.Get()
                                                                 : nullptr,
                            lyricEffectsEnabled && lyricGlow_ ? brushLyricGlow_.Get() : nullptr,
                            nullptr, 0.0f, 1.0f - transition.fadeOut);
                        if (transition_.outgoingDoubleLine() &&
                            typesetter_.resources().outgoingNextLyricLayout_.Get()) {
                            ID2D1Brush* previewBrush =
                                brushLyricDim_.Get()
                                    ? static_cast<ID2D1Brush*>(brushLyricDim_.Get())
                                    : static_cast<ID2D1Brush*>(brushDim_.Get());
                            drawLyricScrollingText(
                                typesetter_.resources().outgoingNextLyricLayout_.Get(),
                                outgoingNextLyricWidth_, outgoingNextLyricHeight_, lyricAreaW,
                                lyricAreaX,
                                outgoingY + outgoingLyricHeight_ + kLyricPreviewGap + oldShift,
                                0.0f, previewBrush, secondOutline, secondGlow, nullptr, 0.0f,
                                kLyricPreviewOpacity * (1.0f - transition.fadeOut));
                        } else if (typesetter_.resources().outgoingSecondaryLayout_.Get()) {
                            drawLyricScrollingText(
                                typesetter_.resources().outgoingSecondaryLayout_.Get(),
                                outgoingSecondaryWidth_, outgoingSecondaryHeight_, lyricAreaW,
                                lyricAreaX, outgoingY + outgoingLyricHeight_ + outgoingGap + oldShift,
                                outgoingSecondaryScrollOffset_, secondaryTextBrush(), secondOutline,
                                secondGlow, nullptr, 0.0f, 1.0f - transition.fadeOut);
                        }
                    }
                    // 入场行同步显示真实播放位置的逐字填充，避免转场结束时突然跳色。
                    drawLyricScrollingText(
                        typesetter_.resources().lyricLayout_.Get(), lyricWidth_, lyricHeight_,
                        lyricAreaW, lyricAreaX, lyricCenter - lyricBlockH * 0.5f + newShift,
                        scroll_.lyric(), incomingBrush,
                        lyricEffectsEnabled && lyricOutline_ ? brushLyricOutline_.Get() : nullptr,
                        lyricEffectsEnabled && lyricGlow_ ? brushLyricGlow_.Get() : nullptr,
                        incomingKaraoke ? brushLyric_.Get() : nullptr, incomingProgX,
                        transition.fadeIn, true);
                    if (typesetter_.resources().secondaryLayout_.Get())
                        drawLyricScrollingText(
                            typesetter_.resources().secondaryLayout_.Get(), secondaryWidth_,
                            secondaryHeight_, lyricAreaW, lyricAreaX,
                            lyricCenter - lyricBlockH * 0.5f + lyricHeight_ +
                                (typesetter_.resources().secondaryLayout_.Get() ? 1.0f : 0.0f) +
                                newShift,
                            scroll_.secondary(), secondaryTextBrush(), secondOutline, secondGlow,
                            nullptr, 0.0f, transition.fadeIn, true);
                } else {
                    // 逐字高亮：当前行有逐字时间轴且歌词布局对应该行时，
                    // 整行先画未播放色，再按像素进度裁剪出已唱区域画已播放色
                    const auto interlude = currentInterludeState();
                    const bool karaoke = karaokeFillActive();
                    const float progX = karaoke ? karaokeFillX() : 0.0f;
                    const float baseY = lyricCenter - lyricBlockH * 0.5f;
                    if (!interlude.active || interlude.textOpacity > 0.01f) {
                        const float textAlpha = interlude.active ? interlude.textOpacity : 1.0f;
                        drawLyricScrollingText(
                            typesetter_.resources().lyricLayout_.Get(), lyricWidth_, lyricHeight_,
                            lyricAreaW, lyricAreaX, baseY, scroll_.lyric(),
                            karaoke ? static_cast<ID2D1Brush*>(brushLyricDim_.Get()) : primaryBrush,
                            lyricEffectsEnabled && lyricOutline_ ? brushLyricOutline_.Get()
                                                                 : nullptr,
                            lyricEffectsEnabled && lyricGlow_ ? brushLyricGlow_.Get() : nullptr,
                            karaoke ? brushLyric_.Get() : nullptr, progX, textAlpha);
                        // 翻译/罗马音不参与逐字裁剪；透明歌词条开启第二行效果时带描边与光晕。
                        if (typesetter_.resources().secondaryLayout_.Get())
                            drawLyricScrollingText(
                                typesetter_.resources().secondaryLayout_.Get(), secondaryWidth_,
                                secondaryHeight_, lyricAreaW, lyricAreaX,
                                baseY + lyricHeight_ +
                                    (typesetter_.resources().secondaryLayout_.Get() ? 1.0f : 0.0f),
                                scroll_.secondary(), secondaryTextBrush(), secondOutline,
                                secondGlow, nullptr, 0.0f, textAlpha);
                    }
                    if (interlude.active) {
                        drawInterludeIndicator(
                            contentRt,
                            D2D1::RectF(lyricAreaX, baseY, lyricAreaX + lyricAreaW,
                                        baseY + lyricBlockH),
                            activeLyricAlignment(), false, primaryBrush, interlude);
                    }
                }
            }
            if (songInfoAbove)
                contentRt->PopAxisAlignedClip();
        }

        drawTargetOverride_ = previousTarget;
    }

    D2D1_ROUNDED_RECT taskbarBackgroundRect(float w, float h) const {
        const float radius = isFloatingView() ? floating_.cornerRadius(isFloatingView(), w, h)
                                              : std::min({kCornerRadius, w * 0.5f, h * 0.5f});
        return D2D1_ROUNDED_RECT{D2D1::RectF(0.0f, 0.0f, w, h), radius, radius};
    }

    ID2D1PathGeometry* currentFloatingIslandGeometry(float w, float h) {
        if (!floatingIslandShrunk())
            return nullptr;
        return floatingRenderer_.ensureIslandGeometry(
            renderer.d2d(), w, h, floating_.islandProgress(), floating_.islandDockEdge());
    }

    // 背景不透明度按样式分别保存；歌词条悬停或拖动时临时提高，贴边胶囊展开期间按进度变形。
    void drawFloatingPanel(ID2D1DeviceContext* rt, const D2D1_ROUNDED_RECT& bg) {
        if (!isFloatingView())
            return;
        floatingRenderer_.drawPanel({
            .rt = rt,
            .factory = renderer.d2d(),
            .brushBackground = brushBackground_.Get(),
            .rounded = &bg,
            .widthDip = bg.rect.right,
            .heightDip = bg.rect.bottom,
            .scale = scale(),
            .alpha = floatingPanelAlpha(),
            .lightTheme = lightTheme_,
            .islandShrunk = floatingIslandShrunk(),
            .islandProgress = floating_.islandProgress(),
            .islandDockEdge = floating_.islandDockEdge(),
        });
    }

    void drawTaskbarDynamicBackground(float w, float h) {
        if (powerSaving_)
            return;
        const auto regions = taskbarDynamicBackgroundRegions(w, h);
        auto* rt = renderer.renderTarget();
        for (size_t i = 0; i < regions.count; ++i) {
            taskbar_detail::drawIdleQuoteBackground({
                .rt = rt,
                .style = idleQuoteBackground_,
                .width = w,
                .height = h,
                .region = regions.rects[i],
                .frameNowMs = frameNowMs_,
                .brushWarm = brushIdleWarm_.Get(),
                .brushCool = brushIdleCool_.Get(),
                .brushAccent = brushIdleAccent_.Get(),
                .fallbackTextBrush = brushText_.Get(),
                .binaryFontFormat = typesetter_.resources().fmtSecondary_.Get(),
            });
        }
    }

    void drawTaskbarBackground(float w, float h, float progressExtent, bool vertical,
                               ID2D1Effect* coverBlurChain) {
        auto* rt = renderer.renderTarget();
        if (!rt)
            return;

        rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
        const D2D1_ROUNDED_RECT bg = taskbarBackgroundRect(w, h);
        ID2D1PathGeometry* islandMask = currentFloatingIslandGeometry(w, h);
        drawFloatingPanel(rt, bg);
        if (isExpandedView() && albumGlowActive()) {
            // 展开视图铺满宿主窗口，与下方的矩形模糊层对齐，不使用圆角。
            drawAlbumGlow(rt, D2D1_ROUNDED_RECT{D2D1::RectF(0.0f, 0.0f, w, h), 0.0f, 0.0f},
                          nullptr);
        }
        if (isAppBarView() && brushBackground_.Get()) {
            // 扩展模式会在下方提前返回；Dock 面向工作区的一侧要在此处绘制分隔线。
            const bool appDark = fluent::isWindowsAppDarkMode();
            brushBackground_->SetColor(appDark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f)
                                               : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.16f));
            const float pixel = 1.0f / std::max(scale(), 1.0f);
            const float top = appBarEdge_ == AppBarEdge::Top ? std::max(0.0f, h - pixel) : 0.0f;
            rt->FillRectangle(D2D1::RectF(0.0f, top, w, std::min(h, top + pixel)),
                              brushBackground_.Get());
        }
        if (isExpandedView()) {
            // 主背景由 Composition 模糊层绘制；动态装饰仍需绘制到透明宿主上。
            drawTaskbarDynamicBackground(w, h);
            return;
        }

        if (coverBlurChain && coverLayer_.Get() && brushBackground_.Get()) {
            ID2D1Geometry* clip = islandMask;
            Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> roundedClip;
            if (!clip) {
                if (auto* factory = renderer.d2d())
                    factory->CreateRoundedRectangleGeometry(bg, roundedClip.GetAddressOf());
                clip = roundedClip.Get();
            }
            if (clip) {
                rt->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), clip,
                                                     D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                     D2D1::Matrix3x2F::Identity(),
                                                     coverBackgroundOpacityPct_ / 100.0f),
                              coverLayer_.Get());
                rt->DrawImage(coverBlurChain, D2D1::Point2F(0.0f, 0.0f));
                rt->PopLayer();
                brushBackground_->SetColor(lightTheme_ ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.45f)
                                                       : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.45f));
                if (islandMask)
                    rt->FillGeometry(islandMask, brushBackground_.Get());
                else
                    rt->FillRoundedRectangle(bg, brushBackground_.Get());
            }
        } else if (background_ == TaskbarBackground::Solid && brushBackground_.Get()) {
            brushBackground_->SetColor(lightTheme_ ? D2D1::ColorF(0.97f, 0.97f, 0.97f, 0.85f)
                                                   : D2D1::ColorF(0.13f, 0.13f, 0.13f, 0.85f));
            if (islandMask)
                rt->FillGeometry(islandMask, brushBackground_.Get());
            else
                rt->FillRoundedRectangle(bg, brushBackground_.Get());
        } else if (albumGlowActive()) {
            drawAlbumGlow(rt, bg, islandMask);
        }

        if (!isExpandedView()) {
            if (islandMask)
                rt->FillGeometry(islandMask, brushBg_.Get());
            else
                rt->FillRoundedRectangle(bg, brushBg_.Get());
            if (mouseOver_ && brushHover_.Get() && !floatingIslandShrunk()) {
                const auto color = brushHover_->GetColor();
                auto fill = color;
                // 整窗按压加深只提示“松开会展开悬浮卡片”；悬停展开、没有可展开的卡片、
                // 按在封面或控件上时，点击没有卡片交互，不加深。
                if (pressOpensCard_ && drag_.pressed() && !drag_.dragging() &&
                    inlineControlHover_ < 0 && GetCapture() == hwnd)
                    fill.a = std::min(1.0f, color.a * kPressedFillAlphaScale);
                brushHover_->SetColor(fill);
                if (islandMask)
                    rt->FillGeometry(islandMask, brushHover_.Get());
                else
                    rt->FillRoundedRectangle(bg, brushHover_.Get());
                brushHover_->SetColor(color);
            }
        }

        if (progressBackgroundActive() && brushProgressBg_.Get() && media.durationMs > 0) {
            const float fraction = static_cast<float>(
                std::clamp(static_cast<double>(positionMs_) / static_cast<double>(media.durationMs),
                           0.0, 1.0));
            const float fillExtent = progressExtent * fraction;
            if (fillExtent > 0.5f) {
                const COLORREF rawProgress =
                    media.hasDominantColor ? media.dominantColor : fluent::accentColor();
                const D2D1_COLOR_F progressColor =
                    media.hasDominantColor
                        ? graphics::adaptColorForBackdrop(rawProgress, effectiveBackdropContext(),
                                                          graphics::ColorContrastRole::SurfaceTint,
                                                          progressBackgroundOpacityPct_ / 100.0f)
                        : fluent::toD2D(rawProgress, progressBackgroundOpacityPct_ / 100.0f);
                brushProgressBg_->SetColor(progressColor);
                const float fillRadius = vertical
                                             ? std::min({bg.radiusX, fillExtent * 0.5f, w * 0.5f})
                                             : std::min({bg.radiusX, fillExtent * 0.5f, h * 0.5f});
                const D2D1_RECT_F fillRect = vertical ? D2D1::RectF(0.0f, 0.0f, w, fillExtent)
                                                      : D2D1::RectF(0.0f, 0.0f, fillExtent, h);
                if (islandMask) {
                    rt->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), islandMask),
                                  nullptr);
                    rt->FillRoundedRectangle(D2D1::RoundedRect(fillRect, fillRadius, fillRadius),
                                             brushProgressBg_.Get());
                    rt->PopLayer();
                } else {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(fillRect, fillRadius, fillRadius),
                                             brushProgressBg_.Get());
                }
            }
        }

        drawTaskbarDynamicBackground(w, h);
    }

    bool finishTaskbarFrame(HRESULT hr) {
        if (hr == D2DERR_RECREATE_TARGET) {
            runtime_log::writef(
                L"[taskbar] EndDraw requests device recreate, discarding device resources");
            discardDeviceResources();
            return false;
        }
        if (SUCCEEDED(hr)) {
            const bool startSongTransition = isSongTransitionPending();
            const bool immersiveLayerActive = immersiveSongContentLayerActive();
            const bool finishSongContent =
                immersiveLayerActive && songContentTransition_->finishRequested;
            if (finishSongContent)
                clearImmersiveSongContentTransition();
            // 悬浮窗口不做切歌入场动画；根视觉透明度还承载锁定悬停的显隐过渡，不能被复位。
            if (startSongTransition && !finishSongContent && !isFloatingView()) {
                // 展开视图的根视觉只承载沉浸模式显隐过渡，切歌不能把它复位。
                if (!isExpandedView())
                    resetRootVisual();
                if (!isMinimalMode() && songOverlay_.pendingInstall()) {
                    installSongOverlayTransition();
                } else if (!isMinimalMode() && !usesSongContentTransition() &&
                           !songTransitionUsesOutgoingFrame()) {
                    const float durationSec = songTransitionDurationMs() / 1000.0f;
                    if (songTransitionStyle() == SongTransitionStyle::Zoom) {
                        songRootAnimationInstalled_ = renderer.animateRootScale(
                            song_transition::kZoomFromScale, lastPxW_ * 0.5f, lastPxH_ * 0.5f,
                            0.0f, durationSec);
                    } else {
                        const float travel = kSongTransitionTravelDip * scale();
                        const bool vertical = isVerticalTaskbar();
                        const float fromX = vertical ? 0.0f : travel;
                        const float fromY =
                            vertical ? (taskbarEdge_ == ABE_LEFT ? -travel : travel) : 0.0f;
                        songRootAnimationInstalled_ = renderer.animateRoot(
                            fromX, 0.0f, fromY, 0.0f, 0.0f, 1.0f, durationSec);
                    }
                    if (!songRootAnimationInstalled_)
                        resetRootVisual();
                }
            }
            // Present 失败（设备丢失/重置）时丢弃设备链，下一帧惰性重建
            const ULONGLONG presentStart = monotonicNowMs();
            const bool presented = renderer.present();
            framePresentMs_ += monotonicNowMs() - presentStart;
            if (!presented) {
                discardDeviceResources();
                return false;
            }
            runtime_log::recordTaskbarFrame(
                reinterpret_cast<uintptr_t>(hwnd), frameDisplayName_,
                static_cast<UINT>(std::lround(displayRefreshHz_)));
            songOverlay_.onPresented();
            // 只有真正 Present 成功后才消费该阶段；设备丢失时保留 Pending，
            // 下一次资源重建仍会以同一首歌的完整帧启动转场。
            if (finishSongContent && startSongTransition) {
                requestFrame();
            } else if (startSongTransition) {
                // 合成层已经在运行时，新的切歌请求不能在本帧被旧动画消费；
                // 等当前层收尾后再启动下一张快照。
                if (immersiveLayerActive) {
                    if (songContentTransition_ && !songContentTransition_->pendingConsumed) {
                        setSongTransitionPending(false);
                        songContentTransition_->pendingConsumed = true;
                    }
                } else {
                    setSongTransitionPending(false);
                }
            }
            return true;
        } else {
            runtime_log::writef(L"[taskbar] EndDraw failed: 0x%08X", hr);
            discardDeviceResources();
            return false;
        }
    }

    bool renderVerticalTaskbar(float w, float h, ID2D1Effect* coverBlurChain,
                               const D2D1::Matrix3x2F& baseTransform, bool clipViewport) {
        auto* rt = renderer.renderTarget();
        if (!rt || w <= 0.0f || h <= 0.0f)
            return false;

        const VerticalLayout layout = verticalLayout();
        if (layout.w <= 0.0f || layout.h <= 0.0f)
            return false;

        rt->BeginDraw();
        rt->SetTransform(baseTransform);
        if (clipViewport) {
            // Clear 受当前裁剪影响，先清整张固定画布再裁剪到动画视口，避免边缘残留上一帧内容。
            rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
            rt->PushAxisAlignedClip(D2D1::RectF(0.0f, 0.0f, w, h),
                                    D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        }
        drawTaskbarBackground(w, h, h, true, coverBlurChain);
        // 竖向胶囊从灵动岛展开的后半段：外形已在背景中变形，完整内容随进度淡入并按梯形裁剪。
        const float islandContentAlpha = floating_.islandFadeInAlpha(isFloatingView());
        ID2D1PathGeometry* islandMask = currentFloatingIslandGeometry(w, h);
        const bool islandContentFade = islandContentAlpha < 1.0f;
        if (islandContentFade)
            rt->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), islandMask,
                                                 D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                 D2D1::Matrix3x2F::Identity(), islandContentAlpha),
                          nullptr);

        const bool playbackScene =
            scene_ != DisplayScene::Idle && scene_ != DisplayScene::NoPlayback;
        if (layout.coverSize > 0.0f && playbackScene) {
            const float s = layout.coverSize;
            const float radius = std::min(4.0f, s * 0.18f);
            if (songCoverFlipHidesCover()) {
                recordSongFlipCover(layout.coverX, layout.coverY, s, radius);
            } else {
                drawAlbumCover(rt, layout.coverX, layout.coverY, s, radius);
                drawPlatformIcon(layout.coverX, layout.coverY, layout.coverSize);
            }
        }

        const float infoHeight = layout.songInfo.bottom - layout.songInfo.top;
        if (infoHeight > 0.0f) {
            const float gap = artistWidth_ > 0.0f ? taskbar_detail::kSongInfoLineGap : 0.0f;
            const float left = (layout.w - titleWidth_ - gap - artistWidth_) * 0.5f;
            const auto drawColumn = [&](const auto& parts, float width, float height, float x,
                                        float offset, bool dualCopy, ID2D1Brush* brush) {
                const float y = layout.songInfo.top + std::max(0.0f, infoHeight - height) * 0.5f;
                drawVerticalLyricParts(parts, height, infoHeight, width, y, offset, brush, nullptr,
                                       nullptr, nullptr, 0.0f, 1.0f, !dualCopy, 0.0f, kTextPadding,
                                       layout.songInfo.top, x, true);
            };
            const auto& text = typesetter_.resources();
            drawColumn(text.verticalTitleParts_, titleWidth_, titleHeight_, left + artistWidth_ + gap,
                       scroll_.title(), scroll_.titleDualCopy(), brushText_.Get());
            drawColumn(text.verticalArtistParts_, artistWidth_, artistHeight_, left, scroll_.artist(),
                       scroll_.artistDualCopy(), brushDim_.Get());
            if (lyricAreaVisible_ || layout.showControls)
                drawSongInfoDivider(layout.lyricY - kSongInfoLyricGap, layout.w, kSongInfoLyricGap,
                                    true);
        }

        // 歌词上方模式：歌曲信息作为歌词左侧的一列，与翻译列同样沿歌词区滚动。
        if (!layout.showControls && verticalSongInfoColumnShown(scene_) &&
            layout.lyricBottom > layout.lyricY) {
            const auto info = verticalSongInfoColumns(layout.w);
            drawVerticalLyricParts(typesetter_.resources().verticalTitleParts_, titleHeight_,
                                   layout.lyricBottom - layout.lyricY, info.infoWidth,
                                   layout.lyricY, scroll_.title(), brushText_.Get(), nullptr,
                                   nullptr, nullptr, 0.0f, 1.0f, !scroll_.titleDualCopy(),
                                   kVerticalLyricGap, kVerticalLyricGap, layout.lyricY, info.infoX,
                                   true);
        }

        if (layout.showControls) {
            for (int i = 0; i < 3; ++i)
                drawButton(i, layout.controlCenters[i], layout.controlRadius);
            if (layout.showProgressControl && inlineProgressAvailable())
                drawProgressButton(layout.controlCenters[5], layout.controlRadius);
            drawVolumeButton(layout.controlCenters[3], layout.controlRadius);
            if (media.canSwitchSource)
                drawSwitchSourceButton(layout.controlCenters[4], layout.controlRadius);
        } else {
            drawVerticalLyrics(layout);
            drawIdleMusicNote(rt, 0.0f, layout.lyricY, w, layout.lyricBottom);
        }
        if (layout.resources.bottom > layout.resources.top && ensureResourceFormat())
            resourcePanel_.drawVertical(rt, typesetter_.resources().fmtResource_.Get(),
                                        brushText_.Get(), layout.resources);
        drawFloatingTools(rt);
        if (islandContentFade)
            rt->PopLayer();
        if (clipViewport)
            rt->PopAxisAlignedClip();

        return finishTaskbarFrame(rt->EndDraw());
    }

    bool ensureDragPreviewLayout(bool vertical, float areaW) {
        auto* dwrite = renderer.dwrite();
        auto* format = typesetter_.resources().fmtDragPreview_.Get();
        if (!dwrite || !format)
            return false;
        const float maxW = vertical ? std::max(1.0f, areaW) : 10000.0f;
        const float maxH = vertical ? 10000.0f : 1000.0f;
        if (dragPreviewLayout_ && dragPreviewLayoutVertical_ == vertical &&
            (!vertical || std::fabs(dragPreviewLayout_->GetMaxWidth() - maxW) <= 0.5f))
            return true;

        dragPreviewLayout_.Reset();
        constexpr wchar_t verticalText[] = L"松\n手\n固\n定\n到\n这\n里";
        const wchar_t* text = vertical ? verticalText : kDragPreviewText;
        const UINT32 len = vertical ? static_cast<UINT32>(_countof(verticalText) - 1)
                                    : static_cast<UINT32>(_countof(kDragPreviewText) - 1);
        if (FAILED(dwrite->CreateTextLayout(text, len, format, maxW, maxH,
                                            dragPreviewLayout_.ReleaseAndGetAddressOf())) ||
            !dragPreviewLayout_)
            return false;
        dragPreviewLayout_->SetTextAlignment(
            vertical ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_LEADING);
        dragPreviewLayout_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        dragPreviewLayout_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        DWRITE_TEXT_METRICS metrics{};
        if (FAILED(dragPreviewLayout_->GetMetrics(&metrics))) {
            dragPreviewLayout_.Reset();
            return false;
        }
        dragPreviewLayoutVertical_ = vertical;
        dragPreviewTextWidth_ = metrics.widthIncludingTrailingWhitespace;
        dragPreviewTextHeight_ = metrics.height;
        return true;
    }

    bool renderDragPreview(float w, float h) {
        auto* rt = renderer.renderTarget();
        if (!rt || !brushBackground_.Get() || !brushDim_.Get() || !brushText_.Get() ||
            !typesetter_.resources().fmtDragPreview_.Get() || w <= 0.0f || h <= 0.0f)
            return false;

        rt->BeginDraw();
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

        const float inset = 1.5f;
        const float radius = std::max(1.0f, std::min(kCornerRadius, std::min(w, h) * 0.5f - inset));
        const D2D1_ROUNDED_RECT preview = D2D1::RoundedRect(
            D2D1::RectF(inset, inset, std::max(inset, w - inset), std::max(inset, h - inset)),
            radius, radius);
        brushBackground_->SetColor(lightTheme_ ? D2D1::ColorF(0.97f, 0.97f, 0.97f, 0.88f)
                                               : D2D1::ColorF(0.12f, 0.12f, 0.12f, 0.82f));
        rt->FillRoundedRectangle(preview, brushBackground_.Get());
        rt->DrawRoundedRectangle(preview, brushDim_.Get(), 1.25f, dragPreviewStroke_.Get());

        const float textInset = 8.0f;
        const D2D1_RECT_F textRect =
            D2D1::RectF(textInset, textInset, std::max(textInset, w - textInset),
                        std::max(textInset, h - textInset));
        const float areaW = textRect.right - textRect.left;
        const float areaH = textRect.bottom - textRect.top;
        const bool vertical = isVerticalTaskbar();
        if (ensureDragPreviewLayout(vertical, areaW)) {
            constexpr float kDragPreviewScrollSpeed = 26.0f;
            constexpr float kDragPreviewLoopGap = kTextPadding * 2.0f;
            const ULONGLONG now = monotonicNowMs();
            const float dt =
                dragPreviewScrollTickMs_ != 0 && now > dragPreviewScrollTickMs_
                    ? std::min(static_cast<float>(now - dragPreviewScrollTickMs_) / 1000.0f, 0.1f)
                    : 0.0f;
            dragPreviewScrollTickMs_ = now;

            const float extent = vertical ? dragPreviewTextHeight_ : dragPreviewTextWidth_;
            const float area = vertical ? areaH : areaW;
            taskbar_detail::MarqueeConfig dragCfg;
            dragCfg.speed = kDragPreviewScrollSpeed;
            dragCfg.returnSpeedScale = 1.35f;
            dragCfg.holdStartSec = 0.55f;
            dragCfg.holdEndSec = 0.75f;
            dragCfg.rampSec = 0.4f;
            dragCfg.loopGap = kDragPreviewLoopGap;
            dragCfg.loopRatioThreshold = vertical ? 100.0f : 2.5f;
            dragCfg.mode = taskbar_detail::MarqueeMode::Auto;
            const bool wasAnimating = dragPreviewScrollAnimating_;
            const auto dragStep =
                dragPreviewScroll_.advance(extent, area, dt, clientAnimations_, dragCfg);
            dragPreviewScrollAnimating_ = area > 0.0f && dragStep.active;
            if (dragPreviewScrollAnimating_ != wasAnimating)
                refreshFrameTimer();

            if (vertical) {
                const float drawY =
                    extent <= area ? textRect.top + (areaH - dragPreviewTextHeight_) * 0.5f
                                   : textRect.top;
                drawVerticalScrollingText(dragPreviewLayout_.Get(), dragPreviewTextWidth_,
                                          dragPreviewTextHeight_, areaH, textRect.left, drawY,
                                          -dragPreviewScroll_.offset(), brushText_.Get(), nullptr,
                                          nullptr, nullptr, 0.0f, 1.0f, LyricAlignment::Center,
                                          true, false, 0.0f, 0.0f, false, textRect.top, -1, 0.0f,
                                          1.0f, -1.0f, true);
            } else {
                const float drawY = textRect.top + (areaH - dragPreviewTextHeight_) * 0.5f;
                drawScrollingText(dragPreviewLayout_.Get(), dragPreviewTextWidth_,
                                  dragPreviewTextHeight_, areaW, textRect.left, drawY,
                                  dragPreviewScroll_.offset(), brushText_.Get(), nullptr, nullptr,
                                  nullptr, 0.0f, 1.0f, LyricAlignment::Center,
                                  !dragPreviewScroll_.dualCopy());
            }
        } else if (vertical) {
            constexpr wchar_t verticalText[] = L"松\n手\n固\n定\n到\n这\n里";
            rt->DrawTextW(verticalText, _countof(verticalText) - 1,
                          typesetter_.resources().fmtDragPreview_.Get(), textRect, brushText_.Get(),
                          D2D1_DRAW_TEXT_OPTIONS_CLIP);
        } else {
            rt->DrawTextW(kDragPreviewText, _countof(kDragPreviewText) - 1,
                          typesetter_.resources().fmtDragPreview_.Get(), textRect, brushText_.Get(),
                          D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        return finishTaskbarFrame(rt->EndDraw());
    }

    void render() {
        if (updateDepth_ != 0) {
            requestFrame();
            paintPending_ = true;
            return;
        }
        if (rendering_) {
            requestFrame();
            return;
        }
        if (!isWindowVisible() || !hwnd || displaySuspended_)
            return;

        struct RenderScope {
            bool& active;
            ULONGLONG& elapsed;
            ULONGLONG start = monotonicNowMs();
            RenderScope(bool& value, ULONGLONG& total) : active(value), elapsed(total) {
                active = true;
            }
            ~RenderScope() {
                active = false;
                elapsed += monotonicNowMs() - start;
            }
        } renderScope(rendering_, frameRenderMs_);
        coverEffectRenderer_.beginFrame();
        // 只有歌词面板使用根视觉 3D 投影；离开面板后随本帧提交撤除。
        if (!isFloatingPanel())
            renderer.setRootTransform3D(nullptr);

        int currentWidth = 0;
        int currentHeight = 0;
        clientPixelSize(currentWidth, currentHeight);
        if (currentHeight > 0)
            syncCompactTaskbarLayout(currentHeight);

        // 灵动岛展开/收起：窗口几何随进度插值，统一经 applyWindowPlacement 去重并延后锚点更新。
        if (floatingIslandAnimating()) {
            cancelSceneWindowResize();
            const auto step = floating_.advanceIsland(isFloatingView(), monotonicNowMs(),
                                                      drag_.dragging(),
                                                      taskbar_detail::SceneTransition::kDurationMs);
            bool placementReady = false;
            if (step.changed) {
                WindowPlacement placement;
                if (calculateFloatingPlacement(placement)) {
                    applyWindowPlacement(placement, false, true, step.finished);
                    placementReady = true;
                }
            }
            if (step.finished)
                onFloatingIslandAnimationFinished(step.expanded, placementReady);
        }

        if (isExpandedView() && isSceneResizeActive())
            cancelSceneWindowResize();
        if (isSceneResizeActive() &&
            (!sceneTransition_.resizeFollowsContent() || !isLyricTransitionPending()))
            updateSceneWindowResize(monotonicNowMs());

        // 先调整窗口，再读取客户区并绑定位图，避免用旧尺寸的位图提交后
        // 把刚刚收缩/扩展的窗口尺寸恢复回去。
        // 窗口尺寸动画期间不做一次性定位，Layout 失效保留到动画结束后的首帧处理。
        const bool layoutDeferredByResize = isSceneResizeActive();
        if (isInvalidated(RenderInvalidation::Layout) && !layoutDeferredByResize &&
            !drag_.dragging()) {
            adjustPosition();
            if (!isWindowVisible())
                return;
        }
        ensureImmersiveZOrder();

        int pxW = 0;
        int pxH = 0;
        clientPixelSize(pxW, pxH);
        if (pxW <= 0 || pxH <= 0)
            return;
        const bool vertical = isVerticalTaskbar();
        int logicalPxW = pxW;
        int logicalPxH = pxH;
        logicalClientPixelSize(logicalPxW, logicalPxH);
        int viewportOffsetPxX = 0;
        int viewportOffsetPxY = 0;
        const bool resizeViewport = resizeViewportOffsetPx(viewportOffsetPxX, viewportOffsetPxY);
        const D2D1::Matrix3x2F baseTransform =
            resizeViewport
                ? D2D1::Matrix3x2F::Translation(dip(viewportOffsetPxX), dip(viewportOffsetPxY))
                : D2D1::Matrix3x2F::Identity();
        if (pxW != lastPxW_ || pxH != lastPxH_) {
            if (isLyricDCompActive())
                requestLyricDCompEnd();
            if (songContentTransition_ && songContentTransition_->compositorLayer)
                clearImmersiveSongContentTransition();
            clearSongOverlayTransition();
            if (vertical && pxW != lastPxW_) {
                requestInvalidation(RenderInvalidation::SongInfo);
                // 歌词旁的歌曲信息列按宽度决定是否成立，主歌词列宽随之重新排版。
                if (songInfoPosition_ == SongInfoPosition::AboveLyrics)
                    requestInvalidation(RenderInvalidation::Text);
                recreateResourceFormat();
            }
            lastPxW_ = pxW;
            lastPxH_ = pxH;
            requestInvalidation(RenderInvalidation::Geometry);
            if (vertical)
                requestInvalidation(RenderInvalidation::Text);
            // 横向文本布局以超宽无换行创建，度量与窗口尺寸无关；侧边竖排布局
            // 依赖任务栏窄栏宽度，已在上面标记 Text 失效以便重建。
        }
        lastLogicalPxW_ = logicalPxW;
        lastLogicalPxH_ = logicalPxH;

        syncCompactTaskbarLayout(pxH);

        if (!bindRenderer(pxW, pxH))
            return;
        auto* rt = renderer.renderTarget();
        if (!rt)
            return;

        // 预处理和资源创建阶段可能追加失效项；从这里开始才捕获本次提交快照，
        // 避免把本帧刚处理的尺寸/字体失效错误地留到下一帧。
        InvalidationSnapshot invalidation = renderState_.beginInvalidation();
        if (layoutDeferredByResize)
            invalidation.mask &= ~toMask(RenderInvalidation::Layout);

        // 悬浮模式拖动的是窗口本身，继续绘制正常内容，不使用任务栏锚点预览。
        if (drag_.dragging() && !isFloatingView()) {
            if (isInvalidated(RenderInvalidation::Text) ||
                isInvalidated(RenderInvalidation::SongInfo))
                buildTextLayouts(0.0f, 0.0f);
            if (updateDragPreviewPlacement()) {
                clientPixelSize(pxW, pxH);
                if (pxW <= 0 || pxH <= 0 || !bindRenderer(pxW, pxH))
                    return;
                rt = renderer.renderTarget();
                if (!rt)
                    return;
                renderer.setDpi(dpi_);
            }
            if (renderDragPreview(dip(pxW), dip(pxH))) {
                // 预览只消费本帧实际处理过的文字/布局/绘制失效；封面、图标与普通
                // 内容几何继续保留，松手恢复歌词后再由完整渲染链处理。
                InvalidationSnapshot previewInvalidation = invalidation;
                previewInvalidation.mask &=
                    toMask(RenderInvalidation::Paint) | toMask(RenderInvalidation::Text) |
                    toMask(RenderInvalidation::SongInfo) | toMask(RenderInvalidation::Layout);
                renderState_.commitInvalidation(previewInvalidation);
            }
            return;
        }

        ensureGeometry();
        if (isInvalidated(RenderInvalidation::Cover))
            decodeCover();
        if (isInvalidated(RenderInvalidation::PlatformIcon))
            decodePlatformIcon();

        if (isFloatingPanel()) {
            renderFloatingLyricPanel(invalidation);
            return;
        }

        if (floating_.islandCollapsedHalf(isFloatingView())) {
            renderFloatingIsland(dip(pxW), dip(pxH), invalidation);
            return;
        }

        prepareSongOverlayTransition();

        if (vertical) {
            if (isInvalidated(RenderInvalidation::Text) ||
                isInvalidated(RenderInvalidation::SongInfo))
                buildTextLayouts(0.0f, 0.0f);
            advanceKaraokeFrame();
            if (isLyricDCompActive() || isLyricDCompEndRequested()) {
                renderer.clearTransitionLayers();
                clearLyricDCompState();
            }
            ID2D1Effect* coverBlurChain =
                background_ == TaskbarBackground::CoverBlur && cover_.bitmap()
                    ? ensureCoverBlurChain(dip(logicalPxW), dip(logicalPxH))
                    : nullptr;
            if (renderVerticalTaskbar(dip(logicalPxW), dip(logicalPxH), coverBlurChain,
                                      baseTransform, resizeViewport))
                renderState_.commitInvalidation(invalidation);
            return;
        }

        // 时钟按本地分钟缓存；首帧在这里同步，后续由帧定时器仅在分钟变化时重绘。
        if (!isAppBarView())
            refreshImmersiveClockText();

        LayoutMetrics layout = layoutMetrics(logicalPxW, logicalPxH);
        float w = layout.w;
        float h = layout.h;
        float leftW = layout.leftW;
        float rightW = layout.rightW;

        if (isInvalidated(RenderInvalidation::Text) || isInvalidated(RenderInvalidation::SongInfo))
            buildTextLayouts(leftW, rightW);
        advanceKaraokeFrame();

        const LyricArea lyricArea = lyricAreaForScene(scene_, logicalPxW, logicalPxH);
        const float lyricAreaX = lyricArea.x;
        const float lyricAreaW = lyricArea.w;
        float secondaryGap = typesetter_.resources().secondaryLayout_.Get() ? 1.0f : 0.0f;
        float lyricBlockH = lyricHeight_ + secondaryGap + secondaryHeight_;
        const float lyricCenter = lyricCenterY(scene_, h);
        float lyricY = lyricCenter - lyricBlockH * 0.5f;
        const bool idleScene = scene_ == DisplayScene::Idle;
        // 每日一言属于任务栏主题正文，不继承上一次播放歌词的用户自定义颜色。
        const bool lyricEffectsEnabled = !idleScene;
        ID2D1Brush* primaryBrush =
            idleScene ? static_cast<ID2D1Brush*>(brushText_.Get())
                      : static_cast<ID2D1Brush*>(brushLyric_.Get() ? brushLyric_.Get()
                                                                   : brushText_.Get());
        // 只有内嵌控件需要占用歌词区时才替换歌词，否则保持歌词/频谱视图。
        const auto pinnedControls =
            pinnedInlineControlsLayoutForScene(scene_, logicalPxW, logicalPxH);
        bool showControls =
            !pinnedControls.active() && inlineControlsRequested() && !idleScene &&
            !isExpandedView() &&
            !(transition_.kind() == LyricTransitionKind::Scene && isLyricTransitionActive() &&
              isTaskbarSceneTransition(sceneTransition_.outgoingScene(), scene_));
        // 频谱依附歌词区，歌词隐藏时一并不显示。
        const bool spectrumShown = !idleScene && spectrumVisible_ && lyricAreaVisible_;
        const bool backgroundSpectrum = spectrumShown && backgroundWaveEnabled();
        // 独立频谱占用歌词区右端；背景波浪不改变窗口宽度和歌词布局。
        bool showSpectrum =
            spectrumShown && !showControls && !backgroundSpectrum && !integratedSpectrum();
        const bool bottomSpectrum =
            spectrumShown && !showControls && spectrumStyle_ == SpectrumStyle::BottomBand;
        const float backgroundRight =
            lyricAreaVisible_ ? lyricAreaX + lyricAreaW : w - embeddedTrailingExtra();
        syncLyricTransitionDComp(showControls || !lyricAreaVisible_, lyricAreaX, lyricAreaW, h,
                                 lyricBlockH);

        // 模糊效果链涉及资源创建（CreateEffect），与画刷一样放在 BeginDraw 之前
        ID2D1Effect* coverBlurChain = background_ == TaskbarBackground::CoverBlur && cover_.bitmap()
                                          ? ensureCoverBlurChain(w, h)
                                          : nullptr;

        beginImmersiveSongContentTransition();
        bool compositorSongContent =
            !resizeViewport && immersiveSongContentLayerActive() &&
            !songContentTransition_->finishRequested;
        bool compositorSongContentPending = false;
        if (!resizeViewport && usesSongContentTransition() && songContentTransition_ &&
            !songContentTransition_->compositorLayer) {
            // 歌词行转场也使用 transitionLayers_。整首歌切换时先交给歌曲内容层，
            // 保证封面、歌曲信息和歌词成为同一张快照，避免两套合成层互相抢占。
            renderer.clearTransitionLayers();
            clearLyricDCompState();
            if (renderer.ensureTransitionLayers(lastPxW_, lastPxH_, 1, 1)) {
                compositorSongContent = true;
                compositorSongContentPending = true;
            }
        }

        rt->BeginDraw();
        rt->SetTransform(baseTransform);
        if (resizeViewport) {
            // Clear 受当前裁剪影响，先清整张固定画布再裁剪到动画视口，避免边缘残留上一帧内容。
            rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
            rt->PushAxisAlignedClip(D2D1::RectF(0.0f, 0.0f, w, h),
                                    D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        }
        // 背景、进度和动态底图由横竖两种布局共用，避免后续修复只落在一条路径。
        drawTaskbarBackground(w, h, backgroundRight, false, coverBlurChain);
        // 灵动岛展开后半段：外形已在背景中变形，完整内容随进度淡入并按梯形裁剪。
        const float islandContentAlpha = floating_.islandFadeInAlpha(isFloatingView());
        ID2D1PathGeometry* islandMask = currentFloatingIslandGeometry(w, h);
        const bool islandContentFade = islandContentAlpha < 1.0f;
        if (islandContentFade)
            rt->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), islandMask,
                                                 D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                 D2D1::Matrix3x2F::Identity(), islandContentAlpha),
                          nullptr);

        if (backgroundSpectrum) {
            const float waveX = infoStartX();
            const float waveRight = backgroundWaveRight(w);
            const float waveW = std::max(1.0f, waveRight - waveX);
            drawBackgroundWaveSpectrum(waveX, h, waveW);
        }
        if (bottomSpectrum)
            drawBottomSpectrum(lyricAreaX, h, lyricAreaW);

        // 沉浸模式的操作组、频谱和时钟都属于固定遮罩层内容，必须在歌曲内容
        // 过渡变换之前绘制；切歌时只让封面、歌曲信息和歌词内容移动。
        if (isExpandedView()) {
            drawImmersiveControls(leftW, h);
            if (!idleScene)
                drawDockPet(w, h, leftW);
            drawImmersiveRightSide(w, h, showSpectrum);
        } else if (embeddedResourceVisible()) {
            const auto resourceRect = horizontalResourceRect(w, h);
            drawDockResourceStatus(resourceRect.left, h, resourceRect.right - resourceRect.left);
        }

        const bool clipSongContent = embeddedResourceVisible() || embeddedPetSeatW() > 0.0f;
        const float songContentLeft = embeddedResourceLeftOffset();
        const float songContentRight = w - embeddedTrailingExtra();
        if (clipSongContent)
            rt->PushAxisAlignedClip(D2D1::RectF(songContentLeft, 0.0f, songContentRight, h),
                                    D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        bool contentTransitionActive = false;
        if (!compositorSongContent) {
            contentTransitionActive = applyImmersiveSongContentTransform(rt, w, h);
        }

        // 左侧封面
        if (!compositorSongContent) {
            float s = coverSize();
            float coverX = songContentLeft + kCoverPadding;
            float coverY = (h - s) * 0.5f;
            const auto leadingClipRight =
                showControls ? slidingControlsLeft() : std::optional<float>{};
            if (leadingClipRight)
                rt->PushAxisAlignedClip(D2D1::RectF(0.0f, 0.0f, *leadingClipRight, h),
                                        D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            if (albumCoverVisible_ && !idleScene && songCoverFlipHidesCover()) {
                recordSongFlipCover(coverX, coverY, s, 4.0f);
            } else if (albumCoverVisible_ && !idleScene) {
                drawAlbumCover(rt, coverX, coverY, s, 4.0f);
                // 平台图标必须在封面之后绘制，保证它位于专辑封面的最顶层。
                drawPlatformIcon(coverX, coverY, s);
            }

            const float songInfoX = infoStartX();
            const float songInfoW = leftW - songInfoX - kTextPadding;
            // 压缩宽度下封面右侧可能已没有歌曲信息区，此时不绘制，避免文字越过分隔线进入歌词区。
            const bool songInfoColumn = songInfoColumnShown();
            if (songInfoColumn && !idleScene && songInfoW > 0.0f) {
                // 左侧歌曲信息（封面显示时位于封面右侧，整体垂直居中，超长自动滚动）
                // 左右边缘都保留渐隐，右缘在分隔线前收束，避免标题/歌手撞到歌词区
                drawSongInfoColumn(songInfoX, songInfoW, 0.0f, h);
            }
            if (!idleScene) {
                drawPinnedInlineControls(pinnedControls);
                if (!isExpandedView() && (lyricAreaVisible_ || showControls) &&
                    (songInfoColumn || pinnedControls.active())) {
                    const float dividerStartX =
                        pinnedControls.active() ? pinnedControls.boundsRight : leftW;
                    const float dividerGap = songInfoColumn ? kSongInfoLyricGap : kTextPadding;
                    drawSongInfoDivider(dividerStartX, h, dividerGap);
                }
            }
            if (leadingClipRight)
                rt->PopAxisAlignedClip();

            if (showControls) {
                drawInlineHoverControls();
            } else if (lyricAreaVisible_) {
                if (showSpectrum && !isExpandedView()) {
                    const float spectrumW = spectrumContentWForScene(scene_, w);
                    drawSpectrum(w - embeddedTrailingExtra() - spectrumW - kTextPadding, h,
                                 spectrumW);
                }
                lyricEffectsRenderer_.setContext(lyricEffectsContext(drawTarget()));
                lyricEffectsRenderer_.drawEasterEggs(
                    D2D1::RectF(lyricAreaX, 0.0f, lyricAreaX + lyricAreaW, h));
                // 歌词上方模式：先画歌曲信息行，再把歌词与换行动画裁剪在这一行之下。
                const bool songInfoAbove = songInfoAboveLineShown(scene_);
                if (songInfoAbove) {
                    drawSongInfoAboveLine(lyricAreaX, lyricAreaW, h);
                    rt->PushAxisAlignedClip(
                        D2D1::RectF(0.0f, songInfoAboveY(h) + titleHeight_, w, h),
                        D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                }
                if (transition_.kind() == LyricTransitionKind::Scene && isLyricTransitionActive() &&
                    typesetter_.resources().outgoingLyricLayout_.Get()) {
                    drawSceneTransition(w, lyricAreaX, lyricAreaW, h, lyricBlockH);
                } else if (useDoubleLineLyrics()) {
                    drawDoubleLineLyrics(lyricAreaX, lyricAreaW, h, primaryBrush);
                } else if (!isLyricDCompActive()) {
                    ID2D1Brush* secondOutline = secondLineEffect(
                        lyricEffectsEnabled && lyricOutline_ ? brushLyricOutline_.Get() : nullptr);
                    ID2D1Brush* secondGlow = secondLineEffect(
                        lyricEffectsEnabled && lyricGlow_ ? brushLyricGlow_.Get() : nullptr);
                    if (isLyricTransitionActive() &&
                        (typesetter_.resources().outgoingLyricLayout_.Get() ||
                         transition_.hideOutgoing())) {
                        // 位移使用平滑的 ease-in-out，避免一开始就冲得太快。
                        const LyricTransitionSample transition = lyricTransitionSample();
                        const float movementT = transition.movement;
                        bool incomingKaraoke = karaokeFillActive();
                        ID2D1Brush* incomingBrush =
                            incomingKaraoke ? static_cast<ID2D1Brush*>(brushLyricDim_.Get())
                                            : primaryBrush;
                        const float incomingProgX = incomingKaraoke ? karaokeFillX() : 0.0f;
                        const float outgoingPreviewH =
                            transition_.outgoingDoubleLine() &&
                                    typesetter_.resources().outgoingNextLyricLayout_.Get()
                                ? kLyricPreviewGap + outgoingNextLyricHeight_
                            : typesetter_.resources().outgoingSecondaryLayout_.Get()
                                ? 1.0f + outgoingSecondaryHeight_
                                : 0.0f;
                        float outgoingGap =
                            transition_.outgoingDoubleLine() &&
                                    typesetter_.resources().outgoingNextLyricLayout_.Get()
                                ? kLyricPreviewGap
                            : typesetter_.resources().outgoingSecondaryLayout_.Get() ? 1.0f
                                                                                     : 0.0f;
                        float outgoingBlockH = outgoingLyricBlockHeight_ > 0.0f
                                                   ? outgoingLyricBlockHeight_
                                                   : outgoingLyricHeight_ + outgoingPreviewH;
                        float outgoingY = lyricCenter - outgoingBlockH * 0.5f;
                        float travel = std::max(lyricBlockH, outgoingBlockH);
                        float oldShift =
                            -static_cast<float>(transition_.direction()) * travel * movementT;
                        float newShift = transition_.hideOutgoing()
                                             ? 0.0f
                                             : static_cast<float>(transition_.direction()) *
                                                   travel * (1.0f - movementT);
                        if (!transition_.hideOutgoing() &&
                            typesetter_.resources().outgoingLyricLayout_.Get()) {
                            drawLyricScrollingText(
                                typesetter_.resources().outgoingLyricLayout_.Get(),
                                outgoingLyricWidth_, outgoingLyricHeight_, lyricAreaW, lyricAreaX,
                                outgoingY + oldShift, outgoingLyricScrollOffset_, primaryBrush,
                                lyricEffectsEnabled && lyricOutline_ ? brushLyricOutline_.Get()
                                                                     : nullptr,
                                lyricEffectsEnabled && lyricGlow_ ? brushLyricGlow_.Get() : nullptr,
                                nullptr, 0.0f, 1.0f - transition.fadeOut);
                            if (transition_.outgoingDoubleLine() &&
                                typesetter_.resources().outgoingNextLyricLayout_.Get()) {
                                ID2D1Brush* previewBrush =
                                    brushLyricDim_.Get()
                                        ? static_cast<ID2D1Brush*>(brushLyricDim_.Get())
                                        : static_cast<ID2D1Brush*>(brushDim_.Get());
                                drawLyricScrollingText(
                                    typesetter_.resources().outgoingNextLyricLayout_.Get(),
                                    outgoingNextLyricWidth_, outgoingNextLyricHeight_, lyricAreaW,
                                    lyricAreaX,
                                    outgoingY + outgoingLyricHeight_ + kLyricPreviewGap + oldShift,
                                    0.0f, previewBrush, secondOutline, secondGlow, nullptr, 0.0f,
                                    kLyricPreviewOpacity * (1.0f - transition.fadeOut));
                            } else if (typesetter_.resources().outgoingSecondaryLayout_.Get())
                                drawLyricScrollingText(
                                    typesetter_.resources().outgoingSecondaryLayout_.Get(),
                                    outgoingSecondaryWidth_, outgoingSecondaryHeight_, lyricAreaW,
                                    lyricAreaX,
                                    outgoingY + outgoingLyricHeight_ + outgoingGap + oldShift,
                                    outgoingSecondaryScrollOffset_, secondaryTextBrush(),
                                    secondOutline, secondGlow, nullptr, 0.0f,
                                    1.0f - transition.fadeOut);
                        }
                        // 入场行同步显示真实播放位置的逐字填充，避免转场结束时突然跳色。
                        drawLyricScrollingText(
                            typesetter_.resources().lyricLayout_.Get(), lyricWidth_, lyricHeight_,
                            lyricAreaW, lyricAreaX, lyricY + newShift, scroll_.lyric(),
                            incomingBrush,
                            lyricEffectsEnabled && lyricOutline_ ? brushLyricOutline_.Get()
                                                                 : nullptr,
                            lyricEffectsEnabled && lyricGlow_ ? brushLyricGlow_.Get() : nullptr,
                            incomingKaraoke ? brushLyric_.Get() : nullptr, incomingProgX,
                            transition.fadeIn, true);
                        if (typesetter_.resources().secondaryLayout_.Get())
                            drawLyricScrollingText(typesetter_.resources().secondaryLayout_.Get(),
                                                   secondaryWidth_, secondaryHeight_, lyricAreaW,
                                                   lyricAreaX,
                                                   lyricY + lyricHeight_ + secondaryGap + newShift,
                                                   scroll_.secondary(), secondaryTextBrush(),
                                                   secondOutline, secondGlow, nullptr, 0.0f,
                                                   transition.fadeIn, true);
                    } else {
                        // 逐字高亮：当前行有逐字时间轴且歌词布局对应该行时，
                        // 整行先画未播放色，再按像素进度裁剪出已唱区域画已播放色
                        const auto interlude = currentInterludeState();
                        bool karaoke = karaokeFillActive();
                        float progX = karaoke ? karaokeFillX() : 0.0f;
                        if (!interlude.active || interlude.textOpacity > 0.01f) {
                            const float textAlpha =
                                interlude.active ? interlude.textOpacity : 1.0f;
                            drawLyricScrollingText(
                                typesetter_.resources().lyricLayout_.Get(), lyricWidth_,
                                lyricHeight_, lyricAreaW, lyricAreaX, lyricY, scroll_.lyric(),
                                karaoke ? static_cast<ID2D1Brush*>(brushLyricDim_.Get())
                                        : primaryBrush,
                                lyricEffectsEnabled && lyricOutline_ ? brushLyricOutline_.Get()
                                                                     : nullptr,
                                lyricEffectsEnabled && lyricGlow_ ? brushLyricGlow_.Get() : nullptr,
                                karaoke ? brushLyric_.Get() : nullptr, progX, textAlpha);
                            // 翻译/罗马音不参与逐字裁剪；透明歌词条开启第二行效果时带描边与光晕。
                            if (typesetter_.resources().secondaryLayout_.Get())
                                drawLyricScrollingText(
                                    typesetter_.resources().secondaryLayout_.Get(), secondaryWidth_,
                                    secondaryHeight_, lyricAreaW, lyricAreaX,
                                    lyricY + lyricHeight_ + secondaryGap, scroll_.secondary(),
                                    secondaryTextBrush(), secondOutline, secondGlow, nullptr, 0.0f,
                                    textAlpha);
                        }
                        if (interlude.active) {
                            drawInterludeIndicator(
                                rt,
                                D2D1::RectF(lyricAreaX, lyricY, lyricAreaX + lyricAreaW,
                                            lyricY + lyricBlockH),
                                activeLyricAlignment(), false, primaryBrush, interlude);
                        }
                    }
                }
                if (songInfoAbove)
                    rt->PopAxisAlignedClip();
            }
        }

        if (contentTransitionActive)
            rt->SetTransform(baseTransform);
        if (isExpandedView() || isFloatingView())
            drawIdleMusicNote(rt, lyricAreaX, 0.0f, lyricAreaX + lyricAreaW, h);
        else
            drawIdleMusicNote(rt, songContentLeft, 0.0f, songContentRight, h);
        if (clipSongContent)
            rt->PopAxisAlignedClip();
        // Idle 内容先绘制每日一言，再把宠物放到内容层上方，保证两者同时可见；
        // 内嵌宠物位于歌曲内容裁剪区之外，不随切歌转场移动。
        if (!isExpandedView() || idleScene)
            drawDockPet(w, h, leftW);
        drawFloatingTools(rt);
        if (islandContentFade)
            rt->PopLayer();
        if (resizeViewport)
            rt->PopAxisAlignedClip();

        HRESULT frameHr = rt->EndDraw();
        // 合成器继续负责转场位移，只刷新其中的动态歌词内容，不重启动画。
        if (SUCCEEDED(frameHr) && compositorSongContent && !compositorSongContentPending &&
            lyricEffectsAnimating()) {
            if (auto* layerRt = renderer.beginTransitionLayerDraw(0)) {
                drawHorizontalSongContent(layerRt, w, h, leftW, lyricAreaX, lyricAreaW, lyricBlockH,
                                          primaryBrush, idleScene, lyricEffectsEnabled,
                                          showControls, showSpectrum, pinnedControls);
                if (!renderer.endTransitionLayerDraw(0, layerRt))
                    clearImmersiveSongContentTransition();
            }
        }
        if (SUCCEEDED(frameHr) && compositorSongContentPending) {
            bool layerReady = false;
            if (ID2D1DeviceContext* layerRt = renderer.beginTransitionLayerDraw(0)) {
                drawHorizontalSongContent(layerRt, w, h, leftW, lyricAreaX, lyricAreaW, lyricBlockH,
                                          primaryBrush, idleScene, lyricEffectsEnabled,
                                          showControls, showSpectrum, pinnedControls);
                layerReady = renderer.endTransitionLayerDraw(0, layerRt);
            }
            if (layerReady) {
                const float durationSec = songTransitionDurationMs() / 1000.0f;
                const float clipRight = clipSongContent && embeddedTrailingExtra() > 0.0f
                                            ? songContentRight * scale()
                                            : 0.0f;
                if (songTransitionStyle() == SongTransitionStyle::Zoom) {
                    layerReady = renderer.animateTransitionLayerScale(
                        0, song_transition::kZoomFromScale,
                        (songContentLeft + songContentRight) * 0.5f * scale(), h * 0.5f * scale(),
                        0.0f, durationSec, clipRight);
                } else {
                    const float travelPx = kSongTransitionTravelDip * scale();
                    layerReady = renderer.animateTransitionLayerX(
                        0, travelPx, 0.0f, 0.0f, 1.0f, 1.0f, durationSec, clipRight);
                }
            }
            if (layerReady && songContentTransition_) {
                songContentTransition_->compositorLayer = true;
                // DComp 动画的真实起点在本次 Present/Commit 附近；快照绘制可能耗时，
                // 不能沿用创建转场时的时间，否则动画会被提前收尾。
                songContentTransition_->startMs = monotonicNowMs();
            } else {
                renderer.clearTransitionLayers();
                clearLyricDCompState();
                // 合成层创建失败时回到原有 D2D 路径，当前帧仍然完整可见。
                rt->BeginDraw();
                rt->SetTransform(baseTransform);
                if (resizeViewport) {
                    rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
                    rt->PushAxisAlignedClip(D2D1::RectF(0.0f, 0.0f, w, h),
                                            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                }
                drawTaskbarBackground(w, h, backgroundRight, false, coverBlurChain);
                if (backgroundSpectrum) {
                    const float waveX = infoStartX();
                    const float waveRight = backgroundWaveRight(w);
                    const float waveW = std::max(1.0f, waveRight - waveX);
                    drawBackgroundWaveSpectrum(waveX, h, waveW);
                }
                if (bottomSpectrum)
                    drawBottomSpectrum(lyricAreaX, h, lyricAreaW);
                if (isExpandedView()) {
                    drawImmersiveControls(leftW, h);
                    if (!idleScene)
                        drawDockPet(w, h, leftW);
                    drawImmersiveRightSide(w, h, showSpectrum);
                } else if (embeddedResourceVisible()) {
                    const auto resourceRect = horizontalResourceRect(w, h);
                    drawDockResourceStatus(resourceRect.left, h,
                                           resourceRect.right - resourceRect.left);
                }
                if (clipSongContent)
                    rt->PushAxisAlignedClip(D2D1::RectF(songContentLeft, 0.0f, songContentRight, h),
                                            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                contentTransitionActive = applyImmersiveSongContentTransform(rt, w, h);
                // 失败回退时仍需绘制歌曲内容；这里复用与快照相同的绘制入口，
                // 避免回退路径和正常路径再次产生视觉差异。
                drawHorizontalSongContent(rt, w, h, leftW, lyricAreaX, lyricAreaW, lyricBlockH,
                                          primaryBrush, idleScene, lyricEffectsEnabled,
                                          showControls, showSpectrum, pinnedControls);
                if (contentTransitionActive)
                    rt->SetTransform(baseTransform);
                if (clipSongContent)
                    rt->PopAxisAlignedClip();
                if (!isExpandedView() || idleScene)
                    drawDockPet(w, h, leftW);
                if (resizeViewport)
                    rt->PopAxisAlignedClip();
                frameHr = rt->EndDraw();
            }
        }
        if (finishTaskbarFrame(frameHr))
            renderState_.commitInvalidation(invalidation);
    }

    // ---------- 滚动字幕 ----------

    void updateScroll() {
        const ULONGLONG now = monotonicNowMs();
        frameNowMs_ = now;
        if (isLyricTransitionInProgress() && transition_.revision() != 0 &&
            transition_.revision() != frameRevision_) {
            // 不存在历史过渡队列：版本过期时直接丢弃旧过渡，下一次排版只处理当前行。
            resetLyricTransition();
            requestInvalidation(RenderInvalidation::Text);
        }

        const bool wasTransitioning = isLyricTransitionInProgress();
        if (isLyricTransitionActive() &&
            now - transition_.startMs() >= static_cast<ULONGLONG>(lyricTransitionDurationMs())) {
            finalizeLyricTransition(now);
        }

        TextScrollInput input;
        input.now = now;
        input.animations = clientAnimations_;
        input.wasTransitioning = wasTransitioning;
        input.hold = isLyricTransitionInProgress();
        input.vertical = isVerticalTaskbar();
        input.playing = media.playing;
        input.idle = scene_ == DisplayScene::Idle;
        input.karaoke = karaokeLine() != nullptr;
        input.karaokeProgress = karaoke_.progressForLine(currentLine);
        int width = 0, height = 0;
        logicalClientPixelSize(width, height);
        input.songInfoVisible = songInfoVisible_;
        input.showInlineControls =
            !pinnedInlineControlsLayoutForScene(scene_, width, height).active() &&
            inlineControlsRequested();
        input.titleWidth = titleWidth_;
        input.artistWidth = artistWidth_;
        input.lyricWidth = lyricAreaVisible_ ? lyricWidth_ : 0.0f;
        input.secondaryWidth = lyricAreaVisible_ ? secondaryWidth_ : 0.0f;
        if (isFloatingPanel()) {
            const auto panel = floatingPanelContentLayout();
            input.areaValid = true;
            input.infoWidth = panel.infoWidth;
            input.area = panel.lyricWidth;
            input.showInlineControls = false;
        } else if (input.vertical) {
            const auto layout = verticalLayout();
            input.infoWidth = layout.songInfo.bottom - layout.songInfo.top;
            if (songInfoAboveActive())
                input.infoWidth = layout.lyricBottom - layout.lyricY;
            input.titleWidth = titleHeight_;
            input.artistWidth = artistHeight_;
            input.area = layout.lyricBottom - layout.lyricY;
            if (lyricAreaVisible_) {
                input.verticalExtent =
                    verticalLyricHeight_ > 0.0f ? verticalLyricHeight_ : lyricWidth_;
                input.verticalSecondaryExtent = verticalLyricColumns_.secondaryHeight;
            }
            input.showControls = layout.showControls;
            if (floating_.islandCollapsedHalf(isFloatingView())) {
                input.area = floating_.islandLyricWidth(isFloatingView(), dip(width), dip(height));
                input.showControls = false;
                input.showInlineControls = false;
            }
        } else {
            const auto layout = layoutMetrics(width, height);
            input.areaValid = layout.w > 0.0f && layout.h > 0.0f;
            input.infoWidth = std::max(1.0f, layout.leftW - infoStartX() - kTextPadding);
            input.area = lyricAreaForScene(scene_, width, height).w;
            if (songInfoAboveActive())
                input.infoWidth = input.area;
            if (floating_.islandCollapsedHalf(isFloatingView())) {
                input.area = floating_.islandLyricWidth(isFloatingView(), dip(width), dip(height));
                input.showInlineControls = false;
            }
        }
        scroll_.advance(input);
    }

    void updateVinylRotation() {
        if (vinyl_.advance(monotonicNowMs(), media.playing,
                           albumCoverEffect_ == AlbumCoverEffect::Vinyl && albumCoverVisible_ &&
                               clientAnimations_))
            requestFrame();
    }

    void updateCoverEffectAnimation() {
        const bool animated = albumCoverVisible_ && clientAnimations_;
        if (!animated || albumCoverEffect_ != AlbumCoverEffect::Stack)
            coverEffect_.stopShuffle();
        if (coverEffect_.advance(monotonicNowMs(), media.playing,
                                 animated && albumCoverEffect_ == AlbumCoverEffect::Glow))
            requestFrame();
    }

    // 呼吸光晕在播放中持续变化，叠放卡片只在换卡期间变化。
    bool coverEffectAnimating() const {
        if (!clientAnimations_ || !albumCoverVisible_)
            return false;
        if (albumCoverEffect_ == AlbumCoverEffect::Glow)
            return media.playing;
        return albumCoverEffect_ == AlbumCoverEffect::Stack && coverEffect_.shuffling();
    }

    // ---------- 事件 ----------

    struct FrameSchedulePlan {
        double intervalMs = kTimerIdleMs;
        bool alignToVSync = false;
    };

    void updateDisplayRefresh() {
        HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        std::wstring deviceName;
        const double nextHz = taskbar_detail::queryDisplayRefreshHz(monitor, &deviceName);
        if (deviceName.empty())
            return;
        frameDisplayName_ = std::move(deviceName);
        if (std::fabs(displayRefreshHz_ - nextHz) > 0.05) {
            displayRefreshHz_ = nextHz;
            runtime_log::writef(L"[ui][frame-scheduler] monitor=%s refresh=%.2fHz",
                                frameDisplayName_.c_str(), displayRefreshHz_);
            refreshFrameTimer();
        }
    }

    void refreshFrameTimer() {
        if (!timerRunning_ || !hwnd)
            return;
        const FrameSchedulePlan want = desiredFrameSchedule();
        if (want.intervalMs == timerMs_ && want.alignToVSync == timerVSync_)
            return;
        frameScheduler_.setSchedule(want.intervalMs, want.alignToVSync);
        timerMs_ = want.intervalMs;
        timerVSync_ = want.alignToVSync;
    }

    double activeFrameMs() const {
        // 低渲染模式或系统节电模式固定 ~30fps；极简模式仍使用正常刷新率，歌词帧率不变。
        if (isRenderMode(RenderMode::Low) || powerSaving_)
            return kTimerPausedMs;
        const double hz = displayRefreshHz_ >= 24.0 ? displayRefreshHz_ : 60.0;
        const int preference = appearance_ ? appearance_->frameRate : 1;
        const double targetHz = preference == 0 ? std::min(hz, 30.0)
                                : preference == 1 ? std::min(hz, 60.0) : hz;
        return 1000.0 / targetHz;
    }

    bool hasHighFrequencyAnimation() const {
        const bool songLayerActive = immersiveSongContentLayerActive();
        if (vinyl_.armMoving() && clientAnimations_ && albumCoverVisible_ &&
            albumCoverEffect_ == AlbumCoverEffect::Vinyl && !songLayerActive)
            return true;
        if (dockPetHostActive() && clientAnimations_ && dockPet_.animating())
            return true;
        if (isLyricTransitionInProgress() && !songLayerActive)
            return true;
        if (lyricColorAnimating())
            return true;
        if (isSceneResizeActive())
            return true;
        if (drag_.dragging() && !isFloatingView() && dragPreviewScrollAnimating_)
            return true;
        if (floatingIslandAnimating())
            return true;
        if (floatingPanelScrolling())
            return true;
        if (songContentTransition_ && !songContentTransition_->compositorLayer)
            return true;
        if (taskbarDynamicBackgroundAnimating() || backgroundWaveAnimating())
            return true;
        if (spectrumVisualsAnimating() || spectrumEffectsAnimating() || lyricEffectsAnimating())
            return true;
        if (interludeAnimating() && !songLayerActive)
            return true;
        if (albumGlowAnimating())
            return true;
        if (resourceMonitoringEnabled() &&
            resourcePanel_.transientLabelsFading(monotonicNowMs(), clientAnimations_))
            return true;
        if (media.playing && scroll_.animating() && !songLayerActive)
            return true;
        if (media.playing && clientAnimations_ && karaokeLine() && !songLayerActive)
            return true;
        if (media.playing && clientAnimations_ && albumCoverVisible_ &&
            albumCoverEffect_ == AlbumCoverEffect::Vinyl && !songLayerActive)
            return true;
        if (coverEffectAnimating() && !songLayerActive)
            return true;
        // 播放中的进度背景每帧都在推进
        if (media.playing && progressBackgroundActive())
            return true;
        if (media.playing && spectrumVisible_) {
            for (float v : spectrum_.bands())
                if (v > 0.01f)
                    return true;
        }
        return false;
    }

    FrameSchedulePlan desiredFrameSchedule() const {
        if (hasHighFrequencyAnimation())
            return {activeFrameMs(), true};
        // 暂停或空闲状态下的超长文本跑马灯仍按 ~30fps 对齐合成器时钟分频滚动。
        if (clientAnimations_ && scroll_.animating() && !immersiveSongContentLayerActive())
            return {kTimerPausedMs, true};
        return {kTimerIdleMs, false};
    }

    // 帧定时器只在窗口可见且未挂起时运行：隐藏或息屏后的固定间隔 tick（进度插值、滚动、
    // 快照读取）没有任何可见效果，可见性恢复由 SMTC 与系统亮屏事件驱动（不依赖定时器）。
    void startFrameTimer() {
        if (!timerRunning_ && hwnd && !displaySuspended_) {
            lastFrameTick_ = 0;
            updateDisplayRefresh();
            const FrameSchedulePlan initial = desiredFrameSchedule();
            timerRunning_ =
                frameScheduler_.start(hwnd, kFrameMessage, initial.intervalMs, initial.alignToVSync);
            timerMs_ = timerRunning_ ? initial.intervalMs : 0.0;
            timerVSync_ = timerRunning_ ? initial.alignToVSync : false;
            if (!timerRunning_)
                runtime_log::writef(L"[ui][frame-scheduler] start failed error=%lu", GetLastError());
        }
    }

    void stopFrameTimer() {
        if (lyricColorTransition_.snapToTarget())
            applyAnimatedLyricColor(true);
        runtime_log::removeTaskbarFrameRate(reinterpret_cast<uintptr_t>(hwnd));
        if (timerRunning_) {
            frameScheduler_.stop();
            MSG message{};
            while (hwnd && PeekMessageW(&message, hwnd, kFrameMessage, kFrameMessage, PM_REMOVE)) {
            }
            timerRunning_ = false;
            timerMs_ = 0;
            timerVSync_ = false;
            lastFrameTick_ = 0;
        }
    }

    void setPowerSaving(bool enabled) {
        if (powerSaving_ == enabled)
            return;
        powerSaving_ = enabled;
        mediaPopup.setAlbumGlowStatic(isRenderMode(RenderMode::Low) || powerSaving_);
        if (enabled)
            albumGlow_.advance(false);
        refreshFrameTimer();
        if (isWindowVisible() && !displaySuspended_)
            requestFrameAndFlush();
        publishDiagnosticsSnapshot();
    }

    void setDisplaySuspended(bool suspended) {
        if (displaySuspended_ == suspended)
            return;
        displaySuspended_ = suspended;
        if (displaySuspended_) {
            // 息屏/锁屏挂起期间停掉全部周期性调度与轮询，保留窗口与内存数据以便亮屏零闪烁恢复。
            stopFrameTimer();
            stopPlacementTimer();
            stopProbe();
            stopResourceMonitoring();
            syncFloatingPollTimer();
            resetImmersivePresence();
            hoverTip_.hide();
            inlineControlHover_ = -1;
            immersiveControlHover_ = -1;
            volumeHover_ = false;
            progressHover_ = false;
            volumePopup_.hide();
            hideProgressPopup();
            mediaPopup.onAnchorLeave();
            mediaPopup.hideImmediate();
            publishDiagnosticsSnapshot();
            return;
        }
        // 亮屏或解锁恢复：重置各动画时钟基线，避免跨越息屏时长造成跳变或误报帧间隔告警。
        const ULONGLONG now = monotonicNowMs();
        lastFrameTick_ = 0;
        lastSlowTickMs_ = 0;
        scroll_.resetClock();
        vinyl_.resetClock(now);
        albumGlow_.advance(false);
        if (isStoppedMode() || !hwnd)
            return;
        if (!isDetachedView())
            startProbe();
        if (resourceMonitoringEnabled())
            startResourceMonitoring();
        syncFloatingPollTimer();
        updateDisplayRefresh();
        const bool visibilityChanged = reconcileWindowVisibility();
        if (isWindowVisible()) {
            startFrameTimer();
            if (!visibilityChanged)
                requestFrameAndFlush();
        } else if (!isDetachedView() && renderState_.visibilitySuppressed()) {
            startPlacementTimer();
        }
        publishDiagnosticsSnapshot();
    }

    void setRenderMode(RenderMode mode) {
        if (mode == renderState_.mode())
            return;
        const bool leavingStopped = isStoppedMode() && mode != RenderMode::Stopped;
        const bool wasMinimal = isMinimalMode();
        renderState_.setMode(mode);
        if (appearance_)
            applyResourceCardTheme(*appearance_);
        if (leavingStopped) {
            if (resourceMonitoringEnabled())
                startResourceMonitoring();
            if (isDetachedView()) {
                renderState_.setVisibilitySuppressed(false);
                setPlacementStatus(TaskbarPlacementStatus::Safe);
            } else {
                // 完全停止期间避让缓存可能已经过期。恢复显示前必须重新等待一次
                // 真实探测，不能按旧的“有空间”结果先显示一帧再隐藏。
                renderState_.setVisibilitySuppressed(true);
                probeReady_ = false;
                placementProbe_.clearResult();
            }
            stopFrameTimer();
            stopPlacementTimer();
            if (!isDetachedView() && !attachment_.embedded())
                scheduleTaskbarAttachRetry();
            reconcileWindowVisibility();
        }
        if (wasMinimal != isMinimalMode()) {
            // 极简关闭逐字绘制后，清掉当前帧的逐字状态；退出时由重新排版恢复几何缓存。
            requestInvalidation(RenderInvalidation::Text);
            karaoke_.clearGeometry();
            karaoke_.reset();
            if (mode != RenderMode::Stopped && petVisible_ && petEmbeddedVisible_ &&
                viewMode_ == TaskbarViewMode::Embedded)
                adjustPosition();
        }
        const bool popupAvailable = mediaPopupAvailable(isSessionVisible());
        mediaPopup.beginPresentationUpdate();
        mediaPopup.setRenderMode(static_cast<int>(mode));
        mediaPopup.setAlbumGlowStatic(isRenderMode(RenderMode::Low) || powerSaving_);
        mediaPopup.setIdleContent(mediaIdlePresentation(idle), popupAvailable);
        mediaPopup.setMedia(media, popupAvailable);
        mediaPopup.setPresentationMode(scene_, popupAvailable,
                                       popupUsesInlineStyle());
        mediaPopup.endPresentationUpdate();
        syncMediaPopupEnabled();
        if (isMinimalMode()) {
            // 极简仍保留歌词和方形封面，因此不释放主任务栏渲染器；只清掉附加背景链和媒体卡片。
            inlineControlHover_ = -1;
            volumeHover_ = false;
            volumePopup_.hide();
            hideProgressPopup();
            mediaPopupEnabled_ = false;
            mediaPopup.setEnabled(false);
            releaseCoverBackgroundResources();
            // 切歌转场只改变合成器根视觉；进入极简时立即恢复到静止位置。
            setSongTransitionPending(false);
            clearSongTransitionLayers();
            resetRootVisual();
        }
        if (mode == RenderMode::Stopped) {
            // 完全停止：隐藏窗口、停帧定时器、释放 GPU 设备链。此后 SMTC 事件仍更新
            // 内存中的歌词/媒体数据，但 render() 因窗口隐藏直接早退，不占 GPU/CPU
            inlineControlHover_ = -1;
            volumeHover_ = false;
            volumePopup_.hide();
            hideProgressPopup();
            mediaPopupEnabled_ = false;
            mediaPopup.setEnabled(false);
            reconcileWindowVisibility();
            cancelTaskbarAttachRetry();
            stopPlacementTimer();
            stopResourceMonitoring();
            releaseAll();
            publishDiagnosticsSnapshot();
            return;
        }
        if (lyricColorTransition_.active() && !allowLyricColorAnimation()) {
            lyricColorTransition_.snapToTarget();
            applyAnimatedLyricColor(true);
        }
        // 帧定时器运行中则立即按新档位调整间隔与合成器对齐策略
        refreshFrameTimer();
        if (!isDetachedView() && renderState_.visibilitySuppressed() && !timerRunning_)
            startPlacementTimer();
        // 从完全停止恢复：按最近会话可见性立即还原窗口；设备链由 render() 惰性重建
        reconcileWindowVisibility();
        if (isWindowVisible())
            requestFrameAndFlush();
    }

    // 静止判定：所有动画源都停止且没有待处理的布局/资源变化时，跳过整帧重绘。
    // 跳过时屏幕上保持上一次 DirectComposition 提交的内容，不会闪烁或丢状态。
    bool needsFrameRender() const {
        const bool songLayerActive = immersiveSongContentLayerActive();
        if (vinyl_.armMoving() && clientAnimations_ && albumCoverVisible_ &&
            albumCoverEffect_ == AlbumCoverEffect::Vinyl && !songLayerActive)
            return true;
        if (renderState_.hasInvalidation())
            return true;
        if (dockPetHostActive() && clientAnimations_ && dockPet_.animating())
            return true;
        if (isLyricTransitionInProgress() && !songLayerActive)
            return true;
        if (lyricColorAnimating())
            return true;
        if (isSceneResizeActive())
            return true;
        if (drag_.dragging() && !isFloatingView() && dragPreviewScrollAnimating_)
            return true;
        // 灵动岛展开/收起由 render 推进进度并调整窗口；漏掉时动画停在中途，直到下一次鼠标事件。
        if (floatingIslandAnimating())
            return true;
        // 歌词面板换行滚动由 render 按时间轴推进，结束前每帧都需要提交。
        if (floatingPanelScrolling())
            return true;
        if (songContentTransition_ && !songContentTransition_->compositorLayer)
            return true;
        if (taskbarDynamicBackgroundAnimating() || backgroundWaveAnimating())
            return true;
        if (scroll_.animating() && !songLayerActive)
            return true;
        if (albumGlowAnimating())
            return true;
        // 高亮失效或播放补间未收敛时需要刷新。
        if (karaokeLine() && !karaoke_.settled() && !songLayerActive)
            return true;
        // 播放中的逐字推进和黑胶旋转每帧都在变
        if (media.playing && !songLayerActive &&
            (karaokeLine() || (clientAnimations_ && albumCoverVisible_ &&
                               albumCoverEffect_ == AlbumCoverEffect::Vinyl)))
            return true;
        if (coverEffectAnimating() && !songLayerActive)
            return true;
        // 进度背景随播放进度持续推进
        if (media.playing && progressBackgroundActive())
            return true;
        // 进度环推进满半个像素才重绘；暂停中的跳转同样经此刷新。
        if (!songLayerActive && albumCoverEffect_ == AlbumCoverEffect::Progress &&
            coverEffectRenderer_.progressRingOutdated(coverProgressFraction()))
            return true;
        // 频谱柱等静音衰减到阈值以下才算静止
        if (spectrumVisualsAnimating() || spectrumEffectsAnimating() || lyricEffectsAnimating())
            return true;
        if (interludeAnimating() && !songLayerActive)
            return true;
        if (resourceMonitoringEnabled() &&
            resourcePanel_.transientLabelsFading(monotonicNowMs(), clientAnimations_))
            return true;
        if (spectrumVisible_) {
            for (float v : spectrum_.bands())
                if (v > 0.01f)
                    return true;
        }
        return false;
    }

    void processPlacementProbe() {
        if (isDetachedView()) {
            const UpdateScope update(*this);
            updateDisplayRefresh();
            if (detectChanges())
                adjustPosition();
            return;
        }
        const bool probeWasReady = probeReady_;
        {
            const UpdateScope update(*this);
            updateDisplayRefresh();
            bool changed = detectChanges();
            if (pickProbeResult())
                changed = true;
            if (changed)
                adjustPosition();
        }
        if (!probeWasReady && probeReady_) {
            // 首次真实探测结果到达后再决定是否显示；否则创建期间可能先按
            // 空占用区显示一帧，随后被 UIA/窗口探测结果立即隐藏而产生闪烁。
            if (onPlacementStatusChanged_)
                onPlacementStatusChanged_(placementStatus_);
        }
        if (probeReady_)
            releaseVisibilitySuppression();
    }

    void onTimer() {
        if (displaySuspended_)
            return;
        const auto tickNow = monotonicNowMs();
        if (lastFrameTick_ != 0 && tickNow - lastFrameTick_ > std::max(64.0, timerMs_ * 3)) {
            // work 为上一帧 onTimer 耗时；render/present 为两次帧消息之间（含同步重绘）的累计耗时。
            runtime_log::writef(L"[ui][taskbar-frame-gap] elapsed=%llums interval=%.3fms thread=%lu "
                                L"work=%llums render=%llums present=%llums",
                                static_cast<unsigned long long>(tickNow - lastFrameTick_),
                                timerMs_, GetCurrentThreadId(),
                                static_cast<unsigned long long>(lastFrameWorkMs_),
                                static_cast<unsigned long long>(frameRenderMs_),
                                static_cast<unsigned long long>(framePresentMs_));
        }
        lastFrameTick_ = tickNow;
        frameRenderMs_ = 0;
        framePresentMs_ = 0;
        // 视图模式与悬浮胶囊方向等其余输入在可见期间按帧补查，只在变化时通知。
        publishOrientation();
        if (tick)
            tick();
        advancePlaybackClock();
        syncPausedContent();
        if (spectrumVisible_ && spectrumReader_)
            spectrum_.setBands(spectrumReader_());
        finishImmersiveSongContentTransitionIfNeeded();
        finishSongOverlayTransitionIfNeeded();
        // TrafficMonitor 可能在两次渲染之间调整自己的任务栏子窗口 Z 序；
        // 即使当前画面静止，也要及时把沉浸宿主恢复到最上层。
        ensureImmersiveZOrder();
        ensureFloatingFallbackZOrder();
        // 只有可见动画源跟随当前显示器刷新率（VSync 对齐）；静态跑马灯降到 ~30fps，
        // 完全静止降到 10Hz 低频巡检。状态事件（悬停、恢复播放、seek）走同步 render 路径。
        refreshFrameTimer();
        frameNowMs_ = monotonicNowMs();
        if (lyricColorTransition_.active()) {
            if (!allowLyricColorAnimation()) {
                lyricColorTransition_.snapToTarget();
                applyAnimatedLyricColor(true);
                refreshFrameTimer();
                requestFrame();
            } else {
                const auto step = lyricColorTransition_.advance(frameNowMs_);
                if (step.changed || step.finished) {
                    applyAnimatedLyricColor(step.finished);
                    if (step.finished)
                        refreshFrameTimer();
                    requestFrame();
                }
            }
        }
        updateSpectrumVisuals(frameNowMs_);
        advanceSpectrumWavePhase(frameNowMs_);
        updateSpectrumEffects(frameNowMs_);
        const bool lyricAnimating = lyricEffectsAnimating();
        if (lyricAnimating || lyricFxWasAnimating_)
            requestFrame();
        lyricFxWasAnimating_ = lyricAnimating;
        const bool interludeActive = currentInterludeState().active;
        if (interludeActive && interludeIndicatorStyle_ == InterludeIndicatorStyle::AudioPulse) {
            const bool allowAudio = isRenderMode(RenderMode::Normal) &&
                                    static_cast<bool>(spectrumReader_);
            if (allowAudio) {
                if (spectrumVisible_) {
                    interludeAudio_.update(spectrum_.bands(), frameNowMs_, media.playing, true);
                } else {
                    const auto bands = spectrumReader_();
                    interludeAudio_.update(bands, frameNowMs_, media.playing, true);
                }
            } else {
                interludeAudio_.update({}, frameNowMs_, media.playing, false);
            }
        } else if (interludeWasActive_) {
            interludeAudio_.reset();
        }
        if (interludeActive || interludeWasActive_)
            requestFrame();
        interludeWasActive_ = interludeActive;
        dockPet_.tick(frameNowMs_);
        albumGlow_.advance(albumGlowFlowing());
        updateVinylRotation();
        updateCoverEffectAnimation();
        if (refreshResourceSnapshot() ||
            (resourceMonitoringEnabled() &&
             resourcePanel_.tickTransientLabels(frameNowMs_, clientAnimations_)))
            requestFrame();
        // 任务栏位置/DPI/主题跟踪与避让探测结果拾取，按固定 250ms 节流，不随高刷屏倍增。
        if (lastSlowTickMs_ == 0 || frameNowMs_ - lastSlowTickMs_ >= kSlowTickIntervalMs) {
            lastSlowTickMs_ = frameNowMs_;
            processPlacementProbe();
        }
        updateScroll();
        refreshFrameTimer();
        if (!isAppBarView() && refreshImmersiveClockText())
            requestFrame();
        const bool statusCycleCallbackHandled = scroll_.consumeCompleted();
        if (statusCycleCallbackHandled) {
            if (onStatusTextCycleCompleted_)
                onStatusTextCycleCompleted_();
        }
        // 静止场景跳过整帧重绘：动画源全部停止且无脏状态时，画面保持上一帧内容
        if (!statusCycleCallbackHandled && needsFrameRender())
            requestFrameAndFlush();
    }

    void onPlacementTimer() {
        if (isStoppedMode() || !hwnd)
            return;
        processPlacementProbe();
    }

    void trackMouseLeave() {
        if (trackingLeave_)
            return;
        TRACKMOUSEEVENT tme{};
        tme.cbSize = sizeof(tme);
        tme.dwFlags = TME_LEAVE;
        tme.hwndTrack = hwnd;
        TrackMouseEvent(&tme);
        trackingLeave_ = true;
    }

    // WM_MOUSELEAVE 与悬浮胶囊光标轮询共用；按下或拖动期间保留悬停状态。
    void handleMouseLeave() {
        hoverTip_.hide();
        sourceWheelRemainder_ = 0;
        panelWheelRemainder_ = 0;
        floating_.setToolHover(-1);
        if (drag_.pressed() || drag_.dragging())
            return;
        cancelImmersiveYield();
        mouseOver_ = false;
        panelInfoHover_ = false;
        panelLyricHover_ = -1;
        resourceHovered_ = false;
        verticalResourceHovered_ = false;
        trackingLeave_ = false;
        volumeHover_ = false;
        progressHover_ = false;
        immersiveControlHover_ = -1;
        inlineControlHover_ = -1;
        volumePopup_.onAnchorLeave();
        progressPopup_.onAnchorLeave();
        resourceDetailPopup_.notifyAnchorHover(false);
        if (isFloatingView())
            resourceHoverPanel_.onAnchorLeave();
        mediaPopup.onAnchorLeave();
        syncPausedContent();
        // 统一卡片不在这里立即关闭：由轮询控制器根据光标是否移到卡片上决定保持或收起。
        requestFrameAndFlush();
    }

    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
        case WM_CREATE:
            // 普通创建保持不可见；若正在等待首次避让探测，定时器会由
            // createWindow() 启动，但仍禁止提交可见窗口。
            return 0;
        case kFrameMessage:
            frameScheduler_.acknowledge();
            if (timerRunning_) {
                const ULONGLONG workStart = monotonicNowMs();
                onTimer();
                lastFrameWorkMs_ = monotonicNowMs() - workStart;
            }
            // 投递消息先于输入消息取出：渲染耗时超过帧间隔时下一帧已在队列中，右键等输入
            // 会一直排在帧消息之后。此时有输入等待就让出这一帧，下一个节拍照常出帧。
            if (hwnd && HIWORD(GetQueueStatus(QS_INPUT)) != 0) {
                MSG queuedFrame{};
                if (PeekMessageW(&queuedFrame, hwnd, kFrameMessage, kFrameMessage,
                                 PM_REMOVE | PM_QS_POSTMESSAGE))
                    frameScheduler_.acknowledge();
            }
            return 0;
        case WM_TIMER:
            if (wp == kPlacementTimerId)
                onPlacementTimer();
            else if (wp == kTaskbarAttachTimerId)
                retryTaskbarAttach();
            else if (wp == kImmersiveYieldTimerId)
                onImmersiveYieldTimer();
            else if (wp == kImmersivePresenceTimerId)
                onImmersivePresenceTimer();
            else if (wp == kRepeatHintTimerId)
                onRepeatHintTimer();
            else if (wp == kFloatingPollTimerId)
                onFloatingPollTimer();
            else if (wp == kResourceDetailTimerId) {
                KillTimer(hwnd, kResourceDetailTimerId);
                if (resourceDetailPending_) {
                    resourceDetailPending_ = false;
                    const std::wstring preferredId = std::move(pendingResourceDetailId_);
                    pendingResourceDetailId_.clear();
                    const POINT anchorPoint = pendingResourceDetailPoint_;
                    openResourceDetail(pendingResourceDetail_, anchorPoint, preferredId);
                }
            } else if (wp == kPinnedCardTimerId) {
                updateUnifiedCards();
            } else if (wp == kPanelBrowseReturnTimerId)
                onPanelBrowseReturnTimer();
            return 0;
        case WM_DISPLAYCHANGE: {
            // 显示拓扑/分辨率变化（远程接入、虚拟屏开关等）是设备丢失的前置信号，
            // 记录下来便于和随后的 device lost / 重建日志对照。
            runtime_log::writef(
                L"[display] changed: %lux%lu %lubpp", static_cast<unsigned long>(LOWORD(lp)),
                static_cast<unsigned long>(HIWORD(lp)), static_cast<unsigned long>(wp));
            const HWND previousTaskbar = taskbar_;
            findTaskbar();
            updateDisplayRefresh();
            if (isAppBarView()) {
                if (appBar_.registered())
                    updateAppBarPosition();
            } else if (isFloatingView()) {
                adjustPosition();
            } else {
                if (!attachment_.embedded() && taskbar_ && taskbar_ != previousTaskbar) {
                    attachment_.reset();
                    if (!attachToTaskbar(hwnd))
                        scheduleTaskbarAttachRetry();
                    else
                        cancelTaskbarAttachRetry();
                }
                adjustPosition();
            }
            // 不等待歌词、频谱等下一次内容变化才发现客户区尺寸已改变。立即按新
            // 任务栏几何重算安全区，并让 renderer.bind() 在下一帧同步交换链尺寸。
            requestInvalidation(toMask(RenderInvalidation::Layout) |
                                toMask(RenderInvalidation::Geometry));
            hasSampledBackdrop_ = false;
            sampleUnderlyingBackdrop(true);
            requestFrameAndFlush();
            return 0;
        }
        case WM_SIZE:
            hoverTip_.hide();
            if (wp != SIZE_MINIMIZED) {
                // SetWindowPos/Explorer/AppBar 都可能直接改变客户区；显式唤醒一帧，
                // 避免 DXGI_SCALING_STRETCH 暂时拉伸旧帧直到下一句歌词出现。
                requestInvalidation(RenderInvalidation::Geometry);
                requestFrame();
            }
            if (volumeHover_ && !isExpandedView() && !isVerticalTaskbar() &&
                pinnedInlineControlsConfigured() && !pinnedInlineControlsLayout().visible[4]) {
                volumeHover_ = false;
                volumePopup_.hide();
            }
            if (progressHover_ && !isExpandedView() && !isVerticalTaskbar() &&
                pinnedInlineControlsConfigured() &&
                !pinnedInlineControlsLayout().visible[kInlineProgressControl]) {
                hideProgressPopup();
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_SHOWWINDOW:
            if (!wp) {
                hoverTip_.hide();
                resetPanelBrowseState(false);
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_DPICHANGED:
            hoverTip_.hide();
            if (isFloatingView()) {
                // 位置与尺寸始终按目标显示器重新计算，不采用系统建议的矩形。
                syncDetachedDpi();
                if (rendering_ || floatingIslandAnimating()) {
                    requestInvalidation(RenderInvalidation::Layout);
                    requestFrame();
                    return 0;
                }
                adjustPosition();
                requestFrameAndFlush();
                return 0;
            }
            if (isAppBarView() && appBar_.registered()) {
                // 同样以目标显示器 DPI 为准；注册定位期间移屏触发的本消息不会改变 DPI，
                // 由 updateAppBarPosition 自身的重入守卫跳过重复定位。
                updateAppBarPosition();
                requestFrameAndFlush();
                return 0;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_ACTIVATE:
            if (appBar_.registered()) {
                APPBARDATA data{};
                data.cbSize = sizeof(data);
                data.hWnd = hwnd;
                data.lParam = LOWORD(wp) != WA_INACTIVE;
                SHAppBarMessage(ABM_ACTIVATE, &data);
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_WINDOWPOSCHANGED:
            if (appBar_.registered()) {
                APPBARDATA data{};
                data.cbSize = sizeof(data);
                data.hWnd = hwnd;
                SHAppBarMessage(ABM_WINDOWPOSCHANGED, &data);
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_ERASEBKGND:
            return 1;
        case WM_NCHITTEST:
            // 整个窗口区域都视为客户区，让透明背景也能接收鼠标消息
            return HTCLIENT;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT && drag_.dragging()) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
                return TRUE;
            }
            if (LOWORD(lp) == HTCLIENT) {
                POINT point{};
                GetCursorPos(&point);
                ScreenToClient(hwnd, &point);
                const float x = static_cast<float>(point.x);
                const float y = static_cast<float>(point.y);
                if (isFloatingView() && hitFloatingTool(x, y) >= 0) {
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                    return TRUE;
                }
                if (isFloatingPanel() && !floating_.locked() && !panelInfoHover_ &&
                    hitPanelLyricLine(x, y) >= 0) {
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                    return TRUE;
                }
                const int control = isExpandedView() ? hitImmersiveControl(x, y)
                                                     : hitInlineControl(x, y);
                if (hitAlbumCover(x, y) || control == kInlineSourceControl) {
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                    return TRUE;
                }
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_MOUSEMOVE: {
            // 悬浮窗口快捷按钮；锁定时窗口只在按钮区可命中，其余悬停逻辑全部跳过。
            if (isFloatingView() && !drag_.pressed()) {
                const float toolX = static_cast<float>(GET_X_LPARAM(lp));
                const float toolY = static_cast<float>(GET_Y_LPARAM(lp));
                const int tool = hitFloatingTool(toolX, toolY);
                if (floating_.setToolHover(tool))
                    requestFrameAndFlush();
                if (floating_.locked() || tool >= 0) {
                    RECT coverBounds{};
                    if (tool >= 0)
                        hoverTip_.mouseMove(hwnd, floatingToolClientRect(tool), wp, lp,
                                            floating_.toolLabel(tool));
                    else if (floating_.locked() && pressedCoverSource_.empty() &&
                             hitAlbumCover(toolX, toolY, &coverBounds))
                        hoverTip_.mouseMove(hwnd, coverBounds, wp, lp, L"点击打开当前音乐播放器");
                    else
                        hoverTip_.hide();
                    if (!floating_.locked()) {
                        const bool wasOver = mouseOver_;
                        mouseOver_ = true;
                        inlineControlHover_ = -1;
                        const bool panelHoverChanged = panelLyricHover_ >= 0;
                        panelLyricHover_ = -1;
                        if (volumeHover_) {
                            volumeHover_ = false;
                            volumePopup_.onAnchorLeave();
                        }
                        if (progressHover_) {
                            progressHover_ = false;
                            progressPopup_.onAnchorLeave();
                        }
                        mediaPopup.onAnchorLeave();
                        // 歌词面板头部歌曲信息区与快捷按钮相邻，快速移入按钮时同样要恢复歌曲信息。
                        const bool infoHoverChanged = updatePanelInfoHover(toolX, toolY);
                        if (!wasOver || infoHoverChanged || panelHoverChanged)
                            requestFrameAndFlush();
                    }
                    trackMouseLeave();
                    return 0;
                }
            }
            RECT coverBounds{};
            const bool coverHovered = !drag_.pressed() && pressedCoverSource_.empty() &&
                hitAlbumCover(static_cast<float>(GET_X_LPARAM(lp)),
                              static_cast<float>(GET_Y_LPARAM(lp)), &coverBounds);
            if (coverHovered)
                hoverTip_.mouseMove(hwnd, coverBounds, wp, lp, L"点击打开当前音乐播放器");
            POINT cursor{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ClientToScreen(hwnd, &cursor);
            if (drag_.pressed()) {
                const int thresholdX = std::max(GetSystemMetrics(SM_CXDRAG),
                                                (int)std::lround(kLyricDragThresholdDip * scale()));
                const int thresholdY = std::max(GetSystemMetrics(SM_CYDRAG),
                                                (int)std::lround(kLyricDragThresholdDip * scale()));
                if (drag_.move(cursor, thresholdX, thresholdY))
                    beginLyricDrag();
                if (drag_.dragging() && isFloatingView())
                    moveFloatingDrag();
                else if (drag_.dragging() && updateDragPreviewPlacement())
                    requestFrameAndFlush();
                return 0;
            }
            const float mouseX = static_cast<float>(GET_X_LPARAM(lp));
            const float mouseY = static_cast<float>(GET_Y_LPARAM(lp));
            const bool inPinnedControls = pointInPinnedControlsZone(mouseX, mouseY);
            const bool wasOverResource = resourceHovered_;
            const bool wasOverVerticalResource = verticalResourceHovered_;
            resourceHovered_ = pointInResourceArea(mouseX, mouseY);
            verticalResourceHovered_ = isVerticalTaskbar() && resourceHovered_;
            const bool triggeredResourceLabels =
                !wasOverResource && resourceHovered_ && resourcePanel_.visibility().hideLabels();
            if (triggeredResourceLabels)
                resourcePanel_.triggerTransientLabels(monotonicNowMs());
            resourceDetailPopup_.notifyAnchorHover(resourceHovered_);
            bool wasOver = mouseOver_;
            mouseOver_ = true;
            if (isFloatingView()) {
                if (mediaPopupEnabledForScene()) {
                    if (mediaPopupBlockedAt(mouseX, mouseY))
                        mediaPopup.onAnchorLeave();
                    else
                        mediaPopup.onAnchorEnter();
                }
            } else {
                // 统一居中卡片浮层：悬停任务栏任意位置都由同一控制器驱动三张卡片。
                notePointerOverHost();
            }
            if (!wasOver || wasOverVerticalResource != verticalResourceHovered_ ||
                triggeredResourceLabels)
                requestFrameAndFlush();
            trackMouseLeave();
            const int immersiveHover = isExpandedView() ? hitImmersiveControl(mouseX, mouseY) : -1;
            if (immersiveHover != immersiveControlHover_) {
                immersiveControlHover_ = immersiveHover;
                requestFrameAndFlush();
            }
            if (viewMode_ == TaskbarViewMode::Immersive)
                updateImmersiveYield(immersiveYieldExemptAt(mouseX, mouseY));
            const bool panelInfoChanged = updatePanelInfoHover(mouseX, mouseY);
            const bool panelLyricChanged = updatePanelLyricHover(mouseX, mouseY);
            if (panelInfoChanged || panelLyricChanged)
                requestFrameAndFlush();
            // 内嵌控件的音量按钮：悬停弹出音量滑块浮窗
            const int inlineHover = hitInlineControl(mouseX, mouseY);
            if (!coverHovered) {
                if ((isExpandedView() ? immersiveHover : inlineHover) == kInlineSourceControl) {
                    RECT bounds{};
                    GetClientRect(hwnd, &bounds);
                    hoverTip_.mouseMove(hwnd, bounds, wp, lp, L"切换到下一个播放来源");
                } else {
                    hoverTip_.hide();
                }
            }
            const bool volHover = (isExpandedView() ? immersiveHover : inlineHover) ==
                                  kImmersiveControlVolume;
            const bool progHover = isExpandedView() ? (immersiveHover == kImmersiveControlProgress)
                                                    : (inlineHover == kInlineProgressControl);
            if (inlineHover != inlineControlHover_) {
                inlineControlHover_ = inlineHover;
                requestFrameAndFlush();
            }
            if (volHover != volumeHover_) {
                volumeHover_ = volHover;
                if (!volHover)
                    volumePopup_.onAnchorLeave();
            }
            if (progHover != progressHover_) {
                progressHover_ = progHover;
                if (!progHover)
                    progressPopup_.onAnchorLeave();
            }
            if (volHover && volumeControlAvailable() && immersiveYieldAllowedState()) {
                if (inPinnedControls)
                    mediaPopup.hideImmediate();
                hideProgressPopup();
                volumePopup_.onAnchorEnter();
                volumePopup_.showNear(volumeButtonScreenRect(), isVerticalTaskbar(),
                                      verticalPopupOnRight());
            }
            if (progHover && inlineProgressAvailable() && immersiveYieldAllowedState()) {
                if (inPinnedControls)
                    mediaPopup.hideImmediate();
                volumeHover_ = false;
                volumePopup_.onAnchorLeave();
                volumePopup_.hide();
                syncProgressPopup();
                progressPopup_.onAnchorEnter();
                progressPopup_.showNear(progressButtonScreenRect(), isVerticalTaskbar(),
                                        verticalPopupOnRight());
            }
            syncPausedContent();
            return 0;
        }
        case WM_MOUSELEAVE:
            handleMouseLeave();
            return 0;
        case WM_MOUSEWHEEL: {
            if (isFloatingView() && floating_.locked())
                return 0;
            // 滚轮消息使用屏幕坐标；音量/进度图标上滚动直接微调
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &pt);
            const int delta = GET_WHEEL_DELTA_WPARAM(wp);
            const bool volumeHit = hitVolumeButton(static_cast<float>(pt.x),
                                                    static_cast<float>(pt.y));
            if (appVolume_.available && onAppVolume && volumeHit) {
                sourceWheelRemainder_ = 0;
                const int steps = delta / WHEEL_DELTA;
                if (steps != 0) {
                    const auto request = AppVolumeRequest::create(
                        std::clamp(appVolume_.percent + steps * 2, 0, 100));
                    appVolume_.percent = request.percent;
                    appVolume_.muted = false;
                    appVolume_.requestRevision = request.revision;
                    volumePopup_.setVolume(appVolume_);
                    mediaPopup.setAppVolume(appVolume_);
                    requestFrameAndFlush();
                    onAppVolume(request);
                }
                return 0;
            }
            if (inlineProgressAvailable() && onControl &&
                hitProgressButton(static_cast<float>(pt.x), static_cast<float>(pt.y))) {
                sourceWheelRemainder_ = 0;
                const int steps = delta / WHEEL_DELTA;
                if (steps != 0) {
                    syncProgressPopup();
                    progressPopup_.seekBy(static_cast<int64_t>(steps) * 5000);
                }
                return 0;
            }
            if (hitDockResourceArea(static_cast<float>(pt.x), static_cast<float>(pt.y))) {
                const int steps = delta / WHEEL_DELTA;
                if (steps != 0)
                    advanceDockResourcePage(steps);
                return 0;
            }
            if (panelLyricBrowseAvailable() &&
                hitFloatingTool(static_cast<float>(pt.x), static_cast<float>(pt.y)) < 0) {
                float xDip = 0.0f;
                float yDip = 0.0f;
                clientPointToLogicalDip(static_cast<float>(pt.x), static_cast<float>(pt.y), xDip,
                                        yDip);
                const auto panel = floatingPanelContentLayout();
                if (xDip >= 0.0f && yDip >= 0.0f && xDip <= panel.width && yDip <= panel.height) {
                    const int total = panelWheelRemainder_ + delta;
                    panelWheelRemainder_ = total % WHEEL_DELTA;
                    const int notches = total / WHEEL_DELTA;
                    if (notches != 0) {
                        const ULONGLONG now = monotonicNowMs();
                        const bool animate = clientAnimations_ && !isMinimalMode();
                        if (panelScroll_.scrollBy(-notches, static_cast<int>(lines.size()), now,
                                                  animate)) {
                            panelScrollFinalRendered_ = !panelScroll_.animating(now);
                            schedulePanelBrowseTimer(
                                taskbar_detail::LyricPanelScroll::kBrowseReturnMs);
                            refreshFrameTimer();
                            requestFrameAndFlush();
                        }
                    }
                    return 0;
                }
            }
            panelWheelRemainder_ = 0;
            if (hitSourceWheelArea(static_cast<float>(pt.x), static_cast<float>(pt.y))) {
                const int total = sourceWheelRemainder_ + delta;
                sourceWheelRemainder_ = total % WHEEL_DELTA;
                const int steps = total / WHEEL_DELTA;
                const auto action =
                    steps > 0 ? MediaControl::PreviousSource : MediaControl::NextSource;
                for (int i = 0; i < std::abs(steps); ++i)
                    onControl(action, media.sessionGeneration, 0);
            } else {
                sourceWheelRemainder_ = 0;
            }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            hoverTip_.hide();
            cancelPendingResourceDetail();
            {
                const float px = static_cast<float>(GET_X_LPARAM(lp));
                const float py = static_cast<float>(GET_Y_LPARAM(lp));
                if (resourceDetailPopup_.isVisible() && !resourceDetailPopup_.isPinned() &&
                    !resourceMetricAt(px, py).has_value())
                    resourceDetailPopup_.close();
            }
            if (isFloatingView()) {
                const int tool = hitFloatingTool(static_cast<float>(GET_X_LPARAM(lp)),
                                                 static_cast<float>(GET_Y_LPARAM(lp)));
                floating_.setToolPressed(tool);
                if (tool >= 0 || floating_.locked()) {
                    if (tool >= 0) {
                        SetCapture(hwnd);
                        requestFrameAndFlush();
                    } else if (hitAlbumCover(static_cast<float>(GET_X_LPARAM(lp)),
                                             static_cast<float>(GET_Y_LPARAM(lp)))) {
                        // 锁定后封面仍可点击：只记录按下，松开时确认仍在封面上才打开播放器。
                        pressedCoverSource_ = media.sourceAppUserModelId;
                        SetCapture(hwnd);
                    }
                    return 0;
                }
            }
            pressedControlSessionGeneration_ = media.sessionGeneration;
            pressedCoverSource_ =
                hitAlbumCover(static_cast<float>(GET_X_LPARAM(lp)),
                              static_cast<float>(GET_Y_LPARAM(lp)))
                    ? media.sourceAppUserModelId : std::wstring{};
            // 点击与拖动从同一次按下并行识别：未越过系统拖动阈值仍按原按钮/卡片
            // 点击处理，越过阈值后才取消点击并进入位置拖拽。
            if (isExpandedView()) {
                immersiveControlPressed_ = hitImmersiveControl(
                    static_cast<float>(GET_X_LPARAM(lp)), static_cast<float>(GET_Y_LPARAM(lp)));
                if (immersiveControlPressed_ >= 0 || !pressedCoverSource_.empty()) {
                    if (viewMode_ == TaskbarViewMode::Immersive)
                        cancelImmersiveHide();
                    SetCapture(hwnd);
                }
                requestFrameAndFlush();
                return 0;
            }
            POINT pressPoint{};
            GetCursorPos(&pressPoint);
            {
                const float pressX = static_cast<float>(GET_X_LPARAM(lp));
                const float pressY = static_cast<float>(GET_Y_LPARAM(lp));
                const int pressedControl = hitInlineControl(pressX, pressY);
                inlineSourcePressed_ = pressedControl == kInlineSourceControl;
                panelLyricPressed_ = (pressedCoverSource_.empty() && pressedControl < 0)
                                         ? hitPanelLyricLine(pressX, pressY)
                                         : -1;
                panelLyricPressedRevision_ =
                    panelLyricPressed_ >= 0 ? panelLyricsRevision_ : 0;
                // 与松开时展开卡片的条件一致：点击展开、有可展开的卡片，且没有按在
                // 封面、控件、常驻控件区、歌词行或收起的灵动岛上。
                pressOpensCard_ = floatingCardTrigger_ == MediaPopupTrigger::Click &&
                                  mediaPopupEnabledForScene() && !floatingIslandShrunk() &&
                                  pressedCoverSource_.empty() && pressedControl < 0 &&
                                  panelLyricPressed_ < 0 &&
                                  !pointInPinnedControlsZone(pressX, pressY);
            }
            drag_.press(pressPoint, -1);
            SetCapture(hwnd);
            if (mouseOver_)
                requestFrameAndFlush();
            return 0;
        }
        case WM_LBUTTONUP: {
            if (isFloatingView() && (floating_.toolPressed() >= 0 || floating_.locked())) {
                const int pressedTool = floating_.consumeToolPressed();
                const auto pressedCover = std::exchange(pressedCoverSource_, std::wstring{});
                if (GetCapture() == hwnd)
                    ReleaseCapture();
                const float upX = static_cast<float>(GET_X_LPARAM(lp));
                const float upY = static_cast<float>(GET_Y_LPARAM(lp));
                if (pressedTool >= 0 &&
                    hitFloatingTool(upX, upY) == pressedTool)
                    activateFloatingTool(pressedTool);
                else if (!pressedCover.empty() && pressedCover == media.sourceAppUserModelId &&
                         hitAlbumCover(upX, upY))
                    onSourceOpen(pressedCover);
                requestFrameAndFlush();
                return 0;
            }
            const auto pressedControlSession = std::exchange(pressedControlSessionGeneration_, 0);
            const bool sourceControlPressed = std::exchange(inlineSourcePressed_, false);
            const auto pressedSource = std::exchange(pressedCoverSource_, std::wstring{});
            const int pressedPanelLine = std::exchange(panelLyricPressed_, -1);
            const uint64_t pressedPanelRev = std::exchange(panelLyricPressedRevision_, 0);
            // 双击资源监视区启动指定应用。必须放在视图分支之前：内嵌模式的按下总会
            // 进入拖动手势（hadPress 恒为真），而 Dock/AppBar 在展开分支会提前返回。
            const float releaseX = static_cast<float>(GET_X_LPARAM(lp));
            const float releaseY = static_cast<float>(GET_Y_LPARAM(lp));
            if (!drag_.dragging()) {
                const auto metric = resourceMetricAt(releaseX, releaseY);
                if (tryLaunchResourceAppOnDoubleClick(releaseX, releaseY)) {
                    cancelPendingResourceDetail();
                    if (drag_.pressed())
                        finishLyricDrag(false);
                    if (GetCapture() == hwnd)
                        ReleaseCapture();
                    requestFrameAndFlush();
                    return 0;
                }
                if (metric) {
                    POINT clickPoint{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                    ClientToScreen(hwnd, &clickPoint);
                    if (resourceLaunchEnabled_ && !resourceLaunchApp_.empty()) {
                        // 双击启动开启时延迟一个系统双击间隔判定：未形成双击才打开详情。
                        cancelPendingResourceDetail();
                        pendingResourceDetail_ = metric->metric;
                        pendingResourceDetailId_ = metric->detailId;
                        pendingResourceDetailPoint_ = clickPoint;
                        resourceDetailPending_ = true;
                        SetTimer(hwnd, kResourceDetailTimerId, GetDoubleClickTime(), nullptr);
                    } else {
                        openResourceDetail(metric->metric, clickPoint, metric->detailId);
                    }
                    if (drag_.pressed())
                        finishLyricDrag(false);
                    if (GetCapture() == hwnd)
                        ReleaseCapture();
                    requestFrameAndFlush();
                    return 0;
                }
            }
            if (isExpandedView()) {
                const int pressed = immersiveControlPressed_;
                const int released = hitImmersiveControl(static_cast<float>(GET_X_LPARAM(lp)),
                                                         static_cast<float>(GET_Y_LPARAM(lp)));
                immersiveControlPressed_ = -1;
                if (GetCapture() == hwnd)
                    ReleaseCapture();
                // 沉浸层可能在一次任务栏点击的按下与松开之间出现。只有本窗口
                // 确实收到同一控件的按下事件，才把随后到达的松开解释为点击。
                if (!pressedSource.empty() && pressedSource == media.sourceAppUserModelId &&
                    hitAlbumCover(static_cast<float>(GET_X_LPARAM(lp)),
                                  static_cast<float>(GET_Y_LPARAM(lp))))
                    onSourceOpen(pressedSource);
                else if (pressed >= 0 && pressed == released &&
                         (pressed > kImmersiveControlRepeat ||
                          pressedControlSession == media.sessionGeneration))
                    activateImmersiveControl(pressed);
                requestFrameAndFlush();
                return 0;
            }
            const bool hadPress = drag_.pressed() || drag_.dragging();
            const bool wasDragging = drag_.dragging();
            if (hadPress)
                finishLyricDrag(true);
            if (wasDragging)
                return 0;
            if (pressedPanelLine >= 0) {
                RECT client{};
                POINT releasePoint{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                GetClientRect(hwnd, &client);
                const float mx = static_cast<float>(releasePoint.x);
                const float my = static_cast<float>(releasePoint.y);
                if (hadPress && PtInRect(&client, releasePoint) && panelLyricSeekAvailable() &&
                    pressedControlSession == media.sessionGeneration &&
                    pressedPanelRev == panelLyricsRevision_ &&
                    pressedPanelLine == hitPanelLyricLine(mx, my) &&
                    static_cast<size_t>(pressedPanelLine) < lines.size()) {
                    const int64_t rawMs = lines[static_cast<size_t>(pressedPanelLine)].ms;
                    const int64_t targetMs = std::clamp<int64_t>(rawMs, 0, media.durationMs);
                    const ULONGLONG now = monotonicNowMs();
                    const bool animate = clientAnimations_ && !isMinimalMode();
                    const bool pending = panelScroll_.beginSeekPending(
                        pressedPanelLine, displayLyricLine(), static_cast<int>(lines.size()), now,
                        animate);
                    panelScrollFinalRendered_ = !panelScroll_.animating(now);
                    if (pending)
                        schedulePanelBrowseTimer(
                            taskbar_detail::LyricPanelScroll::kSeekPendingTimeoutMs);
                    else
                        cancelPanelBrowseTimer();
                    refreshFrameTimer();
                    onControl(MediaControl::Seek, pressedControlSession, targetMs);
                }
                requestFrameAndFlush();
                if (panelLyricSeekAvailable() && PtInRect(&client, releasePoint) &&
                    hitPanelLyricLine(mx, my) >= 0)
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return 0;
            }
            if (hadPress) {
                RECT client{};
                POINT releasePoint{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                GetClientRect(hwnd, &client);
                if (!PtInRect(&client, releasePoint))
                    return 0;
            }
            float mx = static_cast<float>(GET_X_LPARAM(lp));
            float my = static_cast<float>(GET_Y_LPARAM(lp));
            if (!pressedSource.empty()) {
                if (hadPress && pressedSource == media.sourceAppUserModelId && hitAlbumCover(mx, my))
                    onSourceOpen(pressedSource);
                return 0;
            }
            // 从封面外按下再移入，不把松开误认为封面点击或卡片点击。
            if (hitAlbumCover(mx, my))
                return 0;
            const int btn = hitInlineControl(mx, my);
            if (sourceControlPressed || btn == kInlineSourceControl) {
                if (sourceControlPressed && hadPress && btn == kInlineSourceControl && onControl)
                    onControl(MediaControl::NextSource, media.sessionGeneration, 0);
                return 0;
            }
            if (btn >= 0 && btn <= kImmersiveControlRepeat &&
                (!hadPress || pressedControlSession != media.sessionGeneration))
                return 0;
            // 循环按钮点击后先记下期望模式，等回读结果出来再显示提示词。
            if (btn == static_cast<int>(MediaControl::Repeat))
                armRepeatHint(SmtcSnapshot::nextPlayMode(media.repeatMode));
            if (btn == kInlineProgressControl) {
                if (inlineProgressAvailable()) {
                    if (pointInPinnedControlsZone(mx, my))
                        mediaPopup.hideImmediate();
                    volumeHover_ = false;
                    volumePopup_.onAnchorLeave();
                    volumePopup_.hide();
                    syncProgressPopup();
                    trackMouseLeave();
                    progressHover_ = true;
                    progressPopup_.onAnchorEnter();
                    progressPopup_.showNear(progressButtonScreenRect(), isVerticalTaskbar(),
                                            verticalPopupOnRight());
                }
                return 0;
            }
            if (btn == kImmersiveControlVolume) {
                if (volumeControlAvailable()) {
                    if (pointInPinnedControlsZone(mx, my))
                        mediaPopup.hideImmediate();
                    hideProgressPopup();
                    trackMouseLeave();
                    volumeHover_ = true;
                    volumePopup_.onAnchorEnter();
                    volumePopup_.showNear(volumeButtonScreenRect(), isVerticalTaskbar(),
                                          verticalPopupOnRight());
                }
                return 0;
            }
            if (btn >= 0 && btn != kImmersiveControlVolume && onControl)
                onControl(static_cast<MediaControl>(btn), media.sessionGeneration, 0);
            // 卡片的当前页面自己判断是否为点击展开；这样无播放时的每日一言卡片
            // 可以独立于媒体控件样式使用点击展开。
            else if (!pointInPinnedControlsZone(mx, my) && !hitVolumeButton(mx, my) &&
                     !hitProgressButton(mx, my) && !pointInResourceArea(mx, my) &&
                     !isMinimalMode() && !isExpandedView() && !floatingIslandShrunk())
                mediaPopup.onAnchorClick();
            return 0;
        }
        case WM_CAPTURECHANGED:
            pressedCoverSource_.clear();
            inlineSourcePressed_ = false;
            pressOpensCard_ = false;
            immersiveControlPressed_ = -1;
            panelLyricPressed_ = -1;
            panelLyricPressedRevision_ = 0;
            floating_.setToolPressed(-1);
            if (drag_.pressed() || drag_.dragging())
                finishLyricDrag(false);
            return 0;
        case WM_CANCELMODE: {
            hoverTip_.hide();
            inlineSourcePressed_ = false;
            panelLyricPressed_ = -1;
            panelLyricPressedRevision_ = 0;
            if (floating_.consumeToolPressed() >= 0 && GetCapture() == hwnd)
                ReleaseCapture();
            const bool hadCoverPress = !pressedCoverSource_.empty();
            pressedCoverSource_.clear();
            const bool hadImmersivePress = immersiveControlPressed_ >= 0;
            immersiveControlPressed_ = -1;
            if ((hadImmersivePress || hadCoverPress) && GetCapture() == hwnd)
                ReleaseCapture();
            if (drag_.pressed() || drag_.dragging())
                finishLyricDrag(false);
            return 0;
        }
        case WM_CONTEXTMENU: {
            if (!contextMenuEnabled_ || !onContextMenu)
                return 0;

            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (pt.x == -1 && pt.y == -1) {
                RECT rc{};
                GetWindowRect(hwnd, &rc);
                pt = POINT{(rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2};
            }

            openTaskbarMenu(pt);
            return 0;
        }
        case kAppBarCallbackMessage:
            if (!appBar_.registered())
                return 0;
            switch (wp) {
            case ABN_POSCHANGED:
                updateAppBarPosition();
                break;
            case ABN_FULLSCREENAPP:
                appBar_.setFullscreen(lp != FALSE);
                runtime_log::writef(L"[dock] fullscreen %s; z-order=%s",
                                    appBar_.fullscreen() ? L"opened" : L"closed",
                                    appBar_.fullscreen() ? L"bottom" : L"topmost");
                updateAppBarZOrder();
                break;
            case ABN_STATECHANGE:
                updateAppBarZOrder();
                break;
            case ABN_WINDOWARRANGE:
                if (lp)
                    ShowWindow(hwnd, SW_HIDE);
                else if (shouldShowWindow())
                    ShowWindow(hwnd, SW_SHOWNA);
                break;
            default:
                break;
            }
            return 0;
        case WM_QUERYENDSESSION:
            return TRUE;
        case WM_ENDSESSION:
            if (wp) {
                if (onClose_)
                    onClose_();
            }
            return 0;
        case WM_CLOSE:
            if (onClose_)
                onClose_();
            return 0;
        case WM_DESTROY:
            hoverTip_.reset();
            pressedCoverSource_.clear();
            runtime_log::writef(L"[taskbar] WM_DESTROY (visible=%d)", isWindowVisible() ? 1 : 0);
            resetImmersivePresence();
            dockBackdrop_.reset();
            renderState_.setWindowPhase(RenderState::WindowPhase::Hidden);
            unregisterAppBar();
            KillTimer(hwnd, kTaskbarAttachTimerId);
            KillTimer(hwnd, kFloatingPollTimerId);
            KillTimer(hwnd, kPanelBrowseReturnTimerId);
            clearPanelLyricPointerState();
            panelRenderedRows_.clear();
            floating_.resetRuntime();
            attachment_.reset();
            floatingZOrderCooldownUntilMs_ = 0;
            stopFrameTimer();
            stopPlacementTimer();
            stopProbe();
            stopResourceMonitoring();
            dragAnchors_.clear();
            drag_.end();
            cancelPendingResourceDetail();
            resourceDetailPopup_.destroy();
            resourceHoverPanel_.destroy();
            volumePopup_.destroy();
            progressPopup_.destroy();
            petBubble_.destroy();
            mediaPopup.destroy();
            releaseAll();
            hwnd = nullptr;
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
        }
    }

    static LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        Impl* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            self = static_cast<Impl*>(cs->lpCreateParams);
            self->hwnd = h;
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<Impl*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        }
        if (self) {
            // 跨线程 SendMessage 等待期间允许重入派发器。即使重入任务释放了
            // 宿主，当前窗口调用栈也必须保有 Impl，直至本次消息处理结束。
            const auto lifetime = self->weak_from_this().lock();
            if (!lifetime)
                return DefWindowProcW(h, msg, wp, lp);
            if (msg == WM_NCDESTROY) {
                SetWindowLongPtrW(h, GWLP_USERDATA, 0);
                if (self->hwnd == h)
                    self->hwnd = nullptr;
                return DefWindowProcW(h, msg, wp, lp);
            }
            if (self->destroying_ && msg != WM_DESTROY)
                return DefWindowProcW(h, msg, wp, lp);
            return self->handle(msg, wp, lp);
        }
        return DefWindowProcW(h, msg, wp, lp);
    }
};

void TaskbarHost::applyAppearance(const TaskbarAppearance& appearance) {
    thread_->invoke([=, this]() mutable {
        impl_->applyAppearance(appearance);
    });
}

TaskbarHost::TaskbarHost()
    : callbacks_(std::make_unique<UiDispatcher>()),
      thread_(std::make_unique<UiThread>(L"taskbar")) {
    thread_->invoke([this] {
        impl_ = std::make_shared<Impl>();
        runtime_log::writef(L"[ui][thread] role=taskbar thread=%lu", GetCurrentThreadId());
    });
}

TaskbarHost::~TaskbarHost() {
    callbacks_->close();
    thread_->invoke([this] {
        impl_->destroying_ = true;
        impl_->stopProbe();
        if (impl_->hwnd)
            DestroyWindow(impl_->hwnd);
        impl_.reset();
    });
}

bool TaskbarHost::create(HINSTANCE inst) {
    return create(inst, L"", TaskbarViewMode::Embedded);
}

bool TaskbarHost::create(HINSTANCE inst, const std::wstring& monitorDeviceName,
                         TaskbarViewMode initialViewMode) {
    return thread_->invoke([=, this]() mutable {
        const bool created = impl_->createWindow(inst, monitorDeviceName, initialViewMode);
        monitorDeviceName_ = impl_->targetMonitorDeviceName_;
        if (created)
            impl_->publishDiagnosticsSnapshot();
        return created;
    });
}

HWND TaskbarHost::hwnd() const {
    return thread_->invoke([=, this]() mutable {
        return impl_ ? impl_->hwnd : nullptr;
    });
}

void TaskbarHost::setTickCallback(std::function<void()> cb) {
    cb = callbacks_->onceCallback(std::move(cb));
    thread_->invoke([=, this]() mutable {
        impl_->tick = std::move(cb);
    });
}

void TaskbarHost::setCloseCallback(std::function<void()> cb) {
    cb = callbacks_->callback(std::move(cb));
    thread_->invoke([this, cb = std::move(cb)]() mutable { impl_->onClose_ = std::move(cb); });
}

void TaskbarHost::setOrientationChangedCallback(std::function<void()> cb) {
    cb = callbacks_->onceCallback(std::move(cb));
    thread_->invoke([this, cb = std::move(cb)]() mutable {
        impl_->onOrientationChanged_ = std::move(cb);
    });
}

void TaskbarHost::applyPresentationFrame(const PresentationFrame& frame) {
    // 完整帧作为单个任务异步提交：与播放补丁同一队列按顺序执行，主线程不等待宿主排版与绘制。
    thread_->post([pending = frame, weak = std::weak_ptr<Impl>(impl_)]() mutable {
        if (const auto impl = weak.lock()) {
            impl->advanceFrameToNow(pending);
            impl->applyPresentationFrame(pending);
        }
    });
}

void TaskbarHost::applyPlaybackPatch(const PlaybackPatch& patch) {
    thread_->post([patch, weak = std::weak_ptr<Impl>(impl_)] {
        if (const auto impl = weak.lock())
            impl->acceptPlaybackPatch(patch);
    });
}

void TaskbarHost::applySpectrumPatch(const SpectrumPatch& patch) {
    thread_->invoke([=, this]() mutable {
        impl_->applySpectrumPatch(patch);
    });
}

void TaskbarHost::setControlCallback(std::function<void(MediaControl, uint64_t, int64_t)> cb) {
    cb = callbacks_->callback(std::move(cb));
    thread_->invoke([=, this]() mutable {
        impl_->onControl = cb;
        impl_->mediaPopup.setControlCallback(std::move(cb));
    });
}

void TaskbarHost::setImmersiveExitCallback(std::function<void()> cb) {
    cb = callbacks_->callback(std::move(cb));
    thread_->invoke([=, this]() mutable {
        impl_->onImmersiveExit = std::move(cb);
    });
}

void TaskbarHost::setAppVolume(const AppVolumeState& state) {
    thread_->invoke([=, this]() mutable {
        if (state.available && state.requestRevision < impl_->appVolume_.requestRevision)
            return;
        const bool changed = state.available != impl_->appVolume_.available ||
                             state.percent != impl_->appVolume_.percent ||
                             state.muted != impl_->appVolume_.muted;
        impl_->appVolume_ = state;
        impl_->volumePopup_.setVolume(state);
        impl_->mediaPopup.setAppVolume(state);
        if (!impl_->volumeControlAvailable())
            impl_->volumePopup_.hide();
        if (changed) {
            impl_->requestFrame();
            impl_->flushRenderRequest();
        }
    });
}

void TaskbarHost::setAudioMixer(const AudioMixerState& state) {
    thread_->invoke([=, this]() mutable {
        const bool wasAvailable = impl_->volumeControlAvailable();
        impl_->audioMixer_ = state;
        impl_->volumePopup_.setMixer(state);
        impl_->mediaPopup.setAudioMixer(state);
        const bool available = impl_->volumeControlAvailable();
        if (!available)
            impl_->volumePopup_.hide();
        if (available != wasAvailable) {
            impl_->requestFrame();
            impl_->flushRenderRequest();
        }
    });
}

void TaskbarHost::setOtherAppVolumeCallback(std::function<void(OtherAppVolumeRequest)> cb) {
    if (cb) {
        // 主线程回调只保留一个待处理任务；每个应用只保留最新的请求。
        struct PendingVolumes {
            std::mutex mutex;
            std::vector<OtherAppVolumeRequest> requests;
        };
        auto pending = std::make_shared<PendingVolumes>();
        auto dispatch = callbacks_->onceCallback([pending, function = std::move(cb)] {
            std::vector<OtherAppVolumeRequest> requests;
            {
                std::lock_guard<std::mutex> lock(pending->mutex);
                requests.swap(pending->requests);
            }
            for (auto& request : requests)
                function(std::move(request));
        });
        cb = [pending, dispatch = std::move(dispatch)](OtherAppVolumeRequest request) {
            {
                std::lock_guard<std::mutex> lock(pending->mutex);
                auto existing = std::find_if(
                    pending->requests.begin(), pending->requests.end(),
                    [&](const OtherAppVolumeRequest& item) { return item.key == request.key; });
                if (existing == pending->requests.end())
                    pending->requests.push_back(std::move(request));
                else if (request.revision > existing->revision)
                    *existing = std::move(request);
            }
            dispatch();
        };
    }
    thread_->invoke([=, this]() mutable {
        impl_->volumePopup_.setOtherCallback(cb);
        impl_->mediaPopup.setOtherAppVolumeCallback(std::move(cb));
    });
}

void TaskbarHost::setAppVolumeCallback(std::function<void(AppVolumeRequest)> cb) {
    if (cb) {
        struct PendingVolume {
            std::mutex mutex;
            std::optional<AppVolumeRequest> request;
        };
        auto pending = std::make_shared<PendingVolume>();
        auto dispatch = callbacks_->onceCallback([pending, function = std::move(cb)] {
            std::optional<AppVolumeRequest> request;
            {
                std::lock_guard<std::mutex> lock(pending->mutex);
                request = std::exchange(pending->request, std::nullopt);
            }
            if (request)
                function(*request);
        });
        cb = [pending, dispatch = std::move(dispatch)](AppVolumeRequest request) {
            {
                std::lock_guard<std::mutex> lock(pending->mutex);
                if (!pending->request || request.revision > pending->request->revision)
                    pending->request = request;
            }
            dispatch();
        };
    }
    thread_->invoke([=, this]() mutable {
        impl_->onAppVolume = cb;
        impl_->volumePopup_.setCallback(cb);
        impl_->mediaPopup.setAppVolumeCallback(std::move(cb));
    });
}

void TaskbarHost::setSourceOpenCallback(std::function<void(const std::wstring&)> cb) {
    cb = callbacks_->callback(std::move(cb));
    thread_->invoke([=, this]() mutable {
        impl_->onSourceOpen = cb;
        impl_->mediaPopup.setSourceOpenCallback(std::move(cb));
    });
}

void TaskbarHost::setIdleAppOpenCallback(std::function<void(const std::wstring&)> cb) {
    cb = callbacks_->callback(std::move(cb));
    thread_->invoke([=, this]() mutable {
        impl_->onIdleAppOpen = cb;
        impl_->mediaPopup.setIdleAppOpenCallback(std::move(cb));
    });
}

void TaskbarHost::setIdleTaskOpenCallback(std::function<void(const IdleTaskInfo&)> cb) {
    cb = callbacks_->callback(std::move(cb));
    thread_->invoke([=, this]() mutable {
        impl_->mediaPopup.setIdleTaskOpenCallback(std::move(cb));
    });
}

void TaskbarHost::setIdleTaskCompleteCallback(std::function<void(const IdleTaskInfo&)> cb) {
    cb = callbacks_->callback(std::move(cb));
    thread_->invoke([=, this]() mutable {
        impl_->mediaPopup.setIdleTaskCompleteCallback(std::move(cb));
    });
}

void TaskbarHost::setMediaPopupOpenedCallback(std::function<void()> cb) {
    cb = callbacks_->callback(std::move(cb));
    thread_->invoke([=, this]() mutable {
        impl_->mediaPopup.setPanelOpenedCallback(std::move(cb));
    });
}

void TaskbarHost::setElevatedRestartCallback(std::function<void()> cb) {
    cb = callbacks_->callback(std::move(cb));
    thread_->invoke([=, this]() mutable {
        impl_->onElevatedRestart = std::move(cb);
    });
}

void TaskbarHost::setContextMenuCallback(std::function<void(TaskbarContextMenuRequest)> cb) {
    cb = callbacks_->callback(std::move(cb));
    thread_->invoke([=, this]() mutable {
        impl_->onContextMenu = std::move(cb);
    });
}

void TaskbarHost::setImmersiveMenuCallback(std::function<void(POINT)> cb) {
    cb = callbacks_->callback(std::move(cb));
    thread_->invoke([=, this]() mutable {
        impl_->onImmersiveMenu = std::move(cb);
    });
}

void TaskbarHost::setDockQuickAppsCallback(std::function<void(POINT)> cb) {
    cb = callbacks_->callback(std::move(cb));
    thread_->invoke([=, this]() mutable {
        impl_->onDockQuickApps = std::move(cb);
    });
}

void TaskbarHost::setResourceHardwareCatalogCallback(
    std::function<void(const ResourceHardwareCatalog&)> cb) {
    cb = callbacks_->callback(std::move(cb));
    thread_->invoke([=, this]() mutable {
        impl_->onResourceHardwareCatalog = std::move(cb);
    });
}

void TaskbarHost::setAnchorChangedCallback(std::function<void(TaskbarAnchorSpec)> cb) {
    cb = callbacks_->callback(std::move(cb));
    thread_->invoke([=, this]() mutable {
        impl_->onAnchorChanged_ = std::move(cb);
    });
}

void TaskbarHost::setAnchorOptionsChangedCallback(
    std::function<void(std::vector<TaskbarAnchorOption>)> cb) {
    cb = callbacks_->callback(std::move(cb));
    thread_->invoke([=, this]() mutable {
        impl_->onAnchorOptionsChanged_ = std::move(cb);
    });
}

void TaskbarHost::setFloatingLayoutChangedCallback(std::function<void(FloatingLayout)> cb) {
    cb = callbacks_->callback(std::move(cb));
    thread_->invoke([=, this]() mutable {
        impl_->onFloatingLayoutChanged_ = std::move(cb);
    });
}

void TaskbarHost::setFloatingToolCallback(std::function<void(FloatingToolAction)> cb) {
    cb = callbacks_->callback(std::move(cb));
    thread_->invoke([=, this]() mutable {
        impl_->onFloatingTool_ = std::move(cb);
    });
}

void TaskbarHost::setStatusTextCycleCompletedCallback(std::function<void()> cb) {
    cb = callbacks_->callback(std::move(cb));
    thread_->invoke([=, this]() mutable {
        impl_->onStatusTextCycleCompleted_ = std::move(cb);
    });
}

void TaskbarHost::setPlacementStatusCallback(std::function<void(TaskbarPlacementStatus)> cb) {
    cb = callbacks_->callback(std::move(cb));
    thread_->invoke([=, this]() mutable {
        impl_->onPlacementStatusChanged_ = std::move(cb);
    });
}

void TaskbarHost::setAllowOverlap(bool on) {
    thread_->invoke([=, this]() mutable {
        impl_->allowOverlap_ = on;
        if (impl_->reconcileWindowVisibility() && impl_->isWindowVisible())
            impl_->requestFrameAndFlush();
    });
}

void TaskbarHost::setVisibilitySuppressed(bool on) {
    thread_->invoke([=, this]() mutable {
        impl_->setVisibilitySuppressed(on);
    });
}

TaskbarPlacementStatus TaskbarHost::refreshPlacement() {
    return thread_->invoke([=, this]() mutable {
        return impl_->refreshPlacement();
    });
}

TaskbarPlacementStatus TaskbarHost::placementStatus() const {
    return thread_->invoke([=, this]() mutable {
        return impl_->placementStatus_;
    });
}

TaskbarPlacementStatus TaskbarHost::spectrumPlacementStatus() const {
    return thread_->invoke([=, this]() mutable {
        return impl_->spectrumPlacementStatus();
    });
}

bool TaskbarHost::isDisplayed() const {
    return thread_->invoke([=, this]() mutable {
        return impl_ && impl_->isWindowVisible() && impl_->hwnd && IsWindowVisible(impl_->hwnd);
    });
}

std::vector<LyricLine> TaskbarHost::lyrics() const {
    return thread_->invoke([=, this]() mutable {
        return impl_->sourceLines_;
    });
}

void TaskbarHost::show() {
    thread_->invoke([=, this]() mutable {
        impl_->show();
    });
}

void TaskbarHost::hide() {
    thread_->invoke([=, this]() mutable {
        impl_->hide();
    });
}

bool TaskbarHost::isTaskbar() const { return true; }

bool TaskbarHost::isVerticalTaskbar() const {
    return thread_->invoke([=, this]() mutable {
        return impl_ && impl_->isVerticalTaskbar();
    });
}

bool TaskbarHost::isVerticalSystemTaskbar() const {
    return thread_->invoke([=, this]() mutable {
        return impl_ && impl_->isVerticalSystemTaskbar();
    });
}

bool TaskbarHost::isCompactTaskbar() const {
    return thread_->invoke([=, this]() mutable {
        return impl_ && impl_->compactTaskbarHeight_ > 0.0f;
    });
}

std::wstring TaskbarHost::monitorDeviceName() const {
    // 目标显示器在创建时确定，此后不变：主线程直接读取创建时记录的值，不再逐次等待宿主线程。
    if (!monitorDeviceName_.empty())
        return monitorDeviceName_;
    monitorDeviceName_ = thread_->invoke([=, this]() mutable {
        return impl_ ? impl_->targetMonitorDeviceName_ : std::wstring{};
    });
    return monitorDeviceName_;
}

TaskbarHostDiagnostics TaskbarHost::diagnosticsSnapshot() const {
    if (!impl_)
        return {};
    std::lock_guard<std::mutex> lock(impl_->diagMutex_);
    return impl_->diagSnapshot_;
}

int TaskbarHost::currentLine() const {
    return thread_->invoke([=, this]() mutable {
        return impl_->currentLine;
    });
}

std::wstring TaskbarHost::statusText() const {
    return thread_->invoke([=, this]() mutable {
        return impl_->statusText;
    });
}

void TaskbarHost::changeFont(float delta) {
    thread_->invoke([=, this]() mutable {
        impl_->changeFont(delta);
    });
}

LyricFontSizeContext TaskbarHost::fontSizeContext() const {
    return thread_->invoke([=, this]() mutable {
        return impl_->fontSizeContext();
    });
}

void TaskbarHost::setResourceLaunchTarget(bool enabled, const std::wstring& appPath) {
    thread_->invoke([=, this]() mutable {
        impl_->setResourceLaunchTarget(enabled, appPath);
    });
}

void TaskbarHost::setEmbeddedWidthPolicy(bool autoWidth, int maxWidthDip) {
    thread_->invoke([=, this]() mutable {
        impl_->setEmbeddedWidthPolicy(autoWidth, maxWidthDip);
    });
}

void TaskbarHost::setFont(const std::wstring& family, float size, LyricFontStyle style,
                          int weight) {
    thread_->invoke([=, this]() mutable {
        impl_->setFont(family, size, style, weight);
    });
}

void TaskbarHost::refreshTheme() {
    thread_->invoke([=, this]() mutable {
        impl_->refreshTheme();
    });
}

void TaskbarHost::setRenderMode(RenderMode mode) {
    thread_->invoke([=, this]() mutable {
        impl_->setRenderMode(mode);
        impl_->publishDiagnosticsSnapshot();
    });
}

void TaskbarHost::setDisplaySuspended(bool suspended) {
    thread_->post([suspended, weak = std::weak_ptr<Impl>(impl_)] {
        if (const auto impl = weak.lock())
            impl->setDisplaySuspended(suspended);
    });
}

void TaskbarHost::setPowerSaving(bool enabled) {
    thread_->post([enabled, weak = std::weak_ptr<Impl>(impl_)] {
        if (const auto impl = weak.lock())
            impl->setPowerSaving(enabled);
    });
}

void TaskbarHost::resetRenderDevice() {
    thread_->invoke([this] { impl_->resetRenderDevice(); });
}

void TaskbarHost::setSpectrumVisible(bool on) {
    thread_->invoke([=, this]() mutable {
        impl_->setSpectrumVisible(on);
    });
}

void TaskbarHost::setSpectrumReader(std::function<std::array<float, kSpectrumBands>()> reader) {
    thread_->invoke([this, reader = std::move(reader)]() mutable {
        impl_->spectrumReader_ = std::move(reader);
    });
}

void TaskbarHost::setViewMode(TaskbarViewMode mode) {
    thread_->invoke([=, this]() mutable {
        impl_->setViewMode(mode);
        impl_->publishDiagnosticsSnapshot();
    });
}

void TaskbarHost::setAppBarEdge(AppBarEdge edge) {
    thread_->invoke([=, this]() mutable {
        impl_->setAppBarEdge(edge);
    });
}

bool TaskbarHost::backgroundBlurAvailable() const {
    return thread_->invoke([=, this]() mutable {
        return impl_->backgroundBlurAvailable();
    });
}

void TaskbarHost::setAnchor(TaskbarAnchorSpec anchor) {
    thread_->invoke([=, this]() mutable {
        impl_->setAnchor(anchor);
    });
}

void TaskbarHost::onTaskbarCreated() {
    thread_->invoke([=, this]() mutable {
        impl_->onTaskbarCreated();
    });
}
