#include "media_popup.h"
#include "ui/font_sizes.h"
#include "ui/popup_placement.h"
#include "ui/media_popup/backdrop_controller.h"
#include "ui/mica_texture.h"
#include "ui/media_popup/visibility.h"
#include "ui/media_popup/transitions.h"
#include "ui/media_popup/page_layout.h"
#include "ui/media_popup/page_painter.h"
#include "ui/media_popup/volume_panel.h"
#include "ui/media_popup/lyric_panel.h"
#include "ui/taskbar/frame_scheduler.h"
#include "ui/card_material.h"
#include "ui/card_timing.h"
#include "ui/taskbar/marquee.h"

#include "graphics/color_contrast.h"
#include "graphics/pixel_luminance.h"
#include "graphics/album_glow.h"
#include "util/dominant_color.h"

#include "fluent_theme.h"
#include "fluent_dialog_surface.h"
#include "graphics/composition_renderer.h"
#include "media_control_icons.h"
#include "platform_icon.h"
#include "song_transition.h"
#include "logging/runtime_logger.h"
#include "logging/ui_timing.h"

#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <gdiplus.h>
#include <objbase.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <source_location>
#include <string>
#include <utility>
#include <vector>

using namespace media_popup_detail;
using media_popup_paint::sourceLabel;

namespace {
constexpr wchar_t kWndClassName[] = L"QQMusicLyricMediaPopup";
constexpr UINT_PTR kShowTimer = 1;
constexpr UINT_PTR kHideTimer = 2;
constexpr UINT_PTR kCloseTimer = 3;
constexpr UINT_PTR kEnterTimer = 5;
constexpr UINT_PTR kIdleQuickExpandTimer = 7;
constexpr UINT_PTR kCategoryTimer = 8;
constexpr UINT_PTR kCopyFeedbackTimer = 9;
constexpr UINT_PTR kIdleSmoothScrollTimer = 10;
constexpr UINT_PTR kSongOverlayTimer = 12;
constexpr UINT_PTR kVolumePanelTimer = 13;
constexpr UINT_PTR kLyricPanelTimer = 14;
constexpr UINT_PTR kLyricFollowTimer = 16;
constexpr UINT_PTR kBackdropTimer = 15;
constexpr UINT kBackdropRefreshMs = 200;
constexpr UINT_PTR kDeviceIdleTimer = 17;
// 歌词面板与音量面板滚动的帧消息：由高精度定时器按显示器刷新率投递，只在滚动动画期间运行。
// 媒体卡片统一帧消息：由 FrameScheduler（Win11 合成器时钟 / 高精度等待定时器）投递，
// 承载面板滚动、音量滑块过渡、长文本跑马灯与动态凝光，只在至少一个动画活跃时运行。
constexpr UINT kPanelScrollFrameMessage = WM_APP + 1;
constexpr UINT kShowDelayMs = 100;
constexpr UINT kHideDelayMs = 180;
constexpr UINT kOpenAnimationMs = 180;
constexpr UINT kCloseAnimationMs = 140;
constexpr UINT kDeviceIdleMs = 5000;
constexpr UINT kCopyFeedbackMs = 900;
constexpr float kSongTransitionTravelDip = 24.0f;
constexpr float kCategoryTransitionMs = 240.0f;
// 页面互切保留方向感，但不把稀疏的卡片内容整体推到可视区外；主要变化由
// 内容透明度完成，避免用户在过渡中只看到空白背景。
constexpr float kCategoryTransitionTravelDip = 24.0f;
constexpr float kInnerContentTransitionMs = 220.0f;
constexpr float kIdleQuickExpandMs = 200.0f;
// 根卡片位移由 DirectComposition 按显示器刷新率执行；只有长文本内容需要
// 重绘，30fps 已足够平滑，也避免与任务栏歌词的高频提交长期争用 UI 线程。
constexpr UINT kScrollTimerMs = 32;
// 页面滑动转场只有 240ms，按 32ms 驱动只有 7-8 帧，肉眼明显卡顿；
// 转场期间改用 16ms（60fps 级别），由 updateScrollTimer 按驱动目的切换间隔。
constexpr UINT kTransitionFrameMs = 16;
// 音量滑块展开/收起过渡时长
constexpr float kVolumeSliderMs = 140.0f;
// 音量面板打开/关闭：媒体内容与面板由 DComp 合成层交叉淡入淡出，面板伴随少量纵向位移
constexpr float kVolumePanelMs = 180.0f;
constexpr float kVolumePanelTravelDip = 8.0f;
// 音量面板其他应用列表的滚轮平滑滚动时长
constexpr float kVolumePanelScrollMs = 220.0f;
// 歌词面板：当前行变化时列表平滑滚动；手动滚动后停留 3 秒再回到当前行。
constexpr float kLyricScrollMs = 260.0f;
constexpr UINT kLyricFollowResumeMs = 3000;
constexpr float kAlbumTintAlpha = 0.08f;


bool contains(const D2D1_RECT_F& rect, float x, float y) {
    return x >= rect.left && x <= rect.right && y >= rect.top && y <= rect.bottom;
}

D2D1_COLOR_F colorFromRef(COLORREF color, float alpha) {
    return D2D1::ColorF(GetRValue(color) / 255.0f, GetGValue(color) / 255.0f,
                        GetBValue(color) / 255.0f, alpha);
}

} // namespace

struct MediaPopup::Impl {
    using PopupPage = media_popup_detail::Page;

    HINSTANCE inst = nullptr;
    HWND hwnd = nullptr;
    HWND anchor = nullptr;
    UINT dpi = 96;

    bool enabled = false;
    bool available = false;
    bool idleMode = false;
    bool playbackScene = false;
    bool inlineControls = false;
    bool idlePanelManual = false;
    bool triggerOnHover = true;
    bool anchorHover = false;
    bool popupHover = false;
    PopupVisibility visibility;
    std::atomic<bool> onScreen{false}; // visibility 的跨线程只读结果，随显示与隐藏同步写入
    bool deferredRender = false;
    int presentationUpdateDepth = 0;
    bool presentationUpdatePending = false;
    bool placedAbove = true;
    // 横向任务栏按上下弹出；侧边任务栏按宿主左右弹出。
    bool sideAnchored = false;
    bool popupOnRightOfAnchor = false;
    // 统一卡片从宿主以光标锚点打开时启用：以光标为中心定位（卡片显示期间固定不变）。
    bool hasUnifiedAnchorPoint = false;
    POINT unifiedAnchorPoint{};
    bool themeDirty = true;
    MediaPopupBackground backgroundMode = MediaPopupBackground::Solid;
    bool captureExcluded = false; // 材质背景模式下窗口已排除出抓屏
    bool backdropTimerRunning = false;
    UINT backdropTimerInterval = 0;
    int renderMode = 0;
    COLORREF floatingCardBackgroundColor = RGB(255, 255, 255);
    bool floatingCardBackgroundColorCustomized = false;
    bool followAlbumBackground = false;
    bool autoTextContrast = true;
    bool materialNeedsApply = true;
    media_popup_detail::MediaPopupBackdrop backdrop;
    graphics::AlbumGlowPainter albumGlow;
    card_style::MicaTexture micaTexture;
    bool albumGlowStatic = false;
    bool albumGlowTimerRunning = false;
    bool coverDirty = true;
    bool sourceIconDirty = true;
    bool textDirty = true;
    bool scrollTimerRunning = false;
    bool scrollTimerHighFreq = false; // 内部内容过渡期或跑马灯运动期高刷，停顿期低频巡检
    bool scrollAnyMoving = false;
    bool clientAnimations = true;
    bool songTransitionEnabled = true;
    SongTransitionStyle songTransitionStyle = SongTransitionStyle::Slide;
    bool songTransitionPending = false;
    bool songRootAnimationInstalled = false;
    // 淡化、擦除、封面翻转：旧卡片表面作为覆盖层，到时由 kSongOverlayTimer 撤除。
    // 封面翻转期间主表面不画封面，由覆盖层的入场翻转层承载新封面。
    struct SongOverlay {
        bool installed = false;
        bool hideCover = false;
    };
    std::optional<SongOverlay> songOverlay;
    media_popup_detail::LayerTransition categoryTransition;
    media_popup_detail::PageSnapshot categorySnapshot;
    media_popup_detail::LayerTransition quickExpandTransition;
    // 音量面板打开/关闭：媒体内容层与面板层交叉淡入淡出，主表面在转场期间保持不变。
    media_popup_detail::LayerTransition volumePanelTransition;
    // 只用于卡片高度变化后的鼠标连续性判断，不扩大可见范围。
    bool categoryHoverEnvelopeActive = false;
    RECT categoryHoverEnvelope{};
    media_popup_detail::IdleContentTransition idleContentTransition;
    media_popup_detail::QuickExpansion quickExpansion;
    int cardScreenX = 0;
    int cardScreenY = 0;
    int cardWidthPx = 0;
    int cardHeightPx = 0;
    int cardOffsetXPx = 0;
    int cardOffsetYPx = 0;
    float cardOriginDip = 0.0f;
    float animationTravelPx = 0.0f;
    ULONGLONG closeStartedMs = 0;
    D2D1_POINT_2F closeOffset{};

    int hoverButton = -1;
    int pressedButton = -1;
    uint64_t pressedControlSessionGeneration = 0;
    bool pressedSource = false;
    std::wstring pressedSourceAppUserModelId;
    bool hoverPageArrow = false;
    bool pressedPageArrow = false;
    bool hoverCopy = false;
    bool pressedCopy = false;
    bool copySucceeded = false;
    std::function<void(MediaControl, uint64_t, int64_t)> onControl;
    std::function<void(const std::wstring&)> onSourceOpen;
    std::function<void(const std::wstring&)> onIdleAppOpen;
    std::function<void(const IdleTaskInfo&)> onIdleTaskOpen;
    std::function<void(const IdleTaskInfo&)> onIdleTaskComplete;
    std::function<void()> onPanelOpened;
    // 宿主主动切换卡片时置位：退场期间即使光标仍在旧卡片上也不反向恢复，直接完成隐藏。
    bool suppressCloseReopen = false;

    // 应用音量控件：图标+数值固定在右上角；点击图标从图标处向左过渡展开卡内滑块
    AppVolumeState volume;
    bool volumeSliderOn = false;       // 展开目标状态
    float volumeSliderT = 0.0f;        // 当前展开进度 0-1（过渡动画）
    bool volumeSliderOpening = false;  // 过渡方向
    bool volumeSliderAnimating = false;
    uint64_t volumeSliderTickMs = 0;
    bool volumeDragging = false;
    bool hoverVolume = false;
    bool pressedVolume = false;
    std::function<void(AppVolumeRequest)> onAppVolume;
    D2D1_RECT_F volumeIconRect{};
    D2D1_RECT_F volumeSliderRect{}; // 滑块轨道矩形（目标值；命中测试自行外扩余量）
    // 音量面板：开启「音量控制显示其他应用」时点击音量图标打开，替代卡内滑块。
    AppVolumeList otherVolumes;
    std::function<void(OtherAppVolumeRequest)> onOtherAppVolume;
    bool volumePanelOn = false;   // 打开目标状态
    bool volumePanelFromLyricPanel = false; // 本次打开由歌词面板切入，仅供转场旧层绘制
    float volumePanelScroll = 0.0f;
    float volumePanelScrollFrom = 0.0f;
    float volumePanelScrollTo = 0.0f;
    uint64_t volumePanelScrollStartMs = 0; // runtime_log::uiTimeMs；0 表示没有进行中的滚动动画
    int volumePanelDrag = kVolumeRowNone; // 拖动中的行（与 volumeDragging 同时置位）
    std::vector<Microsoft::WRL::ComPtr<ID2D1Bitmap>> volumePanelIcons;
    std::vector<std::shared_ptr<const std::vector<uint8_t>>> volumePanelIconSources;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtVolumeName;
    Microsoft::WRL::ComPtr<IDWriteInlineObject> volumeNameTrimmingSign;
    // 歌词面板：开启「媒体卡片歌词面板」时由控制行左侧按钮打开，只属于媒体页，隐藏即收起。
    bool lyricPanelEnabled = false;
    bool lyricPanelOn = false; // 打开目标状态
    media_popup_detail::LayerTransition lyricPanelTransition;
    std::shared_ptr<const std::vector<MediaPopupLyricLine>> lyricLines;
    std::wstring lyricPlaceholder = L"暂无歌词";
    int currentLyricLine = -1;
    float lyricScroll = 0.0f;
    float lyricScrollFrom = 0.0f;
    float lyricScrollTo = 0.0f;
    uint64_t lyricScrollStartMs = 0; // runtime_log::uiTimeMs；0 表示没有进行中的滚动动画
    // 歌词面板与音量面板互斥显示，共用同一个滚动帧调度器。
    taskbar_detail::FrameScheduler panelScrollFrames;
    bool panelScrollFramesRunning = false;
    double panelScrollFrameMs = 0.0; // 帧间隔缓存；显示器或 DPI 变化后清零重新读取
    bool lyricManualScroll = false;   // 手动滚动后暂停跟随，kLyricFollowTimer 到期恢复
    int hoverLyricLine = -1;
    int pressedLyricLine = -1;
    bool hoverLyricButton = false;
    bool pressedLyricButton = false;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtLyric;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtLyricCurrent;
    Microsoft::WRL::ComPtr<IDWriteInlineObject> lyricTrimmingSign;
    Microsoft::WRL::ComPtr<IDWriteInlineObject> lyricCurrentTrimmingSign;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> brushLyricEdgeFade;
    media_popup_paint::LyricIconGeometry lyricIcon;
    D2D1_RECT_F pageArrowRect{};     // 屏幕客户区坐标，供完整按钮区域命中
    D2D1_RECT_F copyRect{};          // 屏幕客户区坐标，供每日一言复制按钮命中
    OverlayMediaInfo media;
    IdlePresentation idle;
    int64_t positionMs = 0;
    // 层转场期间挂起的播放进度（-1 表示无）：转场快照冻结后进度不再直接
    // 更新 positionMs，收尾交接完成后再应用，避免交接瞬间时间文本跳变。
    int64_t deferredPositionMs = -1;
    float idleScrollOffset = 0.0f;
    float idleScrollMax = 0.0f;
    IdleQuickTab idleQuickTab = IdleQuickTab::QuickStart;
    int hoverIdleApp = -1;
    int pressedIdleApp = -1;
    int hoverIdleTask = -1;
    int hoverIdleTaskCheckbox = -1;
    int pressedIdleTask = -1;
    int pressedIdleTaskCheckbox = -1;
    int hoverIdleQuickTab = -1;
    int pressedIdleQuickTab = -1;
    bool hoverIdleQuickExpand = false;
    bool pressedIdleQuickExpand = false;
    bool idleScrollDragging = false;
    float idleScrollDragOffset = 0.0f;
    D2D1_RECT_F idleListRect{};
    D2D1_RECT_F idleScrollTrackRect{};
    D2D1_RECT_F idleScrollThumbRect{};
    D2D1_RECT_F idleQuickExpandRect{};
    D2D1_RECT_F idleQuickTabRects[2]{};
    bool idleTextDirty = true;
    bool idleIconsDirty = true;
    std::vector<Microsoft::WRL::ComPtr<ID2D1Bitmap>> idleIconBitmaps;

    // 媒体卡片在动态凝光等高频整面重绘场景下启用固定原点离屏暂存位图，
    // 避免 IDCompositionSurface 图集偏移每帧变化引起非整数 DPI 下的文字抖动。
    CompositionRenderer renderer{false, true};
    fluent::CompositedScrollView idleScrollView;
    struct PendingIdleScrollSync {
        enum class Action { None, Hide, Show } action = Action::None;
        float widthDip = 0.0f;
    };
    PendingIdleScrollSync pendingIdleScrollSync_;
    uint64_t deviceGeneration = 0;
    ULONGLONG deviceReleaseAt = 0;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushBackground;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushStroke;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushText;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushSecondary;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushDisabled;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushProgressTrack;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushControl;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushControlHover;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushControlPressed;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushIdleCell;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushIdleCellHover;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushAccent;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushAccentHover;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushTextOnAccent;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushTaskPriorityHigh;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushTaskPriorityMedium;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushTaskPriorityLow;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushTaskPriorityNone;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> brushTextEdgeFadeStart;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> brushTextEdgeFadeEnd;

    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtSource;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtTimeRight;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtTitle;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtArtist;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtIcon;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtIdleHeader;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtIdleQuote;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtIdleSource;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtIdleApp;
    Microsoft::WRL::ComPtr<IDWriteInlineObject> idleAppTrimmingSign;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> titleLayout;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> artistLayout;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> idleQuoteLayout;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> idleQuoteSourceLayout;
    float idleQuoteWidth = 0.0f;
    float idleQuoteHeight = 0.0f;
    float idleQuoteSourceWidth = 0.0f;
    float idleQuoteSourceHeight = 0.0f;
    float titleWidth = 0.0f;
    float titleHeight = 0.0f;
    float artistWidth = 0.0f;
    float artistHeight = 0.0f;
    taskbar_detail::MarqueeState titleScroll;
    taskbar_detail::MarqueeState artistScroll;
    taskbar_detail::MarqueeState idleQuoteScroll;
    taskbar_detail::MarqueeState idleQuoteSourceScroll;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> idleTaskTitleLayout;
    float idleTaskTitleWidth = 0.0f;
    float idleTaskTitleHeight = 0.0f;
    taskbar_detail::MarqueeState idleTaskTitleScroll;
    std::wstring idleTaskTitleId;
    std::wstring idleTaskTitleText;
    bool idleTaskScrollPrimed = false;
    ULONGLONG scrollTickMs = 0;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> coverBmp;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> sourceIconBmp;
    std::wstring sourceIconLoadedFor;
    Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> coverClip;
    Microsoft::WRL::ComPtr<ID2D1Layer> coverLayer;
    media_control::Geometry controlGeometry;
    MediaPageLayout mediaLayout_{};

    media_popup_paint::PagePaintContext pagePaintContext() {
        return {renderer.dwrite(),
                {hasBackdropTextContrastForPage(PopupPage::Media),
                 hasBackdropTextContrastForPage(PopupPage::Idle)},
                {materialBackgroundActiveForPage(PopupPage::Media),
                 materialBackgroundActiveForPage(PopupPage::Idle)},
                {cardFillForPage(PopupPage::Media), cardFillForPage(PopupPage::Idle)},
                {idleIconBitmaps,
                 brushStroke.Get(),
                 brushText.Get(),
                 brushSecondary.Get(),
                 brushDisabled.Get(),
                 brushProgressTrack.Get(),
                 brushControl.Get(),
                 brushControlHover.Get(),
                 brushControlPressed.Get(),
                 brushIdleCell.Get(),
                 brushIdleCellHover.Get(),
                 brushAccent.Get(),
                 brushAccentHover.Get(),
                 brushTextOnAccent.Get(),
                 brushTaskPriorityHigh.Get(),
                 brushTaskPriorityMedium.Get(),
                 brushTaskPriorityLow.Get(),
                 brushTaskPriorityNone.Get(),
                 brushTextEdgeFadeStart.Get(),
                 brushTextEdgeFadeEnd.Get(),
                 fmtSource.Get(),
                 fmtTimeRight.Get(),
                 fmtTitle.Get(),
                 fmtArtist.Get(),
                 fmtIcon.Get(),
                 fmtIdleHeader.Get(),
                 fmtIdleQuote.Get(),
                 fmtIdleSource.Get(),
                 fmtIdleApp.Get(),
                 titleLayout.Get(),
                 artistLayout.Get(),
                 idleQuoteLayout.Get(),
                 idleQuoteSourceLayout.Get(),
                 coverBmp.Get(),
                 sourceIconBmp.Get(),
                 sourceIconLoadedFor,
                 coverClip.Get(),
                 coverLayer.Get(),
                 controlGeometry},
                {categorySnapshot, media, positionMs, titleWidth, titleHeight, artistWidth,
                 artistHeight, titleScroll.offset(), titleScroll.dualCopy(), artistScroll.offset(),
                 artistScroll.dualCopy()},
                {quickExpansion, idle, idleScrollOffset, idleScrollMax, idleQuickTab,
                 idleQuoteWidth, idleQuoteHeight, idleQuoteSourceWidth, idleQuoteSourceHeight,
                 idleQuoteScroll.offset(), idleQuoteScroll.dualCopy(),
                 idleQuoteSourceScroll.offset(), idleQuoteSourceScroll.dualCopy(),
                 idleTaskTitleLayout.Get(), idleTaskTitleWidth, idleTaskTitleHeight,
                 idleTaskTitleScroll.offset(), idleTaskTitleScroll.dualCopy()},
                {hoverButton, pressedButton, hoverCopy, pressedCopy, copySucceeded, hoverIdleApp,
                 pressedIdleApp,
                 hoverIdleTask, hoverIdleTaskCheckbox, pressedIdleTask, pressedIdleTaskCheckbox,
                 hoverIdleQuickTab, pressedIdleQuickTab, hoverIdleQuickExpand,
                 pressedIdleQuickExpand},
                {cardOriginDip, copyRect, idleListRect, idleScrollTrackRect, idleScrollThumbRect,
                 idleQuickExpandRect, idleQuickTabRects, mediaLayout_},
                {available, playbackScene, idlePanelManual, categoryTransition,
                 songOverlay && songOverlay->hideCover}};
    }

    PopupPage currentPage() const {
        return idleMode ? PopupPage::Idle : PopupPage::Media;
    }

    bool opensOnHover() const {
        return triggerOnHover;
    }

    bool idlePageAllowed() const {
        return available && idle.hasContent();
    }

    static int categoryDirection(PopupPage from, PopupPage to) {
        // 媒体卡片进入组合面板时，新面板从右侧进入；返回媒体卡片时反向。
        return from == PopupPage::Media && to == PopupPage::Idle ? 1 : -1;
    }

    float popupContentHeightDip() const {
        if (!idleMode || playbackScene)
            return kPopupHeightDip;
        return IdlePageLayout::contentHeight(
            idle, media_popup_paint::idleUnitHeight(idle, true, idle, idleQuoteLayout.Get(),
                                                    idleQuoteHeight));
    }

    float popupContentWidthDip() const {
        if (!idleMode || playbackScene)
            return kPopupWidthDip;
        return IdlePageLayout::contentWidth(idle, idleQuoteWidth, idleQuoteSourceWidth);
    }

    float cardWidthDip() const {
        return cardWidthPx > 0 ? dip(cardWidthPx) : popupContentWidthDip();
    }

    float idleQuoteAreaWidth() const {
        // 复制按钮已经移到标题行，与返回按钮并排；正文可以使用完整宽度，
        // 文本滚动区域必须与实际绘制区域保持一致。
        return std::max(1.0f, cardWidthDip() - 40.0f);
    }

    float idleContentTransitionProgress() const {
        return idleContentTransition.progress(GetTickCount64(), kInnerContentTransitionMs);
    }

    // 空闲页（每日一言 + 快速打开）的纵向布局量测：活页绘制、转场快照和
    // 快速展开层转场共用同一份几何，保证三条路径的端点完全一致。
    using IdleLayout = media_popup_detail::IdleLayout;
    IdlePageLayout idlePageLayout(const IdlePresentation& content) const {
        return {quickExpansion.progress, idleQuickTab,
                media_popup_paint::idleReturnArrowVisible(content, playbackScene, available,
                                                          idlePanelManual) ||
                    categoryTransition.active()};
    }
    float idleQuickExpandProgress(const IdlePresentation& content) const {
        return idlePageLayout(content).idleQuickExpandProgress(content);
    }
    float idleQuickHeaderTop(float collapsedTop, const IdlePresentation& content) const {
        return idlePageLayout(content).idleQuickHeaderTop(collapsedTop, content);
    }
    float idleQuickExpandButtonTop(float headerTop) const {
        return idlePageLayout(idle).idleQuickExpandButtonTop(headerTop);
    }
    std::size_t idleQuickRowCount(const IdlePresentation& content) const {
        return idlePageLayout(content).idleQuickRowCount(content);
    }
    float idleQuickGridContentHeight(const IdlePresentation& content) const {
        return idlePageLayout(content).idleQuickGridContentHeight(content);
    }
    float idleQuickTaskContentHeight(const IdlePresentation& content) const {
        return idlePageLayout(content).idleQuickTaskContentHeight(content);
    }
    float idleQuickListContentHeight(const IdlePresentation& content) const {
        return idlePageLayout(content).idleQuickListContentHeight(content);
    }
    float idleQuickGridLeft() const { return idlePageLayout(idle).idleQuickGridLeft(idleListRect); }
    float idleQuickListHeight(const IdlePresentation& content, float progress) const {
        return idlePageLayout(content).idleQuickListHeight(content, progress);
    }
    float idleQuickListTop(float headerTop) const {
        return idlePageLayout(idle).idleQuickListTop(headerTop);
    }
    float idleQuickTabContentOffset(float progress, const IdlePresentation& content) const {
        return idlePageLayout(content).idleQuickTabContentOffset(progress, content);
    }
    float idleQuickTabTop(float contentTop, float progress, const IdlePresentation& content) const {
        return idlePageLayout(content).idleQuickTabTop(contentTop, progress, content);
    }
    D2D1_RECT_F idleQuickExpandLocalRect(float w, float headerTop,
                                         const IdlePresentation& content) const {
        return idlePageLayout(content).idleQuickExpandLocalRect(w, headerTop, content);
    }
    D2D1_RECT_F idleQuickTriggerLocalRect(float w, float headerTop,
                                          const IdlePresentation& content) const {
        return idlePageLayout(content).idleQuickTriggerLocalRect(w, headerTop, content);
    }
    IdleLayout idleLayout(const IdlePresentation& content, float quoteHeight) const {
        return idlePageLayout(content).idleLayout(content, quoteHeight);
    }
    void layoutIdleList(float width, float top, const IdlePresentation* content = nullptr) {
        const auto& value = content ? *content : idle;
        const auto layout = idlePageLayout(value).list(width, top, value, idleScrollOffset);
        idleListRect = layout.rect;
        idleScrollTrackRect = layout.track;
        idleScrollThumbRect = layout.thumb;
        idleScrollOffset = layout.offset;
        idleScrollMax = layout.maxScroll;
    }

    MediaPopupBackground backgroundModeForPage(PopupPage page) const {
        (void)page;
        return backgroundMode;
    }

    bool materialBackgroundActiveForPage(PopupPage page) const {
        return card_style::isMaterialBackground(backgroundModeForPage(page));
    }

    bool acrylicBackdropActiveForPage(PopupPage page) const {
        return card_style::isLiveBackdropMaterial(backgroundModeForPage(page));
    }

    bool albumGlowActiveForPage(PopupPage page) const {
        return backgroundModeForPage(page) == MediaPopupBackground::AlbumGlow;
    }

    // 播放时缓慢流动、暂停即停住；无播放的组合面板与低渲染模式保持静态渐变。
    bool albumGlowFlowing() const {
        return albumGlowActiveForPage(currentPage()) && playbackScene && !idleMode &&
               media.playing && clientAnimations && !albumGlowStatic;
    }

    void updateAlbumGlowTimer() {
        if (!hwnd)
            return;
        const bool run = visibility.visible() && !visibility.animating() && enabled &&
                         albumGlowActiveForPage(currentPage()) &&
                         (albumGlowFlowing() || albumGlow.fading());
        if (run == albumGlowTimerRunning)
            return;
        albumGlowTimerRunning = run;
        if (run)
            albumGlow.advance(false);
        syncAnimationFrames();
    }

    void drawAlbumGlow(ID2D1DeviceContext* rt, const D2D1_ROUNDED_RECT& card) {
        if (!albumGlow.hasPalette())
            albumGlow.setPalette(deriveAlbumPalette(fluent::accentColor()), false);
        albumGlow.draw(rt, {.rounded = card},
                       {.lightTheme = !fluent::isDarkMode(fluent::ThemeTarget::Window),
                        .opacity = 1.0f,
                        .strokeDip = 1.0f});
    }

    // 纯色卡片的“颜色跟随专辑”：仅在播放场景且存在有效专辑主色时生效。
    bool albumColorFollowActiveForPage(PopupPage page) const {
        (void)page;
        return followAlbumBackground && playbackScene && media.hasDominantColor;
    }

    std::optional<bool> lastPreferDarkText;

    MediaPopupBackground activeBackgroundMode() const {
        return backgroundModeForPage(currentPage());
    }

    bool backdropTextContrastEnabledForPage(PopupPage page) const {
        // 媒体卡片、每日一言/快捷启动卡片与三种材质/纯色/凝光共用同一个动态文字颜色开关。
        (void)page;
        return autoTextContrast;
    }

    bool hasBackdropTextContrastForPage(PopupPage page) const {
        if (!backdropTextContrastEnabledForPage(page))
            return false;
        return !acrylicBackdropActiveForPage(page) || backdrop.hasContrastReady();
    }

    D2D1_COLOR_F solidCardFillForPage(PopupPage page) const {
        const auto& p = fluent::palette(fluent::ThemeTarget::Window);
        if (albumColorFollowActiveForPage(page))
            return colorFromRef(media.dominantColor, 1.0f);
        if (floatingCardBackgroundColorCustomized)
            return fluent::toD2D(floatingCardBackgroundColor);
        return p.windowBg;
    }

    D2D1_COLOR_F cardFillForPage(PopupPage page) const {
        const auto& p = fluent::palette(fluent::ThemeTarget::Window);
        const MediaPopupBackground mode = backgroundModeForPage(page);
        const bool dark = fluent::isDarkMode(fluent::ThemeTarget::Window);
        if (mode == MediaPopupBackground::Solid)
            return solidCardFillForPage(page);
        if (mode == MediaPopupBackground::AlbumGlow)
            return p.windowBg;
        if (card_style::usesWallpaperMaterial(mode))
            return card_style::micaFallbackFill(mode, dark);
        return card_style::acrylicTint(mode, dark);
    }

    bool ensureMicaTexture(PopupPage page) {
        if (!card_style::usesWallpaperMaterial(backgroundModeForPage(page)) ||
            !card_style::micaMaterialAvailable())
            return false;
        auto* rt = renderer.renderTarget();
        if (!rt || cardWidthPx <= 0 || cardHeightPx <= 0)
            return false;
        const RECT cardRect{cardScreenX, cardScreenY, cardScreenX + cardWidthPx,
                            cardScreenY + cardHeightPx};
        const bool dark = fluent::isDarkMode(fluent::ThemeTarget::Window);
        return micaTexture.prepare(rt, cardRect, dpi, backgroundModeForPage(page), dark) &&
               micaTexture.available();
    }

    D2D1_COLOR_F cardStrokeForPage(PopupPage page) const {
        const auto& p = fluent::palette(fluent::ThemeTarget::Window);
        return backgroundModeForPage(page) == MediaPopupBackground::Solid ? p.controlStroke
                                                                          : p.cardStroke;
    }

    void resetBackdropTextColors() {
        const auto& p = fluent::palette(fluent::ThemeTarget::Window);
        if (brushText)
            brushText->SetColor(p.text);
        if (brushSecondary)
            brushSecondary->SetColor(p.textSecondary);
        if (brushDisabled)
            brushDisabled->SetColor(p.disabled);
        if (brushAccent)
            brushAccent->SetColor(p.accent);
        if (brushAccentHover)
            brushAccentHover->SetColor(p.accentHover);
        if (brushTextOnAccent)
            brushTextOnAccent->SetColor(p.textOnAccent);
    }

    // 背景最终亮度已由各材质/纯色/凝光计算给出；这里统一做 APCA 滞后极性判定、
    // 文字配色以及强调色/按钮图标对比度适配。
    void applyTextContrastLuminance(float luminance, PopupPage page) {
        const bool acrylic = card_style::isLiveBackdropMaterial(backgroundModeForPage(page));
        const float spread =
            acrylic ? std::clamp(backdrop.lastSpread(), 0.0f, 1.0f) : 0.0f;
        const graphics::BackdropContrastContext ctx{luminance, spread, false,
                                                    lastPreferDarkText};
        const bool useBlack =
            graphics::prefersDarkTextOnBackdrop(ctx.luminance, lastPreferDarkText);
        lastPreferDarkText = useBlack;
        const D2D1_COLOR_F text = useBlack ? D2D1::ColorF(D2D1::ColorF::Black)
                                            : D2D1::ColorF(D2D1::ColorF::White);
        const D2D1_COLOR_F secondary =
            useBlack ? D2D1::ColorF(D2D1::ColorF::Black, 0.70f)
                     : D2D1::ColorF(D2D1::ColorF::White, 0.72f);
        const D2D1_COLOR_F disabled =
            useBlack ? D2D1::ColorF(D2D1::ColorF::Black, 0.42f)
                     : D2D1::ColorF(D2D1::ColorF::White, 0.46f);
        if (brushText)
            brushText->SetColor(text);
        if (brushSecondary)
            brushSecondary->SetColor(secondary);
        if (brushDisabled)
            brushDisabled->SetColor(disabled);

        // 动态背景下同步约束强调色（进度条/主按钮）的 APCA 对比度，并按按钮底色选择黑/白图标。
        const auto& p = fluent::palette(fluent::ThemeTarget::Window);
        const COLORREF accentSeed = graphics::colorToRef(p.accent);
        const D2D1_COLOR_F adaptedAccent = graphics::adaptColorForBackdrop(
            accentSeed, ctx, graphics::ColorContrastRole::UiAccent, 1.0f);
        graphics::Oklch hoverLch = graphics::oklabToOklch(graphics::srgbToOklab(adaptedAccent));
        hoverLch.l = std::clamp(hoverLch.l + (useBlack ? -0.05f : 0.06f), 0.04f, 0.96f);
        const D2D1_COLOR_F adaptedHover =
            graphics::oklabToSrgbGamutMapped(graphics::oklchToOklab(hoverLch), 1.0f);
        const bool darkOnAccent =
            graphics::prefersDarkTextOnBackdrop(graphics::apcaLuminance(adaptedAccent));
        if (brushAccent)
            brushAccent->SetColor(adaptedAccent);
        if (brushAccentHover)
            brushAccentHover->SetColor(adaptedHover);
        if (brushTextOnAccent) {
            brushTextOnAccent->SetColor(darkOnAccent ? D2D1::ColorF(D2D1::ColorF::Black)
                                                     : D2D1::ColorF(D2D1::ColorF::White));
        }
    }

    // 所有卡片背景都支持自动黑白字：纯色按实际填充色、凝光按底色+专辑光斑、
    // 三种材质按抓屏亮度叠加背景着色与 Mica Alt 强调色。
    void applyTextContrastForPage(PopupPage page) {
        if (!backdropTextContrastEnabledForPage(page)) {
            resetBackdropTextColors();
            return;
        }
        const bool dark = fluent::isDarkMode(fluent::ThemeTarget::Window);
        const MediaPopupBackground mode = backgroundModeForPage(page);
        float luminance = 0.0f;
        if (card_style::usesWallpaperMaterial(mode)) {
            if (ensureMicaTexture(page)) {
                luminance = micaTexture.luminance();
            } else {
                luminance = card_style::colorLuminance(card_style::micaFallbackFill(mode, dark));
            }
        } else if (card_style::isLiveBackdropMaterial(mode)) {
            if (!backdrop.hasContrastReady()) {
                resetBackdropTextColors();
                return;
            }
            luminance = card_style::materialLuminance(backdrop.lastLuminance(), mode, dark);
        } else if (mode == MediaPopupBackground::Solid) {
            luminance = card_style::colorLuminance(solidCardFillForPage(page));
        } else {
            const AlbumPalette palette =
                media.hasDominantColor ? media.albumPalette
                                       : deriveAlbumPalette(fluent::accentColor());
            luminance = card_style::albumGlowLuminance(palette, !dark);
        }
        applyTextContrastLuminance(luminance, page);
    }

    void applyTextContrast() { applyTextContrastForPage(currentPage()); }

    void syncCaptureExclusion() {
        if (!hwnd)
            return;
        const bool want = card_style::isLiveBackdropMaterial(backgroundMode);
        if (want == captureExcluded)
            return;
        if (want) {
            captureExcluded =
                SetWindowDisplayAffinity(hwnd, 0x00000011 /* WDA_EXCLUDEFROMCAPTURE */) != FALSE;
            // 可见状态下切入材质模式：等一帧让 DWM 应用排除，避免本次抓屏把卡片自身拍进去。
            if (captureExcluded && IsWindowVisible(hwnd))
                DwmFlush();
        } else {
            if (captureExcluded)
                SetWindowDisplayAffinity(hwnd, 0);
            captureExcluded = false;
        }
    }

    void clearCaptureExclusionForHide() {
        if (captureExcluded && hwnd) {
            // 先清抓屏排除再隐藏窗口，否则 WDA 生效时隐藏会让 DWM 在原位置残留灰色占位块。
            SetWindowDisplayAffinity(hwnd, 0);
            captureExcluded = false;
        }
    }

    void updateBackdropTimer() {
        if (!hwnd)
            return;
        const bool run = visibility.visible() && !visibility.animating() && enabled &&
                         acrylicBackdropActiveForPage(currentPage()) && captureExcluded;
        const UINT interval = static_cast<UINT>(card_timing::frameIntervalMs(hwnd, renderMode));
        if (run == backdropTimerRunning && (!run || interval == backdropTimerInterval))
            return;
        backdropTimerRunning = run;
        backdropTimerInterval = run ? interval : 0;
        if (run)
            SetTimer(hwnd, kBackdropTimer, interval, nullptr);
        else
            KillTimer(hwnd, kBackdropTimer);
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
        if (msg == WM_NCDESTROY) {
            // 窗口销毁的最后一条消息：清除实例指针，并以真实句柄交给默认处理。
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            return DefWindowProcW(h, msg, wp, lp);
        }
        // WM_DESTROY 已置空实例句柄，其后的残余消息直接以真实句柄交给默认处理。
        if (self && self->hwnd)
            return self->handle(msg, wp, lp);
        return DefWindowProcW(h, msg, wp, lp);
    }

    float scale() const {
        return static_cast<float>(dpi) / 96.0f;
    }

    float dip(int px) const {
        return static_cast<float>(px) / scale();
    }

    int shadowPaddingPx() const {
        return static_cast<int>(std::ceil(kPopupShadowPaddingDip * scale()));
    }

    float clientDipX(int px) const { return dip(px - cardOffsetXPx); }
    float clientDipY(int px) const { return dip(px - cardOffsetYPx); }

    float popupHeightDip() const {
        return popupContentHeightDip();
    }

    RECT popupCardScreenRect() const {
        return RECT{cardScreenX, cardScreenY, cardScreenX + cardWidthPx,
                    cardScreenY + cardHeightPx};
    }

    static RECT mergeScreenRects(const RECT& first, const RECT& second) {
        return RECT{std::min(first.left, second.left), std::min(first.top, second.top),
                    std::max(first.right, second.right), std::max(first.bottom, second.bottom)};
    }

    void killTimers() {
        idleScrollOffset = idleScrollView.offset();
        idleScrollView.stop();
        idleScrollView.setVisible(false);
        if (!hwnd)
            return;
        KillTimer(hwnd, kShowTimer);
        KillTimer(hwnd, kHideTimer);
        KillTimer(hwnd, kCloseTimer);
        KillTimer(hwnd, kEnterTimer);
        KillTimer(hwnd, kIdleQuickExpandTimer);
        KillTimer(hwnd, kCategoryTimer);
        KillTimer(hwnd, kCopyFeedbackTimer);
        KillTimer(hwnd, kBackdropTimer);
        backdropTimerRunning = false;
        KillTimer(hwnd, kSongOverlayTimer);
        KillTimer(hwnd, kLyricFollowTimer);
        if (lyricScrollStartMs != 0) {
            lyricScroll = lyricScrollTo;
            lyricScrollStartMs = 0;
        }
        finishVolumePanelScroll();
        lyricManualScroll = false;
        albumGlowTimerRunning = false;
        scrollTimerRunning = false;
        scrollTimerHighFreq = false;
        scrollAnyMoving = false;
        volumeSliderAnimating = false;
        volumeSliderTickMs = 0;
        stopPanelScrollFrames();
        visibility.finishOpen();
        deferredRender = false;
    }

    // 结束 DComp 层转场（页面互切或快速打开展开/收起）：撤掉合成层并停掉
    // 收尾定时器。多次调用安全；调用方负责在必要时把最终主表面帧提交后，
    // 再提交层的移除。两个转场共用同一组临时合成层，不会同时激活（切换按钮
    // 在页面互切期间禁点，setPage 也会先停掉另一个转场）。
    void stopLayerTransition(media_popup_detail::LayerTransition& transition, UINT_PTR timer) {
        const bool hadLayers = transition.hasLayers();
        transition.reset();
        deferredPositionMs = -1;
        if (hadLayers) {
            renderer.clearTransitionLayers();
        }
        if (hwnd)
            KillTimer(hwnd, timer);
    }

    void stopCategoryTransition() { stopLayerTransition(categoryTransition, kCategoryTimer); }

    void stopQuickExpandTransition() {
        stopLayerTransition(quickExpandTransition, kIdleQuickExpandTimer);
    }

    void stopVolumePanelTransition() {
        stopLayerTransition(volumePanelTransition, kVolumePanelTimer);
    }

    void stopLyricPanelTransition() {
        stopLayerTransition(lyricPanelTransition, kLyricPanelTimer);
    }

    // 任一合成层转场进行中：主表面保持上一张完整卡片，逐帧状态冻结到收尾交接。
    bool layerTransitionActive() const {
        return categoryTransition.active() || quickExpandTransition.active() ||
               volumePanelTransition.active() || lyricPanelTransition.active();
    }

    void releaseDeviceResources() {
        songRootAnimationInstalled = false;
        clearSongOverlay();
        idleScrollOffset = idleScrollView.offset();
        idleScrollView.stop();
        idleScrollView.setVisible(false);
        stopCategoryTransition();
        stopQuickExpandTransition();
        stopVolumePanelTransition();
        stopLyricPanelTransition();
        releaseVisualResources();
        themeDirty = true;
        coverDirty = true;
        materialNeedsApply = true;
    }

    void cancelDeviceIdleRelease() {
        if (hwnd)
            KillTimer(hwnd, kDeviceIdleTimer);
        deviceReleaseAt = 0;
    }

    void releaseDrawingResources(const wchar_t* failure = nullptr,
                                 std::source_location caller = std::source_location::current()) {
        if (failure) {
            runtime_log::writef(L"[media-popup][render-failure] reason=%ls line=%u generation=%llu",
                                failure, static_cast<unsigned>(caller.line()), renderer.deviceGeneration());
        }
        cancelDeviceIdleRelease();
        releaseDeviceResources();
        idleScrollView.discardDeviceResources();
        renderer.discard();
        deviceGeneration = 0;
    }

    void applyWindowMaterial() {
        if (!hwnd)
            return;

        // 这个窗口使用 WS_EX_NOREDIRECTIONBITMAP，卡片圆角、边框和背景全部
        // 在同一个 D2D 合成表面里绘制。不要再给 HWND 设置 DWM 圆角/边框/材质，
        // 否则系统会保留一层窗口级底板，根视觉位移动画时就会和内容错开。
        // 这里只关闭系统自己的显示/隐藏过渡，动画由 DirectComposition 统一负责。
        BOOL disableTransitions = TRUE;
        DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &disableTransitions,
                              sizeof(disableTransitions));
    }

    void releaseVisualResources() {
        coverBmp.Reset();
        sourceIconBmp.Reset();
        sourceIconLoadedFor.clear();
        idleIconBitmaps.clear();
        idleIconsDirty = true;
        volumePanelIcons.clear();
        volumePanelIconSources.clear();
        sourceIconDirty = true;
        backdrop.releaseCaptureResources();
        brushBackground.Reset();
        brushStroke.Reset();
        brushText.Reset();
        brushSecondary.Reset();
        brushDisabled.Reset();
        brushProgressTrack.Reset();
        brushControl.Reset();
        brushControlHover.Reset();
        brushControlPressed.Reset();
        brushIdleCell.Reset();
        brushIdleCellHover.Reset();
        brushAccent.Reset();
        brushAccentHover.Reset();
        brushTextOnAccent.Reset();
        brushTaskPriorityHigh.Reset();
        brushTaskPriorityMedium.Reset();
        brushTaskPriorityLow.Reset();
        brushTaskPriorityNone.Reset();
        brushTextEdgeFadeStart.Reset();
        brushTextEdgeFadeEnd.Reset();
        backdrop.releaseDynamicBackground();
        albumGlow.discardDeviceResources();
        micaTexture.releaseDeviceResources();
        fmtSource.Reset();
        fmtTimeRight.Reset();
        fmtTitle.Reset();
        fmtArtist.Reset();
        volumeNameTrimmingSign.Reset();
        fmtVolumeName.Reset();
        lyricTrimmingSign.Reset();
        lyricCurrentTrimmingSign.Reset();
        fmtLyric.Reset();
        fmtLyricCurrent.Reset();
        brushLyricEdgeFade.Reset();
        lyricIcon = {};
        fmtIcon.Reset();
        fmtIdleHeader.Reset();
        fmtIdleQuote.Reset();
        fmtIdleSource.Reset();
        idleAppTrimmingSign.Reset();
        fmtIdleApp.Reset();
        titleLayout.Reset();
        artistLayout.Reset();
        idleQuoteLayout.Reset();
        idleQuoteSourceLayout.Reset();
        titleWidth = 0.0f;
        titleHeight = 0.0f;
        artistWidth = 0.0f;
        artistHeight = 0.0f;
        idleQuoteWidth = 0.0f;
        idleQuoteHeight = 0.0f;
        idleQuoteSourceWidth = 0.0f;
        idleQuoteSourceHeight = 0.0f;
        idleQuoteScroll.reset();
        idleQuoteSourceScroll.reset();
        idleTaskTitleLayout.Reset();
        idleTaskTitleWidth = 0.0f;
        idleTaskTitleHeight = 0.0f;
        idleTaskTitleScroll.reset();
        idleTaskTitleId.clear();
        idleTaskTitleText.clear();
        idleTaskScrollPrimed = false;
        textDirty = true;
        idleTextDirty = true;
        coverClip.Reset();
        media_control::release(controlGeometry);
        coverLayer.Reset();
        // 几何图层会随页面资源一起重建；页面互切时另外保留已解码的页面位图，
        // 避免来源页快照因资源重建而丢失图标。
        backdrop.releaseGeometryAndLayer();
    }

    void releaseAll() {
        releaseDrawingResources();
        renderer.releaseAll();
    }

    // 后端切换后重建设备链：隐藏时释放仍持有的设备（含闲置计时器保留的设备），退场中直接隐藏；
    // 入场中先结束入场再重绘，避免剩余入场时间内卡片空白。
    void resetRenderDevice() {
        if (!visibility.visible()) {
            if (deviceReleaseAt != 0 || deviceGeneration != 0) {
                releaseDrawingResources();
                runtime_log::writef(L"[ui][media-popup] device released for backend switch");
            }
            return;
        }
        if (visibility.closing()) {
            hideImmediate();
            releaseDrawingResources();
            return;
        }
        const bool wasOpening = visibility.opening();
        if (wasOpening) {
            KillTimer(hwnd, kEnterTimer);
            visibility.finishOpen();
        }
        releaseDrawingResources();
        deferredRender = false;
        if (!render()) {
            hideImmediate();
            return;
        }
        if (wasOpening) {
            updateScrollTimer(textAreaWidth(kPopupWidthDip));
            updateAlbumGlowTimer();
        }
    }

    bool createTextFormat(float size, DWRITE_FONT_WEIGHT weight,
                          Microsoft::WRL::ComPtr<IDWriteTextFormat>& out,
                          DWRITE_PARAGRAPH_ALIGNMENT paragraph = DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                          bool wrap = false) {
        out.Reset();
        if (!renderer.dwrite())
            return false;
        HRESULT hr = fluent::createUiTextFormat(renderer.dwrite(), size, weight, out.GetAddressOf());
        if (FAILED(hr) || !out)
            return false;
        out->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP
                                  : DWRITE_WORD_WRAPPING_NO_WRAP);
        out->SetParagraphAlignment(paragraph);
        DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        out->SetTrimming(&trimming, nullptr);
        fluent::applyUiFontFallback(out.Get());
        return true;
    }

    bool createResources() {
        if (!themeDirty && brushBackground)
            return true;
        if (brushBackground) {
            const auto& p = fluent::palette(fluent::ThemeTarget::Window);
            brushBackground->SetColor(cardFillForPage(currentPage()));
            brushStroke->SetColor(cardStrokeForPage(currentPage()));
            resetBackdropTextColors();
            brushProgressTrack->SetColor(p.separator);
            brushControl->SetColor(p.controlFill);
            brushControlHover->SetColor(p.controlHover);
            brushControlPressed->SetColor(p.controlPressed);
            brushIdleCell->SetColor(p.listHover);
            brushIdleCellHover->SetColor(p.listSelected);
            brushAccent->SetColor(p.accent);
            brushAccentHover->SetColor(p.accentHover);
            brushTextOnAccent->SetColor(p.textOnAccent);
            applyTextContrastForPage(currentPage());
            themeDirty = false;
            return true;
        }
        releaseVisualResources();
        auto* rt = renderer.renderTarget();
        if (!rt)
            return false;

        const auto& p = fluent::palette(fluent::ThemeTarget::Window);
        const D2D1_COLOR_F cardFill = cardFillForPage(currentPage());
        if (FAILED(rt->CreateSolidColorBrush(cardFill, &brushBackground)) ||
            FAILED(rt->CreateSolidColorBrush(cardStrokeForPage(currentPage()), &brushStroke)) ||
            FAILED(rt->CreateSolidColorBrush(p.text, &brushText)) ||
            FAILED(rt->CreateSolidColorBrush(p.textSecondary, &brushSecondary)) ||
            FAILED(rt->CreateSolidColorBrush(p.disabled, &brushDisabled)) ||
            FAILED(rt->CreateSolidColorBrush(p.separator, &brushProgressTrack)) ||
            FAILED(rt->CreateSolidColorBrush(p.controlFill, &brushControl)) ||
            FAILED(rt->CreateSolidColorBrush(p.controlHover, &brushControlHover)) ||
            FAILED(rt->CreateSolidColorBrush(p.controlPressed, &brushControlPressed)) ||
            FAILED(rt->CreateSolidColorBrush(p.listHover, &brushIdleCell)) ||
            FAILED(rt->CreateSolidColorBrush(p.listSelected, &brushIdleCellHover)) ||
            FAILED(rt->CreateSolidColorBrush(p.accent, &brushAccent)) ||
            FAILED(rt->CreateSolidColorBrush(p.accentHover, &brushAccentHover)) ||
            FAILED(rt->CreateSolidColorBrush(p.textOnAccent, &brushTextOnAccent)) ||
            FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(0xD13438, 0.96f),
                                             &brushTaskPriorityHigh)) ||
            FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(0x2F78D0, 0.96f),
                                             &brushTaskPriorityMedium)) ||
            FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(0xD99A00, 0.96f),
                                             &brushTaskPriorityLow)) ||
            FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(0x8A8A8A, 0.82f),
                                             &brushTaskPriorityNone)) ||
            !createTextFormat(fluent::font_sizes::mediaPopup::source, DWRITE_FONT_WEIGHT_NORMAL, fmtSource) ||
            !createTextFormat(fluent::font_sizes::mediaPopup::time, DWRITE_FONT_WEIGHT_NORMAL, fmtTimeRight) ||
            !createTextFormat(fluent::font_sizes::mediaPopup::icon, DWRITE_FONT_WEIGHT_SEMI_BOLD, fmtIcon)) {
            releaseDrawingResources(L"common-resources-create-failed");
            return false;
        }
        if (FAILED(fmtTimeRight->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING))) {
            releaseDrawingResources(L"time-alignment-failed");
            return false;
        }

        applyTextContrastForPage(currentPage());
        themeDirty = false;
        return true;
    }

    bool createPageResources(bool needsMedia, bool needsIdle) {
        auto* rt = renderer.renderTarget();
        auto* factory = renderer.d2d();
        if (!rt || !factory)
            return false;

        const bool createMedia = needsMedia && !fmtTitle;
        const bool createIdle = needsIdle && !fmtIdleApp;
        if (createMedia &&
            (!createTextFormat(fluent::font_sizes::mediaPopup::title,
                               DWRITE_FONT_WEIGHT_SEMI_BOLD, fmtTitle) ||
             !createTextFormat(fluent::font_sizes::mediaPopup::artist,
                               DWRITE_FONT_WEIGHT_NORMAL, fmtArtist) ||
             FAILED(factory->CreateRoundedRectangleGeometry(
                 D2D1::RoundedRect(D2D1::RectF(0.0f, 0.0f, kCoverSizeDip, kCoverSizeDip),
                                  8.0f, 8.0f), &coverClip)) ||
             FAILED(rt->CreateLayer(&coverLayer)) ||
             !media_control::create(factory, controlGeometry))) {
            releaseDrawingResources(L"media-page-resources-failed");
            return false;
        }
        if (createMedia) {
            DWRITE_TRIMMING volumeNameTrimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            if (!createTextFormat(fluent::font_sizes::mediaPopup::source,
                                  DWRITE_FONT_WEIGHT_NORMAL, fmtVolumeName) ||
                !renderer.dwrite() ||
                FAILED(renderer.dwrite()->CreateEllipsisTrimmingSign(
                    fmtVolumeName.Get(), &volumeNameTrimmingSign)) ||
                FAILED(fmtVolumeName->SetTrimming(&volumeNameTrimming,
                                                  volumeNameTrimmingSign.Get()))) {
                releaseDrawingResources(L"volume-name-format-failed");
                return false;
            }
            // 歌词面板两种字重同字号，当前行加粗时行高不变；可视区上下边缘渐隐，
            // 渐变端点在绘制时按面板实际高度设置。
            auto createLyricFormat = [&](DWRITE_FONT_WEIGHT weight,
                                         Microsoft::WRL::ComPtr<IDWriteTextFormat>& format,
                                         Microsoft::WRL::ComPtr<IDWriteInlineObject>& sign) {
                DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                return createTextFormat(fluent::font_sizes::mediaPopup::lyric, weight, format) &&
                       SUCCEEDED(format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER)) &&
                       SUCCEEDED(renderer.dwrite()->CreateEllipsisTrimmingSign(format.Get(),
                                                                               &sign)) &&
                       SUCCEEDED(format->SetTrimming(&trimming, sign.Get()));
            };
            const D2D1_GRADIENT_STOP lyricFadeStops[] = {
                {0.0f, D2D1::ColorF(D2D1::ColorF::White, 0.0f)},
                {0.12f, D2D1::ColorF(D2D1::ColorF::White, 1.0f)},
                {0.88f, D2D1::ColorF(D2D1::ColorF::White, 1.0f)},
                {1.0f, D2D1::ColorF(D2D1::ColorF::White, 0.0f)},
            };
            Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> lyricFadeStopCollection;
            if (!createLyricFormat(DWRITE_FONT_WEIGHT_NORMAL, fmtLyric, lyricTrimmingSign) ||
                !createLyricFormat(DWRITE_FONT_WEIGHT_SEMI_BOLD, fmtLyricCurrent,
                                   lyricCurrentTrimmingSign) ||
                FAILED(rt->CreateGradientStopCollection(lyricFadeStops, _countof(lyricFadeStops),
                                                        &lyricFadeStopCollection)) ||
                FAILED(rt->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, 0.0f),
                                                        D2D1::Point2F(0.0f, 1.0f)),
                    lyricFadeStopCollection.Get(), &brushLyricEdgeFade)) ||
                !media_popup_paint::createLyricIcon(factory, lyricIcon)) {
                releaseDrawingResources(L"lyric-panel-resources-failed");
                return false;
            }
        }
        if (createIdle) {
            if (!createTextFormat(fluent::font_sizes::mediaPopup::idleHeader,
                                  DWRITE_FONT_WEIGHT_NORMAL, fmtIdleHeader) ||
                !createTextFormat(fluent::font_sizes::mediaPopup::idleQuote,
                                  DWRITE_FONT_WEIGHT_NORMAL, fmtIdleQuote,
                                  DWRITE_PARAGRAPH_ALIGNMENT_NEAR) ||
                !createTextFormat(fluent::font_sizes::mediaPopup::idleSource,
                                  DWRITE_FONT_WEIGHT_NORMAL, fmtIdleSource) ||
                !createTextFormat(fluent::font_sizes::mediaPopup::idleApp,
                                  DWRITE_FONT_WEIGHT_NORMAL, fmtIdleApp) ||
                FAILED(fmtIdleQuote->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING)) ||
                FAILED(fmtIdleApp->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER))) {
                releaseDrawingResources(L"idle-page-resources-failed");
                return false;
            }
            DWRITE_TRIMMING idleAppTrimming{
                DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            if (!renderer.dwrite() ||
                FAILED(renderer.dwrite()->CreateEllipsisTrimmingSign(
                    fmtIdleApp.Get(), &idleAppTrimmingSign)) ||
                FAILED(fmtIdleApp->SetTrimming(&idleAppTrimming, idleAppTrimmingSign.Get()))) {
                releaseDrawingResources(L"idle-text-trimming-failed");
                return false;
            }
        }

        // 通用左右单侧 5 点 S 曲线不透明度渐隐画刷；绘制时原地更新起止点以适配任意文本框宽度。
        auto ensureEdgeFadeBrush = [&](const auto& stopSpec,
                                       Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush>& out) {
            if (out)
                return true;
            D2D1_GRADIENT_STOP stops[5];
            for (size_t i = 0; i < stopSpec.size(); ++i) {
                stops[i] = {stopSpec[i].position,
                            D2D1::ColorF(D2D1::ColorF::White, stopSpec[i].alpha)};
            }
            Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> collection;
            if (FAILED(rt->CreateGradientStopCollection(stops, _countof(stops), &collection)) ||
                !collection)
                return false;
            const auto gradient = D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, 0.0f),
                                                                      D2D1::Point2F(1.0f, 0.0f));
            return SUCCEEDED(rt->CreateLinearGradientBrush(gradient, collection.Get(),
                                                           out.GetAddressOf())) &&
                   out;
        };
        if (createMedia || createIdle) {
            ensureEdgeFadeBrush(taskbar_detail::kEdgeFadeStopsStart, brushTextEdgeFadeStart);
            ensureEdgeFadeBrush(taskbar_detail::kEdgeFadeStopsEnd, brushTextEdgeFadeEnd);
        }

        return true;
    }

    bool captureBackdrop(bool force = false) {
        const MediaPopupBackground mode = activeBackgroundMode();
        if (!card_style::isLiveBackdropMaterial(mode))
            return true;
        if (backdrop.needsRecapture(categoryTransition.active()))
            resetBackdropTextColors();
        const bool ok = backdrop.capture(
            hwnd, anchor, popupCardScreenRect(), dpi, renderer.renderTarget(),
            categoryTransition.active(), true, force, captureExcluded,
            card_style::blurSigmaDip(mode));
        if (ok && backdrop.hasContrastReady())
            applyTextContrastForPage(currentPage());
        return ok;
    }

    void refreshClientAnimations() {
        BOOL animations = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0);
        clientAnimations = animations != FALSE;
        if (!clientAnimations) {
            titleScroll.reset();
            artistScroll.reset();
            idleQuoteScroll.reset();
            idleQuoteSourceScroll.reset();
            idleTaskTitleScroll.reset();
            scrollAnyMoving = false;
            scrollTickMs = 0;
            stopCategoryTransition();
            categoryHoverEnvelopeActive = false;
            categoryHoverEnvelope = {};
            idleContentTransition.active = false;
            quickExpansion.progress = quickExpansion.expanded ? 1.0f : 0.0f;
            quickExpansion.opening = false;
            stopQuickExpandTransition();
        }
    }

    void buildTextLayouts() {
        if (!textDirty)
            return;
        textDirty = false;
        titleLayout.Reset();
        artistLayout.Reset();
        titleWidth = 0.0f;
        titleHeight = 0.0f;
        artistWidth = 0.0f;
        artistHeight = 0.0f;

        if (!renderer.dwrite() || !fmtTitle || !fmtArtist)
            return;

        media_popup_paint::createMeasuredTextLayout(
            renderer.dwrite(), media.title, fmtTitle.Get(), 40.0f,
            titleLayout.ReleaseAndGetAddressOf(), titleWidth, titleHeight);
        media_popup_paint::createMeasuredTextLayout(
            renderer.dwrite(), mediaArtistAlbumText(media), fmtArtist.Get(), 40.0f,
            artistLayout.ReleaseAndGetAddressOf(), artistWidth, artistHeight);
    }

    void buildIdleTextLayout() {
        if (!idleTextDirty)
            return;
        idleTextDirty = false;
        idleQuoteLayout.Reset();
        idleQuoteSourceLayout.Reset();
        idleQuoteWidth = 0.0f;
        idleQuoteHeight = 0.0f;
        idleQuoteSourceWidth = 0.0f;
        idleQuoteSourceHeight = 0.0f;
        if (!renderer.dwrite())
            return;

        if (fmtIdleQuote && !idle.sentence.empty() &&
            media_popup_paint::createMeasuredTextLayout(
                renderer.dwrite(), idle.sentence, fmtIdleQuote.Get(), 42.0f,
                idleQuoteLayout.ReleaseAndGetAddressOf(), idleQuoteWidth, idleQuoteHeight)) {
            idleQuoteHeight = std::min(42.0f, idleQuoteHeight);
        }
        if (fmtIdleSource && !idle.source.empty()) {
            media_popup_paint::createMeasuredTextLayout(
                renderer.dwrite(), idle.source, fmtIdleSource.Get(), 18.0f,
                idleQuoteSourceLayout.ReleaseAndGetAddressOf(),
                idleQuoteSourceWidth, idleQuoteSourceHeight);
            idleQuoteSourceHeight = std::min(18.0f, idleQuoteSourceHeight);
        }
    }

    void decodeIdleIcons() {
        if (!idleIconsDirty)
            return;
        auto* rt = renderer.renderTarget();
        if (!rt)
            return;
        const auto props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                              D2D1_ALPHA_MODE_PREMULTIPLIED),
            static_cast<float>(dpi), static_cast<float>(dpi));
        // 先在临时数组中完成整批位图创建，最后再整体替换。不能先清空正在
        // 使用的数组，否则任务数据刷新恰好落在绘制交接处时，图标会短暂变成
        // 空白，表现为图标区域像被刷新了一次。
        std::vector<Microsoft::WRL::ComPtr<ID2D1Bitmap>> nextBitmaps;
        nextBitmaps.reserve(idle.apps.size());
        for (const auto& app : idle.apps) {
            Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
            if (app.iconPixels && !app.iconPixels->empty() && app.iconWidth > 0 &&
                app.iconHeight > 0 &&
                SUCCEEDED(rt->CreateBitmap(
                    D2D1::SizeU(app.iconWidth, app.iconHeight), app.iconPixels->data(),
                    app.iconWidth * 4, &props, &bitmap))) {
                nextBitmaps.push_back(std::move(bitmap));
            } else {
                nextBitmaps.emplace_back();
            }
        }
        idleIconBitmaps = std::move(nextBitmaps);
        idleIconsDirty = false;
    }


    float textAreaWidth(float popupWidth) const {
        return std::max(1.0f, popupWidth - kPopupTextLeftDip - kPopupTextRightPaddingDip);
    }

    float idleTaskDueWidth() const {
        if (hoverIdleTask < 0 ||
            static_cast<size_t>(hoverIdleTask) >= idle.todayTasks.size() || !renderer.dwrite() ||
            !fmtTimeRight)
            return 0.0f;
        const std::wstring& due = idle.todayTasks[static_cast<size_t>(hoverIdleTask)].dueText;
        if (due.empty())
            return 0.0f;
        IDWriteTextLayout* layout = nullptr;
        float width = 0.0f;
        float height = 0.0f;
        if (!media_popup_paint::createMeasuredTextLayout(renderer.dwrite(), due, fmtTimeRight.Get(),
                                                         kIdleTaskRowHeightDip, &layout, width,
                                                         height))
            return 0.0f;
        layout->Release();
        return width + kIdleTaskDueSlackDip;
    }

    float idleTaskTitleAreaWidth() const {
        if (idleListRect.right <= idleListRect.left)
            return 0.0f;
        const float dueWidth = idleTaskDueWidth();
        const float dueReserve = dueWidth > 0.0f ? dueWidth + 16.0f : 8.0f;
        return std::max(1.0f, (idleListRect.right - dueReserve) - (idleListRect.left + 38.0f));
    }

    void refreshIdleTaskTitleLayout() {
        std::wstring title;
        std::wstring id;
        if (hoverIdleTask >= 0 &&
            static_cast<size_t>(hoverIdleTask) < idle.todayTasks.size()) {
            const auto& task = idle.todayTasks[static_cast<size_t>(hoverIdleTask)];
            title = task.title;
            id = task.id;
        }
        // 同一条任务只是被再次同步时，保留已经滚过的位置，避免标题跳回开头。
        const bool keepProgress = !id.empty() && id == idleTaskTitleId && title == idleTaskTitleText;
        const auto keptScroll = idleTaskTitleScroll;
        const bool keptPrimed = idleTaskScrollPrimed;
        idleTaskTitleLayout.Reset();
        idleTaskTitleWidth = 0.0f;
        idleTaskTitleHeight = 0.0f;
        if (keepProgress)
            idleTaskTitleScroll = keptScroll;
        else
            idleTaskTitleScroll.reset();
        idleTaskScrollPrimed = keepProgress && keptPrimed;
        idleTaskTitleId = id;
        idleTaskTitleText = title;
        if (title.empty() || !renderer.dwrite() || !fmtSource)
            return;
        media_popup_paint::createMeasuredTextLayout(
            renderer.dwrite(), title, fmtSource.Get(), kIdleTaskRowHeightDip - 6.0f,
            idleTaskTitleLayout.ReleaseAndGetAddressOf(), idleTaskTitleWidth, idleTaskTitleHeight);
    }

    void updateScrollTimer(float areaWidth) {
        const float idleAreaWidth = idleQuoteAreaWidth();
        const bool idleQuoteOverflow = idleQuoteWidth > idleAreaWidth;
        const bool idleSourceOverflow = idleQuoteSourceWidth > idleAreaWidth;
        const bool idleTaskOverflow =
            hoverIdleTask >= 0 && idleTaskTitleWidth > idleTaskTitleAreaWidth();
        const bool idleOverflow = idleQuoteOverflow || idleSourceOverflow || idleTaskOverflow;
        const bool mediaOverflow = titleWidth > areaWidth || artistWidth > areaWidth;
        const bool transitionDriving = idleContentTransition.active;
        const bool textDriving = transitionDriving || (idleMode && idleOverflow) ||
                                 (!idleMode && available && media.playing && mediaOverflow);
        const bool shouldRun = visibility.visible() && !visibility.animating() && enabled &&
                               clientAnimations && textDriving;
        if (shouldRun) {
            if (!scrollTimerRunning)
                scrollTickMs = GetTickCount64();
            scrollTimerRunning = true;
            scrollTimerHighFreq = transitionDriving || scrollAnyMoving;
            syncAnimationFrames();
            return;
        } else if (scrollTimerRunning) {
            scrollTimerRunning = false;
            scrollTimerHighFreq = false;
            scrollAnyMoving = false;
            syncAnimationFrames();
        }
        if (!idleMode || !idleOverflow || !clientAnimations)
            idleQuoteScroll.reset();
        if (!idleMode || !idleOverflow || !clientAnimations)
            idleQuoteSourceScroll.reset();
        if (!clientAnimations || hoverIdleTask < 0 ||
            idleTaskTitleWidth <= idleTaskTitleAreaWidth())
            idleTaskTitleScroll.reset();
        if (idleMode || !mediaOverflow || !clientAnimations || !media.playing) {
            titleScroll.reset();
            artistScroll.reset();
        }
    }

    struct ScrollStep {
        bool anyMoved = false;
        bool anyMoving = false;
        bool quoteMoved = false;
        bool taskMoved = false;
    };

    ScrollStep advanceTextScroll() {
        ScrollStep result;
        const ULONGLONG now = GetTickCount64();
        if (scrollTickMs == 0) {
            scrollTickMs = now;
            return result;
        }
        const float dt = static_cast<float>(now - scrollTickMs) / 1000.0f;
        scrollTickMs = now;
        const bool scrollingIdleQuote = idleMode;
        if (!clientAnimations || (!scrollingIdleQuote && !media.playing))
            return result;

        const float mediaAreaWidth = textAreaWidth(kPopupWidthDip);
        const float idleAreaWidth = idleQuoteAreaWidth();
        taskbar_detail::MarqueeConfig infoCfg;
        infoCfg.speed = kPopupInfoScrollSpeed;
        infoCfg.returnSpeedScale = 1.35f;
        infoCfg.holdStartSec = 1.4f;
        infoCfg.holdEndSec = 1.1f;
        infoCfg.rampSec = 0.5f;
        infoCfg.loopGap = kPopupTextPaddingDip * 2.0f;
        infoCfg.loopRatioThreshold = 2.5f;
        infoCfg.mode = taskbar_detail::MarqueeMode::Auto;

        taskbar_detail::MarqueeConfig taskCfg = infoCfg;
        taskCfg.speed = kIdleTaskTitleScrollSpeed;
        taskCfg.holdStartSec = 0.35f;
        taskCfg.holdEndSec = 0.85f;
        taskCfg.rampSec = 0.4f;

        if (scrollingIdleQuote) {
            const auto quoteStep =
                idleQuoteScroll.advance(idleQuoteWidth, idleAreaWidth, dt, true, infoCfg);
            const auto sourceStep = idleQuoteSourceScroll.advance(
                idleQuoteSourceWidth, idleAreaWidth, dt, true, infoCfg);
            // 启动后的第一帧可能隔了一次较慢的整卡绘制。限制步长，避免标题突然跳一段。
            const auto taskStep = idleTaskTitleScroll.advance(
                idleTaskTitleWidth, idleTaskTitleAreaWidth(), std::min(dt, 0.02f),
                hoverIdleTask >= 0, taskCfg);
            result.quoteMoved = quoteStep.moved || sourceStep.moved;
            result.taskMoved = taskStep.moved;
            result.anyMoved = result.quoteMoved || result.taskMoved;
            result.anyMoving = quoteStep.moving || sourceStep.moving || taskStep.moving;
        } else {
            const auto titleStep =
                titleScroll.advance(titleWidth, mediaAreaWidth, dt, true, infoCfg);
            const auto artistStep =
                artistScroll.advance(artistWidth, mediaAreaWidth, dt, true, infoCfg);
            result.anyMoved = titleStep.moved || artistStep.moved;
            result.anyMoving = titleStep.moving || artistStep.moving;
        }
        return result;
    }

    void decodeCover() {
        coverDirty = false;
        coverBmp.Reset();
        auto* rt = renderer.renderTarget();
        if (!rt || !media.thumbnail || media.thumbnail->empty())
            return;

        HGLOBAL hglobal = GlobalAlloc(GHND, media.thumbnail->size());
        if (!hglobal)
            return;
        void* ptr = GlobalLock(hglobal);
        if (!ptr) {
            GlobalFree(hglobal);
            return;
        }
        std::memcpy(ptr, media.thumbnail->data(), media.thumbnail->size());
        GlobalUnlock(hglobal);

        Microsoft::WRL::ComPtr<IStream> stream;
        HRESULT hr = CreateStreamOnHGlobal(hglobal, TRUE, &stream);
        if (FAILED(hr) || !stream) {
            GlobalFree(hglobal);
            return;
        }
        Gdiplus::Bitmap bitmap(stream.Get());
        if (bitmap.GetLastStatus() != Gdiplus::Ok)
            return;

        UINT w = bitmap.GetWidth();
        UINT h = bitmap.GetHeight();
        const UINT targetPx = std::max(
            1u, static_cast<UINT>(std::ceil(kCoverSizeDip * scale())));
        Gdiplus::Bitmap scaled(static_cast<INT>(targetPx), static_cast<INT>(targetPx),
                               PixelFormat32bppPARGB);
        Gdiplus::Bitmap* pixels = &bitmap;
        if ((w > targetPx || h > targetPx) && scaled.GetLastStatus() == Gdiplus::Ok) {
            Gdiplus::Graphics graphics(&scaled);
            graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
            graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
            if (graphics.DrawImage(&bitmap,
                                   Gdiplus::Rect(0, 0, static_cast<INT>(targetPx),
                                                 static_cast<INT>(targetPx)),
                                   0, 0, static_cast<INT>(w), static_cast<INT>(h),
                                   Gdiplus::UnitPixel) == Gdiplus::Ok) {
                pixels = &scaled;
                w = targetPx;
                h = targetPx;
            }
        }

        Gdiplus::BitmapData data{};
        Gdiplus::Rect rect(0, 0, static_cast<INT>(w), static_cast<INT>(h));
        if (pixels->LockBits(&rect, Gdiplus::ImageLockModeRead, PixelFormat32bppPARGB,
                             &data) != Gdiplus::Ok) {
            return;
        }
        auto props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            static_cast<float>(dpi), static_cast<float>(dpi));
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> decoded;
        hr = rt->CreateBitmap(D2D1::SizeU(w, h), data.Scan0, data.Stride, &props, &decoded);
        if (SUCCEEDED(hr))
            coverBmp = std::move(decoded);
        pixels->UnlockBits(&data);
    }

    void decodeSourceIcon() {
        sourceIconDirty = false;
        auto* rt = renderer.renderTarget();
        if (media.sourceAppUserModelId.empty()) {
            sourceIconBmp.Reset();
            sourceIconLoadedFor.clear();
            return;
        }
        if (!rt)
            return;

        std::vector<BYTE> pixels;
        UINT width = 0;
        UINT height = 0;
        if (!platform_icon::readSourceIconPixels(media.sourceAppUserModelId, pixels, width,
                                                 height)) {
            if (sourceIconLoadedFor != media.sourceAppUserModelId) {
                sourceIconBmp.Reset();
                sourceIconLoadedFor.clear();
            }
            return;
        }

        const auto props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            static_cast<float>(dpi), static_cast<float>(dpi));
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> decoded;
        if (FAILED(rt->CreateBitmap(D2D1::SizeU(width, height), pixels.data(), width * 4,
                                    &props, &decoded)))
            return;

        // 只有新位图创建成功后才替换旧位图。切换期间路径解析或进程图标读取
        // 出现一次性失败时，仍然保留上一帧可用的 QQ 音乐图标。
        sourceIconBmp = std::move(decoded);
        sourceIconLoadedFor = media.sourceAppUserModelId;
    }

    void drawIdleQuickList(ID2D1DeviceContext* rt, float w, float top,
                           const IdlePresentation& content, bool updateHitTest) {
        if (!rt)
            return;
        if (!content.hasQuickPanel()) {
            if (updateHitTest) {
                idleListRect = {};
                idleScrollMax = 0.0f;
                pendingIdleScrollSync_ = {PendingIdleScrollSync::Action::Hide, 0.0f};
            }
            return;
        }
        const bool composited = updateHitTest && visibility.visible() && idleMode &&
                                !visibility.animating() && !categoryTransition.active() &&
                                !quickExpandTransition.active();
        if (composited && idleScrollView.animating())
            idleScrollOffset = idleScrollView.offset();
        layoutIdleList(w, top, &content);
        const float progress = idleQuickExpandProgress(content);
        media_popup_paint::drawIdleQuickTabs(pagePaintContext(), rt, w,
                                             idleQuickTabTop(top, progress, content), progress,
                                             content, updateHitTest);
        if (composited) {
            // 子滚动层与主弹窗共享 D2D/DComp 设备：不能在父表面 BeginDraw 尚未
            // EndDraw 时嵌套子层绘制、Commit 或 WaitForCommitCompletion。
            // 这里先登记同步请求，待 endSurfaceDraw() 结束后统一更新子层并提交。
            pendingIdleScrollSync_ = {PendingIdleScrollSync::Action::Show, w};
            if (idleScrollMax > 0.0f) {
                const float previousOpacity = brushSecondary->GetOpacity();
                rt->FillRoundedRectangle(D2D1::RoundedRect(idleScrollTrackRect, 1.5f, 1.5f),
                                          brushProgressTrack.Get());
                brushSecondary->SetOpacity(previousOpacity * 0.55f);
                rt->FillRoundedRectangle(D2D1::RoundedRect(idleScrollThumbRect, 1.5f, 1.5f),
                                          brushSecondary.Get());
                brushSecondary->SetOpacity(previousOpacity);
            }
        } else {
            // 离屏快照只负责绘制，不能提前隐藏仍在屏幕上显示的滚动层。
            if (updateHitTest)
                pendingIdleScrollSync_ = {PendingIdleScrollSync::Action::Hide, 0.0f};
            media_popup_paint::drawIdleQuickListContent(pagePaintContext(), rt, w, content);
        }
    }

    void syncIdleScrollViewAfterSurfaceDraw() {
        const auto sync = std::exchange(pendingIdleScrollSync_, {});
        if (sync.action == PendingIdleScrollSync::Action::None)
            return;
        if (sync.action == PendingIdleScrollSync::Action::Hide) {
            idleScrollView.setVisible(false);
            return;
        }
        // 收尾预绘制时保持滚动内容透明，避免它叠在仍可见的转场快照上。
        idleScrollView.setContentVisible(!categoryTransition.hasLayers() &&
                                         !quickExpandTransition.hasLayers());
        const float offsetXDip = dip(cardOffsetXPx);
        const float offsetYDip = dip(cardOffsetYPx);
        idleScrollView.layout(
            D2D1::RectF(idleListRect.left + offsetXDip,
                        idleListRect.top + cardOriginDip + offsetYDip,
                        idleListRect.right + offsetXDip,
                        idleListRect.bottom + cardOriginDip + offsetYDip),
            idleQuickListContentHeight(idle), dpi, false);
        if (!idleScrollView.animating())
            idleScrollView.setOffset(idleScrollOffset);
        idleScrollOffset = idleScrollView.offset();
        paintIdleScrollView(sync.widthDip);
    }

    void paintIdleScrollView(float widthDip) {
        const float offsetXDip = dip(cardOffsetXPx);
        const float offsetYDip = dip(cardOffsetYPx);
        idleScrollView.paint([&](fluent::FluentDialogSurface::Painter& painter,
                                 const D2D1_RECT_F& bounds, float position) {
            auto* target = static_cast<ID2D1DeviceContext*>(painter.target());
            D2D1_MATRIX_3X2_F saved{};
            target->GetTransform(&saved);
            target->SetTransform(D2D1::Matrix3x2F::Translation(
                offsetXDip, cardOriginDip + offsetYDip) * saved);
            const auto localBounds = D2D1::RectF(
                bounds.left - offsetXDip, bounds.top - cardOriginDip - offsetYDip,
                bounds.right - offsetXDip, bounds.bottom - cardOriginDip - offsetYDip);
            const float previous = idleScrollOffset;
            idleScrollOffset = position;
            media_popup_paint::drawIdleQuickListContent(pagePaintContext(), target, widthDip, idle,
                                                        &localBounds);
            idleScrollOffset = previous;
            target->SetTransform(saved);
        });
    }

    void drawIdle(ID2D1DeviceContext* rt, float w, bool updateHitTest) {
        if (!rt)
            return;
        D2D1_MATRIX_3X2_F contentTransform{};
        rt->GetTransform(&contentTransform);
        if (updateHitTest) {
            copyRect = {};
            idleQuickExpandRect = {};
        }
        const float quoteHeight =
            media_popup_paint::idleUnitHeight(idle, true, idle, idleQuoteLayout.Get(),
                                              idleQuoteHeight);
        const IdleLayout layout = idleLayout(idle, quoteHeight);

        if (idle.showText) {
            // 快速启动区域从底部向上覆盖每日一言；先裁掉被覆盖的旧内容，
            // 这样在半透明卡片或动态背景下也不会残留文字。
            rt->PushAxisAlignedClip(D2D1::RectF(0.0f, 0.0f, w, layout.expandButtonTop),
                                    D2D1_ANTIALIAS_MODE_ALIASED);
            media_popup_paint::drawText(
                rt, idle.showQuote ? L"每日一言" : L"欢迎", fmtIdleHeader.Get(),
                D2D1::RectF(20.0f, kIdleHeaderTopDip, w - 20.0f, kIdleHeaderBottomDip),
                brushText.Get());

            if (idleContentTransition.active && !categoryTransition.active()) {
                const float progress = idleContentTransitionProgress();
                if (progress >= 1.0f) {
                    idleContentTransition.active = false;
                    media_popup_paint::drawIdleQuoteUnit(pagePaintContext(), rt, w, idle, true);
                } else {
                    const float travel = w + 24.0f;
                    const float oldOffset = -travel * progress;
                    const float newOffset = travel * (1.0f - progress);
                    const float transitionBottom = std::min(layout.sourceTop + 18.0f,
                                                            layout.expandButtonTop);
                    if (transitionBottom > kIdleHeaderBottomDip) {
                        rt->PushAxisAlignedClip(D2D1::RectF(8.0f, kIdleHeaderBottomDip,
                                                            w - 8.0f, transitionBottom),
                                                D2D1_ANTIALIAS_MODE_ALIASED);
                        rt->SetTransform(D2D1::Matrix3x2F::Translation(oldOffset, 0.0f) * contentTransform);
                        media_popup_paint::drawIdleQuoteUnit(pagePaintContext(), rt, w,
                                                             idleContentTransition.from, false);
                        rt->SetTransform(D2D1::Matrix3x2F::Translation(newOffset, 0.0f) * contentTransform);
                        media_popup_paint::drawIdleQuoteUnit(pagePaintContext(), rt, w, idle, true);
                        rt->SetTransform(contentTransform);
                        rt->PopAxisAlignedClip();
                    }
                }
            } else {
                media_popup_paint::drawIdleQuoteUnit(pagePaintContext(), rt, w, idle, true);
            }

            media_popup_paint::drawIdleCopyButton(pagePaintContext(), rt, w, idle, updateHitTest);
            rt->PopAxisAlignedClip();

            if (updateHitTest && copyRect.right > copyRect.left &&
                copyRect.bottom > cardOriginDip + layout.expandButtonTop)
                copyRect = {};
        }

        media_popup_paint::drawIdleQuickHeader(pagePaintContext(), rt, w, layout.headerTop, idle,
                                               updateHitTest);
        drawIdleQuickList(rt, w, layout.listTop, idle, updateHitTest);
    }

    void drawPageArrow(ID2D1DeviceContext* rt, float w, PopupPage page,
                       bool updateHitTest) {
        if (updateHitTest)
            pageArrowRect = {};
        if (!rt || !playbackScene || !available || !idlePageAllowed() ||
            (page != PopupPage::Media && !(page == PopupPage::Idle && idlePanelManual)) ||
            (page == PopupPage::Media && volumePanelOn))
            return;

        const D2D1_RECT_F local = D2D1::RectF(w - 44.0f, 7.0f, w - 12.0f, 39.0f);
        if (updateHitTest)
            pageArrowRect = D2D1::RectF(local.left, cardOriginDip + local.top,
                                        local.right, cardOriginDip + local.bottom);
        // 高亮跟随视觉状态而不是命中测试标志：合成层路径（updateHitTest=false）
        // 必须画出与主表面一致的高亮，否则点击箭头触发转场时，按下/悬停高亮
        // 会在层挂载与撤层瞬间凭空消失/出现。
        if (hoverPageArrow || pressedPageArrow)
            media_popup_paint::drawAdaptiveControlSurface(pagePaintContext(), rt, local, 8.0f,
                                                          pressedPageArrow, page);
        media_popup_paint::drawChevron(
            rt, D2D1::Point2F((local.left + local.right) * 0.5f,
                              (local.top + local.bottom) * 0.5f),
            6.0f, brushSecondary.Get(), page == PopupPage::Media);
    }

    void drawVolumeControl(ID2D1DeviceContext* rt, float w, PopupPage page,
                           bool interactive) {
        // 图标固定在来源行右端，32 DIP 的命中区域与顶栏控件保持一致。
        const float cy = 23.0f;
        const bool arrowVisible = playbackScene && available && idlePageAllowed() &&
                                  page == PopupPage::Media;
        const float volumeRight = arrowVisible ? w - 52.0f : w - 6.0f;
        const D2D1_RECT_F localIconRect =
            D2D1::RectF(volumeRight - 32.0f, cy - 16.0f, volumeRight, cy + 16.0f);
        volumeIconRect = D2D1::RectF(
            localIconRect.left, localIconRect.top + cardOriginDip,
            localIconRect.right, localIconRect.bottom + cardOriginDip);

        // 滑块轨道目标矩形：图标左侧 112 DIP（与内嵌控件音量浮窗宽度相当）
        const float trackRight = localIconRect.left - 10.0f;
        const float trackLeft = trackRight - 112.0f;
        const D2D1_RECT_F localSliderRect =
            D2D1::RectF(trackLeft, cy - 2.0f, trackRight, cy + 2.0f);
        volumeSliderRect = D2D1::RectF(
            localSliderRect.left, localSliderRect.top + cardOriginDip,
            localSliderRect.right, localSliderRect.bottom + cardOriginDip);

        // easeOutCubic：展开从图标处向左长出，收起反向缩回
        const float t = volumeSliderT <= 0.0f
                            ? 0.0f
                            : 1.0f - std::pow(1.0f - volumeSliderT, 3.0f);
        if (t > 0.0f && volume.available) {
            const float revealLeft = trackRight - (trackRight - trackLeft) * t;
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(revealLeft, cy - 2.0f, trackRight, cy + 2.0f),
                                  2.0f, 2.0f),
                brushProgressTrack.Get());
            const float fraction = std::clamp(volume.percent, 0, 100) / 100.0f;
            const float fillRight = trackLeft + (trackRight - trackLeft) * fraction;
            const float fillLeft = std::max(trackLeft, revealLeft);
            if (fillRight > fillLeft)
                rt->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(fillLeft, cy - 2.0f, fillRight, cy + 2.0f),
                                      2.0f, 2.0f),
                    brushAccent.Get());
            if (fillRight >= revealLeft && brushTextOnAccent) {
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(fillRight, cy), 7.0f, 7.0f),
                                brushAccent.Get());
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(fillRight, cy), 2.8f, 2.8f),
                                brushTextOnAccent.Get());
            }
            // 数值随展开淡入，位于轨道左侧（右端预留超过旋钮半径的空隙，0% 时不贴 knob）
            const std::wstring expandedText = std::to_wstring(volume.percent) + L"%";
            brushSecondary->SetOpacity(t);
            media_popup_paint::drawText(
                rt, expandedText, fmtTimeRight.Get(),
                D2D1::RectF(trackLeft - 58.0f, cy - 12.0f, trackLeft - 12.0f, cy + 12.0f),
                brushSecondary.Get());
            brushSecondary->SetOpacity(1.0f);
        } else {
            // 收起状态：数值在图标左侧
            const std::wstring text =
                volume.available ? std::to_wstring(volume.percent) + L"%" : L"--";
            media_popup_paint::drawText(
                rt, text, fmtTimeRight.Get(),
                D2D1::RectF(volumeIconRect.left - 52.0f, cy - 12.0f,
                            volumeIconRect.left - 6.0f, cy + 12.0f),
                volume.available ? brushSecondary.Get() : brushDisabled.Get());
        }

        // 图标悬浮底：与播放键一致的圆形
        const bool iconEnabled = volumeIconEnabled();
        if (iconEnabled && ((interactive && (hoverVolume || pressedVolume)) || volumeSliderOn ||
                            volumePanelOn)) {
            media_popup_paint::drawAdaptiveControlSurface(pagePaintContext(), rt, localIconRect,
                                                          16.0f, pressedVolume, page);
        }
        const float iconCx = (localIconRect.left + localIconRect.right) * 0.5f;
        // 只有其他应用可控时显示普通音量图标，避免被误读为当前播放器已静音。
        const int level = !volume.available ? (iconEnabled ? 3 : 0)
                          : volume.muted     ? 0
                          : volume.percent == 0 ? 1
                          : volume.percent < 50 ? 2
                                                : 3;
        media_control::drawVolume(
            rt, D2D1::Point2F(iconCx, cy), 7.0f,
            iconEnabled ? brushSecondary.Get() : brushDisabled.Get(), level);
    }

    // ---- 音量面板 ----
    // 打开中或正在关闭的转场期间都不响应媒体内容的点击。
    bool volumePanelBlocksMedia() const {
        return volumePanelOn || volumePanelTransition.active();
    }

    // 音量图标可点：当前播放器可控，或开启了其他应用且有可控应用；面板打开时始终可关闭。
    bool volumeIconEnabled() const {
        return volume.available ||
               (otherVolumes.enabled() && (!otherVolumes.empty() || volumePanelOn));
    }

    media_popup_detail::VolumePanelLayout currentVolumePanelLayout() const {
        return volumePanelLayout(kPopupWidthDip, otherVolumes.rows().size());
    }

    bool volumePanelInteractive() const {
        return volumePanelOn && !layerTransitionActive() && currentPage() == PopupPage::Media;
    }

    VolumeRowGeometry volumePanelRowGeometry(const VolumePanelLayout& layout, int row) const {
        return volumeRowGeometry(row == kVolumeRowCurrent
                                     ? layout.currentRow
                                     : volumeOtherRowRect(layout, static_cast<size_t>(row),
                                                          volumePanelScroll));
    }

    bool volumePanelRowEnabled(int row) const {
        if (row == kVolumeRowCurrent)
            return volume.available;
        const auto& rows = otherVolumes.rows();
        return row >= 0 && static_cast<size_t>(row) < rows.size() &&
               rows[static_cast<size_t>(row)].present;
    }

    // 命中可拖动的滑块所在行；y 为客户区坐标。
    int hitVolumePanelTrack(float x, float y) const {
        if (!volumePanelInteractive())
            return kVolumeRowNone;
        const auto layout = currentVolumePanelLayout();
        const float localY = y - cardOriginDip;
        const int row =
            volumeRowAt(layout, otherVolumes.rows().size(), localY, volumePanelScroll);
        if (row == kVolumeRowNone || !volumePanelRowEnabled(row) ||
            !hitVolumeRowTrack(volumePanelRowGeometry(layout, row), x, localY))
            return kVolumeRowNone;
        return row;
    }

    // 命中其他应用的图标（点击切换静音）。
    int hitVolumePanelIcon(float x, float y) const {
        if (!volumePanelInteractive())
            return kVolumeRowNone;
        const auto layout = currentVolumePanelLayout();
        const float localY = y - cardOriginDip;
        const int row =
            volumeRowAt(layout, otherVolumes.rows().size(), localY, volumePanelScroll);
        if (row < 0 || !volumePanelRowEnabled(row) ||
            !hitVolumeRowIcon(volumePanelRowGeometry(layout, row), x, localY))
            return kVolumeRowNone;
        return row;
    }

    bool pointInVolumePanel(float y) const {
        return volumePanelOn && y - cardOriginDip >= currentVolumePanelLayout().currentRow.top;
    }

    void clampVolumePanelScroll() {
        const float maxScroll = currentVolumePanelLayout().maxScroll;
        volumePanelScroll = std::clamp(volumePanelScroll, 0.0f, maxScroll);
        if (volumePanelScrollStartMs != 0 && volumePanelScrollTo > maxScroll)
            setVolumePanelScrollTarget(maxScroll);
    }

    void setVolumePanelScrollTarget(float target) {
        target = std::clamp(target, 0.0f, currentVolumePanelLayout().maxScroll);
        if (!clientAnimations || !hwnd || !volumePanelOn || !visibility.visible() ||
            visibility.animating() || std::fabs(target - volumePanelScroll) < 0.5f) {
            volumePanelScroll = target;
            volumePanelScrollStartMs = 0;
            stopPanelScrollFramesIfIdle();
            return;
        }
        volumePanelScrollFrom = volumePanelScroll;
        volumePanelScrollTo = target;
        volumePanelScrollStartMs = runtime_log::uiTimeMs();
        startPanelScrollFrames();
    }

    void finishVolumePanelScroll() {
        if (volumePanelScrollStartMs == 0)
            return;
        volumePanelScroll = volumePanelScrollTo;
        volumePanelScrollStartMs = 0;
    }

    void resetVolumePanelScroll() {
        volumePanelScroll = 0.0f;
        volumePanelScrollStartMs = 0;
        stopPanelScrollFramesIfIdle();
    }

    // 返回本帧滚动位置是否推进。
    bool advanceVolumePanelScroll() {
        if (volumePanelScrollStartMs == 0)
            return false;
        const float t = std::clamp(
            static_cast<float>(runtime_log::uiTimeMs() - volumePanelScrollStartMs) /
                kVolumePanelScrollMs,
            0.0f, 1.0f);
        const float eased = 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
        volumePanelScroll =
            volumePanelScrollFrom + (volumePanelScrollTo - volumePanelScrollFrom) * eased;
        if (t >= 1.0f)
            finishVolumePanelScroll();
        return true;
    }

    // 指针位于面板内或拖动期间冻结其他应用的顺序与行数。
    void syncVolumePanelFrozen(bool pointerInPanel) {
        if (otherVolumes.setFrozen(volumePanelOn && (pointerInPanel || volumeDragging))) {
            clampVolumePanelScroll();
            renderOrDefer();
        }
    }

    void applyVolumePanelDragAt(float x) {
        if (volumePanelDrag == kVolumeRowNone)
            return;
        const int percent =
            volumePercentAt(volumePanelRowGeometry(currentVolumePanelLayout(), volumePanelDrag), x);
        if (volumePanelDrag == kVolumeRowCurrent) {
            if (volume.available)
                applyCurrentVolume(percent);
            return;
        }
        sendOtherVolumeRequest(
            otherVolumes.setPercent(static_cast<size_t>(volumePanelDrag), percent));
    }

    void sendOtherVolumeRequest(const std::optional<OtherAppVolumeRequest>& request) {
        if (!request)
            return;
        renderOrDefer();
        if (onOtherAppVolume)
            onOtherAppVolume(*request);
    }

    void endVolumePanelDrag() {
        volumePanelDrag = kVolumeRowNone;
        volumeDragging = false;
        if (hwnd && GetCapture() == hwnd)
            ReleaseCapture();
    }

    bool cursorInVolumePanel() const {
        POINT point{};
        if (!hwnd || !cursorInsidePopupCard() || !GetCursorPos(&point) ||
            !ScreenToClient(hwnd, &point))
            return false;
        return pointInVolumePanel(clientDipY(point.y));
    }

    // 目标消失等被动结束音量拖动：标志先于释放捕获清除，WM_CAPTURECHANGED 不再收尾，
    // 这里按指针位置重新冻结面板列表，并恢复延迟隐藏。
    void cancelVolumeDrag() {
        if (!volumeDragging)
            return;
        endVolumePanelDrag();
        syncVolumePanelFrozen(cursorInVolumePanel());
        popupHover = cursorInsidePopupCard();
        scheduleHide();
    }

    void toggleVolumePanel() {
        // 再次点击时先把上一目标交接到主表面，再从该状态反向转场。
        if (volumePanelTransition.active())
            finishLayerTransition(volumePanelTransition, kVolumePanelTimer);
        volumePanelOn = !volumePanelOn;
        // 两个面板互斥：打开音量面板时歌词面板直接收起，转场旧层改为绘制歌词列表，
        // 避免先闪回歌曲信息。
        volumePanelFromLyricPanel = volumePanelOn && lyricPanelOn;
        if (volumePanelOn) {
            closeLyricPanelImmediate();
            resetVolumePanelScroll();
            hoverButton = -1;
            pressedButton = -1;
            hoverPageArrow = false;
            // 面板覆盖媒体内容，进行中的切歌覆盖层与根动画直接结束。
            songTransitionPending = false;
            cancelSongAnimation();
        } else {
            otherVolumes.setFrozen(false);
        }
        runtime_log::writef(L"[action][media-popup] volume-panel %s others=%zu",
                            volumePanelOn ? L"open" : L"close", otherVolumes.rows().size());
        // 交叉淡入淡出交给合成器按刷新率执行：render() 按新状态装层，主表面在
        // 转场期间保持旧画面，定时器在动画到达终点后收尾交接。
        if (!clientAnimations || !hwnd || !visibility.visible() || visibility.animating()) {
            renderOrDefer();
            return;
        }
        volumePanelTransition.begin();
        SetTimer(hwnd, kVolumePanelTimer, static_cast<UINT>(kVolumePanelMs) + 32, nullptr);
        render();
    }

    // 不经过渡关闭（翻页、隐藏、功能关闭）。
    void closeVolumePanelImmediate() {
        if (volumePanelDrag != kVolumeRowNone)
            endVolumePanelDrag();
        volumePanelOn = false;
        stopVolumePanelTransition();
        resetVolumePanelScroll();
        otherVolumes.reset();
    }

    // 图标位图按像素缓冲复用；行变化时整批替换，未变化的位图保留。
    void syncVolumePanelIcons(ID2D1DeviceContext* rt) {
        const auto& rows = otherVolumes.rows();
        bool same = rows.size() == volumePanelIconSources.size();
        for (size_t i = 0; same && i < rows.size(); ++i)
            same = rows[i].app.iconPixels == volumePanelIconSources[i];
        if (same || !rt)
            return;
        const auto props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        std::vector<Microsoft::WRL::ComPtr<ID2D1Bitmap>> nextIcons;
        std::vector<std::shared_ptr<const std::vector<uint8_t>>> nextSources;
        nextIcons.reserve(rows.size());
        nextSources.reserve(rows.size());
        for (const auto& row : rows) {
            const auto& app = row.app;
            Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
            for (size_t i = 0; i < volumePanelIconSources.size(); ++i) {
                if (app.iconPixels && volumePanelIconSources[i] == app.iconPixels) {
                    bitmap = volumePanelIcons[i];
                    break;
                }
            }
            if (!bitmap && app.iconPixels && app.iconWidth > 0 && app.iconHeight > 0 &&
                app.iconPixels->size() >= static_cast<size_t>(app.iconWidth) * app.iconHeight * 4)
                rt->CreateBitmap(D2D1::SizeU(app.iconWidth, app.iconHeight),
                                 app.iconPixels->data(), app.iconWidth * 4, &props, &bitmap);
            nextIcons.push_back(std::move(bitmap));
            nextSources.push_back(app.iconPixels);
        }
        volumePanelIcons = std::move(nextIcons);
        volumePanelIconSources = std::move(nextSources);
    }

    void drawVolumePanelContent(ID2D1DeviceContext* rt, float w) {
        syncVolumePanelIcons(rt);
        const auto layout = volumePanelLayout(w, otherVolumes.rows().size());
        const float scroll = std::clamp(volumePanelScroll, 0.0f, layout.maxScroll);
        std::wstring currentName = sourceLabel(media.sourceAppUserModelId);
        if (currentName.empty())
            currentName = L"当前播放器";
        media_popup_paint::drawVolumePanel(
            pagePaintContext(), rt,
            {layout, volume, currentName, otherVolumes.rows(), volumePanelIcons,
             fmtVolumeName.Get(), scroll, volumePanelDrag});
    }

    // 音量面板转场：固定背景层为卡片底板、来源行、音量图标与翻页箭头；层 0 为来源行以下的
    // 媒体内容，层 1 为面板内容。两层整卡大小、只画一次，打开时层 0 淡出、层 1
    // 自下方少量上移并淡入，关闭时反向；终点状态与主表面稳态绘制一致。
    bool startVolumePanelLayerTransition(float w) {
        if (!hwnd || cardWidthPx <= 0 || cardHeightPx <= 0 ||
            !renderer.ensureTransitionLayers(cardWidthPx, cardHeightPx, cardWidthPx,
                                             cardHeightPx, kPopupCornerDip * scale()))
            return false;
        const float s = scale();
        const float baseY = cardOriginDip * s;
        if (!renderer.ensureTransitionBackdrop(cardWidthPx, cardHeightPx, baseY,
                                               kPopupCornerDip * s))
            return false;
        if (auto* dc = renderer.beginTransitionBackdropDraw()) {
            drawCardBackground(dc, w, popupHeightDip(), PopupPage::Media, false);
            media_popup_paint::drawSource(pagePaintContext(), dc);
            drawVolumeControl(dc, w, PopupPage::Media, false);
            drawPageArrow(dc, w, PopupPage::Media, false);
            if (!renderer.endTransitionBackdropDraw(dc))
                return false;
        } else {
            return false;
        }
        if (auto* dc = renderer.beginTransitionLayerDraw(0)) {
            if (volumePanelFromLyricPanel) {
                drawLyricPanelContent(dc, w);
                media_popup_paint::drawMediaButtons(pagePaintContext(), dc, media);
            } else {
                media_popup_paint::drawMediaBody(pagePaintContext(), dc, w, false);
            }
            drawLyricToggle(dc);
            volumePanelFromLyricPanel = false;
            if (!renderer.endTransitionLayerDraw(0, dc))
                return false;
        } else {
            return false;
        }
        if (auto* dc = renderer.beginTransitionLayerDraw(1)) {
            drawVolumePanelContent(dc, w);
            if (!renderer.endTransitionLayerDraw(1, dc))
                return false;
        } else {
            return false;
        }

        // 与页面互切相同的两段提交：新表面先以透明状态进入合成树，再转可见并启动动画。
        renderer.commit();
        renderer.waitForCommitCompletion();
        const bool opening = volumePanelOn;
        const float travel = kVolumePanelTravelDip * s;
        const float durationSec = kVolumePanelMs / 1000.0f;
        if (!renderer.showTransitionBackdrop() ||
            !renderer.animateTransitionLayer(0, baseY, baseY, opening ? 1.0f : 0.0f,
                                             opening ? 0.0f : 1.0f, durationSec) ||
            !renderer.animateTransitionLayer(1, opening ? baseY + travel : baseY,
                                             opening ? baseY : baseY + travel,
                                             opening ? 0.0f : 1.0f, opening ? 1.0f : 0.0f,
                                             durationSec))
            return false;
        volumePanelTransition.markComposited();
        renderer.commit();
        return true;
    }

    // ---- 歌词面板 ----
    // 打开中或正在关闭的转场期间，歌曲信息与进度条不响应点击，也不播放切歌转场。
    bool lyricPanelBlocksMedia() const {
        return lyricPanelOn || lyricPanelTransition.active();
    }

    std::size_t lyricLineCount() const { return lyricLines ? lyricLines->size() : 0; }

    std::span<const MediaPopupLyricLine> lyricLineSpan() const {
        return lyricLines ? std::span<const MediaPopupLyricLine>(*lyricLines)
                          : std::span<const MediaPopupLyricLine>();
    }

    // 只有能跳转进度的播放器允许点击歌词，判定与进度条一致。
    bool lyricSeekAvailable() const {
        return available && media.canSeek && media.durationMs > 0;
    }

    media_popup_detail::LyricPanelLayout currentLyricPanelLayout() const {
        return lyricPanelLayout(kPopupWidthDip, mediaLayout_.buttons[1].top - cardOriginDip);
    }

    bool lyricPanelInteractive() const {
        return lyricPanelOn && !layerTransitionActive() && currentPage() == PopupPage::Media;
    }

    bool pointInLyricPanel(float x, float y) const {
        return lyricPanelInteractive() &&
               contains(currentLyricPanelLayout().list, x, y - cardOriginDip);
    }

    // 可点击跳转的歌词行；y 为客户区坐标。
    int hitLyricLine(float x, float y) const {
        if (!lyricPanelInteractive() || !lyricSeekAvailable())
            return -1;
        return lyricRowAt(currentLyricPanelLayout(), lyricLineCount(), x, y - cardOriginDip,
                          lyricScroll);
    }

    bool hitLyricButton(float x, float y) const {
        return lyricPanelEnabled && available && !categoryTransition.active() &&
               currentPage() == PopupPage::Media && !volumePanelBlocksMedia() &&
               contains(mediaLayout_.lyricButton, x, y);
    }

    void refreshLyricHover() {
        POINT point{};
        int line = -1;
        if (hwnd && cursorInsidePopupCard() && GetCursorPos(&point) &&
            ScreenToClient(hwnd, &point))
            line = hitLyricLine(clientDipX(point.x), clientDipY(point.y));
        hoverLyricLine = line;
    }

    void setLyricScrollTarget(float target, bool animate) {
        target = std::clamp(target, 0.0f, lyricMaxScroll(lyricLineCount()));
        if (!animate || !clientAnimations || !hwnd || !lyricPanelOn || !visibility.visible() ||
            visibility.animating() || std::fabs(target - lyricScroll) < 0.5f) {
            lyricScroll = target;
            lyricScrollStartMs = 0;
            stopPanelScrollFramesIfIdle();
            return;
        }
        lyricScrollFrom = lyricScroll;
        lyricScrollTo = target;
        lyricScrollStartMs = runtime_log::uiTimeMs();
        startPanelScrollFrames();
    }

    // 帧节拍跟随卡片所在显示器的真实刷新率；读取失败时按 60Hz。
    double panelScrollFrameInterval() {
        if (panelScrollFrameMs > 0.0)
            return panelScrollFrameMs;
        double hz = 60.0;
        if (hwnd)
            hz = taskbar_detail::queryDisplayRefreshHz(
                MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST));
        panelScrollFrameMs = 1000.0 / std::max(24.0, hz);
        return panelScrollFrameMs;
    }

    bool anyPanelScrollAnimating() const {
        return lyricScrollStartMs != 0 || volumePanelScrollStartMs != 0;
    }

    void syncAnimationFrames() {
        if (!hwnd || !visibility.visible() || visibility.animating()) {
            stopPanelScrollFrames();
            return;
        }
        const bool panelScrolling = anyPanelScrollAnimating();
        const bool highFreq =
            panelScrolling || volumeSliderAnimating || (scrollTimerRunning && scrollTimerHighFreq);
        const bool anyActive = highFreq || scrollTimerRunning || albumGlowTimerRunning;
        if (!anyActive) {
            stopPanelScrollFrames();
            return;
        }
        const double targetMs =
            highFreq ? panelScrollFrameInterval() : static_cast<double>(kScrollTimerMs);
        if (panelScrollFramesRunning) {
            panelScrollFrames.setSchedule(targetMs, true);
            return;
        }
        panelScrollFramesRunning =
            panelScrollFrames.start(hwnd, kPanelScrollFrameMessage, targetMs, true);
        if (!panelScrollFramesRunning) {
            // 帧调度器不可用时直接落到目标位置，不退回低精度动画。
            if (lyricScrollStartMs != 0) {
                lyricScroll = lyricScrollTo;
                lyricScrollStartMs = 0;
            }
            finishVolumePanelScroll();
            if (volumeSliderAnimating) {
                volumeSliderT = volumeSliderOpening ? 1.0f : 0.0f;
                volumeSliderAnimating = false;
                volumeSliderTickMs = 0;
            }
            scrollTimerRunning = false;
            scrollTimerHighFreq = false;
            scrollAnyMoving = false;
            albumGlowTimerRunning = false;
        }
    }

    void startPanelScrollFrames() { syncAnimationFrames(); }

    void stopPanelScrollFrames() {
        if (!panelScrollFramesRunning)
            return;
        panelScrollFrames.stop();
        panelScrollFramesRunning = false;
        MSG message{};
        while (hwnd && PeekMessageW(&message, hwnd, kPanelScrollFrameMessage,
                                    kPanelScrollFrameMessage, PM_REMOVE)) {
        }
    }

    // 全部动画结束后停止统一帧调度。
    void stopPanelScrollFramesIfIdle() { syncAnimationFrames(); }

    // 返回本帧滚动位置是否推进。
    bool advanceLyricScroll() {
        if (lyricScrollStartMs == 0)
            return false;
        const float t = std::clamp(
            static_cast<float>(runtime_log::uiTimeMs() - lyricScrollStartMs) / kLyricScrollMs,
            0.0f, 1.0f);
        const float eased = 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
        lyricScroll = lyricScrollFrom + (lyricScrollTo - lyricScrollFrom) * eased;
        if (t >= 1.0f) {
            lyricScroll = lyricScrollTo;
            lyricScrollStartMs = 0;
        }
        refreshLyricHover();
        return true;
    }

    void followCurrentLyric(bool animate) {
        if (!lyricManualScroll)
            setLyricScrollTarget(lyricScrollForLine(currentLyricLine), animate);
    }

    // 返回是否需要重绘歌词面板。
    bool applyLyricLine(int line) {
        if (line == currentLyricLine)
            return false;
        currentLyricLine = line;
        if (!lyricPanelOn)
            return false;
        followCurrentLyric(true);
        return true;
    }

    void scrollLyricsBy(float delta) {
        if (!hwnd || lyricLineCount() == 0)
            return;
        lyricManualScroll = true;
        const float base = lyricScrollStartMs != 0 ? lyricScrollTo : lyricScroll;
        setLyricScrollTarget(base + delta, true);
        SetTimer(hwnd, kLyricFollowTimer, kLyricFollowResumeMs, nullptr);
        refreshLyricHover();
        renderOrDefer();
    }

    void resumeLyricFollow() {
        if (hwnd)
            KillTimer(hwnd, kLyricFollowTimer);
        if (!lyricManualScroll)
            return;
        lyricManualScroll = false;
        followCurrentLyric(true);
        renderOrDefer();
    }

    void resetLyricScrollState() {
        if (hwnd)
            KillTimer(hwnd, kLyricFollowTimer);
        lyricScrollStartMs = 0;
        stopPanelScrollFramesIfIdle();
        lyricManualScroll = false;
        hoverLyricLine = -1;
        pressedLyricLine = -1;
        lyricScroll = std::clamp(lyricScrollForLine(currentLyricLine), 0.0f,
                                 lyricMaxScroll(lyricLineCount()));
    }

    void toggleLyricPanel() {
        // 再次点击时先把上一目标交接到主表面，再从该状态反向转场。
        if (lyricPanelTransition.active())
            finishLayerTransition(lyricPanelTransition, kLyricPanelTimer);
        lyricPanelOn = !lyricPanelOn;
        resetLyricScrollState();
        if (lyricPanelOn) {
            // 面板覆盖歌曲信息，进行中的切歌覆盖层与根动画直接结束。
            songTransitionPending = false;
            cancelSongAnimation();
        }
        runtime_log::writef(L"[action][media-popup] lyric-panel %s lines=%zu",
                            lyricPanelOn ? L"open" : L"close", lyricLineCount());
        if (!clientAnimations || !hwnd || !visibility.visible() || visibility.animating()) {
            renderOrDefer();
            return;
        }
        lyricPanelTransition.begin();
        SetTimer(hwnd, kLyricPanelTimer, static_cast<UINT>(kVolumePanelMs) + 32, nullptr);
        render();
    }

    // 不经过渡收起（翻页、隐藏、打开音量面板、关闭设置）。
    void closeLyricPanelImmediate() {
        lyricPanelOn = false;
        hoverLyricButton = false;
        pressedLyricButton = false;
        stopLyricPanelTransition();
        resetLyricScrollState();
    }

    void drawLyricPanelContent(ID2D1DeviceContext* rt, float w) {
        const auto layout = lyricPanelLayout(w, mediaLayout_.buttons[1].top - cardOriginDip);
        media_popup_paint::drawLyricPanel(
            pagePaintContext(), rt,
            {layout, lyricLineSpan(), lyricPlaceholder, fmtLyric.Get(), fmtLyricCurrent.Get(),
             brushLyricEdgeFade.Get(), lyricScroll, currentLyricLine, hoverLyricLine,
             pressedLyricLine});
    }

    void drawLyricToggle(ID2D1DeviceContext* rt) {
        if (!lyricPanelEnabled)
            return;
        const auto& hit = mediaLayout_.lyricButton;
        media_popup_paint::drawLyricButton(
            pagePaintContext(), rt,
            D2D1::RectF(hit.left, hit.top - cardOriginDip, hit.right, hit.bottom - cardOriginDip),
            available, lyricPanelOn, hoverLyricButton, pressedLyricButton, lyricIcon);
    }

    // 歌词面板转场：固定背景层为卡片底板、来源行、音量图标、翻页箭头与播放按钮；层 0 为
    // 歌曲信息与进度，层 1 为歌词列表。交叉淡入淡出方式与音量面板一致，播放按钮保持不动。
    bool startLyricPanelLayerTransition(float w) {
        if (!hwnd || cardWidthPx <= 0 || cardHeightPx <= 0 ||
            !renderer.ensureTransitionLayers(cardWidthPx, cardHeightPx, cardWidthPx,
                                             cardHeightPx, kPopupCornerDip * scale()))
            return false;
        const float s = scale();
        const float baseY = cardOriginDip * s;
        if (!renderer.ensureTransitionBackdrop(cardWidthPx, cardHeightPx, baseY,
                                               kPopupCornerDip * s))
            return false;
        if (auto* dc = renderer.beginTransitionBackdropDraw()) {
            drawCardBackground(dc, w, popupHeightDip(), PopupPage::Media, false);
            media_popup_paint::drawSource(pagePaintContext(), dc);
            drawVolumeControl(dc, w, PopupPage::Media, false);
            drawPageArrow(dc, w, PopupPage::Media, false);
            media_popup_paint::drawMediaButtons(pagePaintContext(), dc, media);
            drawLyricToggle(dc);
            if (!renderer.endTransitionBackdropDraw(dc))
                return false;
        } else {
            return false;
        }
        if (auto* dc = renderer.beginTransitionLayerDraw(0)) {
            media_popup_paint::drawMediaInfo(pagePaintContext(), dc, w, false);
            if (!renderer.endTransitionLayerDraw(0, dc))
                return false;
        } else {
            return false;
        }
        if (auto* dc = renderer.beginTransitionLayerDraw(1)) {
            drawLyricPanelContent(dc, w);
            if (!renderer.endTransitionLayerDraw(1, dc))
                return false;
        } else {
            return false;
        }

        renderer.commit();
        renderer.waitForCommitCompletion();
        const bool opening = lyricPanelOn;
        const float travel = kVolumePanelTravelDip * s;
        const float durationSec = kVolumePanelMs / 1000.0f;
        if (!renderer.showTransitionBackdrop() ||
            !renderer.animateTransitionLayer(0, baseY, baseY, opening ? 1.0f : 0.0f,
                                             opening ? 0.0f : 1.0f, durationSec) ||
            !renderer.animateTransitionLayer(1, opening ? baseY + travel : baseY,
                                             opening ? baseY : baseY + travel,
                                             opening ? 0.0f : 1.0f, opening ? 1.0f : 0.0f,
                                             durationSec))
            return false;
        lyricPanelTransition.markComposited();
        renderer.commit();
        return true;
    }

    void drawIdleSnapshot(ID2D1DeviceContext* rt, float w, const IdlePresentation& content) {
        Microsoft::WRL::ComPtr<IDWriteTextLayout> snapshotQuoteLayout;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> snapshotSourceLayout;
        float snapshotQuoteWidth = 0.0f;
        float snapshotQuoteHeight = 0.0f;
        float snapshotSourceWidth = 0.0f;
        float snapshotSourceHeight = 0.0f;
        media_popup_paint::createMeasuredTextLayout(
            renderer.dwrite(), content.sentence, fmtIdleQuote.Get(), 42.0f,
            snapshotQuoteLayout.GetAddressOf(), snapshotQuoteWidth, snapshotQuoteHeight);
        snapshotQuoteHeight = std::min(42.0f, snapshotQuoteHeight);
        media_popup_paint::createMeasuredTextLayout(
            renderer.dwrite(), content.source, fmtIdleSource.Get(), 18.0f,
            snapshotSourceLayout.GetAddressOf(), snapshotSourceWidth, snapshotSourceHeight);
        snapshotSourceHeight = std::min(18.0f, snapshotSourceHeight);
        const float quoteHeight = snapshotQuoteLayout
                                       ? std::max(18.0f, snapshotQuoteHeight)
                                       : 18.0f;
        const IdleLayout layout = idleLayout(content, quoteHeight);

        if (content.showText) {
            rt->PushAxisAlignedClip(D2D1::RectF(0.0f, 0.0f, w, layout.expandButtonTop),
                                    D2D1_ANTIALIAS_MODE_ALIASED);
            media_popup_paint::drawText(
                rt, content.showQuote ? L"每日一言" : L"欢迎", fmtIdleHeader.Get(),
                D2D1::RectF(20.0f, kIdleHeaderTopDip, w - 20.0f, kIdleHeaderBottomDip),
                brushText.Get());
            media_popup_paint::drawIdleQuoteText(
                pagePaintContext(), rt, w, content, quoteHeight, snapshotQuoteLayout.Get(),
                snapshotQuoteWidth, snapshotQuoteHeight, categorySnapshot.idleQuoteScrollOffset,
                categorySnapshot.idleQuoteScrollDualCopy, snapshotSourceLayout.Get(),
                snapshotSourceWidth, snapshotSourceHeight,
                categorySnapshot.idleQuoteSourceScrollOffset,
                categorySnapshot.idleQuoteSourceScrollDualCopy);
            media_popup_paint::drawIdleCopyButton(pagePaintContext(), rt, w, content, false);
            rt->PopAxisAlignedClip();
        }

        media_popup_paint::drawIdleQuickHeader(pagePaintContext(), rt, w, layout.headerTop, content,
                                               false);
        const float savedScrollOffset = idleScrollOffset;
        idleScrollOffset = categorySnapshot.idleScrollOffset;
        drawIdleQuickList(rt, w, layout.listTop, content, false);
        idleScrollOffset = savedScrollOffset;
    }

    void drawPageContent(ID2D1DeviceContext* rt, float w, PopupPage page, bool oldLayer,
                         bool updateHitTest, bool useCachedLayers) {
        if (page == PopupPage::Idle) {
            if (oldLayer && categorySnapshot.from == PopupPage::Idle)
                drawIdleSnapshot(rt, w, categorySnapshot.idle);
            else
                drawIdle(rt, w, updateHitTest);
        } else {
            if (oldLayer && categorySnapshot.from == PopupPage::Media)
                media_popup_paint::drawMediaSnapshot(pagePaintContext(), rt, w,
                                                     categorySnapshot.media, useCachedLayers);
            else
                media_popup_paint::drawMediaContent(pagePaintContext(), rt, w, useCachedLayers);
        }
    }

    void drawPageLayer(ID2D1DeviceContext* rt, float w, PopupPage page, bool oldLayer,
                       bool updateHitTest, bool useCachedLayers) {
        // 音量面板覆盖来源行以下的媒体内容，来源行与音量图标照常绘制。
        if (page == PopupPage::Media && !oldLayer && volumePanelOn) {
            media_popup_paint::drawSource(pagePaintContext(), rt);
            drawVolumePanelContent(rt, w);
        } else if (page == PopupPage::Media && !oldLayer && lyricPanelOn) {
            // 歌词面板替换歌曲信息与进度，播放按钮保留。
            media_popup_paint::drawSource(pagePaintContext(), rt);
            drawLyricPanelContent(rt, w);
            media_popup_paint::drawMediaButtons(pagePaintContext(), rt, media);
            drawLyricToggle(rt);
        } else {
            drawPageContent(rt, w, page, oldLayer, updateHitTest, useCachedLayers);
            if (page == PopupPage::Media)
                drawLyricToggle(rt);
        }
        if (page == PopupPage::Media)
            drawVolumeControl(rt, w, page, updateHitTest);
        drawPageArrow(rt, w, page, updateHitTest);
    }

    void drawCardBackground(ID2D1DeviceContext* rt, float w, float h, PopupPage page,
                            bool useCachedLayer) {
        if (!rt)
            return;

        D2D1_COLOR_F previousFill{};
        if (brushBackground)
            previousFill = brushBackground->GetColor();
        const MediaPopupBackground mode = backgroundModeForPage(page);
        const bool dark = fluent::isDarkMode(fluent::ThemeTarget::Window);
        const bool micaMode = card_style::usesWallpaperMaterial(mode);
        const bool micaReady = micaMode && ensureMicaTexture(page);
        const bool acrylic = card_style::isLiveBackdropMaterial(mode);
        const bool backdropReady = acrylic && backdrop.hasBackdrop();
        if (brushBackground) {
            if (micaMode) {
                brushBackground->SetColor(card_style::micaFallbackFill(mode, dark));
            } else {
                brushBackground->SetColor(
                    acrylic && !backdropReady
                        ? fluent::palette(fluent::ThemeTarget::Window).cardFillSolid
                        : cardFillForPage(page));
            }
        }
        if (acrylic)
            backdrop.drawBackdrop(rt, w, h, backdropReady, useCachedLayer);

        const auto card = D2D1::RoundedRect(D2D1::RectF(0.0f, 0.0f, w, h),
                                             kPopupCornerDip, kPopupCornerDip);
        if (micaReady)
            micaTexture.draw(rt, card);
        else
            rt->FillRoundedRectangle(card, brushBackground.Get());
        if (albumGlowActiveForPage(page))
            drawAlbumGlow(rt, card);
        // 卡片外缘不画描边：与资源浮窗统一为“无外描边 + 根阴影”。

        // 页面切换不再重建画笔；目标页的文字对比色要在主表面接管前
        // 由当前页面显式恢复，避免复用上一页画笔颜色。
        applyTextContrastForPage(page);

        if (brushBackground)
            brushBackground->SetColor(previousFill);
    }

    void drawCategoryContentLayer(ID2D1DeviceContext* rt, float w, PopupPage page,
                                  bool oldLayer) {
        if (!rt)
            return;

        D2D1_COLOR_F previousText{};
        D2D1_COLOR_F previousSecondary{};
        D2D1_COLOR_F previousDisabled{};
        D2D1_COLOR_F previousAccent{};
        D2D1_COLOR_F previousAccentHover{};
        D2D1_COLOR_F previousTextOnAccent{};
        if (brushText)
            previousText = brushText->GetColor();
        if (brushSecondary)
            previousSecondary = brushSecondary->GetColor();
        if (brushDisabled)
            previousDisabled = brushDisabled->GetColor();
        if (brushAccent)
            previousAccent = brushAccent->GetColor();
        if (brushAccentHover)
            previousAccentHover = brushAccentHover->GetColor();
        if (brushTextOnAccent)
            previousTextOnAccent = brushTextOnAccent->GetColor();
        const auto previousPreferDark = lastPreferDarkText;

        applyTextContrastForPage(page);

        // 内容层随卡片横向移动。内容不经过外层几何裁剪：各元素均够不到圆角
        // 区，新页卡片背景自身已是圆角绘制（模糊图有内层裁剪），与主表面稳态
        // 渲染保持一致——避免层中间纹理重采样导致文字在交接瞬间偏移。
        // 新页背景随内容一起滑入（旧页背景由固定背景层保留到转场结束），
        // 收尾时主表面终帧与层内终态一致，撤层不再出现背景换色。
        if (!oldLayer)
            drawCardBackground(rt, w, popupHeightDip(), page, false);
        drawPageLayer(rt, w, page, oldLayer, false, false);

        if (brushText)
            brushText->SetColor(previousText);
        if (brushSecondary)
            brushSecondary->SetColor(previousSecondary);
        if (brushDisabled)
            brushDisabled->SetColor(previousDisabled);
        if (brushAccent)
            brushAccent->SetColor(previousAccent);
        if (brushAccentHover)
            brushAccentHover->SetColor(previousAccentHover);
        if (brushTextOnAccent)
            brushTextOnAccent->SetColor(previousTextOnAccent);
        lastPreferDarkText = previousPreferDark;
    }

    void drawCategoryContent(ID2D1DeviceContext* rt, float w, float cardH) {
        // 页面互切期间，两页内容承载在两个 DComp 合成层上，横向滑动由合成器
        // 按刷新率执行（BeginDraw 前统一启动）；主表面保留上一张完整卡片，
        // UI 线程不再逐帧刷新主卡片。
        if (categoryTransition.active())
            return;
        // 快速打开展开/收起期间，一言区、标题/Tab、列表主体承载在 DComp 合成层上，
        // 不重复绘制空闲页内容。
        if (quickExpandTransition.active() && currentPage() == PopupPage::Idle) {
            drawPageArrow(rt, w, PopupPage::Idle, false);
            return;
        }
        drawPageLayer(rt, w, currentPage(), false, true, true);
    }

    // 把旧页快照和新页内容分别画进两个 DComp 合成层并启动横向位移动画。
    // 必须在 createResources/文本布局/封面与图标解码之后调用，保证两页都按
    // 最新画笔和内容绘制。失败返回 false，调用方直接呈现最终页。
    bool startCategoryLayerTransition(float w) {
        if (!hwnd || cardWidthPx <= 0 || cardHeightPx <= 0 ||
            !renderer.ensureTransitionLayers(cardWidthPx, cardHeightPx, cardWidthPx,
                                                  cardHeightPx, kPopupCornerDip * scale()))
            return false;

        const float baseY = cardOriginDip * scale();
        if (!renderer.ensureTransitionBackdrop(cardWidthPx, cardHeightPx, baseY,
                                                    kPopupCornerDip * scale()))
            return false;
        if (auto* dc = renderer.beginTransitionBackdropDraw()) {
            drawCardBackground(dc, w, popupHeightDip(), categorySnapshot.from, false);
            if (!renderer.endTransitionBackdropDraw(dc))
                return false;
        } else {
            return false;
        }

        struct LayerJob {
            int index;
            PopupPage page;
            bool oldLayer;
        };
        const LayerJob jobs[2] = {
            {0, categorySnapshot.from, true},
            {1, currentPage(), false},
        };
        for (const auto& job : jobs) {
            auto* dc = renderer.beginTransitionLayerDraw(job.index);
            if (!dc)
                return false;
            drawCategoryContentLayer(dc, w, job.page, job.oldLayer);
            if (!renderer.endTransitionLayerDraw(job.index, dc))
                return false;
        }

        // 先以挂载初始状态（内容层创建即 0 透明度、背景层同为 0 透明度）
        // 提交并等待合成器处理完，让新表面先进入合成树；再启动动画并把背景层
        // 转可见，避免新表面首帧在合成器里显示空白底色。主表面在整个页面
        // 互切期间保持上一张完整卡片。
        renderer.commit();
        renderer.waitForCommitCompletion();
        const float travel = kCategoryTransitionTravelDip * scale();
        const float dir = static_cast<float>(categorySnapshot.direction);
        const float durationSec = kCategoryTransitionMs / 1000.0f;
        if (!renderer.showTransitionBackdrop() ||
            !renderer.animateTransitionLayerX(0, 0.0f, -dir * travel, baseY, 1.0f, 0.0f,
                                         durationSec) ||
            !renderer.animateTransitionLayerX(1, dir * travel, 0.0f, baseY, 0.0f, 1.0f,
                                         durationSec))
            return false;
        categoryTransition.markComposited();
        // 滚动层与转场层共用合成设备，在同一事务中交接，避免重复显示。
        idleScrollView.setContentVisible(false);
        renderer.commit();
        // 合成器动画在 kCategoryTransitionMs 后停在终点；定时器稍加余量收尾：
        // 先预绘制目标页，再撤层提交。余量内层已静止在终点，交接无跳变。
        SetTimer(hwnd, kCategoryTimer, static_cast<UINT>(kCategoryTransitionMs) + 32,
                 nullptr);
        return true;
    }

    // 快速打开展开/收起：主表面保持上一张完整卡片，把固定背景、一言区和展开态
    // 的快速打开区交给 DComp。固定背景覆盖主表面，避免旧内容重影；内容层只
    // 做合成器位移、裁剪和透明度。展开时快速打开区整体上移并淡入，收起时整体下移
    // 并淡出。列表视口高度通过层内矩形裁剪底边收放（该底边在层内坐标系中与位移
    // 无关，直接按两个端点值插值）。一言区原地不动，由裁剪底边扫过模拟被覆盖/显露。
    // 几何与 drawIdle 的逐帧版本在两个端点完全一致。
    bool startQuickExpandLayerTransition(float w) {
        if (!hwnd || cardWidthPx <= 0 || cardHeightPx <= 0)
            return false;

        const float s = scale();
        const bool opening = quickExpansion.expanded;
        const float quoteHeight =
            media_popup_paint::idleUnitHeight(idle, true, idle, idleQuoteLayout.Get(),
                                              idleQuoteHeight);
        const IdleLayout layout = idleLayout(idle, quoteHeight);
        const float collapsedHeaderTop = layout.collapsedHeaderTop;
        const float expandedHeaderTop = kIdleQuickExpandedTopDip;
        const float delta = std::max(0.0f, collapsedHeaderTop - expandedHeaderTop);
        const float expandedButtonTop = idleQuickExpandButtonTop(expandedHeaderTop);
        const float collapsedButtonTop = idleQuickExpandButtonTop(collapsedHeaderTop);
        // 层 1（快速打开区）原点对齐展开态按钮顶；按钮与标题同体平移
        const float quickOriginY = expandedButtonTop;

        const float expandedListTop = idleQuickListTop(expandedHeaderTop) +
                                      idleQuickTabContentOffset(1.0f, idle);
        const float collapsedListTop = idleQuickListTop(collapsedHeaderTop) +
                                       idleQuickTabContentOffset(0.0f, idle);
        auto availableHeight = [&](float listTop) {
            return std::max(0.0f, kIdlePopupHeightDip - listTop -
                                      kIdleListBottomPaddingDip);
        };
        const float expandedListHeight =
            std::min(idleQuickListHeight(idle, 1.0f), availableHeight(expandedListTop));
        const float collapsedListHeight =
            std::min(idleQuickListHeight(idle, 0.0f), availableHeight(collapsedListTop));
        // 层内坐标（原点 = 卡片 y=quickOriginY）的列表可见底边端点
        const float clipBottomExpanded =
            (expandedListTop - quickOriginY) + expandedListHeight;
        const float clipBottomCollapsed =
            (expandedListTop - quickOriginY) + collapsedListHeight;
        const float expandedTabTop = idleQuickTabTop(expandedListTop, 1.0f, idle);

        const int layer0W = cardWidthPx;
        const int layer0H = static_cast<int>(std::lround(collapsedButtonTop * s)) + 1;
        const int layer1W = cardWidthPx;
        const int layer1H = static_cast<int>(std::lround(clipBottomExpanded * s)) + 1;
        const int layer2W = cardWidthPx;
        const int layer2H = static_cast<int>(std::lround(32.0f * s)) + 1;
        const int layer3W = cardWidthPx;
        const int layer3H = static_cast<int>(std::lround(expandedListHeight * s)) + 1;
        if (!renderer.ensureTransitionLayers(layer0W, layer0H, layer1W, layer1H,
                                                  layer2W, layer2H, layer3W, layer3H))
            return false;
        const float baseY = cardOriginDip * s;
        if (!renderer.ensureTransitionBackdrop(cardWidthPx, cardHeightPx, baseY,
                                                    kPopupCornerDip * s))
            return false;
        if (auto* dc = renderer.beginTransitionBackdropDraw()) {
            drawCardBackground(dc, w, popupHeightDip(), PopupPage::Idle, false);
            // 固定背景层位于主表面之上，因此把快速展开期间仍需可见的页面
            // 返回箭头一并画进稳定层，避免它被整卡片背景覆盖。
            drawPageArrow(dc, w, PopupPage::Idle, false);
            if (!renderer.endTransitionBackdropDraw(dc))
                return false;
        } else {
            return false;
        }

        // 层 0：一言区，原点即卡片原点，随裁剪底边扫过被隐藏/显露。
        // 固定背景层覆盖主表面的旧内容，避免重影。
        if (auto* dc = renderer.beginTransitionLayerDraw(0)) {
            if (idle.showText) {
                media_popup_paint::drawText(
                    dc, idle.showQuote ? L"每日一言" : L"欢迎", fmtIdleHeader.Get(),
                    D2D1::RectF(20.0f, kIdleHeaderTopDip, w - 20.0f, kIdleHeaderBottomDip),
                    brushText.Get());
                media_popup_paint::drawIdleQuoteUnit(pagePaintContext(), dc, w, idle, true);
                media_popup_paint::drawIdleCopyButton(pagePaintContext(), dc, w, idle, false);
            }
            if (!renderer.endTransitionLayerDraw(0, dc))
                return false;
        } else {
            return false;
        }

        // 层 1：快速打开区的标题和 Tab，按展开态绘制。展开时上移并淡入，
        // 收起时下移并淡出；列表主体单独放在层 3，避免图标跟随整层透明度
        // 在转场首尾闪烁。
        if (auto* dc = renderer.beginTransitionLayerDraw(1)) {
            const bool savedExpanded = quickExpansion.expanded;
            const float savedT = quickExpansion.progress;
            quickExpansion.expanded = true;
            quickExpansion.progress = 1.0f;
            // 保留 BeginDraw 的表面更新偏移，在其上叠加层原点平移
            D2D1_MATRIX_3X2_F baseTransform;
            dc->GetTransform(&baseTransform);
            dc->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, -quickOriginY) *
                             baseTransform);
            media_popup_paint::drawIdleQuickHeader(pagePaintContext(), dc, w, expandedHeaderTop,
                                                   idle, false);
            media_popup_paint::drawIdleQuickTabs(pagePaintContext(), dc, w, expandedTabTop, 1.0f,
                                                 idle, false);
            quickExpansion.expanded = savedExpanded;
            quickExpansion.progress = savedT;
            if (!renderer.endTransitionLayerDraw(1, dc))
                return false;
        } else {
            return false;
        }

        // 层 2：收起态标题/按钮。它与层 1 使用相同的垂直轨迹，但反向交叉淡入，
        // 使收起动画的最后一帧已经包含最终静态态的标题和按钮，避免撤层时补画闪烁。
        if (auto* dc = renderer.beginTransitionLayerDraw(2)) {
            const bool savedExpanded = quickExpansion.expanded;
            const float savedT = quickExpansion.progress;
            quickExpansion.expanded = false;
            quickExpansion.progress = 0.0f;
            D2D1_MATRIX_3X2_F baseTransform;
            dc->GetTransform(&baseTransform);
            dc->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, -collapsedButtonTop) *
                             baseTransform);
            media_popup_paint::drawIdleQuickHeader(pagePaintContext(), dc, w, collapsedHeaderTop,
                                                   idle, false);
            quickExpansion.expanded = savedExpanded;
            quickExpansion.progress = savedT;
            if (!renderer.endTransitionLayerDraw(2, dc))
                return false;
        } else {
            return false;
        }

        // 层 3：列表主体（应用图标/任务行）。只绘制展开态主体，但把它的局部
        // 原点放在列表顶部，因此视觉层可以从收起态列表顶平滑移动到展开态列表顶，
        // 且整个过程保持不透明，避免图标在画面交接或层淡出时短暂消失。
        if (auto* dc = renderer.beginTransitionLayerDraw(3)) {
            const bool savedExpanded = quickExpansion.expanded;
            const float savedT = quickExpansion.progress;
            const D2D1_RECT_F savedListRect = idleListRect;
            const D2D1_RECT_F savedScrollTrackRect = idleScrollTrackRect;
            const D2D1_RECT_F savedScrollThumbRect = idleScrollThumbRect;
            const float savedScrollMax = idleScrollMax;
            const float savedScrollOffset = idleScrollOffset;
            quickExpansion.expanded = true;
            quickExpansion.progress = 1.0f;
            layoutIdleList(w, expandedListTop, &idle);
            D2D1_MATRIX_3X2_F baseTransform;
            dc->GetTransform(&baseTransform);
            dc->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, -expandedListTop) *
                             baseTransform);
            media_popup_paint::drawIdleQuickListContent(pagePaintContext(), dc, w, idle);
            quickExpansion.expanded = savedExpanded;
            quickExpansion.progress = savedT;
            idleListRect = savedListRect;
            idleScrollTrackRect = savedScrollTrackRect;
            idleScrollThumbRect = savedScrollThumbRect;
            idleScrollMax = savedScrollMax;
            idleScrollOffset = savedScrollOffset;
            if (!renderer.endTransitionLayerDraw(3, dc))
                return false;
        } else {
            return false;
        }

        // 先挂载透明的背景/内容层并等待表面进入合成树，再转可见并设置动画。
        // 主表面保持旧画面，直到收尾帧准备完成后再撤除固定层。
        renderer.commit();
        renderer.waitForCommitCompletion();
        if (!renderer.showTransitionBackdrop())
            return false;

        const float quoteBaseY = baseY;
        const float quickBaseY = (cardOriginDip + quickOriginY) * s;
        const float collapsedHeaderY = (cardOriginDip + collapsedButtonTop) * s;
        const float expandedHeaderY = (cardOriginDip + expandedButtonTop) * s;
        const float collapsedBodyY = (cardOriginDip + collapsedListTop) * s;
        const float expandedBodyY = (cardOriginDip + expandedListTop) * s;
        const float travelPx = delta * s;
        const float durationSec = kIdleQuickExpandMs / 1000.0f;
        if (!renderer.animateTransitionLayerClipSlide(
                0, 0.0f, quoteBaseY, quoteBaseY,
                (opening ? collapsedButtonTop : expandedButtonTop) * s,
                (opening ? expandedButtonTop : collapsedButtonTop) * s, durationSec))
            return false;
        if (!renderer.animateTransitionLayerClipSlide(
                1, 0.0f, opening ? quickBaseY + travelPx : quickBaseY,
                opening ? quickBaseY : quickBaseY + travelPx,
                (opening ? clipBottomCollapsed : clipBottomExpanded) * s,
                (opening ? clipBottomExpanded : clipBottomCollapsed) * s, durationSec,
                opening ? 0.0f : 1.0f, opening ? 1.0f : 0.0f))
            return false;
        if (!renderer.animateTransitionLayerClipSlide(
                2, 0.0f, opening ? collapsedHeaderY : expandedHeaderY,
                opening ? expandedHeaderY : collapsedHeaderY, static_cast<float>(layer2H),
                static_cast<float>(layer2H), durationSec, opening ? 1.0f : 0.0f,
                opening ? 0.0f : 1.0f))
            return false;
        if (!renderer.animateTransitionLayerClipSlide(
                3, 0.0f, opening ? collapsedBodyY : expandedBodyY,
                opening ? expandedBodyY : collapsedBodyY,
                (opening ? collapsedListHeight : expandedListHeight) * s,
                (opening ? expandedListHeight : collapsedListHeight) * s, durationSec))
            return false;
        quickExpandTransition.markComposited();
        // 原列表不能留在移动快照上方；与动画启动一起提交隐藏操作。
        idleScrollView.setContentVisible(false);
        renderer.commit();
        return true;
    }

    void resetRootVisual() {
        renderer.resetRoot();
        songRootAnimationInstalled = false;
    }

    void setSongTransitionEnabled(bool on) {
        songTransitionEnabled = on;
        if (on)
            return;
        songTransitionPending = false;
        cancelSongAnimation();
    }

    void setSongTransitionStyle(SongTransitionStyle style) {
        if (songTransitionStyle == style)
            return;
        songTransitionStyle = style;
        cancelSongAnimation();
    }

    // 关闭或更换样式时撤下进行中的切歌动画；封面翻转被打断时重绘补回封面。
    void cancelSongAnimation() {
        const bool hadOverlay = songOverlay.has_value();
        const bool coverHidden = hadOverlay && songOverlay->hideCover;
        clearSongOverlay();
        if (!songRootAnimationInstalled && !hadOverlay)
            return;
        if (songRootAnimationInstalled)
            resetRootVisual();
        if (coverHidden && render())
            return;
        if (!renderer.commit())
            releaseDrawingResources(L"song-animation-reset-commit-failed");
    }

    // 只记录覆盖层撤除，随调用方下一次 commit 生效。
    void clearSongOverlay() {
        if (hwnd)
            KillTimer(hwnd, kSongOverlayTimer);
        if (!songOverlay)
            return;
        songOverlay.reset();
        renderer.clearOutgoingFrame();
    }

    // 新卡片表面绘制完成、提交之前挂载旧表面覆盖层；返回 false 表示本帧省略了封面，需要补画。
    bool installSongOverlay() {
        CompositionRenderer::OutgoingFrameAnimation animation;
        const float durationMs = song_transition::durationMs(songTransitionStyle);
        animation.durationSec = durationMs / 1000.0f;
        animation.effect =
            songTransitionStyle == SongTransitionStyle::Wipe
                ? CompositionRenderer::OutgoingFrameEffect::WipeHorizontal
            : songTransitionStyle == SongTransitionStyle::CoverFlip
                ? CompositionRenderer::OutgoingFrameEffect::Flip
                : CompositionRenderer::OutgoingFrameEffect::Fade;
        bool flipInReady = false;
        if (songOverlay->hideCover) {
            const float s = scale();
            const D2D1_RECT_F cover = mediaLayout_.cover;
            animation.flipRect = {static_cast<LONG>(std::floor(cover.left * s)),
                                  static_cast<LONG>(std::floor((cover.top + cardOriginDip) * s)),
                                  static_cast<LONG>(std::ceil(cover.right * s)),
                                  static_cast<LONG>(std::ceil((cover.bottom + cardOriginDip) * s))};
            if (ID2D1DeviceContext* coverRt = renderer.beginOutgoingFlipInDraw()) {
                D2D1_MATRIX_3X2_F base{};
                coverRt->GetTransform(&base);
                coverRt->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, cardOriginDip) * base);
                media_popup_paint::drawCover(pagePaintContext(), coverRt, false);
                flipInReady = renderer.endOutgoingFlipInDraw(coverRt);
            }
            if (!flipInReady)
                animation.flipRect = {};
        }
        const bool coverHidden = songOverlay->hideCover;
        if (!renderer.animateOutgoingFrame(animation)) {
            clearSongOverlay();
            return !coverHidden;
        }
        songOverlay->installed = true;
        // 没有入场封面时只保留淡化部分，封面回到主表面绘制。
        if (coverHidden && !flipInReady)
            songOverlay->hideCover = false;
        if (hwnd)
            SetTimer(hwnd, kSongOverlayTimer, static_cast<UINT>(std::ceil(durationMs)) + 16,
                     nullptr);
        return !coverHidden || flipInReady;
    }

    void finishSongOverlay() {
        if (!songOverlay)
            return;
        const bool coverHidden = songOverlay->hideCover;
        clearSongOverlay();
        // 合成表面与视觉树在同一事务内生效：补回封面的新表面和撤层一起提交。
        if (coverHidden && render())
            return;
        renderer.commit();
    }

    bool render() {
        // 仅打开准备阶段和可见阶段允许创建设备，隐藏后的消息不能重建缓存。
        if (!hwnd || (!visibility.visible() && !visibility.opening()))
            return false;
        if ((!idleMode && !categoryTransition.active()) || !visibility.visible() ||
            visibility.animating()) {
            idleScrollOffset = idleScrollView.offset();
            idleScrollView.stop();
            idleScrollView.setVisible(false);
        }
        // 合成层已经覆盖卡片时保留主表面；状态会在转场收尾时统一预绘制并交接。
        if ((categoryTransition.active() && categoryTransition.hasLayers()) ||
            (quickExpandTransition.active() && quickExpandTransition.hasLayers()) ||
            (volumePanelTransition.active() && volumePanelTransition.hasLayers()) ||
            (lyricPanelTransition.active() && lyricPanelTransition.hasLayers()))
            return true;
        if (presentationUpdateDepth > 0) {
            presentationUpdatePending = true;
            return true;
        }
        const auto renderStarted = runtime_log::uiTimeMs();
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const int padding = shadowPaddingPx();
        const int pxW = cardWidthPx;
        const int pxH = cardHeightPx;
        if (pxW <= 0 || pxH <= 0 || rc.right - rc.left <= 0 || rc.bottom - rc.top <= 0)
            return false;
        CompositionRenderer::BindTimings bindTimings;
        if (!renderer.bindSurface(hwnd, pxW, pxH, &bindTimings))
            return false;
        const auto renderBound = runtime_log::uiTimeMs();
        if (deviceGeneration != renderer.deviceGeneration()) {
            if (deviceGeneration != 0)
                releaseDeviceResources();
            deviceGeneration = renderer.deviceGeneration();
        }
        if (materialNeedsApply) {
            // 必须在 DirectComposition target 绑定到 HWND 后再设置材质，
            // 否则绑定过程可能重建窗口合成表面并覆盖背景效果。
            applyWindowMaterial();
            materialNeedsApply = false;
        }
        renderer.setDpi(dpi);
        const float cardTopPx = cardOriginDip * scale();
        if (!renderer.setRootRoundedClip(cardTopPx, cardTopPx + static_cast<float>(cardHeightPx),
                                         kPopupCornerDip * scale()))
            return false;
        if (!renderer.setRootShadow(padding, cardTopPx,
                                     cardTopPx + static_cast<float>(cardHeightPx),
                                     kPopupCornerDip * scale(),
                                     fluent::isDarkMode(fluent::ThemeTarget::Window) ? 0.018f : 0.012f,
                                     cardOffsetXPx, cardOffsetYPx)) {
            releaseDrawingResources(L"root-shadow-failed");
            return false;
        }
        if (!createResources())
            return false;
        const bool needsMedia = !idleMode ||
            (categoryTransition.active() && categorySnapshot.from == PopupPage::Media);
        const bool needsIdle = idleMode ||
            (categoryTransition.active() && categorySnapshot.from == PopupPage::Idle);
        if (!createPageResources(needsMedia, needsIdle))
            return false;
        // 空闲卡片尺寸取决于文字量测结果，必须在抓取背景和绘制之前确定。
        if (idleMode)
            buildIdleTextLayout();
        if (syncCardSize())
            return render();
        if (!backdrop.ensureGeometryAndLayer(renderer.d2d(), renderer.renderTarget(),
                                             cardWidthDip(), popupHeightDip(), kPopupCornerDip)) {
            releaseDrawingResources(L"backdrop-geometry-failed");
            return false;
        }
        const auto resourcesReady = runtime_log::uiTimeMs();
        const bool categoryTransitionNeedsBackdrop =
            categoryTransition.active() &&
            (acrylicBackdropActiveForPage(categorySnapshot.from) ||
             acrylicBackdropActiveForPage(currentPage()));
        const bool prewarmBackdrop =
            !visibility.visible() && (acrylicBackdropActiveForPage(PopupPage::Media) ||
                                      acrylicBackdropActiveForPage(PopupPage::Idle));
        const bool acrylicActive = acrylicBackdropActiveForPage(currentPage());
        if (acrylicActive || categoryTransitionNeedsBackdrop || prewarmBackdrop)
            captureBackdrop(!acrylicActive && (categoryTransitionNeedsBackdrop || prewarmBackdrop));
        const auto backdropReady = runtime_log::uiTimeMs();
        if (needsMedia) {
            buildTextLayouts();
            if (coverDirty)
                decodeCover();
            if (sourceIconDirty)
                decodeSourceIcon();
        }
        if (needsIdle)
            decodeIdleIcons();
        const auto contentReady = runtime_log::uiTimeMs();

        const float w = dip(pxW);
        const float cardH = popupHeightDip();
        const float infoW = textAreaWidth(w);
        updateScrollTimer(infoW);
        mediaLayout_ = media_popup_detail::mediaPageLayout(
            w, cardOriginDip, media.durationMs > 0, !mediaArtistAlbumText(media).empty());

        // 页面互切：把固定圆角底板、两页内容和横向位移动画一次性提交到
        // DComp。主表面保留上一张完整卡片，切换期间不再重绘。
        if (categoryTransition.active() && !categoryTransition.hasLayers() &&
            !startCategoryLayerTransition(w)) {
            stopCategoryTransition();
        }
        if (quickExpandTransition.active() && !quickExpandTransition.hasLayers() &&
            !startQuickExpandLayerTransition(w)) {
            stopQuickExpandTransition();
            return render();
        }
        if (volumePanelTransition.active() && !volumePanelTransition.hasLayers() &&
            !startVolumePanelLayerTransition(w)) {
            stopVolumePanelTransition();
            return render();
        }
        if (lyricPanelTransition.active() && !lyricPanelTransition.hasLayers() &&
            !startLyricPanelLayerTransition(w)) {
            stopLyricPanelTransition();
            return render();
        }
        const bool categoryLayersCoverCard =
            categoryTransition.active() && categoryTransition.hasLayers();
        const bool quickExpandLayersCoverCard =
            quickExpandTransition.active() && quickExpandTransition.hasLayers();
        const bool volumePanelLayersCoverCard =
            volumePanelTransition.active() && volumePanelTransition.hasLayers();
        const bool lyricPanelLayersCoverCard =
            lyricPanelTransition.active() && lyricPanelTransition.hasLayers();
        if (categoryLayersCoverCard || quickExpandLayersCoverCard || volumePanelLayersCoverCard ||
            lyricPanelLayersCoverCard) {
            idleScrollView.setVisible(false);
            return true;
        }

        pendingIdleScrollSync_ = {};
        // 覆盖层样式在新表面绘制前接管旧卡片表面；截取失败时本次切歌直接替换内容。
        if (songTransitionPending && song_transition::usesOutgoingFrame(songTransitionStyle)) {
            clearSongOverlay();
            if (renderer.captureOutgoingFrame())
                songOverlay = SongOverlay{false,
                                          songTransitionStyle == SongTransitionStyle::CoverFlip};
        }
        auto* rt = renderer.beginSurfaceDraw(hwnd, pxW, pxH);
        if (!rt) {
            releaseDrawingResources(L"surface-begin-failed");
            return false;
        }
        D2D1_MATRIX_3X2_F surfaceTransform{};
        rt->GetTransform(&surfaceTransform);
        rt->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, cardOriginDip) * surfaceTransform);
        drawCardBackground(rt, w, cardH, currentPage(), true);
        drawCategoryContent(rt, w, cardH);

        const bool drawnSuccessfully = renderer.endSurfaceDraw(rt);
        const auto renderDrawn = runtime_log::uiTimeMs();
        if (!drawnSuccessfully) {
            pendingIdleScrollSync_ = {};
            releaseDrawingResources(L"surface-draw-failed");
            return false;
        }
        const bool showIdleScrollView =
            pendingIdleScrollSync_.action == PendingIdleScrollSync::Action::Show;
        syncIdleScrollViewAfterSurfaceDraw();
        bool redrawCover = false;
        if (songTransitionPending) {
            songTransitionPending = false;
            resetRootVisual();
            if (songOverlay && !songOverlay->installed) {
                redrawCover = !installSongOverlay();
            } else if (!song_transition::usesOutgoingFrame(songTransitionStyle)) {
                const float durationSec =
                    song_transition::durationMs(songTransitionStyle) / 1000.0f;
                if (songTransitionStyle == SongTransitionStyle::Zoom) {
                    // 缩放中心取卡片中心（阴影容器坐标）。
                    const float centerX = static_cast<float>(cardOffsetXPx) +
                                          static_cast<float>(cardWidthPx) * 0.5f;
                    const float centerY = static_cast<float>(cardOffsetYPx) + cardTopPx +
                                          static_cast<float>(cardHeightPx) * 0.5f;
                    songRootAnimationInstalled = renderer.animateRootScale(
                        song_transition::kZoomFromScale, centerX, centerY, 0.0f, durationSec);
                } else {
                    const float travel = kSongTransitionTravelDip * scale();
                    songRootAnimationInstalled = renderer.animateRoot(
                        travel, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, durationSec);
                }
                if (!songRootAnimationInstalled)
                    resetRootVisual();
            }
        }

        if (!renderer.commit()) {
            releaseDrawingResources(L"render-commit-failed");
            return false;
        }
        if (redrawCover)
            return render();
        if (showIdleScrollView)
            idleScrollView.setVisible(true);
        // 悬停开始滚动的这一帧已经画完。从这里重新计时，下一帧只走正常步长。
        if (scrollTimerRunning && hoverIdleTask >= 0 &&
            idleTaskTitleWidth > idleTaskTitleAreaWidth()) {
            idleTaskScrollPrimed = true;
            scrollTickMs = GetTickCount64();
        }
        updateAlbumGlowTimer();
        const auto renderPresented = runtime_log::uiTimeMs();
        if (renderPresented - renderStarted >= 24) {
            runtime_log::writef(
                L"[ui][media-popup-render] bind=%llums resources=%llums backdrop=%llums "
                L"content=%llums draw=%llums present=%llums "
                L"bind-factories=%llums bind-device=%llums bind-surface=%llums",
                static_cast<unsigned long long>(renderBound - renderStarted),
                static_cast<unsigned long long>(resourcesReady - renderBound),
                static_cast<unsigned long long>(backdropReady - resourcesReady),
                static_cast<unsigned long long>(contentReady - backdropReady),
                static_cast<unsigned long long>(renderDrawn - contentReady),
                static_cast<unsigned long long>(renderPresented - renderDrawn),
                static_cast<unsigned long long>(bindTimings.factoriesMs),
                static_cast<unsigned long long>(bindTimings.deviceMs),
                static_cast<unsigned long long>(bindTimings.surfaceMs));
        }
        return true;
    }

    void beginPresentationUpdate() {
        if (presentationUpdateDepth++ == 0)
            presentationUpdatePending = false;
    }

    void endPresentationUpdate() {
        if (presentationUpdateDepth <= 0)
            return;
        if (--presentationUpdateDepth > 0)
            return;

        const bool pending = presentationUpdatePending;
        presentationUpdatePending = false;
        if (!pending || !visibility.visible())
            return;
        if (visibility.animating()) {
            deferredRender = true;
            return;
        }
        render();
    }

    void applyProgress(int64_t nextPositionMs, int lyricLine) {
        nextPositionMs = std::max<int64_t>(nextPositionMs, 0);
        const bool lyricLineChanged = applyLyricLine(lyricLine);
        // 层转场期间新页内容承载在静态合成层快照上：进度只挂起不应用，
        // 由 finishLayerTransition 在撤层交接后再落到 positionMs 并重绘。
        if (layerTransitionActive()) {
            deferredPositionMs = nextPositionMs;
            return;
        }
        if (positionMs == nextPositionMs && !lyricLineChanged)
            return;
        positionMs = nextPositionMs;
        // 每日一言/快捷启动页不展示播放进度，仅保留状态供切回媒体页使用，不触发重绘。
        if (visibility.visible() && !idleMode) {
            if (presentationUpdateDepth > 0 || visibility.animating())
                renderOrDefer();
            else
                InvalidateRect(hwnd, nullptr, FALSE);
        }
    }

    // 层转场收尾（页面互切与快速打开展开/收起共用）：先保留终点层并把最终页面
    // 送入主表面，等待目标帧进入合成器后再撤层，避免撤层与主表面交接时闪烁。
    void finishLayerTransition(media_popup_detail::LayerTransition& transition, UINT_PTR timer) {
        if (!transition.active())
            return;
        // 转场期间挂起的进度先取出来：预绘制必须用冻结的旧值，与层内快照
        // 逐像素一致；撤层交接完成后再应用新进度，表现为正常的一帧跳秒。
        const int64_t pendingPosition = deferredPositionMs;
        const bool canPrimeTarget = visibility.visible() && !visibility.animating();
        if (canPrimeTarget) {
            // 先保留终点层，只结束“转场中”状态，让 render() 把最终卡片画到
            // 主表面。转场层仍在合成树中时，提交画面不会露出空白
            // 的图标区域；等待目标帧真正进入合成器后再撤层。
            transition.retainFinal();
            if (render())
                renderer.waitForCommitCompletion();
            else
                renderer.commit();
            stopLayerTransition(transition, timer);
            if (idleMode)
                idleScrollView.setContentVisible(true);
            renderer.commit();
        } else {
            stopLayerTransition(transition, timer);
            renderer.commit();
        }
        if (pendingPosition >= 0 && positionMs != pendingPosition) {
            positionMs = pendingPosition;
            renderOrDefer();
        }
    }

    int targetCardHeightPx() const {
        return static_cast<int>(std::lround(popupHeightDip() * scale()));
    }

    int targetCardWidthPx() const {
        return static_cast<int>(std::lround(popupContentWidthDip() * scale()));
    }

    // 卡片尺寸随内容或播放会话变化时重新定位，返回 true 表示尺寸已变，需要按新尺寸重画。
    // 合成层转场按固定卡片尺寸制作，尺寸不同时撤掉转场，直接切换到新内容。
    bool syncCardSize() {
        const int previousWidth = cardWidthPx;
        const int previousHeight = cardHeightPx;
        if (targetCardWidthPx() == previousWidth && targetCardHeightPx() == previousHeight)
            return false;
        const RECT previousRect = popupCardScreenRect();
        stopCategoryTransition();
        stopQuickExpandTransition();
        reposition();
        if (cardWidthPx == previousWidth && cardHeightPx == previousHeight)
            return false;
        // 卡片变小后鼠标可能落在原来的范围内，沿用翻页时的连续悬浮判定，避免立即收起。
        if (visibility.visible() && !visibility.animating()) {
            categoryHoverEnvelope = mergeScreenRects(previousRect, popupCardScreenRect());
            categoryHoverEnvelopeActive = true;
            refreshPopupHoverAfterTransition();
        }
        return true;
    }

    void reposition() {
        // 卡片可能换到刷新率不同的显示器，下次滚动重新读取帧间隔。
        panelScrollFrameMs = 0.0;
        if (!hwnd || !anchor || !IsWindow(anchor))
            return;
        RECT anchorRect{};
        if (!GetWindowRect(anchor, &anchorRect))
            return;
        dpi = GetDpiForWindow(hwnd);
        if (dpi == 0)
            dpi = GetDpiForSystem();
        const float s = scale();
        const int popupW = targetCardWidthPx();
        const int popupH = targetCardHeightPx();
        const int padding = shadowPaddingPx();
        const int gap = static_cast<int>(std::lround(kPopupGapDip * s));
        // 卡片与工作区四边保留安全边距，避免贴屏幕边缘或任务栏。
        const int edge = static_cast<int>(std::lround(12.0f * s));

        const bool unifiedAnchored = hasUnifiedAnchorPoint;
        HMONITOR monitor = unifiedAnchored
                               ? MonitorFromPoint(unifiedAnchorPoint, MONITOR_DEFAULTTONEAREST)
                               : MonitorFromRect(&anchorRect, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (!GetMonitorInfoW(monitor, &info))
            return;
        const RECT work = info.rcWork;
        const int workLeft = static_cast<int>(work.left);
        const int workTop = static_cast<int>(work.top);
        const int workRight = static_cast<int>(work.right);
        const int workBottom = static_cast<int>(work.bottom);
        // 直接使用歌词宿主自身的长宽比，而不是依赖 Shell_TrayWnd 的外框。
        // 某些 Explorer 版本会让外框覆盖整块屏幕，但宿主尺寸仍准确反映
        // 当前任务栏是横向还是侧边。
        const int anchorWidth = anchorRect.right - anchorRect.left;
        const int anchorHeight = anchorRect.bottom - anchorRect.top;
        const bool verticalTaskbar = anchorHeight > anchorWidth;
        sideAnchored = verticalTaskbar;

        int x = 0;
        int y = 0;
        int winLeft = 0;
        int winTop = 0;
        int winRight = 0;
        int winBottom = 0;
        int travel = 0;

        if (verticalTaskbar) {
            const int monitorCenterX = (info.rcMonitor.left + info.rcMonitor.right) / 2;
            popupOnRightOfAnchor = (anchorRect.left + anchorRect.right) / 2 < monitorCenterX;

            if (unifiedAnchored) {
                const POINT centered = popup_placement::centerOnPoint(
                    unifiedAnchorPoint, work, SIZE{popupW, popupH}, edge);
                x = centered.x;
                y = centered.y;
            } else {
                x = popupOnRightOfAnchor ? anchorRect.right + gap
                                         : anchorRect.left - gap - popupW;
                const int anchorCenterY = (anchorRect.top + anchorRect.bottom) / 2;
                y = anchorCenterY - popupH / 2;
                const int minY = workTop + edge;
                const int maxY = std::max(minY, workBottom - edge - popupH);
                y = std::clamp(y, minY, maxY);

                if (popupOnRightOfAnchor && x + popupW > workRight - edge) {
                    popupOnRightOfAnchor = false;
                    x = anchorRect.left - gap - popupW;
                } else if (!popupOnRightOfAnchor && x < workLeft + edge) {
                    popupOnRightOfAnchor = true;
                    x = anchorRect.right + gap;
                }
                const int minX = workLeft + edge;
                const int maxX = std::max(minX, workRight - edge - popupW);
                x = std::clamp(x, minX, maxX);
            }

            // 靠任务栏一侧停在任务栏外沿（自动隐藏时退回歌词宿主边缘），避免阴影
            // 余量把承载窗口伸入任务栏内部，导致滑出动画压在任务栏歌词上方。
            winTop = y - padding;
            winBottom = y + popupH + padding;
            if (popupOnRightOfAnchor) {
                const int taskbarEdgeX =
                    anchorRect.right <= workLeft ? workLeft : anchorRect.right;
                const int clipLeft = std::min(x, taskbarEdgeX);
                winLeft = clipLeft;
                winRight = x + popupW + padding;
                travel = (x + popupW) - clipLeft;
            } else {
                const int taskbarEdgeX =
                    anchorRect.left >= workRight ? workRight : anchorRect.left;
                const int clipRight = std::max(x + popupW, taskbarEdgeX);
                winLeft = x - padding;
                winRight = clipRight;
                travel = clipRight - x;
            }
        } else {
            const int monitorCenterY = (info.rcMonitor.top + info.rcMonitor.bottom) / 2;
            placedAbove = anchorRect.top >= workBottom ||
                          (anchorRect.bottom > workTop && anchorRect.top < workBottom &&
                           (anchorRect.top + anchorRect.bottom) / 2 >= monitorCenterY);
            if (unifiedAnchored) {
                const POINT centered = popup_placement::centerOnPoint(
                    unifiedAnchorPoint, work, SIZE{popupW, popupH}, edge);
                x = centered.x;
                y = centered.y;
            } else {
                const int minX = workLeft + edge;
                const int maxX = std::max(minX, workRight - edge - popupW);
                const int minY = workTop + edge;
                const int maxY = std::max(minY, workBottom - edge - popupH);
                const int anchorCenterX = (anchorRect.left + anchorRect.right) / 2;
                x = anchorCenterX - popupW / 2;
                x = std::clamp(x, minX, maxX);

                y = placedAbove ? anchorRect.top - gap - popupH : anchorRect.bottom + gap;
                if (placedAbove && y < minY) {
                    placedAbove = false;
                    y = anchorRect.bottom + gap;
                } else if (!placedAbove && y + popupH > workBottom - edge) {
                    placedAbove = true;
                    y = anchorRect.top - gap - popupH;
                }
                y = std::clamp(y, minY, maxY);
            }

            // 承载窗口在靠任务栏一侧严格停在任务栏外沿（自动隐藏时停在歌词宿主边缘），
            // 不再把阴影余量外扩进任务栏内部；其余三侧仍保留完整阴影余量。
            winLeft = x - padding;
            winRight = x + popupW + padding;
            if (placedAbove) {
                const int taskbarEdgeY =
                    anchorRect.top >= workBottom ? workBottom : anchorRect.top;
                const int clipBottom = std::max(y + popupH, taskbarEdgeY);
                winTop = y - padding;
                winBottom = clipBottom;
                travel = clipBottom - y;
            } else {
                const int taskbarEdgeY =
                    anchorRect.bottom <= workTop ? workTop : anchorRect.bottom;
                const int clipTop = std::min(y, taskbarEdgeY);
                winTop = clipTop;
                winBottom = y + popupH + padding;
                travel = (y + popupH) - clipTop;
            }
        }

        const int winW = winRight - winLeft;
        const int winH = winBottom - winTop;
        RECT windowRect{};
        const bool windowRectUnchanged =
            GetWindowRect(hwnd, &windowRect) && windowRect.left == winLeft &&
            windowRect.top == winTop &&
            windowRect.right - windowRect.left == winW &&
            windowRect.bottom - windowRect.top == winH;
        cardScreenX = x;
        cardScreenY = y;
        cardWidthPx = popupW;
        cardHeightPx = popupH;
        cardOffsetXPx = x - winLeft;
        cardOffsetYPx = y - winTop;
        animationTravelPx = static_cast<float>(travel);
        cardOriginDip = 0.0f;
        if (!windowRectUnchanged) {
            SetWindowPos(hwnd, HWND_TOPMOST, winLeft, winTop, winW, winH,
                         SWP_NOACTIVATE | SWP_NOOWNERZORDER);
            // 卡片位置或尺寸变化后，材质背景与文字对比度需要按新位置重新抓取。
            backdrop.markDirty();
        }
    }

    bool hitProgress(float x, float y) const {
        const auto& track = mediaLayout_.track;
        const float localY = y - cardOriginDip;
        return available && media.canSeek && media.durationMs > 0 &&
               currentPage() == PopupPage::Media && !categoryTransition.active() &&
               !volumePanelBlocksMedia() && !lyricPanelBlocksMedia() &&
               track.right > track.left && x >= track.left && x <= track.right &&
               localY >= track.top - 5.0f && localY <= track.bottom + 5.0f;
    }

    int hitButton(float x, float y) const {
        if (categoryTransition.active() || volumePanelBlocksMedia())
            return -1;
        for (size_t i = 0; i < mediaLayout_.buttons.size(); ++i) {
            if (media_popup_paint::buttonEnabled(available, static_cast<int>(i), media) &&
                contains(mediaLayout_.buttons[i], x, y))
                return static_cast<int>(i);
        }
        return -1;
    }

    bool hitVolumeIcon(float x, float y) const {
        return !categoryTransition.active() && currentPage() == PopupPage::Media &&
               volumeIconEnabled() && contains(volumeIconRect, x, y);
    }

    bool hitVolumeSlider(float x, float y) const {
        // 展开过半才允许拖动；命中区域比细轨道上下左右各扩一圈余量
        if (categoryTransition.active() || currentPage() != PopupPage::Media || !volume.available ||
            !volumeSliderOn || volumeSliderT < 0.6f)
            return false;
        return x >= volumeSliderRect.left - 7.0f && x <= volumeSliderRect.right + 7.0f &&
               y >= volumeSliderRect.top - 8.0f && y <= volumeSliderRect.bottom + 8.0f;
    }

    bool hitPageArrow(float x, float y) const {
        return !categoryTransition.active() && playbackScene && idlePageAllowed() &&
               ((currentPage() == PopupPage::Media && !volumePanelBlocksMedia()) ||
                (currentPage() == PopupPage::Idle && idlePanelManual)) &&
               pageArrowRect.right > pageArrowRect.left && contains(pageArrowRect, x, y);
    }

    bool hitCopy(float x, float y) const {
        return !categoryTransition.active() && currentPage() == PopupPage::Idle &&
               idle.copyEnabled && !idle.loading && !idle.sentence.empty() &&
               copyRect.right > copyRect.left && contains(copyRect, x, y);
    }

    void copyIdleQuote() {
        if (!hwnd || !idle.copyEnabled || idle.loading || idle.sentence.empty())
            return;
        const SIZE_T bytes = (idle.sentence.size() + 1) * sizeof(wchar_t);
        HGLOBAL handle = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (!handle)
            return;
        void* memory = GlobalLock(handle);
        if (!memory) {
            GlobalFree(handle);
            return;
        }
        std::memcpy(memory, idle.sentence.c_str(), bytes);
        GlobalUnlock(handle);
        if (!OpenClipboard(hwnd)) {
            GlobalFree(handle);
            return;
        }
        EmptyClipboard();
        if (!SetClipboardData(CF_UNICODETEXT, handle)) {
            GlobalFree(handle);
            CloseClipboard();
            return;
        }
        CloseClipboard();
        KillTimer(hwnd, kCopyFeedbackTimer);
        copySucceeded = true;
        SetTimer(hwnd, kCopyFeedbackTimer, kCopyFeedbackMs, nullptr);
        runtime_log::writef(L"[action][media-popup] idle-quote-copied");
    }

    // 页面级交互元素（页面切换箭头、一言复制、快速启动展开和 Tab）的悬浮/按下状态。
    void resetPageInteractionState() {
        hoverPageArrow = false;
        pressedPageArrow = false;
        hoverCopy = false;
        pressedCopy = false;
        copySucceeded = false;
        hoverIdleQuickExpand = false;
        pressedIdleQuickExpand = false;
        hoverIdleTask = -1;
        hoverIdleTaskCheckbox = -1;
        refreshIdleTaskTitleLayout();
        pressedIdleTask = -1;
        pressedIdleTaskCheckbox = -1;
        idleQuickExpandRect = {};
        hoverIdleQuickTab = -1;
        pressedIdleQuickTab = -1;
        idleQuickTabRects[0] = {};
        idleQuickTabRects[1] = {};
    }

    void setPage(PopupPage target, bool userInitiated = false) {
        const PopupPage from = currentPage();
        if (from == target)
            return;
        // 音量面板与歌词面板只属于媒体页，翻页前直接关闭，转场快照按普通媒体页绘制。
        closeVolumePanelImmediate();
        closeLyricPanelImmediate();

        if (from == PopupPage::Idle) {
            idleScrollOffset = idleScrollView.offset();
            idleScrollView.stop();
        }

        const RECT fromCardRect = popupCardScreenRect();
        const bool hasFromCardRect = visibility.visible() && cardWidthPx > 0 && cardHeightPx > 0;
        if (hwnd)
            KillTimer(hwnd, kHideTimer);
        if (userInitiated && from == PopupPage::Media && target == PopupPage::Idle)
            idlePanelManual = true;
        else if (target == PopupPage::Media)
            idlePanelManual = false;

        categoryHoverEnvelopeActive = false;
        categoryHoverEnvelope = {};
        // 打断可能仍在进行的转场：撤掉旧合成层；若本次也需要转场，接下来的
        // render() 会在同一帧内换上新层，不会闪空帧。
        stopCategoryTransition();
        stopQuickExpandTransition();
        if (visibility.visible() && clientAnimations && !visibility.animating())
            categoryTransition.begin();
        if (categoryTransition.active()) {
            categorySnapshot.from = from;
            categorySnapshot.idle =
                idleContentTransition.active ? idleContentTransition.from : idle;
            categorySnapshot.media = media;
            categorySnapshot.titleScrollOffset = titleScroll.offset();
            categorySnapshot.titleScrollDualCopy = titleScroll.dualCopy();
            categorySnapshot.artistScrollOffset = artistScroll.offset();
            categorySnapshot.artistScrollDualCopy = artistScroll.dualCopy();
            categorySnapshot.idleQuoteScrollOffset = idleQuoteScroll.offset();
            categorySnapshot.idleQuoteScrollDualCopy = idleQuoteScroll.dualCopy();
            categorySnapshot.idleQuoteSourceScrollOffset = idleQuoteSourceScroll.offset();
            categorySnapshot.idleQuoteSourceScrollDualCopy = idleQuoteSourceScroll.dualCopy();
            categorySnapshot.idleScrollOffset = idleScrollOffset;
            categorySnapshot.direction = categoryDirection(from, target);
        }
        idleContentTransition.active = false;
        idleScrollOffset = 0.0f;
        idleQuoteScroll.reset();
        idleQuoteSourceScroll.reset();
        scrollAnyMoving = false;
        scrollTickMs = 0;
        // 类别转场优先于歌曲横向转场；后续完整帧仍会按最新歌曲状态继续更新。
        songTransitionPending = false;
        clearSongOverlay();
        if (hwnd)
            KillTimer(hwnd, kCopyFeedbackTimer);
        resetPageInteractionState();
        idleMode = target != PopupPage::Media;
        resetRootVisual();
        // 播放中两个页面的外层尺寸相同，切换时保持 HWND 的位置和大小；
        // 播放会话开始或结束使尺寸变化时，由 render() 中的 syncCardSize 重新定位。
        if (categoryTransition.active() && hasFromCardRect) {
            categoryHoverEnvelope = mergeScreenRects(fromCardRect, popupCardScreenRect());
            categoryHoverEnvelopeActive = true;
        }
        if (visibility.visible()) {
            if (visibility.animating())
                deferredRender = true;
            else
                render();
        }
    }

    void togglePage() {
        if (!playbackScene || !idlePageAllowed())
            return;
        if (currentPage() == PopupPage::Media)
            setPage(PopupPage::Idle, true);
        else if (currentPage() == PopupPage::Idle && idlePanelManual)
            setPage(PopupPage::Media);
    }

    bool hitIdleQuickExpand(float x, float y) const {
        return !categoryTransition.active() && idleMode && idle.hasQuickPanel() &&
               idle.showText && idleQuickExpandRect.right > idleQuickExpandRect.left &&
               contains(idleQuickExpandRect, x, y);
    }

    int hitIdleQuickTab(float x, float y) const {
        y -= cardOriginDip;
        if (categoryTransition.active() || quickExpandTransition.active() || !idleMode ||
            !idle.quickStartEnabled || !idle.todayTasksEnabled ||
            idleQuickExpandProgress(idle) < 0.99f)
            return -1;
        for (int i = 0; i < 2; ++i) {
            if (contains(idleQuickTabRects[i], x, y))
                return i;
        }
        return -1;
    }

    int hitIdleApp(float x, float y) const {
        y -= cardOriginDip;
        if (categoryTransition.active() || !idleMode || !idle.quickStartEnabled ||
            (idle.todayTasksEnabled && idleQuickTab != IdleQuickTab::QuickStart) ||
            idle.apps.empty() || !contains(idleListRect, x, y))
            return -1;
        const float contentY = y - idleListRect.top + idleScrollOffset;
        const int rowIndex = static_cast<int>(contentY / kIdleQuickRowPitchDip);
        if (rowIndex < 0)
            return -1;
        const float rowOffset = std::fmod(contentY, kIdleQuickRowPitchDip);
        if (rowOffset < 0.0f || rowOffset >= kIdleQuickCellSizeDip)
            return -1;
        const float gridLeft = idleQuickGridLeft();
        const float gridRight = gridLeft + kIdleQuickGridWidthDip;
        if (x < gridLeft || x >= gridRight)
            return -1;
        const float columnPosition = x - gridLeft;
        const int column = static_cast<int>(columnPosition /
                                            (kIdleQuickCellSizeDip +
                                             kIdleQuickCellGapDip));
        if (column < 0 || static_cast<size_t>(column) >= kIdleQuickColumnCount)
            return -1;
        const float cellOffset = std::fmod(columnPosition,
                                           kIdleQuickCellSizeDip +
                                               kIdleQuickCellGapDip);
        if (cellOffset < 0.0f || cellOffset >= kIdleQuickCellSizeDip)
            return -1;
        const int index = rowIndex * static_cast<int>(kIdleQuickColumnCount) + column;
        if (static_cast<size_t>(index) >= idle.apps.size() ||
            !idle.apps[static_cast<size_t>(index)].pathValid)
            return -1;
        return index;
    }

    int hitIdleTask(float x, float y) const {
        y -= cardOriginDip;
        if (categoryTransition.active() || !idleMode || !idle.todayTasksEnabled ||
            idleQuickTab != IdleQuickTab::TodayTasks || idle.todayTasks.empty() ||
            !contains(idleListRect, x, y))
            return -1;

        const float contentY = y - idleListRect.top + idleScrollOffset;
        const float rowPitch = kIdleTaskRowHeightDip + kIdleTaskRowGapDip;
        const int rowIndex = static_cast<int>(contentY / rowPitch);
        if (rowIndex < 0 || static_cast<size_t>(rowIndex) >= idle.todayTasks.size())
            return -1;
        const float rowOffset = std::fmod(contentY, rowPitch);
        if (rowOffset < 0.0f || rowOffset >= kIdleTaskRowHeightDip)
            return -1;

        const auto& task = idle.todayTasks[static_cast<size_t>(rowIndex)];
        return task.id.empty() || task.projectId.empty() ? -1 : rowIndex;
    }

    int hitIdleTaskCheckbox(float x, float y) const {
        const int rowIndex = hitIdleTask(x, y);
        if (rowIndex < 0)
            return -1;

        const float localY = y - cardOriginDip;
        const float rowTop = idleListRect.top +
                             static_cast<float>(rowIndex) *
                                 (kIdleTaskRowHeightDip + kIdleTaskRowGapDip) -
                             idleScrollOffset;
        // 可点击区域比视觉复选框稍大，降低精确点击成本，但仍限制在任务行左侧。
        const float checkboxTop = rowTop + (kIdleTaskRowHeightDip - 14.0f) * 0.5f;
        const D2D1_RECT_F checkboxHit =
            D2D1::RectF(idleListRect.left + 6.0f, checkboxTop - 4.0f,
                        idleListRect.left + 32.0f, checkboxTop + 18.0f);
        return contains(checkboxHit, x, localY) ? rowIndex : -1;
    }

    bool hitIdleScrollBar(float x, float y) const {
        y -= cardOriginDip;
        if (categoryTransition.active() || !idleMode || idleScrollMax <= 0.0f)
            return false;
        const D2D1_RECT_F hit = D2D1::RectF(
            idleScrollTrackRect.left - (kIdleScrollBarHitWidthDip -
                                        kIdleScrollBarWidthDip) * 0.5f,
            idleScrollTrackRect.top - 4.0f,
            idleScrollTrackRect.right + (kIdleScrollBarHitWidthDip -
                                         kIdleScrollBarWidthDip) * 0.5f,
            idleScrollTrackRect.bottom + 4.0f);
        return contains(hit, x, y);
    }

    bool hitIdleScrollThumb(float x, float y) const {
        if (!hitIdleScrollBar(x, y))
            return false;
        return contains(idleScrollThumbRect, x, y);
    }

    void setIdleScrollFromPointer(float y) {
        y -= cardOriginDip;
        if (idleScrollMax <= 0.0f)
            return;
        const float trackHeight = idleScrollTrackRect.bottom - idleScrollTrackRect.top;
        const float thumbHeight = idleScrollThumbRect.bottom - idleScrollThumbRect.top;
        const float usable = std::max(0.0f, trackHeight - thumbHeight);
        if (usable <= 0.0f)
            return;
        const float thumbTop = std::clamp(
            y - idleScrollDragOffset, idleScrollTrackRect.top,
            idleScrollTrackRect.bottom - thumbHeight);
        idleScrollOffset = (thumbTop - idleScrollTrackRect.top) / usable * idleScrollMax;
        idleScrollView.setOffset(idleScrollOffset);
        renderOrDefer();
    }

    void scrollIdleBy(float delta) {
        if (!idleMode || idleScrollMax <= 0.0f)
            return;
        idleScrollView.scrollBy(delta);
    }

    // 拖动/点击滑块：按 x 坐标换算百分比，本地即时反馈并上报
    void applyVolumeAt(float x) {
        const float trackLeft = volumeSliderRect.left;
        const float trackRight = volumeSliderRect.right;
        const float fraction =
            std::clamp((x - trackLeft) / std::max(1.0f, trackRight - trackLeft), 0.0f, 1.0f);
        applyCurrentVolume(static_cast<int>(std::lround(fraction * 100.0f)));
    }

    // 当前播放器音量：本地即时反馈并上报（卡内滑块与音量面板首行共用）
    void applyCurrentVolume(int next) {
        next = std::clamp(next, 0, 100);
        if (next == volume.percent && !volume.muted)
            return;
        volume.percent = next;
        volume.muted = false; // 调整音量即解除静音（控制器侧同样处理）
        const auto request = AppVolumeRequest::create(next);
        volume.requestRevision = request.revision;
        renderOrDefer();
        if (onAppVolume)
            onAppVolume(request);
    }

    // 点击音量图标切换滑块；动画关闭时直接到位
    void toggleVolumeSlider() {
        volumeSliderOn = !volumeSliderOn;
        if (!clientAnimations) {
            volumeSliderT = volumeSliderOn ? 1.0f : 0.0f;
            volumeSliderAnimating = false;
            volumeSliderTickMs = 0;
            syncAnimationFrames();
            renderOrDefer();
            return;
        }
        volumeSliderOpening = volumeSliderOn;
        volumeSliderAnimating = true;
        volumeSliderTickMs = runtime_log::uiTimeMs();
        syncAnimationFrames();
    }

    void toggleIdleQuickExpand() {
        if (!hwnd || !idleMode || !idle.hasQuickPanel() || !idle.showText)
            return;
        // 再次点击时先完成上一目标的图层交接，再从该状态反向展开/收起。
        if (quickExpandTransition.active())
            finishLayerTransition(quickExpandTransition, kIdleQuickExpandTimer);
        idleScrollOffset = idleScrollView.offset();
        idleScrollView.stop();
        quickExpansion.expanded = !quickExpansion.expanded;
        quickExpansion.progress = quickExpansion.expanded ? 1.0f : 0.0f;
        quickExpansion.opening = false;
        if (!clientAnimations || !visibility.visible() || visibility.animating()) {
            KillTimer(hwnd, kIdleQuickExpandTimer);
            renderOrDefer();
            return;
        }
        // 展开/收起由 DComp 合成层执行（render() 里装层）；定时器在合成器
        // 动画到达终点并静止后收尾：先预绘制最终状态，再撤层完成交接。
        quickExpandTransition.begin();
        SetTimer(hwnd, kIdleQuickExpandTimer,
                 static_cast<UINT>(kIdleQuickExpandMs) + 32, nullptr);
        render();
    }

    bool advanceVolumeSlider() {
        if (!volumeSliderAnimating)
            return false;
        const uint64_t now = runtime_log::uiTimeMs();
        const float dtMs =
            volumeSliderTickMs != 0 && now > volumeSliderTickMs
                ? std::min(64.0f, static_cast<float>(now - volumeSliderTickMs))
                : static_cast<float>(kTransitionFrameMs);
        volumeSliderTickMs = now;
        const float step = dtMs / kVolumeSliderMs;
        volumeSliderT += volumeSliderOpening ? step : -step;
        if (volumeSliderT >= 1.0f) {
            volumeSliderT = 1.0f;
            volumeSliderAnimating = false;
            volumeSliderTickMs = 0;
        } else if (volumeSliderT <= 0.0f) {
            volumeSliderT = 0.0f;
            volumeSliderAnimating = false;
            volumeSliderTickMs = 0;
        }
        return true;
    }

    bool hitSource(float x, float y) const {
        if (!available || categoryTransition.active() || currentPage() != PopupPage::Media ||
            media.sourceAppUserModelId.empty())
            return false;
        // 与 drawSource 的顶部来源行保持同一块可点击区域，给图标和名称都留出
        // 一点点击余量，但不侵入下面的封面和歌曲标题区域。
        return contains(mediaLayout_.sourceHit, x, y);
    }

    void trackMouseLeave() {
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
    }

    bool cursorInsideScreenRect(const RECT& rect) const {
        if (rect.right <= rect.left || rect.bottom <= rect.top)
            return false;
        POINT point{};
        if (!GetCursorPos(&point))
            return false;
        return point.x >= rect.left && point.x < rect.right && point.y >= rect.top &&
               point.y < rect.bottom;
    }

    bool cursorInsidePopupCard() const {
        return cursorInsideScreenRect(popupCardScreenRect());
    }

    bool cursorBetweenAnchorAndCard() const {
        RECT host{};
        if (!anchor || !GetWindowRect(anchor, &host))
            return false;
        const RECT card = popupCardScreenRect();
        RECT gap{};
        if (sideAnchored) {
            gap = {popupOnRightOfAnchor ? host.right : card.right, std::max(host.top, card.top),
                   popupOnRightOfAnchor ? card.left : host.left, std::min(host.bottom, card.bottom)};
        } else {
            gap = {std::max(host.left, card.left), placedAbove ? card.bottom : host.bottom,
                   std::min(host.right, card.right), placedAbove ? host.top : card.top};
        }
        return cursorInsideScreenRect(gap);
    }

    void refreshPopupHoverAfterTransition() {
        if (!hwnd || !visibility.visible())
            return;

        if (cursorInsidePopupCard()) {
            popupHover = true;
            categoryHoverEnvelopeActive = false;
            categoryHoverEnvelope = {};
            KillTimer(hwnd, kHideTimer);
            trackMouseLeave();
        } else if (categoryHoverEnvelopeActive &&
                   cursorInsideScreenRect(categoryHoverEnvelope)) {
            // 反向切换时，鼠标可能仍停在较高的旧组合卡片区域；该区域已经
            // 不属于缩短后的 HWND，但仍视为本次切换的连续悬浮范围。
            popupHover = false;
            KillTimer(hwnd, kHideTimer);
            SetTimer(hwnd, kHideTimer, kHideDelayMs, nullptr);
        } else {
            categoryHoverEnvelopeActive = false;
            categoryHoverEnvelope = {};
            popupHover = false;
            if (!anchorHover)
                SetTimer(hwnd, kHideTimer, kHideDelayMs, nullptr);
        }
    }

    void scheduleHide() {
        if (!hwnd || !visibility.visible() || anchorHover || popupHover ||
            volumeDragging || layerTransitionActive())
            return;
        KillTimer(hwnd, kShowTimer);
        SetTimer(hwnd, kHideTimer, kHideDelayMs, nullptr);
    }

    void renderOrDefer() {
        // DComp 正在独立驱动内容层时，主表面重绘不能更新层内快照；
        // 最终收尾帧会统一提交最新状态。
        if (layerTransitionActive())
            return;
        if (visibility.animating()) {
            deferredRender = true;
            return;
        }
        render();
    }

    void refreshThemeColors() {
        themeDirty = true;
        if (hwnd && visibility.visible())
            renderOrDefer();
    }

    void showPopup() {
        if (!hwnd || !enabled || !available)
            return;
        suppressCloseReopen = false;
        cancelDeviceIdleRelease();
        const auto showStarted = runtime_log::uiTimeMs();
        const bool wasVisible = visibility.visible();
        if (visibility.closing()) {
            KillTimer(hwnd, kCloseTimer);
            KillTimer(hwnd, kHideTimer);
            const float t = std::min(1.0f, static_cast<float>(GetTickCount64() - closeStartedMs) /
                                              static_cast<float>(kCloseAnimationMs));
            // Match the SmoothStep offset of the outgoing composition animation.
            const float progress = t * t * (3.0f - 2.0f * t);
            const UINT duration = std::max(1u, static_cast<UINT>(kOpenAnimationMs * t));
            visibility.beginOpen();
            // 先绑定设备并绘制退场期间累积的新内容，再提交反向恢复动画。
            deferredRender = false;
            if (!render()) {
                hideImmediate();
                return;
            }
            if (!renderer.animateRoot(closeOffset.x * progress, 0, closeOffset.y * progress, 0,
                                      1, 1, static_cast<float>(duration) / 1000.0f))
                resetRootVisual();
            if (!renderer.commit()) {
                hideImmediate();
                return;
            }
            SetTimer(hwnd, kEnterTimer, duration, nullptr);
            return;
        }
        KillTimer(hwnd, kShowTimer);
        KillTimer(hwnd, kHideTimer);
        KillTimer(hwnd, kCloseTimer);
        KillTimer(hwnd, kEnterTimer);
        KillTimer(hwnd, kVolumePanelTimer);
        KillTimer(hwnd, kIdleQuickExpandTimer);
        KillTimer(hwnd, kBackdropTimer);
        albumGlowTimerRunning = false;
        backdropTimerRunning = false;
        scrollTimerRunning = false;
        scrollTimerHighFreq = false;
        scrollAnyMoving = false;
        volumeSliderAnimating = false;
        volumeSliderTickMs = 0;
        stopPanelScrollFrames();
        deferredRender = false;
        visibility.beginOpen();
        reposition();
        syncCaptureExclusion();
        const auto positioned = runtime_log::uiTimeMs();
        const bool canUseMaterialBackdropOnEitherPage =
            materialBackgroundActiveForPage(PopupPage::Media) ||
            materialBackgroundActiveForPage(PopupPage::Idle);
        if (canUseMaterialBackdropOnEitherPage)
            backdrop.markDirty();
        if (!render()) {
            hideImmediate();
            return;
        }
        const auto rendered = runtime_log::uiTimeMs();

        // 窗口本身保持固定位置，只让 DirectComposition 根视觉做位移动画。
        // 透明度始终为 1，避免淡入淡出时出现第二层背板。
        resetRootVisual();
        const float fromX = sideAnchored
                                ? (popupOnRightOfAnchor ? -animationTravelPx
                                                         : animationTravelPx)
                                : 0.0f;
        const float fromY = sideAnchored ? 0.0f
                                         : (placedAbove ? animationTravelPx
                                                        : -animationTravelPx);
        if (!renderer.animateRoot(fromX, 0.0f, fromY, 0.0f,
                                  1.0f, 1.0f,
                                  static_cast<float>(kOpenAnimationMs) / 1000.0f)) {
            resetRootVisual();
        }
        renderer.commit();
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        visibility.markVisible();
        onScreen = true;
        updateBackdropTimer();
        runtime_log::writef(L"[action][media-popup] shown trigger=%s",
                            opensOnHover() ? L"hover" : L"click");
        if (!wasVisible && onPanelOpened)
            onPanelOpened();
        SetTimer(hwnd, kEnterTimer, kOpenAnimationMs, nullptr);
        const auto shown = runtime_log::uiTimeMs();
        if (shown - showStarted >= 24) {
            runtime_log::writef(
                L"[ui][media-popup-show] prepare=%llums render=%llums reveal=%llums",
                static_cast<unsigned long long>(positioned - showStarted),
                static_cast<unsigned long long>(rendered - positioned),
                static_cast<unsigned long long>(shown - rendered));
        }
    }

    void hideAnimated() {
        if (!visibility.visible() || visibility.closing() || categoryTransition.active() ||
            quickExpandTransition.active() || volumePanelTransition.active() ||
            lyricPanelTransition.active())
            return;
        idleScrollOffset = idleScrollView.offset();
        idleScrollView.stop();
        idleScrollView.setVisible(false);
        KillTimer(hwnd, kHideTimer);
        KillTimer(hwnd, kEnterTimer);
        KillTimer(hwnd, kVolumePanelTimer);
        KillTimer(hwnd, kIdleQuickExpandTimer);
        KillTimer(hwnd, kBackdropTimer);
        albumGlowTimerRunning = false;
        backdropTimerRunning = false;
        scrollTimerRunning = false;
        scrollTimerHighFreq = false;
        scrollAnyMoving = false;
        volumeSliderAnimating = false;
        volumeSliderTickMs = 0;
        stopPanelScrollFrames();
        deferredRender = false;
        visibility.beginClose();
        if (!render()) {
            hideImmediate();
            return;
        }
        runtime_log::writef(L"[action][media-popup] hide");
        const float toX = sideAnchored
                              ? (popupOnRightOfAnchor ? -animationTravelPx
                                                       : animationTravelPx)
                              : 0.0f;
        const float toY = sideAnchored ? 0.0f
                                       : (placedAbove ? animationTravelPx
                                                      : -animationTravelPx);
        if (!renderer.animateRoot(0.0f, toX, 0.0f, toY,
                                  1.0f, 1.0f,
                                  static_cast<float>(kCloseAnimationMs) / 1000.0f)) {
            hideImmediate();
            return;
        }
        songRootAnimationInstalled = false;
        renderer.commit();
        closeOffset = {toX, toY};
        closeStartedMs = GetTickCount64();
        SetTimer(hwnd, kCloseTimer, kCloseAnimationMs, nullptr);
    }

    void onPopupEnter() {
        popupHover = true;
        if (!categoryTransition.active()) {
            categoryHoverEnvelopeActive = false;
            categoryHoverEnvelope = {};
        }
        KillTimer(hwnd, kHideTimer);
        trackMouseLeave();
        if (visibility.closing() && !suppressCloseReopen)
            showPopup();
    }

    void onPopupLeave() {
        popupHover = false;
        scheduleHide();
    }

    void onAnchorEnter() {
        anchorHover = true;
        if (!hwnd)
            return;
        KillTimer(hwnd, kHideTimer);
        if (visibility.closing() && opensOnHover() && !suppressCloseReopen) {
            showPopup();
            return;
        }
        if (enabled && available && !visibility.visible() && opensOnHover()) {
            SetTimer(hwnd, kShowTimer, kShowDelayMs, nullptr);
        }
    }

    void onAnchorClick() {
        anchorHover = true;
        // 退场动画期间仍处于可见阶段，点击锚点应打断退场恢复显示。
        if (!hwnd || !enabled || !available || opensOnHover() ||
            (visibility.visible() && !visibility.closing()))
            return;
        KillTimer(hwnd, kHideTimer);
        KillTimer(hwnd, kShowTimer);
        showPopup();
    }

    void onAnchorLeave() {
        anchorHover = false;
        KillTimer(hwnd, kShowTimer);
        scheduleHide();
    }

    void hideImmediate() {
        hasUnifiedAnchorPoint = false;
        const bool wasVisible = visibility.visible();
        idleScrollOffset = idleScrollView.offset();
        idleScrollView.stop();
        idleScrollView.setVisible(false);
        if (playbackScene && idleMode && !inlineControls)
            idleMode = false;
        idlePanelManual = false;
        visibility.hide();
        suppressCloseReopen = false;
        onScreen = false;
        stopCategoryTransition();
        stopQuickExpandTransition();
        stopVolumePanelTransition();
        categoryHoverEnvelopeActive = false;
        categoryHoverEnvelope = {};
        idleContentTransition = {};
        categorySnapshot = {};
        songTransitionPending = false;
        clearSongOverlay();
        volumeSliderOn = false;
        volumeSliderT = 0.0f;
        volumeDragging = false;
        volumePanelDrag = kVolumeRowNone;
        volumePanelOn = false;
        resetVolumePanelScroll();
        otherVolumes.reset();
        // 歌词面板不记忆打开状态，隐藏即收起。
        closeLyricPanelImmediate();
        hoverVolume = false;
        pressedVolume = false;
        hoverIdleApp = -1;
        pressedIdleApp = -1;
        hoverIdleTask = -1;
        hoverIdleTaskCheckbox = -1;
        pressedIdleTask = -1;
        idleScrollDragging = false;
        resetPageInteractionState();
        quickExpansion.expanded = false;
        quickExpansion.opening = false;
        quickExpansion.progress = 0.0f;
        if (!hwnd)
            return;
        killTimers();
        clearCaptureExclusionForHide();
        ShowWindow(hwnd, SW_HIDE);
        // 无可见画面时可能重复请求隐藏，不延后已经安排好的设备链空闲回收；
        // 已经彻底释放过设备时也不再重复执行空释放与空提交。
        if ((wasVisible || deviceGeneration != 0) && deviceReleaseAt == 0) {
            resetRootVisual();
            // 画面与合成表面立即回收；短时间连续开关复用设备链，闲置后再释放底层设备。
            releaseDeviceResources();
            idleScrollView.discardDeviceResources();
            renderer.releaseWindowResources();
            renderer.commit();
        }
        if (deviceGeneration != 0 && deviceReleaseAt == 0) {
            deviceReleaseAt = GetTickCount64() + kDeviceIdleMs;
            if (!SetTimer(hwnd, kDeviceIdleTimer, kDeviceIdleMs, nullptr)) {
                deviceReleaseAt = 0;
                releaseDrawingResources();
            }
        }
    }

    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
        case WM_CREATE:
            return 0;
        case kPanelScrollFrameMessage:
            panelScrollFrames.acknowledge();
            if (!panelScrollFramesRunning)
                return 0;
            // 开合动画或隐藏时直接落到目标位置并停止调度；层转场期间冻结视觉进度并同步基准。
            if (visibility.animating() || !visibility.visible()) {
                if (lyricScrollStartMs != 0) {
                    lyricScroll = lyricScrollTo;
                    lyricScrollStartMs = 0;
                }
                finishVolumePanelScroll();
                if (volumeSliderAnimating) {
                    volumeSliderT = volumeSliderOpening ? 1.0f : 0.0f;
                    volumeSliderAnimating = false;
                    volumeSliderTickMs = 0;
                }
                scrollTimerRunning = false;
                scrollTimerHighFreq = false;
                scrollAnyMoving = false;
                albumGlowTimerRunning = false;
                stopPanelScrollFrames();
                return 0;
            }
            if (layerTransitionActive()) {
                if (scrollTimerRunning)
                    scrollTickMs = GetTickCount64();
                if (volumeSliderAnimating)
                    volumeSliderTickMs = runtime_log::uiTimeMs();
                if (albumGlowTimerRunning)
                    albumGlow.advance(false);
                return 0;
            }
            {
                bool needsRender = false;
                if (advanceLyricScroll())
                    needsRender = true;
                if (advanceVolumePanelScroll())
                    needsRender = true;
                if (advanceVolumeSlider())
                    needsRender = true;
                if (scrollTimerRunning) {
                    const auto scrollStep = advanceTextScroll();
                    scrollAnyMoving = scrollStep.anyMoving;
                    scrollTimerHighFreq = idleContentTransition.active || scrollAnyMoving;
                    const bool taskTitleScrolling =
                        idleMode && hoverIdleTask >= 0 &&
                        idleTaskTitleWidth > idleTaskTitleAreaWidth();
                    if (scrollStep.anyMoved || idleContentTransition.active) {
                        // 只有任务标题在滚时，列表层自己重画即可，避免整张卡片反复清屏造成闪烁。
                        if (taskTitleScrolling && scrollStep.taskMoved && !scrollStep.quoteMoved &&
                            !idleContentTransition.active && !layerTransitionActive() &&
                            idleTaskScrollPrimed) {
                            paintIdleScrollView(cardWidthDip());
                        } else {
                            // 第一次滚动先整卡提交一帧，让列表层和卡片在同一帧接上，避免闪一下。
                            idleTaskScrollPrimed = taskTitleScrolling;
                            needsRender = true;
                        }
                    }
                }
                if (albumGlowTimerRunning) {
                    albumGlow.advance(albumGlowFlowing());
                    needsRender = true;
                    updateAlbumGlowTimer();
                }
                syncAnimationFrames();
                if (needsRender)
                    renderOrDefer();
            }
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                POINT point{};
                if (GetCursorPos(&point) && ScreenToClient(hwnd, &point) &&
                    (hitProgress(clientDipX(point.x), clientDipY(point.y)) ||
                     hitSource(clientDipX(point.x), clientDipY(point.y)) ||
                     hitVolumeIcon(clientDipX(point.x), clientDipY(point.y)) ||
                     hitVolumeSlider(clientDipX(point.x), clientDipY(point.y)) ||
                     hitVolumePanelTrack(clientDipX(point.x), clientDipY(point.y)) !=
                         kVolumeRowNone ||
                     hitVolumePanelIcon(clientDipX(point.x), clientDipY(point.y)) !=
                         kVolumeRowNone ||
                     hitLyricButton(clientDipX(point.x), clientDipY(point.y)) ||
                     hitLyricLine(clientDipX(point.x), clientDipY(point.y)) >= 0 ||
                     hitPageArrow(clientDipX(point.x), clientDipY(point.y)) ||
                     hitCopy(clientDipX(point.x), clientDipY(point.y)) ||
                     hitIdleQuickExpand(clientDipX(point.x), clientDipY(point.y)) ||
                     hitIdleQuickTab(clientDipX(point.x), clientDipY(point.y)) >= 0 ||
                     hitIdleApp(clientDipX(point.x), clientDipY(point.y)) >= 0 ||
                     hitIdleTask(clientDipX(point.x), clientDipY(point.y)) >= 0)) {
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                    return TRUE;
                }
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_MOUSEMOVE: {
            onPopupEnter();
            const float mx = clientDipX(GET_X_LPARAM(lp));
            const float my = clientDipY(GET_Y_LPARAM(lp));
            if (idleMode) {
                if (idleScrollDragging) {
                    setIdleScrollFromPointer(my);
                    return 0;
                }
                const int idleApp = hitIdleApp(mx, my);
                const int idleTask = hitIdleTask(mx, my);
                const int idleTaskCheckbox = hitIdleTaskCheckbox(mx, my);
                const bool arrow = hitPageArrow(mx, my);
                const bool copy = hitCopy(mx, my);
                const bool quickExpand = hitIdleQuickExpand(mx, my);
                const int quickTab = hitIdleQuickTab(mx, my);
                if (idleApp != hoverIdleApp || idleTask != hoverIdleTask ||
                    idleTaskCheckbox != hoverIdleTaskCheckbox ||
                    arrow != hoverPageArrow || copy != hoverCopy ||
                    quickExpand != hoverIdleQuickExpand || quickTab != hoverIdleQuickTab ||
                    hoverVolume) {
                    hoverIdleApp = idleApp;
                    if (idleTask != hoverIdleTask) {
                        hoverIdleTask = idleTask;
                        refreshIdleTaskTitleLayout();
                    }
                    hoverIdleTaskCheckbox = idleTaskCheckbox;
                    hoverPageArrow = arrow;
                    hoverCopy = copy;
                    hoverIdleQuickExpand = quickExpand;
                    hoverIdleQuickTab = quickTab;
                    hoverVolume = false;
                    renderOrDefer();
                }
                return 0;
            }
            if (volumeDragging) {
                if (volumePanelDrag != kVolumeRowNone)
                    applyVolumePanelDragAt(mx);
                else
                    applyVolumeAt(mx);
                return 0;
            }
            syncVolumePanelFrozen(pointInVolumePanel(my));
            const int button = hitButton(mx, my);
            const bool volHover = hitVolumeIcon(mx, my) || hitVolumeSlider(mx, my);
            const bool arrow = hitPageArrow(mx, my);
            const bool lyricButton = hitLyricButton(mx, my);
            const int lyricLine = hitLyricLine(mx, my);
            if (button != hoverButton || volHover != hoverVolume || arrow != hoverPageArrow ||
                lyricButton != hoverLyricButton || lyricLine != hoverLyricLine) {
                hoverButton = button;
                hoverVolume = volHover;
                hoverPageArrow = arrow;
                hoverLyricButton = lyricButton;
                hoverLyricLine = lyricLine;
                renderOrDefer();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            hoverButton = -1;
            hoverVolume = false;
            hoverLyricButton = false;
            hoverLyricLine = -1;
            if (!volumeDragging)
                syncVolumePanelFrozen(false);
            hoverIdleApp = -1;
            hoverIdleTask = -1;
            hoverIdleTaskCheckbox = -1;
            refreshIdleTaskTitleLayout();
            hoverPageArrow = false;
            hoverCopy = false;
            hoverIdleQuickExpand = false;
            hoverIdleQuickTab = -1;
            onPopupLeave();
            renderOrDefer();
            return 0;
        case WM_LBUTTONDOWN: {
            idleScrollOffset = idleScrollView.offset();
            idleScrollView.stop();
            const float x = clientDipX(GET_X_LPARAM(lp));
            const float y = clientDipY(GET_Y_LPARAM(lp));
            if (idleMode) {
                if (hitPageArrow(x, y)) {
                    pressedPageArrow = true;
                    SetCapture(hwnd);
                    renderOrDefer();
                    return 0;
                }
                if (hitCopy(x, y)) {
                    pressedCopy = true;
                    SetCapture(hwnd);
                    renderOrDefer();
                    return 0;
                }
                if (hitIdleQuickExpand(x, y)) {
                    pressedIdleQuickExpand = true;
                    SetCapture(hwnd);
                    renderOrDefer();
                    return 0;
                }
                const int quickTab = hitIdleQuickTab(x, y);
                if (quickTab >= 0) {
                    pressedIdleQuickTab = quickTab;
                    SetCapture(hwnd);
                    renderOrDefer();
                    return 0;
                }
                if (hitIdleScrollThumb(x, y)) {
                    idleScrollDragging = true;
                    idleScrollDragOffset = y - cardOriginDip -
                                           idleScrollThumbRect.top;
                    SetCapture(hwnd);
                    return 0;
                }
                if (hitIdleScrollBar(x, y)) {
                    const float localY = y - cardOriginDip;
                    const float page = std::max(1.0f, idleListRect.bottom - idleListRect.top);
                    scrollIdleBy(localY < idleScrollThumbRect.top ? -page : page);
                    return 0;
                }
                pressedIdleApp = hitIdleApp(x, y);
                pressedIdleTask = hitIdleTask(x, y);
                pressedIdleTaskCheckbox = hitIdleTaskCheckbox(x, y);
                if (pressedIdleApp >= 0 || pressedIdleTask >= 0) {
                    SetCapture(hwnd);
                    renderOrDefer();
                }
                return 0;
            }
            if (hitPageArrow(x, y)) {
                pressedPageArrow = true;
                SetCapture(hwnd);
                renderOrDefer();
                return 0;
            }
            // 音量控件优先：图标按下待点击切换滑块；滑块按下直接进入拖动
            if (hitVolumeSlider(x, y)) {
                volumeDragging = true;
                SetCapture(hwnd);
                applyVolumeAt(x);
                return 0;
            }
            if (const int row = hitVolumePanelTrack(x, y); row != kVolumeRowNone) {
                volumeDragging = true;
                volumePanelDrag = row;
                syncVolumePanelFrozen(true);
                SetCapture(hwnd);
                applyVolumePanelDragAt(x);
                renderOrDefer();
                return 0;
            }
            if (const int row = hitVolumePanelIcon(x, y); row >= 0) {
                sendOtherVolumeRequest(otherVolumes.toggleMuted(static_cast<size_t>(row)));
                return 0;
            }
            if (hitVolumeIcon(x, y)) {
                pressedVolume = true;
                SetCapture(hwnd);
                renderOrDefer();
                return 0;
            }
            if (hitLyricButton(x, y)) {
                pressedLyricButton = true;
                SetCapture(hwnd);
                renderOrDefer();
                return 0;
            }
            // 歌词行按下只记录，松开仍在同一行时才跳转，避免滚动浏览时误触。
            if (const int line = hitLyricLine(x, y); line >= 0) {
                pressedLyricLine = line;
                pressedControlSessionGeneration = media.sessionGeneration;
                SetCapture(hwnd);
                renderOrDefer();
                return 0;
            }
            if (onControl && hitProgress(x, y)) {
                const auto& track = mediaLayout_.track;
                const double fraction =
                    static_cast<double>(x - track.left) / (track.right - track.left);
                onControl(MediaControl::Seek, media.sessionGeneration,
                          static_cast<int64_t>(fraction * media.durationMs));
                return 0;
            }
            pressedSource = hitSource(x, y);
            pressedSourceAppUserModelId = pressedSource ? media.sourceAppUserModelId : L"";
            const int button = pressedSource ? -1 : hitButton(x, y);
            if (pressedSource || button >= 0) {
                pressedButton = button;
                pressedControlSessionGeneration = media.sessionGeneration;
                SetCapture(hwnd);
                renderOrDefer();
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            const float x = clientDipX(GET_X_LPARAM(lp));
            const float y = clientDipY(GET_Y_LPARAM(lp));
            if (idleMode) {
                const bool arrow = pressedPageArrow;
                const bool arrowHit = hitPageArrow(x, y);
                pressedPageArrow = false;
                const bool copy = pressedCopy;
                const bool copyHit = hitCopy(x, y);
                pressedCopy = false;
                const bool quickExpand = pressedIdleQuickExpand;
                const bool quickExpandHit = hitIdleQuickExpand(x, y);
                pressedIdleQuickExpand = false;
                if (arrow && arrowHit) {
                    if (GetCapture() == hwnd)
                        ReleaseCapture();
                    togglePage();
                    return 0;
                }
                if (copy && copyHit) {
                    if (GetCapture() == hwnd)
                        ReleaseCapture();
                    copyIdleQuote();
                    renderOrDefer();
                    return 0;
                }
                if (quickExpand && quickExpandHit) {
                    if (GetCapture() == hwnd)
                        ReleaseCapture();
                    toggleIdleQuickExpand();
                    return 0;
                }
                const int pressedTab = pressedIdleQuickTab;
                const int tabHit = hitIdleQuickTab(x, y);
                pressedIdleQuickTab = -1;
                if (pressedTab >= 0 && pressedTab == tabHit) {
                    if (GetCapture() == hwnd)
                        ReleaseCapture();
                    idleQuickTab = pressedTab == 0 ? IdleQuickTab::QuickStart
                                                   : IdleQuickTab::TodayTasks;
                    idleScrollOffset = 0.0f;
                    hoverIdleApp = -1;
                    hoverIdleTask = -1;
                    hoverIdleTaskCheckbox = -1;
                    refreshIdleTaskTitleLayout();
                    renderOrDefer();
                    return 0;
                }
                if (idleScrollDragging) {
                    idleScrollDragging = false;
                    if (GetCapture() == hwnd)
                        ReleaseCapture();
                    return 0;
                }
                const int pressed = pressedIdleApp;
                const int hit = hitIdleApp(x, y);
                pressedIdleApp = -1;
                const int pressedTask = pressedIdleTask;
                const int hitTask = hitIdleTask(x, y);
                pressedIdleTask = -1;
                const int pressedTaskCheckbox = pressedIdleTaskCheckbox;
                const int hitTaskCheckbox = hitIdleTaskCheckbox(x, y);
                pressedIdleTaskCheckbox = -1;
                if (GetCapture() == hwnd)
                    ReleaseCapture();
                renderOrDefer();
                if (pressed >= 0 && pressed == hit &&
                    static_cast<size_t>(pressed) < idle.apps.size() &&
                    onIdleAppOpen) {
                    const std::wstring path = idle.apps[static_cast<size_t>(pressed)].path;
                    hideImmediate();
                    anchorHover = false;
                    onIdleAppOpen(path);
                } else if (idle.todayTasksEnabled && pressedTaskCheckbox >= 0 &&
                           pressedTaskCheckbox == hitTaskCheckbox &&
                           static_cast<size_t>(pressedTaskCheckbox) < idle.todayTasks.size() &&
                           onIdleTaskComplete) {
                    const IdleTaskInfo task =
                        idle.todayTasks[static_cast<size_t>(pressedTaskCheckbox)];
                    onIdleTaskComplete(task);
                } else if (pressedTaskCheckbox < 0 && idle.todayTasksEnabled &&
                           pressedTask >= 0 &&
                           pressedTask == hitTask &&
                           static_cast<size_t>(pressedTask) < idle.todayTasks.size() &&
                           onIdleTaskOpen) {
                    const IdleTaskInfo task = idle.todayTasks[static_cast<size_t>(pressedTask)];
                    hideImmediate();
                    anchorHover = false;
                    onIdleTaskOpen(task);
                }
                return 0;
            }
            if (pressedPageArrow) {
                const bool hit = hitPageArrow(x, y);
                pressedPageArrow = false;
                if (GetCapture() == hwnd)
                    ReleaseCapture();
                if (hit)
                    togglePage();
                renderOrDefer();
                return 0;
            }
            if (volumeDragging) {
                if (volumePanelDrag != kVolumeRowNone) {
                    applyVolumePanelDragAt(x);
                    endVolumePanelDrag();
                    syncVolumePanelFrozen(pointInVolumePanel(y));
                    renderOrDefer();
                } else {
                    applyVolumeAt(x);
                    volumeDragging = false;
                    if (GetCapture() == hwnd)
                        ReleaseCapture();
                }
                popupHover = cursorInsidePopupCard();
                scheduleHide();
                return 0;
            }
            if (pressedVolume) {
                pressedVolume = false;
                if (GetCapture() == hwnd)
                    ReleaseCapture();
                if (hitVolumeIcon(x, y)) {
                    if (otherVolumes.enabled())
                        toggleVolumePanel();
                    else
                        toggleVolumeSlider();
                }
                renderOrDefer();
                return 0;
            }
            if (pressedLyricButton) {
                pressedLyricButton = false;
                if (GetCapture() == hwnd)
                    ReleaseCapture();
                if (hitLyricButton(x, y))
                    toggleLyricPanel();
                else
                    renderOrDefer();
                return 0;
            }
            if (pressedLyricLine >= 0) {
                const int pressed = pressedLyricLine;
                const auto pressedSession = pressedControlSessionGeneration;
                pressedLyricLine = -1;
                if (GetCapture() == hwnd)
                    ReleaseCapture();
                renderOrDefer();
                if (pressed == hitLyricLine(x, y) && onControl &&
                    pressedSession == media.sessionGeneration &&
                    static_cast<size_t>(pressed) < lyricLineCount()) {
                    const int64_t target = (*lyricLines)[static_cast<size_t>(pressed)].ms;
                    // 跳转后恢复跟随，列表随新进度滚到所点的行。
                    resumeLyricFollow();
                    onControl(MediaControl::Seek, pressedSession, std::max<int64_t>(target, 0));
                }
                return 0;
            }
            const bool source = hitSource(x, y);
            const int button = source ? -1 : hitButton(x, y);
            const int pressed = pressedButton;
            const auto pressedControlSession = pressedControlSessionGeneration;
            const bool sourcePressed = pressedSource;
            std::wstring sourceId = std::move(pressedSourceAppUserModelId);
            pressedButton = -1;
            pressedSource = false;
            pressedSourceAppUserModelId.clear();
            if (GetCapture() == hwnd)
                ReleaseCapture();
            renderOrDefer();
            if (sourcePressed && source && !sourceId.empty() &&
                sourceId == media.sourceAppUserModelId && onSourceOpen) {
                hideImmediate();
                onSourceOpen(sourceId);
            } else if (pressed >= 0 && pressed == button && onControl &&
                       pressedControlSession == media.sessionGeneration) {
                onControl(static_cast<MediaControl>(pressed), pressedControlSession, 0);
            }
            return 0;
        }
        case WM_MOUSEWHEEL: {
            // 音量图标/展开的滑块上滚动：直接调整应用音量（每格 ±2）
            POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &point);
            const float x = clientDipX(point.x);
            const float y = clientDipY(point.y);
            if (idleMode) {
                const float localY = y - cardOriginDip;
                if (contains(idleListRect, x, localY) || hitIdleScrollBar(x, y)) {
                    scrollIdleBy(-static_cast<float>(GET_WHEEL_DELTA_WPARAM(wp)) /
                                 WHEEL_DELTA * 32.0f);
                }
                return 0;
            }
            if (pointInLyricPanel(x, y)) {
                scrollLyricsBy(-static_cast<float>(GET_WHEEL_DELTA_WPARAM(wp)) / WHEEL_DELTA *
                               kLyricRowHeightDip);
                return 0;
            }
            if (volumePanelInteractive() && pointInVolumePanel(y)) {
                const int delta = GET_WHEEL_DELTA_WPARAM(wp);
                const auto layout = currentVolumePanelLayout();
                const float localY = y - cardOriginDip;
                const int row = volumeRowAt(layout, otherVolumes.rows().size(), localY,
                                            volumePanelScroll);
                const bool sliderColumn =
                    row != kVolumeRowNone &&
                    x >= volumePanelRowGeometry(layout, row).track.left - 7.0f;
                // 列表内：滑块与数值列调整该行音量；图标与名称列在可滚动时滚动列表。
                if (row != kVolumeRowCurrent && layout.maxScroll > 0.0f && !sliderColumn &&
                    localY >= layout.list.top) {
                    const float base =
                        volumePanelScrollStartMs != 0 ? volumePanelScrollTo : volumePanelScroll;
                    setVolumePanelScrollTarget(base - static_cast<float>(delta) / WHEEL_DELTA *
                                                          36.0f);
                    renderOrDefer();
                    return 0;
                }
                const int steps = delta / WHEEL_DELTA;
                if (steps == 0)
                    return 0;
                if (row == kVolumeRowCurrent) {
                    if (volume.available)
                        applyCurrentVolume(volume.percent + steps * 2);
                } else if (row >= 0) {
                    const auto& rows = otherVolumes.rows();
                    sendOtherVolumeRequest(otherVolumes.setPercent(
                        static_cast<size_t>(row),
                        rows[static_cast<size_t>(row)].app.percent + steps * 2));
                }
                return 0;
            }
            if (onAppVolume && volume.available && (hitVolumeIcon(x, y) || hitVolumeSlider(x, y))) {
                const int steps = GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA;
                if (steps != 0) {
                    volume.percent = std::clamp(volume.percent + steps * 2, 0, 100);
                    volume.muted = false;
                    const auto request = AppVolumeRequest::create(volume.percent);
                    volume.requestRevision = request.revision;
                    renderOrDefer();
                    onAppVolume(request);
                }
            }
            return 0;
        }
        case WM_CAPTURECHANGED:
            if (volumeDragging) {
                volumeDragging = false;
                volumePanelDrag = kVolumeRowNone;
                syncVolumePanelFrozen(false);
                popupHover = cursorInsidePopupCard();
                scheduleHide();
            }
            pressedButton = -1;
            pressedSource = false;
            pressedSourceAppUserModelId.clear();
            pressedVolume = false;
            pressedLyricButton = false;
            pressedLyricLine = -1;
            pressedIdleApp = -1;
            pressedIdleTask = -1;
            pressedIdleTaskCheckbox = -1;
            idleScrollDragging = false;
            pressedPageArrow = false;
            pressedCopy = false;
            pressedIdleQuickExpand = false;
            pressedIdleQuickTab = -1;
            renderOrDefer();
            return 0;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_NCHITTEST:
        {
            POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &point);
            const float x = clientDipX(point.x);
            const float y = clientDipY(point.y);
            if (x < 0.0f || x > cardWidthDip() || y < cardOriginDip ||
                y > cardOriginDip + popupHeightDip())
                return HTTRANSPARENT;
            return HTCLIENT;
        }
        case WM_TIMER:
            if (idleScrollView.tick(wp))
                return 0;
            if (wp == kDeviceIdleTimer) {
                if (!visibility.visible() && deviceReleaseAt != 0 &&
                    GetTickCount64() >= deviceReleaseAt) {
                    releaseDrawingResources();
                    runtime_log::writef(L"[ui][media-popup] idle device released");
                }
            } else if (wp == kShowTimer) {
                KillTimer(hwnd, kShowTimer);
                if (anchorHover && opensOnHover())
                    showPopup();
            } else if (wp == kHideTimer) {
                KillTimer(hwnd, kHideTimer);
                if (volumeDragging || layerTransitionActive())
                    return 0;
                if (categoryHoverEnvelopeActive) {
                    if (cursorInsidePopupCard()) {
                        popupHover = true;
                        categoryHoverEnvelopeActive = false;
                        categoryHoverEnvelope = {};
                        trackMouseLeave();
                        return 0;
                    }
                    if (cursorInsideScreenRect(categoryHoverEnvelope)) {
                        SetTimer(hwnd, kHideTimer, kHideDelayMs, nullptr);
                        return 0;
                    }
                    categoryHoverEnvelopeActive = false;
                    categoryHoverEnvelope = {};
                    popupHover = false;
                }
                if (!anchorHover && !popupHover) {
                    if (cursorInsidePopupCard())
                        onPopupEnter();
                    else if (cursorBetweenAnchorAndCard())
                        SetTimer(hwnd, kHideTimer, kHideDelayMs, nullptr);
                    else
                        hideAnimated();
                }
            } else if (wp == kCloseTimer) {
                KillTimer(hwnd, kCloseTimer);
                if (visibility.closing() &&
                    (suppressCloseReopen ||
                     (!popupHover && (!anchorHover || !opensOnHover()))))
                    hideImmediate();
                else if (visibility.closing())
                    showPopup();
            } else if (wp == kEnterTimer) {
                KillTimer(hwnd, kEnterTimer);
                visibility.finishOpen();
                if (visibility.visible() && !visibility.closing()) {
                    if (deferredRender || idleMode) {
                        deferredRender = false;
                        render();
                    }
                    updateScrollTimer(textAreaWidth(kPopupWidthDip));
                    updateAlbumGlowTimer();
                    updateBackdropTimer();
                }
            } else if (wp == kCopyFeedbackTimer) {
                KillTimer(hwnd, kCopyFeedbackTimer);
                copySucceeded = false;
                renderOrDefer();
            } else if (wp == kSongOverlayTimer) {
                KillTimer(hwnd, kSongOverlayTimer);
                finishSongOverlay();
            } else if (wp == kLyricFollowTimer) {
                resumeLyricFollow();
            } else if (wp == kBackdropTimer) {
                if (visibility.animating() || !visibility.visible() ||
                    !acrylicBackdropActiveForPage(currentPage())) {
                    KillTimer(hwnd, kBackdropTimer);
                    backdropTimerRunning = false;
                    return 0;
                }
                backdrop.markDirty();
                renderOrDefer();
            } else if (wp == kIdleQuickExpandTimer || wp == kCategoryTimer ||
                       wp == kVolumePanelTimer || wp == kLyricPanelTimer) {
                // 合成器动画已到终点并静止：先隐藏着预绘制最终页面，再撤层完成交接。
                KillTimer(hwnd, wp);
                auto& transition = wp == kIdleQuickExpandTimer ? quickExpandTransition
                                   : wp == kVolumePanelTimer   ? volumePanelTransition
                                   : wp == kLyricPanelTimer    ? lyricPanelTransition
                                                               : categoryTransition;
                if (transition.active()) {
                    finishLayerTransition(transition, wp);
                    if (visibility.visible() && !visibility.animating()) {
                        refreshPopupHoverAfterTransition();
                    }
                }
            }
            return 0;
        case WM_DPICHANGED:
            dpi = GetDpiForWindow(hwnd);
            releaseDrawingResources();
            reposition();
            syncAnimationFrames();
            if (visibility.visible())
                render();
            return 0;
        case WM_DISPLAYCHANGE:
            panelScrollFrameMs = 0.0;
            reposition();
            syncAnimationFrames();
            if (visibility.visible())
                renderOrDefer();
            return 0;
        case WM_SETTINGCHANGE:
            refreshClientAnimations();
            refreshThemeColors();
            return 0;
        case WM_THEMECHANGED:
            refreshThemeColors();
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            renderOrDefer();
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_CLOSE:
            hideImmediate();
            return 0;
        case WM_DESTROY:
            cancelDeviceIdleRelease();
            idleScrollView.reset();
            killTimers();
            releaseAll();
            hwnd = nullptr;
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
};

MediaPopup::MediaPopup() : thread_(std::make_unique<UiThread>(L"media-popup")) {
    thread_->invoke([this] {
        impl_ = std::make_unique<Impl>();
        runtime_log::writef(L"[ui][thread] role=media-popup thread=%lu", GetCurrentThreadId());
    });
}

MediaPopup::~MediaPopup() {
    destroy();
    thread_->invoke([this] { impl_.reset(); });
}

void MediaPopup::logEnqueueFailure() {
    const DWORD error = GetLastError();
    const ULONGLONG now = GetTickCount64();
    if (lastEnqueueFailureLogMs_ == 0 || now - lastEnqueueFailureLogMs_ >= 5000) {
        lastEnqueueFailureLogMs_ = now;
        runtime_log::writef(L"[media-popup] enqueue failed error=%lu", error);
    }
}

void MediaPopup::enqueue(std::function<void()> action) {
    if (updateDepth_ != 0) {
        updateActions_.push_back(std::move(action));
    } else if (!thread_->post(std::move(action))) {
        logEnqueueFailure();
    }
}

bool MediaPopup::create(HINSTANCE inst, HWND anchor) {
    return thread_->invoke([=, this]() mutable {
        if (impl_->hwnd) {
            impl_->anchor = anchor;
            impl_->reposition();
            return true;
        }
        impl_->inst = inst;
        impl_->anchor = anchor;
        impl_->refreshClientAnimations();

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = Impl::wndProc;
        wc.hInstance = inst;
        wc.lpszClassName = kWndClassName;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        RegisterClassExW(&wc);

        const DWORD exStyle = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP;
        impl_->hwnd = CreateWindowExW(exStyle, kWndClassName, L"QQMusicLyricMediaPopup",
                                      WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, inst, impl_.get());
        if (!impl_->hwnd)
            return false;
        if (!impl_->idleScrollView.create(impl_->hwnd, kIdleSmoothScrollTimer,
                                          [impl = impl_.get()](float position, bool) {
            impl->idleScrollOffset = position;
            impl->renderOrDefer();
        }, &impl_->renderer)) {
            DestroyWindow(impl_->hwnd);
            return false;
        }
        impl_->dpi = GetDpiForWindow(impl_->hwnd);
        if (impl_->dpi == 0)
            impl_->dpi = GetDpiForSystem();
        impl_->reposition();
        return true;
    });
}

void MediaPopup::destroy() {
    thread_->invoke([=, this]() mutable {
        if (!impl_)
            return;
        impl_->hideImmediate();
        if (impl_->hwnd)
            DestroyWindow(impl_->hwnd);
        impl_->releaseAll();
    });
}

void MediaPopup::showNow(POINT anchorScreenPoint) {
    enqueue([this, anchorScreenPoint]() {
        if (!impl_ || !impl_->hwnd || !impl_->enabled || !impl_->available)
            return;
        impl_->hasUnifiedAnchorPoint = true;
        impl_->unifiedAnchorPoint = anchorScreenPoint;
        impl_->anchorHover = true;
        impl_->popupHover = false;
        impl_->showPopup();
    });
}

void MediaPopup::hideAnimatedNow() {
    enqueue([this]() {
        if (!impl_ || !impl_->hwnd)
            return;
        impl_->anchorHover = false;
        impl_->popupHover = false;
        impl_->suppressCloseReopen = true;
        if (impl_->visibility.visible() && !impl_->visibility.closing())
            impl_->hideAnimated();
    });
}

void MediaPopup::setControlCallback(std::function<void(MediaControl, uint64_t, int64_t)> cb) {
    enqueue([=, this]() mutable {
        impl_->onControl = std::move(cb);
    });
}

void MediaPopup::setAppVolume(const AppVolumeState& state) {
    enqueue([=, this]() mutable {
        if (state.available && state.requestRevision < impl_->volume.requestRevision)
            return;
        const bool changed = state.available != impl_->volume.available ||
                             state.percent != impl_->volume.percent ||
                             state.muted != impl_->volume.muted;
        impl_->volume = state;
        if (!state.available && impl_->volumePanelDrag == kVolumeRowCurrent)
            impl_->cancelVolumeDrag();
        if (!state.available && (impl_->volumeSliderOn || impl_->volumeSliderAnimating)) {
            // 会话消失：直接收起滑块，不走过渡动画
            impl_->volumeSliderOn = false;
            impl_->volumeSliderT = 0.0f;
            impl_->volumeSliderAnimating = false;
            impl_->volumeSliderTickMs = 0;
            impl_->cancelVolumeDrag();
            impl_->syncAnimationFrames();
        }
        if (changed && impl_->visibility.visible())
            impl_->renderOrDefer();
    });
}

void MediaPopup::setAppVolumeCallback(std::function<void(AppVolumeRequest)> cb) {
    enqueue([=, this]() mutable {
        impl_->onAppVolume = std::move(cb);
    });
}

void MediaPopup::setAudioMixer(const AudioMixerState& state) {
    enqueue([=, this]() mutable {
        auto& impl = *impl_;
        bool changed = impl.otherVolumes.apply(state);
        if (!state.enabled) {
            if (impl.volumePanelOn || impl.volumePanelTransition.active()) {
                impl.closeVolumePanelImmediate();
                changed = true;
            }
        } else if (impl.volumeSliderOn || impl.volumeSliderAnimating) {
            // 开启其他应用后音量图标改为打开面板，直接收起已展开的卡内滑块。
            if (impl.volumeDragging && impl.volumePanelDrag == kVolumeRowNone) {
                impl.volumeDragging = false;
                if (impl.hwnd && GetCapture() == impl.hwnd)
                    ReleaseCapture();
            }
            impl.volumeSliderOn = false;
            impl.volumeSliderT = 0.0f;
            impl.volumeSliderAnimating = false;
            impl.volumeSliderTickMs = 0;
            impl.syncAnimationFrames();
            changed = true;
        }
        if (impl.volumePanelDrag >= 0 && !impl.volumePanelRowEnabled(impl.volumePanelDrag))
            impl.cancelVolumeDrag();
        impl.clampVolumePanelScroll();
        if (changed && impl.visibility.visible())
            impl.renderOrDefer();
    });
}

void MediaPopup::setOtherAppVolumeCallback(std::function<void(OtherAppVolumeRequest)> cb) {
    enqueue([=, this]() mutable {
        impl_->onOtherAppVolume = std::move(cb);
    });
}

void MediaPopup::setSourceOpenCallback(std::function<void(const std::wstring&)> cb) {
    enqueue([=, this]() mutable {
        impl_->onSourceOpen = std::move(cb);
    });
}

void MediaPopup::setIdleAppOpenCallback(std::function<void(const std::wstring&)> cb) {
    enqueue([=, this]() mutable {
        impl_->onIdleAppOpen = std::move(cb);
    });
}

void MediaPopup::setIdleTaskOpenCallback(std::function<void(const IdleTaskInfo&)> cb) {
    enqueue([=, this]() mutable {
        impl_->onIdleTaskOpen = std::move(cb);
    });
}

void MediaPopup::setIdleTaskCompleteCallback(
    std::function<void(const IdleTaskInfo&)> cb) {
    enqueue([=, this]() mutable {
        impl_->onIdleTaskComplete = std::move(cb);
    });
}

void MediaPopup::setPanelOpenedCallback(std::function<void()> cb) {
    enqueue([=, this]() mutable {
        impl_->onPanelOpened = std::move(cb);
    });
}

void MediaPopup::setEnabled(bool enabled) {
    enqueue([=, this]() mutable {
        impl_->enabled = enabled;
        if (!enabled) {
            impl_->hideImmediate();
            return;
        }
        if (!impl_->hwnd)
            return;
        if (impl_->opensOnHover() && impl_->anchorHover && impl_->available &&
            !impl_->visibility.visible())
            SetTimer(impl_->hwnd, kShowTimer, kShowDelayMs, nullptr);
    });
}

void MediaPopup::setTriggerOnHover(bool on) {
    enqueue([=, this]() mutable {
        if (impl_->triggerOnHover == on)
            return;
        impl_->triggerOnHover = on;
        if (!impl_->hwnd)
            return;
        if (!impl_->opensOnHover()) {
            KillTimer(impl_->hwnd, kShowTimer);
        } else if (impl_->enabled && impl_->anchorHover && impl_->available &&
                   !impl_->visibility.visible()) {
            SetTimer(impl_->hwnd, kShowTimer, kShowDelayMs, nullptr);
        }
    });
}

void MediaPopup::setBackgroundMode(MediaPopupBackground mode) {
    enqueue([=, this]() mutable {
        if (impl_->backgroundMode == mode)
            return;
        impl_->backgroundMode = mode;
        impl_->syncCaptureExclusion();
        if (card_style::isLiveBackdropMaterial(mode)) {
            impl_->backdrop.markDirty();
        } else {
            impl_->backdrop.releaseCaptureResources();
        }
        // 卡片底色、描边与文字对比度由 createResources 原地更新画刷，不重建设备链。
        impl_->themeDirty = true;
        impl_->updateBackdropTimer();
        if (!impl_->hwnd || !impl_->visibility.visible())
            return;
        impl_->renderOrDefer();
    });
}

void MediaPopup::setBackgroundColor(COLORREF color, bool customized) {
    enqueue([=, this]() mutable {
        if (impl_->floatingCardBackgroundColor == color &&
            impl_->floatingCardBackgroundColorCustomized == customized)
            return;
        impl_->floatingCardBackgroundColor = color;
        impl_->floatingCardBackgroundColorCustomized = customized;
        // 纯色卡片底色与文字对比度需要原地更新。
        impl_->themeDirty = true;
        if (!impl_->hwnd || !impl_->visibility.visible())
            return;
        impl_->renderOrDefer();
    });
}

void MediaPopup::setFollowAlbumBackground(bool on) {
    enqueue([=, this]() mutable {
        if (impl_->followAlbumBackground == on)
            return;
        impl_->followAlbumBackground = on;
        // 纯色卡片使用专辑主色时需刷新填充色与文字对比度。
        impl_->themeDirty = true;
        if (!impl_->hwnd || !impl_->visibility.visible())
            return;
        if (impl_->visibility.animating())
            impl_->deferredRender = true;
        else
            impl_->render();
    });
}

void MediaPopup::setAutoTextContrast(bool on) {
    enqueue([=, this]() mutable {
        if (impl_->autoTextContrast == on)
            return;
        impl_->autoTextContrast = on;
        if (!on)
            impl_->resetBackdropTextColors();
        if (!impl_->hwnd || !impl_->visibility.visible())
            return;
        if (impl_->visibility.animating())
            impl_->deferredRender = true;
        else
            impl_->render();
    });
}

void MediaPopup::setSongTransitionEnabled(bool on) {
    enqueue([=, this] { impl_->setSongTransitionEnabled(on); });
}

void MediaPopup::setSongTransitionStyle(SongTransitionStyle style) {
    enqueue([=, this] { impl_->setSongTransitionStyle(style); });
}

void MediaPopup::setLyricPanelEnabled(bool enabled) {
    enqueue([=, this] {
        auto& impl = *impl_;
        if (impl.lyricPanelEnabled == enabled)
            return;
        impl.lyricPanelEnabled = enabled;
        if (!enabled)
            impl.closeLyricPanelImmediate();
        if (impl.visibility.visible() && !impl.idleMode)
            impl.renderOrDefer();
    });
}

void MediaPopup::setRenderMode(int mode) {
    enqueue([this, mode] {
        if (impl_->renderMode == mode)
            return;
        impl_->renderMode = mode;
        impl_->updateBackdropTimer();
    });
}

void MediaPopup::setAlbumGlowStatic(bool on) {
    enqueue([=, this]() mutable {
        if (impl_->albumGlowStatic == on)
            return;
        impl_->albumGlowStatic = on;
        impl_->updateAlbumGlowTimer();
    });
}

void MediaPopup::refreshTheme() {
    enqueue([=, this]() mutable {
        impl_->refreshThemeColors();
    });
}

void MediaPopup::resetRenderDevice() {
    enqueue([=, this]() mutable {
        impl_->resetRenderDevice();
    });
}

void MediaPopup::setMedia(const OverlayMediaInfo& info, bool available,
                          bool animateSongTransition) {
    enqueue([=, this]() mutable {
        const bool coverChanged = info.thumbnail != impl_->media.thumbnail;
        const bool sourceChanged = info.sourceAppUserModelId != impl_->media.sourceAppUserModelId;
        const bool textChanged = info.title != impl_->media.title ||
                                 info.artist != impl_->media.artist ||
                                 info.album != impl_->media.album;
        const bool dominantColorChanged =
            info.hasDominantColor != impl_->media.hasDominantColor ||
            (info.hasDominantColor && (info.dominantColor != impl_->media.dominantColor ||
                                       info.albumPalette != impl_->media.albumPalette));
        // 切歌后新封面取色完成前沿用上一首的凝光，避免短暂回退到强调色。
        if (info.hasDominantColor)
            impl_->albumGlow.setPalette(
                info.albumPalette, impl_->clientAnimations && impl_->visibility.visible() &&
                                       impl_->albumGlowActiveForPage(impl_->currentPage()));
        const bool changed = coverChanged || info.title != impl_->media.title ||
                             info.artist != impl_->media.artist ||
                             info.album != impl_->media.album ||
                             sourceChanged ||
                             dominantColorChanged ||
                             info.durationMs != impl_->media.durationMs ||
                             info.canPrev != impl_->media.canPrev ||
                             info.canPlayPause != impl_->media.canPlayPause ||
                             info.canNext != impl_->media.canNext ||
                             info.canSeek != impl_->media.canSeek ||
                             info.canRepeat != impl_->media.canRepeat ||
                             info.repeatMode != impl_->media.repeatMode ||
                             info.playing != impl_->media.playing;
        impl_->songTransitionPending = false;
        impl_->media = info;
        impl_->available = available;
        if (!info.canRepeat) {
            if (impl_->hoverButton == 3)
                impl_->hoverButton = -1;
            if (impl_->pressedButton == 3)
                impl_->pressedButton = -1;
        }
        if (!impl_->lyricSeekAvailable()) {
            impl_->hoverLyricLine = -1;
            impl_->pressedLyricLine = -1;
        }
        if (coverChanged)
            impl_->coverDirty = true;
        if (sourceChanged)
            impl_->sourceIconDirty = true;
        if (dominantColorChanged)
            impl_->themeDirty = true;
        if (textChanged) {
            impl_->textDirty = true;
            impl_->titleScroll.reset();
            impl_->artistScroll.reset();
            impl_->scrollAnyMoving = false;
            impl_->scrollTickMs = 0;
        }
        if (!available) {
            impl_->hideImmediate();
            return;
        }
        impl_->songTransitionPending =
            impl_->songTransitionEnabled && animateSongTransition && changed &&
            impl_->visibility.visible() && !impl_->visibility.animating() &&
            impl_->clientAnimations && !impl_->idleMode && !impl_->categoryTransition.active() &&
            !impl_->volumePanelBlocksMedia() && !impl_->lyricPanelBlocksMedia();
        if (changed && impl_->visibility.visible() && !impl_->categoryTransition.active() &&
            !impl_->quickExpandTransition.active() && (!impl_->idleMode || dominantColorChanged)) {
            if (impl_->visibility.animating())
                impl_->deferredRender = true;
            else
                impl_->render();
        }
        if (impl_->hwnd && impl_->anchorHover && impl_->enabled && !impl_->visibility.visible() &&
            impl_->opensOnHover())
            SetTimer(impl_->hwnd, kShowTimer, kShowDelayMs, nullptr);
    });
}

void MediaPopup::setIdleContent(const IdlePresentation& content, bool available) {
    enqueue([=, this]() mutable {
        const bool textVisibilityChanged = content.showText != impl_->idle.showText;
        const bool idleAvailabilityChanged =
            content.hasContent() != impl_->idle.hasContent();
        const bool quoteContentChanged = content.sentence != impl_->idle.sentence ||
                                         content.loading != impl_->idle.loading ||
                                         content.source != impl_->idle.source;
        const bool quoteChanged = quoteContentChanged ||
                                  content.showText != impl_->idle.showText ||
                                  content.showQuote != impl_->idle.showQuote ||
                                  content.copyEnabled != impl_->idle.copyEnabled ||
                                  content.quickStartEnabled != impl_->idle.quickStartEnabled;
        const bool appCountChanged = content.apps.size() != impl_->idle.apps.size();
        bool appsChanged = content.showAppNames != impl_->idle.showAppNames || appCountChanged;
        bool appIconsChanged = appCountChanged;
        const size_t appCount = std::min(content.apps.size(), impl_->idle.apps.size());
        for (size_t i = 0; i < appCount; ++i) {
            const auto& oldApp = impl_->idle.apps[i];
            const auto& newApp = content.apps[i];
            if (oldApp.path != newApp.path || oldApp.customName != newApp.customName ||
                oldApp.name != newApp.name || oldApp.pathValid != newApp.pathValid) {
                appsChanged = true;
            }
            if (oldApp.path != newApp.path || oldApp.iconPixels != newApp.iconPixels ||
                oldApp.iconWidth != newApp.iconWidth || oldApp.iconHeight != newApp.iconHeight ||
                oldApp.pathValid != newApp.pathValid) {
                appIconsChanged = true;
            }
        }

        const bool taskListStateChanged =
            content.todayTasksEnabled != impl_->idle.todayTasksEnabled ||
            content.todayTasks.size() != impl_->idle.todayTasks.size() ||
            content.todayTasksLoading != impl_->idle.todayTasksLoading ||
            content.todayTasksConnected != impl_->idle.todayTasksConnected ||
            content.todayTasksStatus != impl_->idle.todayTasksStatus;
        bool tasksChanged = taskListStateChanged;
        const size_t taskCount = std::min(content.todayTasks.size(), impl_->idle.todayTasks.size());
        for (size_t i = 0; i < taskCount; ++i) {
            const auto& oldTask = impl_->idle.todayTasks[i];
            const auto& newTask = content.todayTasks[i];
            if (oldTask.id != newTask.id || oldTask.projectId != newTask.projectId ||
                oldTask.title != newTask.title ||
                oldTask.dueText != newTask.dueText || oldTask.completed != newTask.completed ||
                oldTask.overdue != newTask.overdue || oldTask.priority != newTask.priority) {
                tasksChanged = true;
            }
        }

        const bool changed = quoteChanged || appsChanged || appIconsChanged || tasksChanged;
        if (appsChanged || appIconsChanged || tasksChanged) {
            impl_->idleScrollOffset = impl_->idleScrollView.offset();
            impl_->idleScrollView.stop();
        }

        if (quoteContentChanged || !content.showQuote || !content.copyEnabled ||
            content.loading || content.sentence.empty()) {
            if (impl_->hwnd)
                KillTimer(impl_->hwnd, kCopyFeedbackTimer);
            impl_->copySucceeded = false;
        }

        if (quoteContentChanged) {
            const bool canAnimateQuote = impl_->idleMode && impl_->visibility.visible() &&
                                         impl_->clientAnimations && !impl_->visibility.animating() &&
                                         !impl_->categoryTransition.active();
            if (canAnimateQuote) {
                if (!impl_->idleContentTransition.active) {
                    impl_->idleContentTransition.from = impl_->idle;
                    impl_->idleContentTransition.startMs = GetTickCount64();
                }
                impl_->idleContentTransition.active = true;
            } else {
                impl_->idleContentTransition.active = false;
            }
        }
        impl_->idle = content;
        impl_->available = available;
        if (tasksChanged)
            impl_->refreshIdleTaskTitleLayout();
        if (!content.todayTasksEnabled) {
            impl_->idleQuickTab = IdleQuickTab::QuickStart;
            impl_->hoverIdleQuickTab = -1;
            impl_->pressedIdleQuickTab = -1;
            impl_->idleQuickTabRects[0] = {};
            impl_->idleQuickTabRects[1] = {};
            impl_->hoverIdleTask = -1;
            impl_->hoverIdleTaskCheckbox = -1;
            impl_->refreshIdleTaskTitleLayout();
            impl_->pressedIdleTask = -1;
            impl_->pressedIdleTaskCheckbox = -1;
            impl_->idleScrollOffset = 0.0f;
            impl_->idleScrollView.setOffset(0.0f);
            impl_->idleScrollDragging = false;
        }
        if (!content.quickStartEnabled && content.todayTasksEnabled) {
            impl_->idleQuickTab = IdleQuickTab::TodayTasks;
            impl_->hoverIdleQuickTab = -1;
            impl_->pressedIdleQuickTab = -1;
            impl_->idleQuickTabRects[0] = {};
            impl_->idleQuickTabRects[1] = {};
        }
        if (!content.hasQuickPanel()) {
            impl_->quickExpansion.expanded = false;
            impl_->quickExpansion.opening = false;
            impl_->quickExpansion.progress = 0.0f;
            impl_->stopQuickExpandTransition();
        } else if (!content.showText) {
            impl_->quickExpansion.expanded = true;
            impl_->quickExpansion.opening = false;
            impl_->quickExpansion.progress = 1.0f;
            impl_->stopQuickExpandTransition();
        } else if (textVisibilityChanged) {
            impl_->quickExpansion.expanded = false;
            impl_->quickExpansion.opening = false;
            impl_->quickExpansion.progress = 0.0f;
            impl_->stopQuickExpandTransition();
        }
        if (changed) {
            if (quoteChanged) {
                impl_->idleQuoteScroll.reset();
                impl_->idleQuoteSourceScroll.reset();
                impl_->scrollAnyMoving = false;
                impl_->scrollTickMs = 0;
            }
            if (quoteContentChanged)
                impl_->idleTextDirty = true;
            if (appIconsChanged)
                impl_->idleIconsDirty = true;
            // 动画和转场期间不改窗口尺寸，结束后的重绘会同步卡片高度。
            if (impl_->visibility.visible() && impl_->idleMode &&
                !impl_->visibility.animating() && !impl_->layerTransitionActive())
                impl_->reposition();
        }
        if (!available) {
            impl_->hideImmediate();
            return;
        }
        if (changed && impl_->visibility.visible() && !impl_->categoryTransition.active() &&
            !impl_->quickExpandTransition.active() && (impl_->idleMode || idleAvailabilityChanged)) {
            if (impl_->visibility.animating())
                impl_->deferredRender = true;
            else
                impl_->render();
        }
        if (impl_->hwnd && impl_->anchorHover && impl_->enabled && !impl_->visibility.visible() &&
            impl_->opensOnHover())
            SetTimer(impl_->hwnd, kShowTimer, kShowDelayMs, nullptr);
    });
}

void MediaPopup::beginPresentationUpdate() {
    ++updateDepth_;
}

void MediaPopup::endPresentationUpdate() {
    if (updateDepth_ == 0 || --updateDepth_ != 0)
        return;
    auto actions = std::move(updateActions_);
    updateActions_.clear();
    enqueue([this, actions = std::move(actions)] {
        impl_->beginPresentationUpdate();
        for (const auto& action : actions)
            action();
        impl_->endPresentationUpdate();
    });
}

void MediaPopup::setPresentationMode(DisplayScene scene, bool available, bool inlineControls) {
    enqueue([=, this]() mutable {
        impl_->inlineControls = inlineControls;

        if (!available) {
            impl_->available = false;
            impl_->playbackScene = false;
            impl_->idlePanelManual = false;
            impl_->idleContentTransition.active = false;
            impl_->hideImmediate();
            return;
        }

        impl_->available = true;
        const bool noPlayback = scene == DisplayScene::Idle || scene == DisplayScene::NoPlayback;
        impl_->playbackScene = !noPlayback;
        if (noPlayback || inlineControls)
            impl_->idlePanelManual = false;
        const bool keepManualIdle = !inlineControls && impl_->playbackScene &&
                                    impl_->idlePanelManual &&
                                    impl_->currentPage() == MediaPopup::Impl::PopupPage::Idle &&
                                    impl_->idlePageAllowed();
        const MediaPopup::Impl::PopupPage target =
            noPlayback || keepManualIdle || inlineControls ? MediaPopup::Impl::PopupPage::Idle
                                                            : MediaPopup::Impl::PopupPage::Media;
        impl_->setPage(target);
        // 页面未变但播放会话开始或结束时，空闲页也要在固定尺寸与内容尺寸之间切换。
        if (impl_->visibility.visible() &&
            (impl_->targetCardHeightPx() != impl_->cardHeightPx ||
             impl_->targetCardWidthPx() != impl_->cardWidthPx))
            impl_->renderOrDefer();
    });
}

void MediaPopup::setProgress(int64_t positionMs, int lyricLine) {
    const int64_t nextPositionMs = std::max<int64_t>(positionMs, 0);
    if (updateDepth_ != 0) {
        // 完整帧批次中的进度直接按序落地，同时作废待处理的独立高频进度，
        // 避免旧进度晚于本次批次覆盖新曲目进度。
        pendingProgressMs_.store(-1, std::memory_order_relaxed);
        enqueue([this, nextPositionMs, lyricLine] {
            impl_->applyProgress(nextPositionMs, lyricLine);
        });
        return;
    }
    // 行号先于进度写入；读取方取到进度后读到的行号不会早于这次写入。
    pendingLyricLine_.store(lyricLine, std::memory_order_relaxed);
    pendingProgressMs_.store(nextPositionMs, std::memory_order_release);
    if (progressDispatchQueued_.exchange(true, std::memory_order_acq_rel))
        return;
    if (!thread_->post([this] {
        progressDispatchQueued_.store(false, std::memory_order_release);
        const int64_t latest = pendingProgressMs_.exchange(-1, std::memory_order_acq_rel);
        if (latest >= 0)
            impl_->applyProgress(latest, pendingLyricLine_.load(std::memory_order_relaxed));
    })) {
        progressDispatchQueued_.store(false, std::memory_order_release);
        logEnqueueFailure();
    }
}

void MediaPopup::setLyrics(std::shared_ptr<const std::vector<MediaPopupLyricLine>> lines,
                           const std::wstring& placeholder) {
    enqueue([this, lines = std::move(lines), placeholder]() mutable {
        auto& impl = *impl_;
        const bool sameLines = lines && impl.lyricLines ? *lines == *impl.lyricLines
                                                        : lines == impl.lyricLines;
        const bool placeholderChanged = placeholder != impl.lyricPlaceholder;
        impl.lyricPlaceholder = std::move(placeholder);
        if (!sameLines) {
            impl.lyricLines = std::move(lines);
            // 换歌或歌词替换后回到当前行，不沿用上一份歌词的手动滚动位置。
            impl.resetLyricScrollState();
        }
        if ((!sameLines || placeholderChanged) && impl.lyricPanelOn &&
            impl.visibility.visible() && !impl.idleMode)
            impl.renderOrDefer();
    });
}

void MediaPopup::setAnchor(HWND anchor) {
    enqueue([=, this]() mutable {
        impl_->anchor = anchor;
        impl_->reposition();
    });
}

void MediaPopup::onAnchorEnter() {
    enqueue([=, this]() mutable {
        impl_->onAnchorEnter();
    });
}

void MediaPopup::onAnchorLeave() {
    enqueue([=, this]() mutable {
        impl_->onAnchorLeave();
    });
}

void MediaPopup::onAnchorClick() {
    enqueue([=, this]() mutable {
        impl_->onAnchorClick();
    });
}

void MediaPopup::hideImmediate() {
    enqueue([=, this]() mutable {
        impl_->hideImmediate();
    });
}

bool MediaPopup::isVisible() const { return impl_ && impl_->onScreen; }
