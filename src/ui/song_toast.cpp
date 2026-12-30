#include "song_toast.h"
#include "ui/font_sizes.h"
#include "ui/taskbar/marquee.h"

#include "util/com_release.h"
#include "graphics/color_contrast.h"

#include "fluent_theme.h"
#include "logging/runtime_logger.h"
#include "graphics/composition_renderer.h"
#include "media_control_icons.h"
#include "platform_icon.h"
#include "ui/card_background.h"
#include "ui/card_material.h"

#include <dwrite.h>
#include <dwmapi.h>
#include <gdiplus.h>
#include <objbase.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

namespace {
constexpr wchar_t kWndClassName[] = L"QQMusicLyricSongToast";
constexpr UINT_PTR kEnterTimer = 1;
constexpr UINT_PTR kAutoHideTimer = 2;
constexpr UINT_PTR kCloseTimer = 3;
constexpr UINT_PTR kFrameTimer = 4;
constexpr UINT_PTR kContentTimer = 5;
constexpr UINT_PTR kDeviceIdleTimer = 6;
constexpr UINT_PTR kCardTimer = 7;
constexpr UINT kDeviceIdleMs = 5000;
constexpr UINT kContentAnimationMs = 160;
constexpr UINT kEnterAnimationMs = 240;
constexpr UINT kCloseAnimationMs = 180;
// 超长文字滚动与底边倒计时进度条：~60fps 保证加减速曲线顺滑
constexpr UINT kFrameTimerMs = 16;
constexpr float kScrollSpeedDip = 26.0f;
// 悬停移开后至少保留的倒计时余量，避免鼠标刚移开弹窗立刻消失
constexpr UINT kResumeMinCountdownMs = 1000;

constexpr float kToastHeightDip = 64.0f;
constexpr float kToastMinWidthDip = 248.0f;
constexpr float kToastInteractiveMinWidthDip = 272.0f;
constexpr float kToastMaxWidthDip = 336.0f;
constexpr float kToastRadiusDip = 12.0f;
constexpr float kShadowPaddingDip = 8.0f;
constexpr float kCoverSizeDip = 36.0f;
constexpr float kCoverRadiusDip = 8.0f;
constexpr float kCoverLeftDip = 10.0f;
constexpr float kCoverTopDip = 13.0f;
constexpr float kTextLeftDip = 58.0f;
constexpr float kTextRightPaddingDip = 12.0f;
constexpr float kTextEdgeFadeDip = 12.0f;
constexpr float kTextGapDip = 2.0f;
constexpr float kProgressHeightDip = 2.0f;
constexpr int kControlButtonCount = 3;
constexpr float kControlButtonSizeDip = 26.0f;
constexpr float kControlButtonGapDip = 4.0f;
constexpr float kControlRightMarginDip = 10.0f;
constexpr float kControlTextGapDip = 8.0f;
// 封面右下角的来源应用角标：跨出封面边缘 2px，固定显示不提供开关
constexpr float kBadgeSizeDip = 12.0f;
constexpr float kBadgeOverhangDip = 2.0f;
// 滚动文本首尾相接时两份文字之间的间隔
constexpr float kTextScrollPaddingDip = 24.0f;
constexpr float kEdgeMarginDip = 20.0f;
constexpr float kEnterTravelDip = 12.0f;
constexpr float kExitTravelDip = 6.0f;

PopupCardTheme defaultToastCardTheme() {
    PopupCardTheme theme;
    theme.enabled = true;
    theme.mode = MediaPopupBackground::Solid;
    return theme;
}

bool isTopPosition(SongToastPosition pos) {
    return pos == SongToastPosition::TopLeft || pos == SongToastPosition::TopCenter ||
           pos == SongToastPosition::TopRight;
}

bool isLeftPosition(SongToastPosition pos) {
    return pos == SongToastPosition::TopLeft || pos == SongToastPosition::BottomLeft;
}

bool isRightPosition(SongToastPosition pos) {
    return pos == SongToastPosition::TopRight || pos == SongToastPosition::BottomRight;
}

// 中上/中下沿垂直方向进出，四个角落沿水平方向从屏幕外侧微滑进出。
D2D1_POINT_2F travelVectorDip(SongToastPosition pos, float distance) {
    if (isLeftPosition(pos))
        return D2D1::Point2F(-distance, 0.0f);
    if (isRightPosition(pos))
        return D2D1::Point2F(distance, 0.0f);
    return D2D1::Point2F(0.0f, isTopPosition(pos) ? -distance : distance);
}

bool rectContains(const D2D1_RECT_F& rect, float x, float y) {
    return x >= rect.left && x <= rect.right && y >= rect.top && y <= rect.bottom;
}

} // namespace

struct SongToast::Impl {
    HINSTANCE inst = nullptr;
    HWND hwnd = nullptr;
    UINT dpi = 96;

    bool enabled = false;
    int durationSec = 4;
    SongToastPosition position = SongToastPosition::BottomCenter;
    bool followMouseMonitor = false;
    bool interactive = false;
    std::function<void(MediaControl, uint64_t)> onControl;
    HMONITOR targetMonitor = nullptr;
    bool positioning = false;
    bool visible = false;
    bool entering = false;
    bool closing = false;
    ULONGLONG closeStartMs = 0;
    float closeTravelPxX = 0.0f;
    float closeTravelPxY = 0.0f;
    bool themeDirty = true;
    bool themeRefreshPending = false;
    bool materialNeedsApply = true;
    bool coverDirty = true;
    bool sourceIconDirty = true;
    bool textDirty = true;
    bool mediaDirty = false;
    bool frameTimerRunning = false;
    bool cardTimerRunning = false;
    int cardTimerIntervalMs = 0;
    bool clientAnimations = true;

    // 倒计时状态机：记录剩余毫秒与最近恢复时刻，支持悬停暂停与移开续走
    UINT countdownTotalMs = 4000;
    UINT countdownRemainingMs = 4000;
    ULONGLONG countdownResumeTickMs = 0;

    // 非穿透交互态
    bool hovered = false;
    int hoverButton = -1;
    int pressedButton = -1;
    uint64_t pressedSession = 0;

    OverlayMediaInfo media;
    int cardScreenX = 0;
    int cardScreenY = 0;
    int cardWidthPx = 0;
    int cardHeightPx = 0;
    float toastWidthDip = kToastMinWidthDip;
    ULONGLONG contentStartMs = 0;
    ULONGLONG deviceReleaseAt = 0;

    CompositionRenderer renderer;
    uint64_t deviceGeneration = 0;
    PopupCardTheme cardTheme = defaultToastCardTheme();
    card_ui::CardBackground cardBackground;
    ID2D1SolidColorBrush* brushBackground = nullptr;
    ID2D1SolidColorBrush* brushStroke = nullptr;
    ID2D1SolidColorBrush* brushText = nullptr;
    ID2D1SolidColorBrush* brushSecondary = nullptr;
    ID2D1SolidColorBrush* brushControl = nullptr;
    ID2D1SolidColorBrush* brushAccent = nullptr;
    ID2D1Layer* contentLayer = nullptr;
    ID2D1RoundedRectangleGeometry* cardClip = nullptr;
    ID2D1Layer* cardLayer = nullptr;
    ID2D1LinearGradientBrush* brushTextEdgeFadeStart = nullptr;
    ID2D1LinearGradientBrush* brushTextEdgeFadeEnd = nullptr;
    ID2D1LinearGradientBrush* brushAccentStroke = nullptr;
    bool accentStrokeValid = false;
    COLORREF accentStrokeColor = 0;
    bool accentStrokeDark = true;
    int accentStrokeBgKey = -1;
    float accentStrokeWidthDip = 0.0f;
    media_control::Geometry controlIcons{};

    IDWriteTextFormat* fmtTitle = nullptr;
    IDWriteTextFormat* fmtArtist = nullptr;
    uint64_t fontRevision = 0;
    IDWriteTextLayout* titleLayout = nullptr;
    IDWriteTextLayout* artistLayout = nullptr;
    float titleWidth = 0.0f;
    float titleHeight = 0.0f;
    float artistWidth = 0.0f;
    float artistHeight = 0.0f;
    taskbar_detail::MarqueeState titleScroll;
    taskbar_detail::MarqueeState artistScroll;
    ULONGLONG scrollTickMs = 0;
    ID2D1Bitmap* coverBmp = nullptr;
    ID2D1Bitmap* sourceIconBmp = nullptr;
    ID2D1RoundedRectangleGeometry* coverClip = nullptr;
    ID2D1Layer* coverLayer = nullptr;
    bool darkBackdrop = true;
    std::optional<bool> lastPreferDarkText;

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
            // WM_DESTROY 已清空 hwnd；最后一条消息直接用真实句柄交给系统，并解除与 Impl 的关联。
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            return DefWindowProcW(h, msg, wp, lp);
        }
        if (self)
            return self->handle(msg, wp, lp);
        return DefWindowProcW(h, msg, wp, lp);
    }

    float scale() const {
        return static_cast<float>(dpi) / 96.0f;
    }

    void killTimers() {
        if (!hwnd)
            return;
        KillTimer(hwnd, kEnterTimer);
        KillTimer(hwnd, kAutoHideTimer);
        KillTimer(hwnd, kCloseTimer);
        KillTimer(hwnd, kFrameTimer);
        KillTimer(hwnd, kContentTimer);
        KillTimer(hwnd, kDeviceIdleTimer);
        KillTimer(hwnd, kCardTimer);
        deviceReleaseAt = 0;
        contentStartMs = 0;
        closeStartMs = 0;
        closeTravelPxX = 0.0f;
        closeTravelPxY = 0.0f;
        countdownResumeTickMs = 0;
        themeRefreshPending = false;
        frameTimerRunning = false;
        cardTimerRunning = false;
        cardTimerIntervalMs = 0;
        entering = false;
        closing = false;
    }

    void clearInteractionState() {
        hovered = false;
        hoverButton = -1;
        pressedButton = -1;
        pressedSession = 0;
        if (hwnd && GetCapture() == hwnd)
            ReleaseCapture();
    }

    void applyInteractiveStyle() {
        if (!hwnd)
            return;
        const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        const LONG_PTR next = interactive ? (ex & ~WS_EX_TRANSPARENT) : (ex | WS_EX_TRANSPARENT);
        if (next != ex) {
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, next);
            SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE |
                             SWP_FRAMECHANGED);
        }
    }

    bool controlsVisible() const {
        return interactive && (hovered || pressedButton >= 0);
    }

    float controlsLeftDip() const {
        const float groupW = kControlButtonCount * kControlButtonSizeDip +
                             (kControlButtonCount - 1) * kControlButtonGapDip;
        return toastWidthDip - kControlRightMarginDip - groupW;
    }

    D2D1_RECT_F controlButtonRect(int index) const {
        const float left = controlsLeftDip() +
                           static_cast<float>(index) * (kControlButtonSizeDip + kControlButtonGapDip);
        const float contentH = kToastHeightDip - kProgressHeightDip;
        const float top = (contentH - kControlButtonSizeDip) * 0.5f;
        return D2D1::RectF(left, top, left + kControlButtonSizeDip, top + kControlButtonSizeDip);
    }

    bool buttonEnabled(int index) const {
        switch (index) {
        case 0:
            return media.canPrev;
        case 1:
            return media.canPlayPause;
        case 2:
            return media.canNext;
        default:
            return false;
        }
    }

    int hitControlButton(float cardDipX, float cardDipY) const {
        if (!controlsVisible())
            return -1;
        for (int i = 0; i < kControlButtonCount; ++i) {
            if (rectContains(controlButtonRect(i), cardDipX, cardDipY))
                return i;
        }
        return -1;
    }

    bool pointInCardClientPx(int clientX, int clientY, float& cardDipX, float& cardDipY) const {
        const float s = scale();
        cardDipX = static_cast<float>(clientX) / s - kShadowPaddingDip;
        cardDipY = static_cast<float>(clientY) / s - kShadowPaddingDip;
        return cardDipX >= 0.0f && cardDipX <= toastWidthDip &&
               cardDipY >= 0.0f && cardDipY <= kToastHeightDip;
    }

    UINT configuredDurationMs() const {
        return static_cast<UINT>(std::clamp(durationSec, 1, 10)) * 1000u;
    }

    UINT currentCountdownRemainingMs() const {
        if (countdownResumeTickMs == 0)
            return countdownRemainingMs;
        const ULONGLONG now = GetTickCount64();
        const ULONGLONG elapsed = now >= countdownResumeTickMs ? now - countdownResumeTickMs : 0;
        if (elapsed >= countdownRemainingMs)
            return 0;
        return countdownRemainingMs - static_cast<UINT>(elapsed);
    }

    float countdownProgress() const {
        if (countdownTotalMs == 0)
            return 0.0f;
        return std::clamp(static_cast<float>(currentCountdownRemainingMs()) /
                              static_cast<float>(countdownTotalMs),
                          0.0f, 1.0f);
    }

    void startCountdown(UINT totalMs, bool paused) {
        countdownTotalMs = std::max(1000u, totalMs);
        countdownRemainingMs = countdownTotalMs;
        if (hwnd)
            KillTimer(hwnd, kAutoHideTimer);
        if (paused) {
            countdownResumeTickMs = 0;
            return;
        }
        countdownResumeTickMs = GetTickCount64();
        if (hwnd)
            SetTimer(hwnd, kAutoHideTimer, countdownRemainingMs, nullptr);
    }

    void pauseCountdown() {
        if (countdownResumeTickMs != 0) {
            countdownRemainingMs = currentCountdownRemainingMs();
            countdownResumeTickMs = 0;
        }
        if (hwnd)
            KillTimer(hwnd, kAutoHideTimer);
    }

    void resumeCountdown(bool enforceMinReserve) {
        if (!visible || closing || !hwnd)
            return;
        if (enforceMinReserve) {
            const UINT reserve = std::min(countdownTotalMs, kResumeMinCountdownMs);
            countdownRemainingMs = std::max(countdownRemainingMs, reserve);
        }
        if (countdownRemainingMs == 0) {
            hideAnimated();
            return;
        }
        countdownResumeTickMs = GetTickCount64();
        SetTimer(hwnd, kAutoHideTimer, countdownRemainingMs, nullptr);
    }

    void refreshClientAnimations() {
        BOOL animations = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0);
        clientAnimations = animations != FALSE;
        if (!clientAnimations) {
            titleScroll.reset();
            artistScroll.reset();
            scrollTickMs = 0;
        }
    }

    float textRightDip() const {
        if (controlsVisible())
            return std::max(kTextLeftDip + 1.0f, controlsLeftDip() - kControlTextGapDip);
        return std::max(kTextLeftDip + 1.0f, toastWidthDip - kTextRightPaddingDip);
    }

    float textAreaWidth() const {
        return std::max(1.0f, textRightDip() - kTextLeftDip);
    }

    void updateFrameTimer() {
        const float areaWidth = textAreaWidth();
        const bool overflow = titleWidth > areaWidth || artistWidth > areaWidth;
        const bool countdownRunning = countdownResumeTickMs != 0;
        const bool shouldRun = visible && !entering && !closing && enabled && clientAnimations &&
                               (overflow || countdownRunning);
        if (shouldRun) {
            if (!frameTimerRunning) {
                scrollTickMs = GetTickCount64();
                SetTimer(hwnd, kFrameTimer, kFrameTimerMs, nullptr);
                frameTimerRunning = true;
            }
            return;
        }
        if (frameTimerRunning) {
            KillTimer(hwnd, kFrameTimer);
            frameTimerRunning = false;
        }
        if (!overflow || !clientAnimations) {
            titleScroll.reset();
            artistScroll.reset();
        }
    }

    bool advanceTextScroll() {
        const ULONGLONG now = GetTickCount64();
        if (scrollTickMs == 0) {
            scrollTickMs = now;
            return false;
        }
        const float dt = static_cast<float>(now - scrollTickMs) / 1000.0f;
        scrollTickMs = now;
        if (!clientAnimations)
            return false;

        const float areaWidth = textAreaWidth();
        taskbar_detail::MarqueeConfig cfg;
        cfg.speed = kScrollSpeedDip;
        cfg.returnSpeedScale = 1.35f;
        cfg.holdStartSec = 0.65f;
        cfg.holdEndSec = 0.85f;
        cfg.rampSec = 0.42f;
        cfg.loopGap = kTextScrollPaddingDip * 2.0f;
        cfg.loopRatioThreshold = 2.5f;
        cfg.mode = taskbar_detail::MarqueeMode::Auto;

        const auto titleStep = titleScroll.advance(titleWidth, areaWidth, dt, true, cfg);
        const auto artistStep = artistScroll.advance(artistWidth, areaWidth, dt, true, cfg);
        return titleStep.moved || artistStep.moved;
    }

    bool createTextFormats() {
        const auto revision = fluent::uiFontRevision();
        if (fmtTitle && fmtArtist && fontRevision == revision)
            return true;
        releaseVisualResources();
        releaseCom(fmtTitle);
        releaseCom(fmtArtist);
        themeDirty = true;
        auto* dw = renderer.dwrite();
        if (!dw)
            return false;
        auto create = [&](float size, DWRITE_FONT_WEIGHT weight, IDWriteTextFormat** out) {
            if (FAILED(fluent::createUiTextFormat(dw, size, weight, out)) ||
                !*out)
                return false;
            (*out)->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            (*out)->SetTrimming(&trimming, nullptr);
            fluent::applyUiFontFallback(*out);
            return true;
        };
        if (!create(fluent::font_sizes::songToast::title, DWRITE_FONT_WEIGHT_SEMI_BOLD, &fmtTitle) ||
            !create(fluent::font_sizes::songToast::artist, DWRITE_FONT_WEIGHT_NORMAL, &fmtArtist))
            return false;
        fontRevision = revision;
        return true;
    }

    void releaseVisualResources() {
        releaseCom(coverBmp);
        releaseCom(sourceIconBmp);
        sourceIconDirty = true;
        lastPreferDarkText.reset();
        releaseCom(brushBackground);
        releaseCom(brushStroke);
        releaseCom(brushText);
        releaseCom(brushSecondary);
        releaseCom(brushControl);
        releaseCom(brushAccent);
        releaseCom(contentLayer);
        releaseCom(cardClip);
        releaseCom(cardLayer);
        releaseCom(brushTextEdgeFadeStart);
        releaseCom(brushTextEdgeFadeEnd);
        releaseCom(brushAccentStroke);
        accentStrokeValid = false;
        media_control::release(controlIcons);
        releaseCom(titleLayout);
        releaseCom(artistLayout);
        titleWidth = 0.0f;
        titleHeight = 0.0f;
        artistWidth = 0.0f;
        artistHeight = 0.0f;
        textDirty = true;
        releaseCom(coverClip);
        releaseCom(coverLayer);
    }

    void releaseDeviceResources() {
        releaseVisualResources();
        cardBackground.releaseDeviceResources();
        themeDirty = true;
        coverDirty = true;
        materialNeedsApply = true;
    }

    void releaseDrawingResources() {
        releaseDeviceResources();
        renderer.discard();
        deviceGeneration = 0;
    }

    void releaseAll() {
        releaseDrawingResources();
        renderer.releaseAll();
        releaseCom(fmtTitle);
        releaseCom(fmtArtist);
    }

    void applyWindowMaterial() {
        if (!hwnd)
            return;
        // 与媒体卡片一致：内容全部在 D2D 交换链里绘制，只关闭系统显示/隐藏过渡，
        // 位移动画由 DirectComposition 负责。
        BOOL disableTransitions = TRUE;
        DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &disableTransitions,
                              sizeof(disableTransitions));
    }

    void updateThemeBrushColors() {
        if (!brushBackground || !brushStroke || !brushText || !brushSecondary || !brushControl)
            return;
        const auto& p = fluent::palette(fluent::ThemeTarget::Window);
        brushBackground->SetColor(p.cardFillSolid);
        brushStroke->SetColor(p.cardStroke);
        brushText->SetColor(p.text);
        brushSecondary->SetColor(p.textSecondary);
        brushControl->SetColor(p.controlFill);
    }

    // 文字颜色跟随 CardBackground 的最终背景亮度，采用 APCA 双极性余量判定黑白字并带滞回。
    void applyCardTextColors() {
        const auto& p = fluent::palette(fluent::ThemeTarget::Window);
        D2D1_COLOR_F text = p.text;
        D2D1_COLOR_F secondary = p.textSecondary;
        const bool themeDark = fluent::isDarkMode(fluent::ThemeTarget::Window);
        if (cardTheme.autoTextContrast && cardBackground.hasTextContrastLuminance()) {
            const bool useBlack = graphics::prefersDarkTextOnBackdrop(
                cardBackground.textLuminance(themeDark), lastPreferDarkText);
            lastPreferDarkText = useBlack;
            darkBackdrop = !useBlack;
            text = useBlack ? D2D1::ColorF(D2D1::ColorF::Black) : D2D1::ColorF(D2D1::ColorF::White);
            secondary = useBlack ? D2D1::ColorF(D2D1::ColorF::Black, 0.70f)
                                 : D2D1::ColorF(D2D1::ColorF::White, 0.72f);
        } else {
            lastPreferDarkText.reset();
            darkBackdrop = themeDark;
        }
        if (brushText)
            brushText->SetColor(text);
        if (brushSecondary)
            brushSecondary->SetColor(secondary);
    }

    void syncThemeWithMedia() {
        const bool hasColor = media.hasDominantColor;
        cardTheme.albumColorAvailable = hasColor;
        if (hasColor) {
            cardTheme.albumColor = media.dominantColor;
            cardTheme.albumPalette = media.albumPalette;
        }
        cardTheme.albumPaletteAvailable = hasColor;
        cardBackground.setTheme(cardTheme);
    }

    void setCardTheme(const PopupCardTheme& theme) {
        cardTheme = theme;
        cardTheme.enabled = true;
        syncThemeWithMedia();
        if (hwnd)
            cardBackground.syncCaptureExclusion(hwnd);
        updateCardTimer();
        if (visible && !closing) {
            if (entering)
                themeRefreshPending = true;
            else
                render();
        }
    }

    void updateCardTimer() {
        if (!hwnd)
            return;
        int interval = visible && !entering && !closing && enabled
                           ? cardBackground.animationIntervalMs(hwnd)
                           : 0;
        if (interval > 0 && card_style::isLiveBackdropMaterial(cardTheme.mode) &&
            !cardBackground.captureExcluded())
            interval = 0;
        if (interval == cardTimerIntervalMs && (interval > 0) == cardTimerRunning)
            return;
        cardTimerRunning = interval > 0;
        cardTimerIntervalMs = interval;
        KillTimer(hwnd, kCardTimer);
        if (cardTimerRunning)
            SetTimer(hwnd, kCardTimer, static_cast<UINT>(interval), nullptr);
    }

    // CardBackground 已把材质底色与专辑色调合成为最终背景亮度；这里给出描边/进度条配色需要的上下文。
    graphics::BackdropContrastContext backdropContext() const {
        const bool themeDark = fluent::isDarkMode(fluent::ThemeTarget::Window);
        const float luminance =
            (cardTheme.autoTextContrast && cardBackground.hasTextContrastLuminance())
                ? cardBackground.textLuminance(themeDark)
                : (darkBackdrop ? 0.045f : 0.72f);
        return graphics::BackdropContrastContext{luminance, 0.0f, false, lastPreferDarkText,
                                                 false};
    }

    void ensureTextEdgeFadeBrushes(ID2D1DeviceContext* rt) {
        if (!rt)
            return;
        auto createBrush = [&](const auto& stopSpec, ID2D1LinearGradientBrush** out) {
            if (*out)
                return;
            D2D1_GRADIENT_STOP stops[5];
            for (size_t i = 0; i < stopSpec.size(); ++i) {
                stops[i] = {stopSpec[i].position,
                            D2D1::ColorF(D2D1::ColorF::White, stopSpec[i].alpha)};
            }
            ID2D1GradientStopCollection* collection = nullptr;
            if (SUCCEEDED(rt->CreateGradientStopCollection(stops, _countof(stops), &collection)) &&
                collection) {
                const auto gradient = D2D1::LinearGradientBrushProperties(
                    D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(1.0f, 0.0f));
                rt->CreateLinearGradientBrush(gradient, collection, out);
                collection->Release();
            }
        };
        createBrush(taskbar_detail::kEdgeFadeStopsStart, &brushTextEdgeFadeStart);
        createBrush(taskbar_detail::kEdgeFadeStopsEnd, &brushTextEdgeFadeEnd);
    }

    // 专辑主色微光主描边：封面侧高光平滑过渡至右侧柔和边框，按色/明暗/背景/宽缓存避免逐帧重建。
    void ensureAccentStrokeBrush(ID2D1DeviceContext* rt, COLORREF color,
                                 const graphics::BackdropContrastContext& backdropCtx,
                                 bool dark, float widthDip) {
        if (!rt)
            return;
        const int bgKey = static_cast<int>(std::lround(backdropCtx.luminance * 100.0f)) * 100 +
                          static_cast<int>(std::lround(backdropCtx.spread * 20.0f));
        if (brushAccentStroke && accentStrokeValid && accentStrokeColor == color &&
            accentStrokeDark == dark && accentStrokeBgKey == bgKey &&
            std::fabs(accentStrokeWidthDip - widthDip) < 0.1f)
            return;
        releaseCom(brushAccentStroke);
        accentStrokeValid = false;
        const D2D1_COLOR_F accent = graphics::adaptColorForBackdrop(
            color, backdropCtx, graphics::ColorContrastRole::UiAccent, 1.0f);
        D2D1_COLOR_F startColor = accent;
        startColor.a = dark ? 0.72f : 0.62f;
        D2D1_COLOR_F midColor = accent;
        midColor.a = dark ? 0.42f : 0.34f;
        D2D1_COLOR_F endColor = accent;
        endColor.a = dark ? 0.22f : 0.18f;
        const D2D1_GRADIENT_STOP stops[] = {
            {0.0f, startColor},
            {0.48f, midColor},
            {1.0f, endColor},
        };
        ID2D1GradientStopCollection* collection = nullptr;
        if (SUCCEEDED(rt->CreateGradientStopCollection(stops, _countof(stops), &collection)) &&
            collection) {
            const auto props = D2D1::LinearGradientBrushProperties(
                D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(widthDip, kToastHeightDip));
            if (SUCCEEDED(rt->CreateLinearGradientBrush(props, collection, &brushAccentStroke))) {
                accentStrokeValid = true;
                accentStrokeColor = color;
                accentStrokeDark = dark;
                accentStrokeBgKey = bgKey;
                accentStrokeWidthDip = widthDip;
            }
            collection->Release();
        }
    }

    bool createResources() {
        if (!createTextFormats())
            return false;
        if (!themeDirty && brushBackground)
            return true;
        releaseVisualResources();
        auto* rt = renderer.renderTarget();
        if (!rt)
            return false;

        const auto& p = fluent::palette(fluent::ThemeTarget::Window);
        if (FAILED(rt->CreateSolidColorBrush(p.cardFillSolid, &brushBackground)) ||
            FAILED(rt->CreateSolidColorBrush(p.cardStroke, &brushStroke)) ||
            FAILED(rt->CreateSolidColorBrush(p.text, &brushText)) ||
            FAILED(rt->CreateSolidColorBrush(p.textSecondary, &brushSecondary)) ||
            FAILED(rt->CreateSolidColorBrush(p.controlFill, &brushControl)) ||
            FAILED(rt->CreateSolidColorBrush(p.accent, &brushAccent)) ||
            FAILED(rt->CreateLayer(&contentLayer))) {
            releaseDrawingResources();
            return false;
        }

        auto* factory = renderer.d2d();
        if (!factory ||
            FAILED(factory->CreateRoundedRectangleGeometry(
                D2D1::RoundedRect(D2D1::RectF(0.0f, 0.0f, toastWidthDip, kToastHeightDip),
                                  kToastRadiusDip, kToastRadiusDip),
                &cardClip)) ||
            FAILED(rt->CreateLayer(&cardLayer)) ||
            FAILED(factory->CreateRoundedRectangleGeometry(
                D2D1::RoundedRect(D2D1::RectF(0.0f, 0.0f, kCoverSizeDip, kCoverSizeDip),
                                  kCoverRadiusDip, kCoverRadiusDip),
                &coverClip)) ||
            FAILED(rt->CreateLayer(&coverLayer)) ||
            !media_control::create(factory, controlIcons)) {
            releaseDrawingResources();
            return false;
        }

        ensureTextEdgeFadeBrushes(rt);

        themeDirty = false;
        return true;
    }

    void buildTextLayouts() {
        if (!textDirty)
            return;
        textDirty = false;
        releaseCom(titleLayout);
        releaseCom(artistLayout);
        titleWidth = 0.0f;
        titleHeight = 0.0f;
        artistWidth = 0.0f;
        artistHeight = 0.0f;
        titleScroll.reset();
        artistScroll.reset();
        scrollTickMs = 0;

        IDWriteFactory* dwrite = renderer.dwrite();
        if (!dwrite || !fmtTitle || !fmtArtist)
            return;

        auto build = [&](const std::wstring& text, IDWriteTextFormat* format,
                         IDWriteTextLayout** layout, float& width, float& height) {
            if (text.empty())
                return;
            if (FAILED(dwrite->CreateTextLayout(text.c_str(),
                                                static_cast<UINT32>(text.size()), format,
                                                100000.0f, 64.0f, layout)) ||
                !*layout)
                return;
            (*layout)->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            DWRITE_TEXT_METRICS metrics{};
            if (SUCCEEDED((*layout)->GetMetrics(&metrics))) {
                width = metrics.width;
                height = metrics.height;
            }
        };
        build(media.title, fmtTitle, &titleLayout, titleWidth, titleHeight);
        build(mediaArtistAlbumText(media), fmtArtist, &artistLayout, artistWidth, artistHeight);
    }

    HMONITOR selectedMonitor() const {
        POINT point{};
        if (followMouseMonitor) {
            if (!GetCursorPos(&point))
                return nullptr;
            return MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST);
        }
        return MonitorFromPoint(point, MONITOR_DEFAULTTOPRIMARY);
    }

    bool layoutAndPosition() {
        if (!hwnd)
            return false;
        if (!createTextFormats())
            return false;
        if (!targetMonitor)
            targetMonitor = selectedMonitor();
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (!targetMonitor || !GetMonitorInfoW(targetMonitor, &info))
            return false;
        dpi = GetDpiForWindow(hwnd);
        if (dpi == 0)
            return false;
        const UINT layoutDpi = dpi;
        buildTextLayouts();
        if (!visible) {
            const float minWidth = interactive ? kToastInteractiveMinWidthDip : kToastMinWidthDip;
            const float nextWidth = std::clamp(
                kTextLeftDip + std::max(titleWidth, artistWidth) + kTextRightPaddingDip,
                minWidth, kToastMaxWidthDip);
            if (nextWidth != toastWidthDip) {
                toastWidthDip = nextWidth;
                themeDirty = true;
            }
        }
        const float s = scale();
        const int widthPx = static_cast<int>(std::lround((toastWidthDip + kShadowPaddingDip * 2.0f) * s));
        const int heightPx = static_cast<int>(std::lround((kToastHeightDip + kShadowPaddingDip * 2.0f) * s));
        const int margin = static_cast<int>(std::lround((kEdgeMarginDip - kShadowPaddingDip) * s));

        const RECT work = info.rcWork;
        const int workWidth = static_cast<int>(work.right - work.left);
        int x = static_cast<int>(work.left) + (workWidth - widthPx) / 2;
        if (isLeftPosition(position))
            x = static_cast<int>(work.left) + margin;
        else if (isRightPosition(position))
            x = static_cast<int>(work.right) - margin - widthPx;
        const int y = isTopPosition(position) ? static_cast<int>(work.top) + margin
                                              : static_cast<int>(work.bottom) - margin - heightPx;

        cardScreenX = x;
        cardScreenY = y;
        cardWidthPx = widthPx;
        cardHeightPx = heightPx;
        positioning = true;
        const bool positioned = SetWindowPos(hwnd, HWND_TOPMOST, x, y, widthPx, heightPx,
                                              SWP_NOACTIVATE | SWP_NOOWNERZORDER) != FALSE;
        positioning = false;
        if (positioned && GetDpiForWindow(hwnd) != layoutDpi)
            return layoutAndPosition();
        return positioned;
    }

    void decodeCover() {
        coverDirty = false;
        releaseCom(coverBmp);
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

        IStream* stream = nullptr;
        HRESULT hr = CreateStreamOnHGlobal(hglobal, TRUE, &stream);
        if (FAILED(hr) || !stream) {
            GlobalFree(hglobal);
            return;
        }
        Gdiplus::Bitmap bitmap(stream);
        if (bitmap.GetLastStatus() != Gdiplus::Ok) {
            stream->Release();
            return;
        }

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
            stream->Release();
            return;
        }
        auto props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            static_cast<float>(dpi), static_cast<float>(dpi));
        ID2D1Bitmap1* decoded = nullptr;
        hr = rt->CreateBitmap(D2D1::SizeU(w, h), data.Scan0, data.Stride, &props, &decoded);
        if (SUCCEEDED(hr))
            coverBmp = decoded;
        pixels->UnlockBits(&data);
        stream->Release();
    }

    void decodeSourceIcon() {
        sourceIconDirty = false;
        releaseCom(sourceIconBmp);
        auto* rt = renderer.renderTarget();
        if (!rt || media.sourceAppUserModelId.empty())
            return;

        std::vector<BYTE> pixels;
        UINT width = 0;
        UINT height = 0;
        if (!platform_icon::readSourceIconPixels(media.sourceAppUserModelId, pixels, width,
                                                 height))
            return;

        const auto props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            static_cast<float>(dpi), static_cast<float>(dpi));
        ID2D1Bitmap1* decoded = nullptr;
        if (SUCCEEDED(rt->CreateBitmap(D2D1::SizeU(width, height), pixels.data(), width * 4,
                                       &props, &decoded)))
            sourceIconBmp = decoded;
    }

    void drawText(ID2D1DeviceContext* rt, const std::wstring& text,
                  IDWriteTextFormat* format, const D2D1_RECT_F& rect, ID2D1Brush* brush) {
        if (text.empty() || !format || !brush)
            return;
        rt->DrawTextW(text.c_str(), static_cast<UINT32>(text.size()), format, rect, brush,
                      D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    // 超出区域时按惯性跑马灯偏移绘制并施加溢出量驱动的双向 S 曲线边缘羽化；未超出时静止显示。
    void drawScrollingText(ID2D1DeviceContext* rt, IDWriteTextLayout* layout,
                           float textWidth, float textHeight, const D2D1_RECT_F& rect,
                           const taskbar_detail::MarqueeState& scroll, ID2D1Brush* brush) {
        (void)textHeight;
        if (!rt || !layout || !brush)
            return;
        const float areaWidth = std::max(0.0f, rect.right - rect.left);
        if (areaWidth <= 0.0f)
            return;
        const float y = std::round(rect.top * scale()) / scale();
        const bool overflow = textWidth > areaWidth;
        const float offset = overflow ? scroll.offset() : 0.0f;
        const bool drawDual = overflow && scroll.dualCopy();
        const float loopWidth = textWidth + kTextScrollPaddingDip * 2.0f;
        const float bases[2] = {overflow ? rect.left - offset : rect.left,
                                rect.left - offset + loopWidth};
        const int count = drawDual ? 2 : 1;

        const auto edgeFade = taskbar_detail::computeMarqueeEdgeFade(
            textWidth, areaWidth, offset, drawDual, kTextEdgeFadeDip, kTextEdgeFadeDip);
        const bool useStartFade = edgeFade.startBand > 0.0f && brushTextEdgeFadeStart;
        const bool useEndFade = edgeFade.endBand > 0.0f && brushTextEdgeFadeEnd;
        if (useEndFade) {
            brushTextEdgeFadeEnd->SetStartPoint(D2D1::Point2F(rect.right - edgeFade.endBand, 0.0f));
            brushTextEdgeFadeEnd->SetEndPoint(D2D1::Point2F(rect.right, 0.0f));
            rt->PushLayer(D2D1::LayerParameters1(rect, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                 D2D1::Matrix3x2F::Identity(), 1.0f,
                                                 brushTextEdgeFadeEnd),
                          nullptr);
        }
        if (useStartFade) {
            brushTextEdgeFadeStart->SetStartPoint(D2D1::Point2F(rect.left, 0.0f));
            brushTextEdgeFadeStart->SetEndPoint(
                D2D1::Point2F(rect.left + edgeFade.startBand, 0.0f));
            rt->PushLayer(D2D1::LayerParameters1(rect, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                 D2D1::Matrix3x2F::Identity(), 1.0f,
                                                 brushTextEdgeFadeStart),
                          nullptr);
        }
        if (!useStartFade && !useEndFade)
            rt->PushAxisAlignedClip(rect, D2D1_ANTIALIAS_MODE_ALIASED);
        for (int i = 0; i < count; ++i) {
            rt->DrawTextLayout(D2D1::Point2F(bases[i], y), layout, brush,
                               D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
        }
        if (!useStartFade && !useEndFade)
            rt->PopAxisAlignedClip();
        if (useStartFade)
            rt->PopLayer();
        if (useEndFade)
            rt->PopLayer();
    }

    bool render() {
        if (!hwnd)
            return false;
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const int pxW = rc.right - rc.left;
        const int pxH = rc.bottom - rc.top;
        if (pxW <= 0 || pxH <= 0)
            return false;
        const int padPx = static_cast<int>(std::lround(kShadowPaddingDip * scale()));
        const int cardW = pxW - padPx * 2;
        const int cardH = pxH - padPx * 2;
        if (cardW <= 0 || cardH <= 0)
            return false;
        renderer.setDpi(dpi);
        ID2D1DeviceContext* rt = renderer.beginSurfaceDraw(hwnd, cardW, cardH, nullptr, true);
        if (!rt)
            return false;
        if (deviceGeneration != renderer.deviceGeneration()) {
            if (deviceGeneration != 0)
                releaseDeviceResources();
            deviceGeneration = renderer.deviceGeneration();
        }
        if (materialNeedsApply) {
            applyWindowMaterial();
            materialNeedsApply = false;
        }
        if (!createResources()) {
            renderer.endSurfaceDraw(rt);
            return false;
        }
        D2D1_MATRIX_3X2_F surfaceTransform{};
        rt->GetTransform(&surfaceTransform);
        rt->SetTransform(surfaceTransform);
        themeRefreshPending = false;
        const float w = toastWidthDip;
        const float h = kToastHeightDip;
        const float radius = kToastRadiusDip;
        const int cardLeft = cardScreenX + padPx;
        const int cardTop = cardScreenY + padPx;
        const RECT cardRect{cardLeft, cardTop, cardLeft + cardW, cardTop + cardH};
        cardBackground.setDpi(dpi);
        cardBackground.syncCaptureExclusion(hwnd);
        cardBackground.prepare(hwnd, rt, cardRect, w, h, radius);
        applyCardTextColors();
        buildTextLayouts();
        if (coverDirty)
            decodeCover();
        if (sourceIconDirty)
            decodeSourceIcon();
        mediaDirty = false;
        updateFrameTimer();

        cardBackground.draw(rt, w, h, radius, brushBackground);

        const float textRight = textRightDip();
        const auto toastBackdropCtx = backdropContext();

        // 底边极细倒计时消退进度条：画在圆角裁剪层内部，自然贴合底部圆角
        if (brushAccent) {
            const COLORREF barSource =
                media.hasDominantColor ? media.dominantColor : fluent::accentColor();
            const D2D1_COLOR_F baseAccent = graphics::adaptColorForBackdrop(
                barSource, toastBackdropCtx, graphics::ColorContrastRole::UiAccent, 1.0f);
            const float progressTop = h - kProgressHeightDip;
            const bool clipped = cardClip && cardLayer;
            if (clipped) {
                rt->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), cardClip,
                                                     D2D1_ANTIALIAS_MODE_PER_PRIMITIVE),
                              cardLayer);
            }
            D2D1_COLOR_F trackColor =
                darkBackdrop ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.08f)
                             : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.07f);
            brushAccent->SetColor(trackColor);
            rt->FillRectangle(D2D1::RectF(0.0f, progressTop, w, h), brushAccent);

            const float ratio = countdownProgress();
            if (ratio > 0.001f) {
                D2D1_COLOR_F fillColor = baseAccent;
                const bool paused = interactive && (hovered || pressedButton >= 0);
                fillColor.a = paused ? 0.45f : (darkBackdrop ? 0.88f : 0.80f);
                brushAccent->SetColor(fillColor);
                rt->FillRectangle(D2D1::RectF(0.0f, progressTop, w * ratio, h), brushAccent);
            }
            if (clipped)
                rt->PopLayer();
        }

        // 专辑主色微光描边（无主色时回退中性边框）
        if (media.hasDominantColor && brushAccent) {
            const D2D1_COLOR_F glowBase = graphics::adaptColorForBackdrop(
                media.dominantColor, toastBackdropCtx, graphics::ColorContrastRole::UiAccent,
                1.0f);
            D2D1_COLOR_F outerGlow = glowBase;
            outerGlow.a = darkBackdrop ? 0.14f : 0.09f;
            brushAccent->SetColor(outerGlow);
            rt->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(-1.5f, -1.5f, w + 1.5f, h + 1.5f),
                                  radius + 1.5f, radius + 1.5f),
                brushAccent, 3.0f);

            D2D1_COLOR_F innerGlow = glowBase;
            innerGlow.a = darkBackdrop ? 0.24f : 0.16f;
            brushAccent->SetColor(innerGlow);
            rt->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(-0.5f, -0.5f, w + 0.5f, h + 0.5f),
                                  radius + 0.5f, radius + 0.5f),
                brushAccent, 1.5f);

            ensureAccentStrokeBrush(rt, media.dominantColor, toastBackdropCtx, darkBackdrop, w);
            ID2D1Brush* edgeBrush =
                brushAccentStroke ? static_cast<ID2D1Brush*>(brushAccentStroke) : brushStroke;
            rt->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, w - 0.5f, h - 0.5f), radius, radius),
                edgeBrush, 1.0f);
        } else if (brushStroke) {
            rt->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, w - 0.5f, h - 0.5f), radius, radius),
                brushStroke, 1.0f);
        }

        const bool animateContent = contentStartMs != 0;
        if (animateContent) {
            const float progress = std::clamp(
                static_cast<float>(GetTickCount64() - contentStartMs) / kContentAnimationMs,
                0.0f, 1.0f);
            const float opacity = progress * progress * (3.0f - 2.0f * progress);
            rt->PushLayer(D2D1::LayerParameters1(
                D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                D2D1::Matrix3x2F::Identity(), opacity), contentLayer);
        }

        // 封面
        const D2D1_RECT_F coverRect =
            D2D1::RectF(kCoverLeftDip, kCoverTopDip, kCoverLeftDip + kCoverSizeDip,
                        kCoverTopDip + kCoverSizeDip);
        if (coverBmp && coverClip && coverLayer) {
            rt->PushLayer(D2D1::LayerParameters1(
                              D2D1::InfiniteRect(), coverClip,
                              D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                              D2D1::Matrix3x2F::Translation(coverRect.left, coverRect.top)),
                          coverLayer);
            rt->DrawBitmap(coverBmp, coverRect, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            rt->PopLayer();
        } else {
            const D2D1_POINT_2F center{(coverRect.left + coverRect.right) * 0.5f,
                                       (coverRect.top + coverRect.bottom) * 0.5f};
            const float side = kCoverSizeDip;
            const bool lightToast = !darkBackdrop;
            if (brushControl) {
                const D2D1_COLOR_F saved = brushControl->GetColor();
                brushControl->SetColor(lightToast ? D2D1::ColorF(0.08f, 0.10f, 0.15f, 0.085f)
                                                  : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.09f));
                rt->FillRoundedRectangle(
                    D2D1::RoundedRect(coverRect, kCoverRadiusDip, kCoverRadiusDip), brushControl);
                brushControl->SetColor(lightToast ? D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.08f)
                                                  : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f));
                rt->DrawRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(coverRect.left + 0.5f, coverRect.top + 0.5f,
                                                  coverRect.right - 0.5f, coverRect.bottom - 0.5f),
                                      kCoverRadiusDip - 0.4f, kCoverRadiusDip - 0.4f),
                    brushControl, 0.8f);
                brushControl->SetColor(saved);
            }
            if (brushSecondary) {
                media_control::drawMusicNote(rt, controlIcons, center, side * 0.44f,
                                             brushSecondary);
            }
        }

        // 封面右下角的来源应用角标
        if (sourceIconBmp) {
            const float badgeRight = coverRect.right + kBadgeOverhangDip;
            const float badgeBottom = coverRect.bottom + kBadgeOverhangDip;
            rt->DrawBitmap(sourceIconBmp,
                           D2D1::RectF(badgeRight - kBadgeSizeDip,
                                       badgeBottom - kBadgeSizeDip, badgeRight, badgeBottom),
                           1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }

        // 标题 + 艺术家：在进度条上方区域垂直居中；无艺术家时标题单独居中
        const float contentH = h - kProgressHeightDip;
        float titleTop = 0.0f;
        float artistTop = 0.0f;
        if (artistHeight > 0.0f && titleHeight > 0.0f) {
            const float total = titleHeight + kTextGapDip + artistHeight;
            titleTop = std::max(0.0f, (contentH - total) * 0.5f);
            artistTop = titleTop + titleHeight + kTextGapDip;
        } else if (titleHeight > 0.0f) {
            titleTop = std::max(0.0f, (contentH - titleHeight) * 0.5f);
        } else if (artistHeight > 0.0f) {
            artistTop = std::max(0.0f, (contentH - artistHeight) * 0.5f);
        }
        if (titleLayout) {
            drawScrollingText(rt, titleLayout, titleWidth, titleHeight,
                              D2D1::RectF(kTextLeftDip, titleTop, textRight,
                                          titleTop + titleHeight),
                              titleScroll, brushText);
        }
        if (artistLayout) {
            drawScrollingText(rt, artistLayout, artistWidth, artistHeight,
                              D2D1::RectF(kTextLeftDip, artistTop, textRight,
                                          artistTop + artistHeight),
                              artistScroll, brushSecondary);
        }

        if (animateContent)
            rt->PopLayer();

        // 非穿透交互模式悬停时在右侧显示播放控制按钮（放在内容淡入层外，连点切歌不闪烁）
        if (controlsVisible() && brushText && brushControl) {
            const D2D1_COLOR_F savedControl = brushControl->GetColor();
            const D2D1_COLOR_F savedText = brushText->GetColor();
            for (int i = 0; i < kControlButtonCount; ++i) {
                const D2D1_RECT_F btn = controlButtonRect(i);
                const bool canClick = buttonEnabled(i);
                const bool isPressed = canClick && pressedButton == i;
                const bool isHovered = canClick && hoverButton == i;
                if (isPressed || isHovered) {
                    const float fillAlpha = isPressed ? 0.24f : 0.14f;
                    brushControl->SetColor(darkBackdrop
                                               ? D2D1::ColorF(1.0f, 1.0f, 1.0f, fillAlpha)
                                               : D2D1::ColorF(0.0f, 0.0f, 0.0f, fillAlpha));
                    const float btnRadius = (btn.right - btn.left) * 0.5f;
                    rt->FillRoundedRectangle(D2D1::RoundedRect(btn, btnRadius, btnRadius),
                                             brushControl);
                }
                D2D1_COLOR_F iconColor = savedText;
                if (!canClick)
                    iconColor.a *= 0.32f;
                brushText->SetColor(iconColor);
                const D2D1_POINT_2F center{(btn.left + btn.right) * 0.5f,
                                           (btn.top + btn.bottom) * 0.5f};
                const float iconRadius = i == 1 ? 6.2f : 5.6f;
                media_control::draw(rt, controlIcons, i, media.playing, center, iconRadius,
                                    brushText);
            }
            brushControl->SetColor(savedControl);
            brushText->SetColor(savedText);
        }

        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        if (!renderer.endSurfaceDraw(rt)) {
            releaseDrawingResources();
            return false;
        }
        const float radiusPx = radius * scale();
        const float shadowOpacity =
            fluent::isDarkMode(fluent::ThemeTarget::Window) ? 0.018f : 0.012f;
        if (!renderer.setRootRoundedClip(0.0f, static_cast<float>(cardH), radiusPx) ||
            !renderer.setRootShadow(padPx, 0.0f, static_cast<float>(cardH), radiusPx,
                                    shadowOpacity, padPx, padPx)) {
            releaseDrawingResources();
            return false;
        }
        if (!renderer.commit()) {
            releaseDrawingResources();
            return false;
        }
        return true;
    }

    void resumeFromClosing(float cardX, float cardY) {
        if (!visible || !closing || !hwnd)
            return;
        KillTimer(hwnd, kCloseTimer);
        closing = false;
        const float t = std::clamp(
            static_cast<float>(GetTickCount64() - closeStartMs) /
                static_cast<float>(kCloseAnimationMs),
            0.0f, 1.0f);
        const float progress = t * t * (3.0f - 2.0f * t);
        closeStartMs = 0;
        const float resumeOffsetX = closeTravelPxX * progress;
        const float resumeOffsetY = closeTravelPxY * progress;
        const float resumeOpacity = 1.0f - progress;
        const UINT resumeDurationMs =
            std::max(1u, static_cast<UINT>(std::lround(kEnterAnimationMs * t)));
        closeTravelPxX = 0.0f;
        closeTravelPxY = 0.0f;

        hovered = true;
        hoverButton = hitControlButton(cardX, cardY);
        pauseCountdown();
        const UINT reserve = std::min(countdownTotalMs, kResumeMinCountdownMs);
        countdownRemainingMs = std::max(countdownRemainingMs, reserve);
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);

        entering = clientAnimations && progress > 0.0f;
        if (!render()) {
            hideImmediate();
            return;
        }
        if (entering &&
            renderer.animateRoot(resumeOffsetX, 0.0f, resumeOffsetY, 0.0f, resumeOpacity, 1.0f,
                                 static_cast<float>(resumeDurationMs) / 1000.0f) &&
            renderer.commit()) {
            SetTimer(hwnd, kEnterTimer, resumeDurationMs, nullptr);
        } else {
            entering = false;
            renderer.resetRoot();
            renderer.commit();
            updateFrameTimer();
        }
    }

    void showSong() {
        if (!hwnd || !enabled || media.title.empty())
            return;
        syncThemeWithMedia();
        const HMONITOR nextMonitor = selectedMonitor();
        if (!nextMonitor)
            return;
        KillTimer(hwnd, kDeviceIdleTimer);
        deviceReleaseAt = 0;
        const bool monitorChanged = targetMonitor != nextMonitor;
        targetMonitor = nextMonitor;
        if (monitorChanged) {
            cardBackground.resetLayout();
            if (visible && !layoutAndPosition())
                return;
        }
        textDirty = true;
        coverDirty = true;
        sourceIconDirty = true;
        mediaDirty = true;
        const UINT durationMs = configuredDurationMs();
        if (visible) {
            const bool wasClosing = closing;
            float resumeOffsetX = 0.0f;
            float resumeOffsetY = 0.0f;
            float resumeOpacity = 1.0f;
            UINT resumeDurationMs = 0;
            if (wasClosing) {
                KillTimer(hwnd, kCloseTimer);
                closing = false;
                const float t = std::clamp(
                    static_cast<float>(GetTickCount64() - closeStartMs) /
                        static_cast<float>(kCloseAnimationMs),
                    0.0f, 1.0f);
                const float progress = t * t * (3.0f - 2.0f * t);
                closeStartMs = 0;
                if (clientAnimations && progress > 0.0f) {
                    resumeOffsetX = closeTravelPxX * progress;
                    resumeOffsetY = closeTravelPxY * progress;
                    resumeOpacity = 1.0f - progress;
                    resumeDurationMs =
                        std::max(1u, static_cast<UINT>(std::lround(kEnterAnimationMs * t)));
                    entering = true;
                }
                closeTravelPxX = 0.0f;
                closeTravelPxY = 0.0f;
            }
            const bool keepPaused = interactive && (hovered || pressedButton >= 0);
            startCountdown(durationMs, keepPaused);
            if (clientAnimations && !entering) {
                contentStartMs = GetTickCount64();
                SetTimer(hwnd, kContentTimer, USER_TIMER_MINIMUM, nullptr);
            }
            const bool rendered = render();
            if (!rendered) {
                if (wasClosing)
                    hideImmediate();
                return;
            }
            if (wasClosing) {
                if (entering &&
                    renderer.animateRoot(resumeOffsetX, 0.0f, resumeOffsetY, 0.0f, resumeOpacity,
                                         1.0f, static_cast<float>(resumeDurationMs) / 1000.0f) &&
                    renderer.commit()) {
                    SetTimer(hwnd, kEnterTimer, resumeDurationMs, nullptr);
                } else {
                    entering = false;
                    renderer.resetRoot();
                    renderer.commit();
                    updateFrameTimer();
                }
            }
            updateCardTimer();
            return;
        }
        killTimers();
        clearInteractionState();
        cardBackground.resetLayout();
        entering = clientAnimations;
        countdownTotalMs = std::max(1000u, durationMs);
        countdownRemainingMs = countdownTotalMs;
        countdownResumeTickMs = 0;
        if (!layoutAndPosition() || !render()) {
            entering = false;
            killTimers();
            return;
        }

        // 窗口保持固定位置，只让 DirectComposition 根视觉滑入 + 淡入；
        // 中上/中下沿垂直方向进出，四角沿水平方向从屏幕外侧微滑入。
        renderer.resetRoot();
        const D2D1_POINT_2F travelDip = travelVectorDip(position, kEnterTravelDip);
        const float travelX = travelDip.x * scale();
        const float travelY = travelDip.y * scale();
        if (clientAnimations &&
            !renderer.animateRoot(travelX, 0.0f, travelY, 0.0f, 0.0f, 1.0f,
                                  static_cast<float>(kEnterAnimationMs) / 1000.0f)) {
            entering = false;
            renderer.resetRoot();
        }
        renderer.commit();
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        visible = true;
        startCountdown(durationMs, false);
        if (entering)
            SetTimer(hwnd, kEnterTimer, kEnterAnimationMs, nullptr);
        else
            updateFrameTimer();
        updateCardTimer();
    }

    void hideAnimated() {
        if (!visible || closing || !hwnd)
            return;
        if (!clientAnimations) {
            hideImmediate();
            return;
        }
        KillTimer(hwnd, kContentTimer);
        contentStartMs = 0;
        KillTimer(hwnd, kEnterTimer);
        KillTimer(hwnd, kAutoHideTimer);
        KillTimer(hwnd, kFrameTimer);
        frameTimerRunning = false;
        countdownResumeTickMs = 0;
        countdownRemainingMs = 0;
        clearInteractionState();
        entering = false;
        closing = true;
        // 轻微偏移 + 淡出，方向与入场一致。
        const D2D1_POINT_2F travelDip = travelVectorDip(position, kExitTravelDip);
        const float travelX = travelDip.x * scale();
        const float travelY = travelDip.y * scale();
        if (!renderer.animateRoot(0.0f, travelX, 0.0f, travelY, 1.0f, 0.0f,
                                  static_cast<float>(kCloseAnimationMs) / 1000.0f) ||
            !renderer.commit() ||
            !SetTimer(hwnd, kCloseTimer, kCloseAnimationMs, nullptr)) {
            hideImmediate();
            return;
        }
        closeStartMs = GetTickCount64();
        closeTravelPxX = travelX;
        closeTravelPxY = travelY;
        updateCardTimer();
    }

    void hideImmediate() {
        // 无播放状态可能重复请求隐藏，不延后已经安排的设备回收。
        if (!visible && deviceReleaseAt != 0)
            return;
        visible = false;
        if (!hwnd)
            return;
        killTimers();
        clearInteractionState();
        cardBackground.clearCaptureExclusion(hwnd);
        ShowWindow(hwnd, SW_HIDE);
        // 画面立即回收；短时间连续切歌复用设备，闲置后再释放设备链。
        releaseDeviceResources();
        renderer.releaseWindowResources();
        renderer.commit();
        if (deviceGeneration != 0) {
            deviceReleaseAt = GetTickCount64() + kDeviceIdleMs;
            if (!SetTimer(hwnd, kDeviceIdleTimer, kDeviceIdleMs, nullptr)) {
                deviceReleaseAt = 0;
                releaseDrawingResources();
            }
        }
    }

    // 后端切换后重建设备链：隐藏或退场中直接释放旧设备（含闲置计时器保留的设备）；
    // 可见时换代重绘并重新计时自动隐藏。
    void resetRenderDevice() {
        if (!hwnd)
            return;
        if (visible && closing)
            hideImmediate();
        if (!visible) {
            if (deviceReleaseAt != 0 || deviceGeneration != 0) {
                KillTimer(hwnd, kDeviceIdleTimer);
                deviceReleaseAt = 0;
                releaseDrawingResources();
                runtime_log::writef(L"[ui][song-toast] device released for backend switch");
            }
            return;
        }
        const bool keepPaused = interactive && (hovered || pressedButton >= 0);
        killTimers();
        releaseDrawingResources();
        startCountdown(configuredDurationMs(), keepPaused);
        if (!render()) {
            hideImmediate();
            return;
        }
        renderer.resetRoot();
        renderer.commit();
        updateFrameTimer();
        updateCardTimer();
    }

    void setMedia(const OverlayMediaInfo& info) {
        if (info.title.empty()) {
            media = info;
            hideImmediate();
            return;
        }
        const bool textChanged = info.title != media.title || info.artist != media.artist ||
                                 info.album != media.album;
        const bool coverChanged = info.thumbnail != media.thumbnail;
        const bool sourceChanged = info.sourceAppUserModelId != media.sourceAppUserModelId;
        const bool colorChanged = info.hasDominantColor != media.hasDominantColor ||
                                  info.dominantColor != media.dominantColor ||
                                  info.albumPalette != media.albumPalette;
        const bool controlsChanged = info.playing != media.playing ||
                                     info.canPrev != media.canPrev ||
                                     info.canPlayPause != media.canPlayPause ||
                                     info.canNext != media.canNext ||
                                     info.sessionGeneration != media.sessionGeneration;
        media = info;
        syncThemeWithMedia();
        if (coverChanged)
            coverDirty = true;
        if (sourceChanged)
            sourceIconDirty = true;
        if (textChanged)
            textDirty = true;
        if (colorChanged || controlsChanged)
            mediaDirty = true;
        if (!visible || entering || closing)
            return;
        if (textChanged || coverChanged || sourceChanged || colorChanged || controlsChanged)
            render();
    }

    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
        case WM_CREATE:
            return 0;
        case WM_NCHITTEST: {
            if (!interactive || !visible)
                return HTTRANSPARENT;
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &pt);
            float cardX = 0.0f;
            float cardY = 0.0f;
            return pointInCardClientPx(pt.x, pt.y, cardX, cardY) ? HTCLIENT : HTTRANSPARENT;
        }
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                const bool hand = interactive && hoverButton >= 0 && buttonEnabled(hoverButton);
                SetCursor(LoadCursorW(nullptr, hand ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_MOUSEMOVE: {
            if (!interactive || !visible)
                return 0;
            float cardX = 0.0f;
            float cardY = 0.0f;
            const bool inside = pointInCardClientPx(GET_X_LPARAM(lp), GET_Y_LPARAM(lp),
                                                    cardX, cardY);
            if (!inside && pressedButton < 0)
                return 0;
            if (closing) {
                resumeFromClosing(cardX, cardY);
                return 0;
            }
            bool changed = false;
            if (!hovered && inside) {
                hovered = true;
                changed = true;
                pauseCountdown();
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
            }
            const int hitBtn = inside ? hitControlButton(cardX, cardY) : -1;
            if (hitBtn != hoverButton) {
                hoverButton = hitBtn;
                changed = true;
            }
            if (changed) {
                updateFrameTimer();
                if (!entering && !closing)
                    render();
                else if (entering)
                    mediaDirty = true;
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            if (!interactive)
                return 0;
            hovered = false;
            hoverButton = -1;
            if (pressedButton < 0) {
                if (visible && !closing)
                    resumeCountdown(true);
                updateFrameTimer();
                if (visible && !entering && !closing)
                    render();
                else if (visible && entering)
                    mediaDirty = true;
            }
            return 0;
        case WM_LBUTTONDOWN: {
            if (!interactive || !visible || closing)
                return 0;
            float cardX = 0.0f;
            float cardY = 0.0f;
            if (!pointInCardClientPx(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), cardX, cardY))
                return 0;
            const int hitBtn = hitControlButton(cardX, cardY);
            if (hitBtn >= 0 && buttonEnabled(hitBtn)) {
                pressedButton = hitBtn;
                pressedSession = media.sessionGeneration;
                SetCapture(hwnd);
                if (!entering)
                    render();
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (pressedButton < 0)
                return 0;
            const int btn = pressedButton;
            const uint64_t session = pressedSession;
            pressedButton = -1;
            pressedSession = 0;
            if (GetCapture() == hwnd)
                ReleaseCapture();
            float cardX = 0.0f;
            float cardY = 0.0f;
            const bool inside = pointInCardClientPx(GET_X_LPARAM(lp), GET_Y_LPARAM(lp),
                                                    cardX, cardY);
            const int hitBtn = inside ? hitControlButton(cardX, cardY) : -1;
            hoverButton = hitBtn;
            if (!inside) {
                hovered = false;
                if (visible && !closing)
                    resumeCountdown(true);
            }
            if (hitBtn == btn && buttonEnabled(btn) && session == media.sessionGeneration &&
                onControl) {
                onControl(static_cast<MediaControl>(btn), session);
            }
            updateFrameTimer();
            if (visible && !entering && !closing)
                render();
            return 0;
        }
        case WM_CAPTURECHANGED:
            if (pressedButton >= 0) {
                pressedButton = -1;
                pressedSession = 0;
                if (!hovered && visible && !closing && countdownResumeTickMs == 0)
                    resumeCountdown(true);
                updateFrameTimer();
                if (visible && !entering && !closing)
                    render();
            }
            return 0;
        case WM_TIMER:
            if (wp == kDeviceIdleTimer) {
                if (!visible && deviceReleaseAt != 0 && GetTickCount64() >= deviceReleaseAt) {
                    KillTimer(hwnd, kDeviceIdleTimer);
                    deviceReleaseAt = 0;
                    releaseDrawingResources();
                    runtime_log::writef(L"[ui][song-toast] idle device released");
                }
            } else if (wp == kContentTimer) {
                if (GetTickCount64() - contentStartMs >= kContentAnimationMs || !clientAnimations) {
                    KillTimer(hwnd, kContentTimer);
                    contentStartMs = 0;
                }
                if (visible && !closing)
                    render();
            } else if (wp == kEnterTimer) {
                KillTimer(hwnd, kEnterTimer);
                entering = false;
                // 入场期间 setMedia 或主题刷新只标记失效；结束后必须补交最新内容，
                // 不能依赖文字溢出才会启动的定时器刷新迟到封面、主色或播放状态。
                if (visible && !closing &&
                    (coverDirty || sourceIconDirty || textDirty || mediaDirty ||
                     themeRefreshPending))
                    render();
                else
                    updateFrameTimer();
                updateCardTimer();
            } else if (wp == kCardTimer) {
                if (visible && !entering && !closing) {
                    render();
                } else {
                    updateCardTimer();
                }
            } else if (wp == kAutoHideTimer) {
                KillTimer(hwnd, kAutoHideTimer);
                if (!interactive || (!hovered && pressedButton < 0))
                    hideAnimated();
            } else if (wp == kCloseTimer) {
                KillTimer(hwnd, kCloseTimer);
                if (closing)
                    hideImmediate();
            } else if (wp == kFrameTimer) {
                if (entering || closing || !visible)
                    return 0;
                const bool textMoved = advanceTextScroll();
                if (textMoved || countdownResumeTickMs != 0)
                    render();
            }
            return 0;
        case WM_DPICHANGED:
            dpi = LOWORD(wp);
            releaseDrawingResources();
            if (positioning)
                return 0;
            if (visible) {
                cardBackground.resetLayout();
                layoutAndPosition();
                render();
            }
            return 0;
        case WM_DISPLAYCHANGE:
            targetMonitor = selectedMonitor();
            if (visible) {
                cardBackground.resetLayout();
                layoutAndPosition();
                render();
            }
            return 0;
        case WM_SETTINGCHANGE:
        case WM_THEMECHANGED:
            refreshClientAnimations();
            if (!themeDirty)
                updateThemeBrushColors();
            if (visible && !entering && !closing)
                render();
            else if (visible && entering)
                themeRefreshPending = true;
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            if (visible && !entering && !closing)
                render();
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_CLOSE:
            hideImmediate();
            return 0;
        case WM_DESTROY:
            killTimers();
            clearInteractionState();
            releaseAll();
            hwnd = nullptr;
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
};

SongToast::SongToast()
    : callbacks_(std::make_unique<UiDispatcher>()),
      thread_(std::make_unique<UiThread>(L"song-toast")) {
    thread_->invoke([this] {
        impl_ = std::make_unique<Impl>();
        runtime_log::writef(L"[ui][thread] role=song-toast thread=%lu", GetCurrentThreadId());
    });
}

SongToast::~SongToast() {
    callbacks_->close();
    destroy();
    thread_->invoke([this] { impl_.reset(); });
}

void SongToast::post(std::function<void()> action) {
    // 投递只在线程退出阶段失败，此时弹窗已不再显示，直接丢弃。
    thread_->post(std::move(action));
}

bool SongToast::create(HINSTANCE inst) {
    return thread_->invoke([=, this] {
        if (impl_->hwnd)
            return true;
        impl_->inst = inst;
        impl_->refreshClientAnimations();
        impl_->cardBackground.setTheme(impl_->cardTheme);
        if (!impl_->renderer.initialize())
            return false;
        if (!impl_->createTextFormats())
            return false;

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = Impl::wndProc;
        wc.hInstance = inst;
        wc.lpszClassName = kWndClassName;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        RegisterClassExW(&wc);

        DWORD exStyle = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED |
                        WS_EX_NOREDIRECTIONBITMAP;
        if (!impl_->interactive)
            exStyle |= WS_EX_TRANSPARENT;
        impl_->hwnd = CreateWindowExW(exStyle, kWndClassName, L"QQMusicLyricSongToast", WS_POPUP,
                                      0, 0, 1, 1, nullptr, nullptr, inst, impl_.get());
        if (!impl_->hwnd)
            return false;
        if (!SetLayeredWindowAttributes(impl_->hwnd, 0, 255, LWA_ALPHA)) {
            runtime_log::writef(L"[song-toast] layered window initialization failed: %lu",
                                GetLastError());
            DestroyWindow(impl_->hwnd);
            return false;
        }
        impl_->dpi = GetDpiForWindow(impl_->hwnd);
        if (impl_->dpi == 0)
            impl_->dpi = GetDpiForSystem();
        return true;
    });
}

void SongToast::destroy() {
    thread_->invoke([this] {
        if (impl_ && impl_->hwnd)
            DestroyWindow(impl_->hwnd);
    });
}

void SongToast::setEnabled(bool enabled) {
    post([this, enabled] {
        impl_->enabled = enabled;
        if (!enabled)
            impl_->hideImmediate();
    });
}

void SongToast::setDurationSec(int seconds) {
    post([this, seconds] { impl_->durationSec = std::clamp(seconds, 1, 10); });
}

void SongToast::setPosition(SongToastPosition position) {
    post([this, position] {
        if (impl_->position == position)
            return;
        impl_->position = position;
        if (impl_->visible) {
            impl_->cardBackground.resetLayout();
            impl_->layoutAndPosition();
            impl_->render();
        }
    });
}

void SongToast::setInteractive(bool interactive) {
    post([this, interactive] {
        if (impl_->interactive == interactive)
            return;
        impl_->interactive = interactive;
        impl_->applyInteractiveStyle();
        if (!interactive) {
            const bool wasPaused = impl_->hovered || impl_->pressedButton >= 0;
            impl_->clearInteractionState();
            if (wasPaused && impl_->visible && !impl_->closing &&
                impl_->countdownResumeTickMs == 0)
                impl_->resumeCountdown(false);
            impl_->updateFrameTimer();
            if (impl_->visible && !impl_->entering && !impl_->closing)
                impl_->render();
        }
    });
}

void SongToast::setControlCallback(std::function<void(MediaControl, uint64_t)> cb) {
    cb = callbacks_->callback(std::move(cb));
    post([this, cb = std::move(cb)]() mutable { impl_->onControl = std::move(cb); });
}

void SongToast::showSong(const OverlayMediaInfo& info) {
    post([this, info] {
        impl_->media = info;
        impl_->showSong();
    });
}

void SongToast::setFollowMouseMonitor(bool follow) {
    post([this, follow] {
        if (impl_->followMouseMonitor == follow)
            return;
        impl_->followMouseMonitor = follow;
        impl_->targetMonitor = impl_->selectedMonitor();
        if (impl_->visible) {
            impl_->cardBackground.resetLayout();
            if (impl_->layoutAndPosition())
                impl_->render();
        }
    });
}

void SongToast::setCardTheme(const PopupCardTheme& theme) {
    post([this, theme] { impl_->setCardTheme(theme); });
}

void SongToast::setMedia(const OverlayMediaInfo& info) {
    post([this, info] { impl_->setMedia(info); });
}

void SongToast::hideImmediate() {
    post([this] { impl_->hideImmediate(); });
}

void SongToast::resetRenderDevice() {
    post([this] { impl_->resetRenderDevice(); });
}

void SongToast::refreshTheme() {
    post([this] {
        if (impl_->hwnd)
            SendMessageW(impl_->hwnd, WM_THEMECHANGED, 0, 0);
    });
}
