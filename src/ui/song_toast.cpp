#include "song_toast.h"
#include "ui/font_sizes.h"

#include "util/com_release.h"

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

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {
constexpr wchar_t kWndClassName[] = L"QQMusicLyricSongToast";
constexpr UINT_PTR kEnterTimer = 1;
constexpr UINT_PTR kAutoHideTimer = 2;
constexpr UINT_PTR kCloseTimer = 3;
constexpr UINT_PTR kScrollTimer = 4;
constexpr UINT_PTR kContentTimer = 5;
constexpr UINT_PTR kDeviceIdleTimer = 6;
constexpr UINT_PTR kCardTimer = 7;
constexpr UINT kDeviceIdleMs = 5000;
constexpr UINT kContentAnimationMs = 160;
constexpr UINT kEnterAnimationMs = 240;
constexpr UINT kCloseAnimationMs = 180;
// 超长文字滚动：与媒体卡片一致约 30fps 重绘，位移由计时器步进
constexpr UINT kScrollTimerMs = 32;
constexpr float kScrollSpeedDip = 24.0f;

constexpr float kToastHeightDip = 64.0f;
constexpr float kToastMinWidthDip = 248.0f;
constexpr float kToastMaxWidthDip = 320.0f;
constexpr float kToastRadiusDip = 10.0f;
constexpr float kShadowPaddingDip = 12.0f;
constexpr float kCoverSizeDip = 36.0f;
constexpr float kCoverRadiusDip = 8.0f;
constexpr float kCoverLeftDip = 10.0f;
constexpr float kCoverTopDip = 14.0f;
constexpr float kTextLeftDip = 58.0f;
constexpr float kTextRightPaddingDip = 12.0f;
constexpr float kTextEdgeFadeDip = 8.0f;
constexpr float kTextGapDip = 2.0f;
// 封面右下角的来源应用角标：跨出封面边缘 2px，固定显示不提供开关
constexpr float kBadgeSizeDip = 12.0f;
constexpr float kBadgeOverhangDip = 2.0f;
// 滚动文本首尾相接时两份文字之间的间隔
constexpr float kTextScrollPaddingDip = 24.0f;
constexpr float kBottomMarginDip = 20.0f;
constexpr float kEnterTravelDip = 12.0f;
constexpr float kExitTravelDip = 6.0f;

PopupCardTheme defaultToastCardTheme() {
    PopupCardTheme theme;
    theme.enabled = true;
    theme.mode = MediaPopupBackground::Solid;
    return theme;
}

} // namespace

struct SongToast::Impl {
    HINSTANCE inst = nullptr;
    HWND hwnd = nullptr;
    UINT dpi = 96;

    bool enabled = false;
    int durationSec = 4;
    bool placementTop = false; // true 中上，false 中下
    bool followMouseMonitor = false;
    HMONITOR targetMonitor = nullptr;
    bool positioning = false;
    bool visible = false;
    bool entering = false;
    bool closing = false;
    ULONGLONG closeStartMs = 0;
    float closeTravelPx = 0.0f;
    bool themeDirty = true;
    bool themeRefreshPending = false;
    bool materialNeedsApply = true;
    bool coverDirty = true;
    bool sourceIconDirty = true;
    bool textDirty = true;
    bool scrollTimerRunning = false;
    bool cardTimerRunning = false;
    int cardTimerIntervalMs = 0;
    bool clientAnimations = true;

    OverlayMediaInfo media;
    int cardScreenX = 0;
    int cardScreenY = 0;
    int cardWidthPx = 0;
    int cardHeightPx = 0;
    float toastWidthDip = kToastMinWidthDip;
    ULONGLONG contentStartMs = 0;
    ULONGLONG scrollReadyMs = 0;
    ULONGLONG deviceReleaseAt = 0;

    CompositionRenderer renderer;
    uint64_t deviceGeneration = 0;
    PopupCardTheme cardTheme = defaultToastCardTheme();
    card_ui::CardBackground cardBackground;
    ID2D1SolidColorBrush* brushBackground = nullptr;
    ID2D1SolidColorBrush* brushText = nullptr;
    ID2D1SolidColorBrush* brushSecondary = nullptr;
    ID2D1SolidColorBrush* brushControl = nullptr;
    ID2D1Layer* contentLayer = nullptr;
    ID2D1LinearGradientBrush* brushTextEdgeFade = nullptr;
    ID2D1Layer* textEdgeFadeLayer = nullptr;

    IDWriteTextFormat* fmtTitle = nullptr;
    IDWriteTextFormat* fmtArtist = nullptr;
    uint64_t fontRevision = 0;
    IDWriteTextLayout* titleLayout = nullptr;
    IDWriteTextLayout* artistLayout = nullptr;
    float titleWidth = 0.0f;
    float titleHeight = 0.0f;
    float artistWidth = 0.0f;
    float artistHeight = 0.0f;
    float titleScrollOffset = 0.0f;
    float artistScrollOffset = 0.0f;
    ULONGLONG scrollTickMs = 0;
    ID2D1Bitmap* coverBmp = nullptr;
    ID2D1Bitmap* sourceIconBmp = nullptr;
    ID2D1RoundedRectangleGeometry* coverClip = nullptr;
    ID2D1Layer* coverLayer = nullptr;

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
        KillTimer(hwnd, kScrollTimer);
        KillTimer(hwnd, kContentTimer);
        KillTimer(hwnd, kDeviceIdleTimer);
        KillTimer(hwnd, kCardTimer);
        deviceReleaseAt = 0;
        contentStartMs = 0;
        closeStartMs = 0;
        closeTravelPx = 0.0f;
        themeRefreshPending = false;
        scrollTimerRunning = false;
        cardTimerRunning = false;
        cardTimerIntervalMs = 0;
        entering = false;
        closing = false;
    }

    void refreshClientAnimations() {
        BOOL animations = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0);
        clientAnimations = animations != FALSE;
        if (!clientAnimations) {
            titleScrollOffset = 0.0f;
            artistScrollOffset = 0.0f;
            scrollTickMs = 0;
        }
    }

    float textAreaWidth() const {
        return std::max(1.0f, toastWidthDip - kTextLeftDip - kTextRightPaddingDip);
    }

    void updateScrollTimer() {
        const float areaWidth = textAreaWidth();
        const bool overflow = titleWidth > areaWidth || artistWidth > areaWidth;
        const bool shouldRun = visible && !entering && !closing && enabled &&
                               clientAnimations && overflow;
        if (shouldRun) {
            if (!scrollTimerRunning) {
                scrollTickMs = GetTickCount64();
                SetTimer(hwnd, kScrollTimer, kScrollTimerMs, nullptr);
                scrollTimerRunning = true;
            }
            return;
        }
        if (scrollTimerRunning) {
            KillTimer(hwnd, kScrollTimer);
            scrollTimerRunning = false;
        }
        if (!overflow || !clientAnimations) {
            titleScrollOffset = 0.0f;
            artistScrollOffset = 0.0f;
        }
    }

    void advanceTextScroll() {
        const ULONGLONG now = GetTickCount64();
        if (now < scrollReadyMs) {
            scrollTickMs = now;
            return;
        }
        if (scrollTickMs == 0) {
            scrollTickMs = now;
            return;
        }
        const float dt = static_cast<float>(now - scrollTickMs) / 1000.0f;
        scrollTickMs = now;
        if (!clientAnimations)
            return;

        const float areaWidth = textAreaWidth();
        auto marquee = [&](float textWidth, float& offset) {
            if (textWidth <= areaWidth) {
                offset = 0.0f;
                return;
            }
            const float loopWidth = textWidth + kTextScrollPaddingDip * 2.0f;
            offset = std::fmod(offset + kScrollSpeedDip * std::max(dt, 0.0f), loopWidth);
            if (offset < 0.0f)
                offset += loopWidth;
        };
        marquee(titleWidth, titleScrollOffset);
        marquee(artistWidth, artistScrollOffset);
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
        releaseCom(brushBackground);
        releaseCom(brushText);
        releaseCom(brushSecondary);
        releaseCom(brushControl);
        releaseCom(contentLayer);
        releaseCom(brushTextEdgeFade);
        releaseCom(textEdgeFadeLayer);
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
        if (!brushBackground || !brushText || !brushSecondary || !brushControl)
            return;
        const auto& p = fluent::palette(fluent::ThemeTarget::Window);
        brushBackground->SetColor(p.cardFillSolid);
        brushText->SetColor(p.text);
        brushSecondary->SetColor(p.textSecondary);
        brushControl->SetColor(p.controlFill);
    }

    void applyCardTextColors() {
        const auto& p = fluent::palette(fluent::ThemeTarget::Window);
        D2D1_COLOR_F text = p.text;
        D2D1_COLOR_F secondary = p.textSecondary;
        const bool dark = fluent::isDarkMode(fluent::ThemeTarget::Window);
        if (cardTheme.autoTextContrast && cardBackground.hasTextContrastLuminance()) {
            const bool useBlack = card_style::usesBlackText(cardBackground.textLuminance(dark));
            text = useBlack ? D2D1::ColorF(D2D1::ColorF::Black) : D2D1::ColorF(D2D1::ColorF::White);
            secondary = useBlack ? D2D1::ColorF(D2D1::ColorF::Black, 0.70f)
                                 : D2D1::ColorF(D2D1::ColorF::White, 0.72f);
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
            FAILED(rt->CreateSolidColorBrush(p.text, &brushText)) ||
            FAILED(rt->CreateSolidColorBrush(p.textSecondary, &brushSecondary)) ||
            FAILED(rt->CreateSolidColorBrush(p.controlFill, &brushControl)) ||
            FAILED(rt->CreateLayer(&contentLayer))) {
            releaseDrawingResources();
            return false;
        }

        auto* factory = renderer.d2d();
        if (!factory ||
            FAILED(factory->CreateRoundedRectangleGeometry(
                D2D1::RoundedRect(D2D1::RectF(0.0f, 0.0f, kCoverSizeDip, kCoverSizeDip),
                                  kCoverRadiusDip, kCoverRadiusDip),
                &coverClip)) ||
            FAILED(rt->CreateLayer(&coverLayer))) {
            releaseDrawingResources();
            return false;
        }

        // 歌曲信息滚动时，左右各 8 DIP 逐渐淡出；使用图层透明度遮罩，
        // 不会把动态背景覆盖成固定颜色。短文本不滚动时不启用该遮罩。
        const float textAreaWidth =
            std::max(1.0f, toastWidthDip - kTextLeftDip - kTextRightPaddingDip);
        const float fadeStop = std::min(0.5f, kTextEdgeFadeDip / textAreaWidth);
        const D2D1_GRADIENT_STOP fadeStops[] = {
            {0.0f, D2D1::ColorF(D2D1::ColorF::White, 0.0f)},
            {fadeStop, D2D1::ColorF(D2D1::ColorF::White, 1.0f)},
            {1.0f - fadeStop, D2D1::ColorF(D2D1::ColorF::White, 1.0f)},
            {1.0f, D2D1::ColorF(D2D1::ColorF::White, 0.0f)},
        };
        ID2D1GradientStopCollection* fadeCollection = nullptr;
        if (SUCCEEDED(rt->CreateGradientStopCollection(fadeStops, _countof(fadeStops),
                                                        &fadeCollection)) &&
            fadeCollection) {
            const auto gradient = D2D1::LinearGradientBrushProperties(
                D2D1::Point2F(kTextLeftDip, 0.0f),
                D2D1::Point2F(toastWidthDip - kTextRightPaddingDip, 0.0f));
            if (FAILED(rt->CreateLinearGradientBrush(gradient, fadeCollection,
                                                     &brushTextEdgeFade)) ||
                FAILED(rt->CreateLayer(&textEdgeFadeLayer))) {
                releaseCom(brushTextEdgeFade);
                releaseCom(textEdgeFadeLayer);
            }
            fadeCollection->Release();
        }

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
        titleScrollOffset = 0.0f;
        artistScrollOffset = 0.0f;
        scrollTickMs = 0;
        scrollReadyMs = GetTickCount64() + 650;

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
        build(media.artist, fmtArtist, &artistLayout, artistWidth, artistHeight);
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
            const float nextWidth = std::clamp(
                kTextLeftDip + std::max(titleWidth, artistWidth) + kTextRightPaddingDip,
                kToastMinWidthDip, kToastMaxWidthDip);
            if (nextWidth != toastWidthDip) {
                toastWidthDip = nextWidth;
                themeDirty = true;
            }
        }
        const float s = scale();
        const int widthPx = static_cast<int>(std::lround((toastWidthDip + kShadowPaddingDip * 2.0f) * s));
        const int heightPx = static_cast<int>(std::lround((kToastHeightDip + kShadowPaddingDip * 2.0f) * s));
        const int margin = static_cast<int>(std::lround((kBottomMarginDip - kShadowPaddingDip) * s));

        const RECT work = info.rcWork;
        const int workWidth = static_cast<int>(work.right - work.left);
        const int x = static_cast<int>(work.left) + (workWidth - widthPx) / 2;
        const int y = placementTop ? static_cast<int>(work.top) + margin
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

    // 超出区域时首尾相接滚动；未超出时静止显示
    void drawScrollingText(ID2D1DeviceContext* rt, IDWriteTextLayout* layout,
                           float textWidth, float textHeight, const D2D1_RECT_F& rect,
                           float offset, ID2D1Brush* brush) {
        if (!rt || !layout || !brush)
            return;
        const float areaWidth = std::max(0.0f, rect.right - rect.left);
        const float y = std::round(rect.top * scale()) / scale();
        const bool scrolling = textWidth > areaWidth;
        const float loopWidth = textWidth + kTextScrollPaddingDip * 2.0f;
        const float bases[2] = {rect.left - offset, rect.left - offset + loopWidth};
        const int count = scrolling ? 2 : 1;

        const bool useEdgeFade = scrolling && brushTextEdgeFade && textEdgeFadeLayer;
        if (useEdgeFade) {
            rt->PushLayer(
                D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr,
                                        D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                        D2D1::Matrix3x2F::Identity(), 1.0f, brushTextEdgeFade),
                textEdgeFadeLayer);
        }
        rt->PushAxisAlignedClip(rect, D2D1_ANTIALIAS_MODE_ALIASED);
        for (int i = 0; i < count; ++i) {
            const float x = std::round((scrolling ? bases[i] : rect.left) * scale()) / scale();
            rt->DrawTextLayout(D2D1::Point2F(x, y), layout, brush);
        }
        rt->PopAxisAlignedClip();
        if (useEdgeFade)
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
        updateScrollTimer();

        cardBackground.draw(rt, w, h, radius, brushBackground);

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
            const bool lightToast = !fluent::isDarkMode(fluent::ThemeTarget::Window);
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
                media_control::drawMusicNote(rt, center, side * 0.44f, brushSecondary);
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

        // 标题 + 艺术家：整体垂直居中；无艺术家时标题单独居中
        const float textRight = std::max(kTextLeftDip + 1.0f, w - kTextRightPaddingDip);
        float titleTop = 0.0f;
        float artistTop = 0.0f;
        if (artistHeight > 0.0f && titleHeight > 0.0f) {
            const float total = titleHeight + kTextGapDip + artistHeight;
            titleTop = std::max(0.0f, (h - total) * 0.5f);
            artistTop = titleTop + titleHeight + kTextGapDip;
        } else if (titleHeight > 0.0f) {
            titleTop = std::max(0.0f, (h - titleHeight) * 0.5f);
        } else if (artistHeight > 0.0f) {
            artistTop = std::max(0.0f, (h - artistHeight) * 0.5f);
        }
        if (titleLayout) {
            drawScrollingText(rt, titleLayout, titleWidth, titleHeight,
                              D2D1::RectF(kTextLeftDip, titleTop, textRight,
                                          titleTop + titleHeight),
                              titleScrollOffset, brushText);
        }
        if (artistLayout) {
            drawScrollingText(rt, artistLayout, artistWidth, artistHeight,
                              D2D1::RectF(kTextLeftDip, artistTop, textRight,
                                          artistTop + artistHeight),
                              artistScrollOffset, brushSecondary);
        }

        if (animateContent)
            rt->PopLayer();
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
        if (visible) {
            const bool wasClosing = closing;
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
                    resumeOffsetY = closeTravelPx * progress;
                    resumeOpacity = 1.0f - progress;
                    resumeDurationMs =
                        std::max(1u, static_cast<UINT>(std::lround(kEnterAnimationMs * t)));
                    entering = true;
                }
                closeTravelPx = 0.0f;
            }
            KillTimer(hwnd, kAutoHideTimer);
            if (clientAnimations && !entering) {
                contentStartMs = GetTickCount64();
                SetTimer(hwnd, kContentTimer, USER_TIMER_MINIMUM, nullptr);
            }
            const bool rendered = render();
            if (!rendered) {
                if (wasClosing) {
                    hideImmediate();
                } else {
                    SetTimer(hwnd, kAutoHideTimer,
                             static_cast<UINT>(std::clamp(durationSec, 1, 10)) * 1000, nullptr);
                }
                return;
            }
            if (wasClosing) {
                if (entering &&
                    renderer.animateRoot(0.0f, 0.0f, resumeOffsetY, 0.0f, resumeOpacity, 1.0f,
                                         static_cast<float>(resumeDurationMs) / 1000.0f) &&
                    renderer.commit()) {
                    SetTimer(hwnd, kEnterTimer, resumeDurationMs, nullptr);
                } else {
                    entering = false;
                    renderer.resetRoot();
                    renderer.commit();
                    updateScrollTimer();
                }
            }
            SetTimer(hwnd, kAutoHideTimer,
                     static_cast<UINT>(std::clamp(durationSec, 1, 10)) * 1000, nullptr);
            updateCardTimer();
            return;
        }
        killTimers();
        cardBackground.resetLayout();
        entering = clientAnimations;
        if (!layoutAndPosition() || !render()) {
            entering = false;
            return;
        }

        // 窗口保持固定位置，只让 DirectComposition 根视觉滑入 + 淡入；
        // 中上时从上方滑入，与中下方向相反。
        renderer.resetRoot();
        const float travel = (placementTop ? -kEnterTravelDip : kEnterTravelDip) * scale();
        if (clientAnimations && !renderer.animateRoot(0.0f, 0.0f, travel, 0.0f, 0.0f, 1.0f,
                                  static_cast<float>(kEnterAnimationMs) / 1000.0f)) {
            entering = false;
            renderer.resetRoot();
        }
        renderer.commit();
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        visible = true;
        if (entering)
            SetTimer(hwnd, kEnterTimer, kEnterAnimationMs, nullptr);
        else
            updateScrollTimer();
        updateCardTimer();
        SetTimer(hwnd, kAutoHideTimer,
                 static_cast<UINT>(std::clamp(durationSec, 1, 10)) * 1000, nullptr);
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
        KillTimer(hwnd, kScrollTimer);
        scrollTimerRunning = false;
        entering = false;
        closing = true;
        // 原地轻微偏移 + 淡出；中上时向上收起，方向与入场一致。
        const float travel = (placementTop ? -kExitTravelDip : kExitTravelDip) * scale();
        if (!renderer.animateRoot(0.0f, 0.0f, 0.0f, travel, 1.0f, 0.0f,
                                  static_cast<float>(kCloseAnimationMs) / 1000.0f) ||
            !renderer.commit() ||
            !SetTimer(hwnd, kCloseTimer, kCloseAnimationMs, nullptr)) {
            hideImmediate();
            return;
        }
        closeStartMs = GetTickCount64();
        closeTravelPx = travel;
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
        killTimers();
        releaseDrawingResources();
        if (!render()) {
            hideImmediate();
            return;
        }
        renderer.resetRoot();
        renderer.commit();
        updateScrollTimer();
        updateCardTimer();
        SetTimer(hwnd, kAutoHideTimer,
                 static_cast<UINT>(std::clamp(durationSec, 1, 10)) * 1000, nullptr);
    }

    void setMedia(const OverlayMediaInfo& info) {
        if (info.title.empty()) {
            media = info;
            hideImmediate();
            return;
        }
        const bool textChanged = info.title != media.title || info.artist != media.artist;
        const bool coverChanged = info.thumbnail != media.thumbnail;
        const bool sourceChanged = info.sourceAppUserModelId != media.sourceAppUserModelId;
        media = info;
        syncThemeWithMedia();
        if (coverChanged)
            coverDirty = true;
        if (sourceChanged)
            sourceIconDirty = true;
        if (textChanged)
            textDirty = true;
        if (!visible || entering || closing)
            return;
        render();
    }

    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
        case WM_CREATE:
            return 0;
        case WM_NCHITTEST:
            return HTTRANSPARENT; // 固定鼠标穿透
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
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
                // 不能依赖文字溢出才会启动的滚动定时器刷新迟到封面或主题色。
                if (visible && !closing &&
                    (coverDirty || sourceIconDirty || textDirty || themeRefreshPending))
                    render();
                else
                    updateScrollTimer();
                updateCardTimer();
            } else if (wp == kCardTimer) {
                if (visible && !entering && !closing) {
                    render();
                } else {
                    updateCardTimer();
                }
            } else if (wp == kAutoHideTimer) {
                KillTimer(hwnd, kAutoHideTimer);
                hideAnimated();
            } else if (wp == kCloseTimer) {
                KillTimer(hwnd, kCloseTimer);
                if (closing)
                    hideImmediate();
            } else if (wp == kScrollTimer) {
                if (entering || closing || !visible)
                    return 0;
                advanceTextScroll();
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
            releaseAll();
            hwnd = nullptr;
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
};

SongToast::SongToast() : thread_(std::make_unique<UiThread>(L"song-toast")) {
    thread_->invoke([this] {
        impl_ = std::make_unique<Impl>();
        runtime_log::writef(L"[ui][thread] role=song-toast thread=%lu", GetCurrentThreadId());
    });
}

SongToast::~SongToast() {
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

        const DWORD exStyle = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED |
                              WS_EX_TRANSPARENT | WS_EX_NOREDIRECTIONBITMAP;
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

void SongToast::setPlacementTop(bool top) {
    post([this, top] {
        if (impl_->placementTop == top)
            return;
        impl_->placementTop = top;
        if (impl_->visible) {
            impl_->cardBackground.resetLayout();
            impl_->layoutAndPosition();
            impl_->render();
        }
    });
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
