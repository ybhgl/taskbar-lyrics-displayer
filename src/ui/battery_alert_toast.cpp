#include "battery_alert_toast.h"
#include "ui/font_sizes.h"

#include "graphics/composition_renderer.h"
#include "graphics/pixel_luminance.h"
#include "logging/runtime_logger.h"
#include "model/battery_alert.h"
#include "ui/fluent_theme.h"
#include "util/com_release.h"

#include <d2d1effects.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <objbase.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <vector>

namespace {
using graphics::backdropLuminance;

constexpr wchar_t kWndClassName[] = L"QQMusicLyricBatteryAlertToast";
constexpr UINT_PTR kEnterTimer = 1;
constexpr UINT_PTR kAutoHideTimer = 2;
constexpr UINT_PTR kCloseTimer = 3;
constexpr UINT_PTR kContentTimer = 4;
constexpr UINT_PTR kDeviceIdleTimer = 5;
constexpr UINT kDeviceIdleMs = 5000;
constexpr UINT kContentAnimationMs = 160;
constexpr UINT kEnterAnimationMs = 240;
constexpr UINT kCloseAnimationMs = 180;

constexpr float kToastHeightDip = 64.0f;
constexpr float kToastMinWidthDip = 248.0f;
constexpr float kToastMaxWidthDip = 320.0f;
constexpr float kToastRadiusDip = 12.0f;
constexpr float kShadowPaddingDip = 8.0f;
// 左侧圆形电量指示器：外圈进度环 + 中心设备类型图标。
constexpr float kIndicatorSizeDip = 36.0f;
constexpr float kIndicatorLeftDip = 10.0f;
constexpr float kIndicatorTopDip = 14.0f;
constexpr float kRingRadiusDip = 14.5f;
constexpr float kRingStrokeDip = 3.0f;
constexpr float kTextLeftDip = 58.0f;
constexpr float kTextRightPaddingDip = 12.0f;
constexpr float kTextGapDip = 2.0f;
constexpr float kBottomMarginDip = 20.0f;
constexpr float kEnterTravelDip = 12.0f;
constexpr float kExitTravelDip = 6.0f;
constexpr float kPi = 3.14159265358979323846f;

// d2d1effects.h 只声明这个 GUID；与 media_popup.cpp / song_toast.cpp 相同，这里保留内部定义。
constexpr CLSID kGaussianBlurClsid = {
    0x1feb6d69, 0x2fe6, 0x4ac9, {0x8c, 0x58, 0x1d, 0x7f, 0x93, 0xe7, 0xa6, 0xa5}};

enum class DeviceIconKind { Computer, Mouse, Keyboard, Headset, Controller, Audio, Other };

DeviceIconKind iconKindFor(const BatteryAlertToastInfo& info) {
    if (info.system)
        return DeviceIconKind::Computer;
    if (info.deviceType == L"mouse")
        return DeviceIconKind::Mouse;
    if (info.deviceType == L"keyboard")
        return DeviceIconKind::Keyboard;
    if (info.deviceType == L"headset")
        return DeviceIconKind::Headset;
    if (info.deviceType == L"controller")
        return DeviceIconKind::Controller;
    if (info.deviceType == L"audio")
        return DeviceIconKind::Audio;
    return DeviceIconKind::Other;
}

D2D1_COLOR_F levelColor(int percent) {
    switch (battery_alert::levelForPercent(percent)) {
    case battery_alert::AlertLevel::Normal:
        return D2D1::ColorF(0.18f, 0.72f, 0.36f); // 绿
    case battery_alert::AlertLevel::Warning:
        return D2D1::ColorF(0.95f, 0.68f, 0.15f); // 黄
    case battery_alert::AlertLevel::Critical:
    default:
        return D2D1::ColorF(0.88f, 0.26f, 0.24f); // 红
    }
}

// 设备类型图标：使用基础图元绘制，不依赖系统图标字体或外部位图。
void drawDeviceIcon(ID2D1DeviceContext* rt, DeviceIconKind kind, float cx, float cy,
                    ID2D1Brush* brush) {
    if (!rt || !brush)
        return;
    switch (kind) {
    case DeviceIconKind::Mouse:
        rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - 5.0f, cy - 7.5f, cx + 5.0f, cy + 7.5f), 5.0f, 5.0f),
            brush, 1.6f);
        rt->DrawLine(D2D1::Point2F(cx, cy - 7.5f), D2D1::Point2F(cx, cy - 1.5f), brush, 1.4f);
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - 0.9f, cy - 4.6f, cx + 0.9f, cy - 1.8f), 0.9f, 0.9f),
            brush);
        break;
    case DeviceIconKind::Keyboard:
        rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - 8.0f, cy - 5.0f, cx + 8.0f, cy + 5.0f), 2.0f, 2.0f),
            brush, 1.5f);
        for (int row = 0; row < 2; ++row) {
            for (int col = 0; col < 4; ++col) {
                const float x = cx - 5.2f + static_cast<float>(col) * 3.4f;
                const float y = cy - 2.4f + static_cast<float>(row) * 2.8f;
                rt->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(x, y, x + 1.8f, y + 1.6f), 0.4f, 0.4f), brush);
            }
        }
        break;
    case DeviceIconKind::Headset:
        rt->DrawLine(D2D1::Point2F(cx - 5.5f, cy - 2.0f), D2D1::Point2F(cx - 5.5f, cy - 5.5f),
                     brush, 1.6f);
        rt->DrawLine(D2D1::Point2F(cx - 5.5f, cy - 5.5f), D2D1::Point2F(cx + 5.5f, cy - 5.5f),
                     brush, 1.6f);
        rt->DrawLine(D2D1::Point2F(cx + 5.5f, cy - 5.5f), D2D1::Point2F(cx + 5.5f, cy - 2.0f),
                     brush, 1.6f);
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - 7.4f, cy - 2.0f, cx - 3.8f, cy + 5.6f), 1.6f, 1.6f),
            brush);
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx + 3.8f, cy - 2.0f, cx + 7.4f, cy + 5.6f), 1.6f, 1.6f),
            brush);
        break;
    case DeviceIconKind::Controller:
        rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - 8.0f, cy - 4.5f, cx + 8.0f, cy + 5.0f), 4.0f, 4.0f),
            brush, 1.5f);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 4.0f, cy + 0.2f), 1.5f, 1.5f), brush);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 4.0f, cy + 0.2f), 1.5f, 1.5f), brush);
        break;
    case DeviceIconKind::Audio:
        rt->DrawLine(D2D1::Point2F(cx - 2.0f, cy + 4.0f), D2D1::Point2F(cx - 2.0f, cy - 5.0f),
                     brush, 1.5f);
        rt->DrawLine(D2D1::Point2F(cx + 4.0f, cy + 2.5f), D2D1::Point2F(cx + 4.0f, cy - 6.0f),
                     brush, 1.5f);
        rt->DrawLine(D2D1::Point2F(cx - 2.0f, cy - 5.0f), D2D1::Point2F(cx + 4.0f, cy - 6.0f),
                     brush, 1.5f);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 3.6f, cy + 4.2f), 2.2f, 1.8f), brush);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 2.6f, cy + 2.8f), 2.2f, 1.8f), brush);
        break;
    case DeviceIconKind::Computer:
    case DeviceIconKind::Other:
    default:
        // 电池轮廓 + 端子 + 内部电量块。
        rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - 8.5f, cy - 5.2f, cx + 5.8f, cy + 5.2f), 2.0f, 2.0f),
            brush, 1.5f);
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - 5.8f, cy - 2.5f, cx + 0.2f, cy + 2.5f), 1.0f, 1.0f),
            brush);
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx + 6.6f, cy - 2.0f, cx + 8.6f, cy + 2.0f), 0.8f, 0.8f),
            brush);
        break;
    }
}

} // namespace

struct BatteryAlertToast::Impl {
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
    bool backdropDirty = true;
    bool textDirty = true;
    bool clientAnimations = true;

    BatteryAlertToastInfo info;
    std::deque<BatteryAlertToastInfo> queue;
    int cardScreenX = 0;
    int cardScreenY = 0;
    int cardWidthPx = 0;
    int cardHeightPx = 0;
    float toastWidthDip = kToastMinWidthDip;
    ULONGLONG contentStartMs = 0;
    ULONGLONG deviceReleaseAt = 0;

    CompositionRenderer renderer;
    uint64_t deviceGeneration = 0;
    ID2D1SolidColorBrush* brushBackground = nullptr;
    ID2D1SolidColorBrush* brushStroke = nullptr;
    ID2D1SolidColorBrush* brushText = nullptr;
    ID2D1SolidColorBrush* brushSecondary = nullptr;
    ID2D1SolidColorBrush* brushControl = nullptr;
    ID2D1SolidColorBrush* brushShadow = nullptr;
    ID2D1SolidColorBrush* brushIndicatorBg = nullptr;
    ID2D1SolidColorBrush* brushIndicatorTrack = nullptr;
    ID2D1SolidColorBrush* brushIndicator = nullptr;
    ID2D1Layer* contentLayer = nullptr;

    IDWriteTextFormat* fmtTitle = nullptr;
    IDWriteTextFormat* fmtSubtitle = nullptr;
    uint64_t fontRevision = 0;
    IDWriteTextLayout* titleLayout = nullptr;
    IDWriteTextLayout* subtitleLayout = nullptr;
    float titleWidth = 0.0f;
    float titleHeight = 0.0f;
    float subtitleWidth = 0.0f;
    float subtitleHeight = 0.0f;
    ID2D1Bitmap* backdropBmp = nullptr;
    ID2D1Effect* backdropBlur = nullptr;
    float lastBackdropLuminance = 0.0f;
    bool hasBackdropLuminance = false;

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
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            return DefWindowProcW(h, msg, wp, lp);
        }
        if (self)
            return self->handle(msg, wp, lp);
        return DefWindowProcW(h, msg, wp, lp);
    }

    float scale() const { return static_cast<float>(dpi) / 96.0f; }

    void killTimers() {
        if (!hwnd)
            return;
        KillTimer(hwnd, kEnterTimer);
        KillTimer(hwnd, kAutoHideTimer);
        KillTimer(hwnd, kCloseTimer);
        KillTimer(hwnd, kContentTimer);
        KillTimer(hwnd, kDeviceIdleTimer);
        deviceReleaseAt = 0;
        contentStartMs = 0;
        closeStartMs = 0;
        closeTravelPx = 0.0f;
        themeRefreshPending = false;
        entering = false;
        closing = false;
    }

    void refreshClientAnimations() {
        BOOL animations = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0);
        clientAnimations = animations != FALSE;
    }

    bool createTextFormats() {
        const auto revision = fluent::uiFontRevision();
        if (fmtTitle && fmtSubtitle && fontRevision == revision)
            return true;
        releaseVisualResources();
        releaseCom(fmtTitle);
        releaseCom(fmtSubtitle);
        themeDirty = true;
        auto* dw = renderer.dwrite();
        if (!dw)
            return false;
        auto create = [&](float size, DWRITE_FONT_WEIGHT weight, IDWriteTextFormat** out) {
            if (FAILED(fluent::createUiTextFormat(dw, size, weight, out)) || !*out)
                return false;
            (*out)->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            (*out)->SetTrimming(&trimming, nullptr);
            fluent::applyUiFontFallback(*out);
            return true;
        };
        if (!create(fluent::font_sizes::batteryAlert::title, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                    &fmtTitle) ||
            !create(fluent::font_sizes::batteryAlert::subtitle, DWRITE_FONT_WEIGHT_NORMAL,
                    &fmtSubtitle))
            return false;
        fontRevision = revision;
        return true;
    }

    void releaseVisualResources() {
        releaseCom(backdropBmp);
        releaseCom(backdropBlur);
        backdropDirty = true;
        lastBackdropLuminance = 0.0f;
        hasBackdropLuminance = false;
        releaseCom(brushBackground);
        releaseCom(brushStroke);
        releaseCom(brushText);
        releaseCom(brushSecondary);
        releaseCom(brushControl);
        releaseCom(brushShadow);
        releaseCom(brushIndicatorBg);
        releaseCom(brushIndicatorTrack);
        releaseCom(brushIndicator);
        releaseCom(contentLayer);
        releaseCom(titleLayout);
        releaseCom(subtitleLayout);
        titleWidth = 0.0f;
        titleHeight = 0.0f;
        subtitleWidth = 0.0f;
        subtitleHeight = 0.0f;
        textDirty = true;
    }

    void releaseDeviceResources() {
        releaseVisualResources();
        themeDirty = true;
        backdropDirty = true;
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
        releaseCom(fmtSubtitle);
    }

    void applyWindowMaterial() {
        if (!hwnd)
            return;
        BOOL disableTransitions = TRUE;
        DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &disableTransitions,
                              sizeof(disableTransitions));
    }

    D2D1_COLOR_F cardFillColor() const {
        const auto& p = fluent::palette(fluent::ThemeTarget::Window);
        D2D1_COLOR_F cardFill = p.cardFill;
        cardFill.a = fluent::isDarkMode(fluent::ThemeTarget::Window) ? 0.10f : 0.16f;
        return cardFill;
    }

    void updateThemeBrushColors() {
        if (!brushBackground || !brushStroke || !brushText || !brushSecondary || !brushControl)
            return;
        const auto& p = fluent::palette(fluent::ThemeTarget::Window);
        const bool dark = fluent::isDarkMode(fluent::ThemeTarget::Window);
        brushBackground->SetColor(cardFillColor());
        brushStroke->SetColor(p.cardStroke);
        brushText->SetColor(p.text);
        brushSecondary->SetColor(p.textSecondary);
        brushControl->SetColor(p.controlFill);
        if (brushIndicatorBg)
            brushIndicatorBg->SetColor(dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f)
                                            : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.07f));
        if (brushIndicatorTrack)
            brushIndicatorTrack->SetColor(dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.24f)
                                               : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.16f));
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
        const bool dark = fluent::isDarkMode(fluent::ThemeTarget::Window);
        const D2D1_COLOR_F cardFill = cardFillColor();
        const D2D1_COLOR_F indicatorBgColor =
            dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.07f);
        const D2D1_COLOR_F indicatorTrackColor =
            dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.24f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.16f);
        if (FAILED(rt->CreateSolidColorBrush(cardFill, &brushBackground)) ||
            FAILED(rt->CreateSolidColorBrush(p.cardStroke, &brushStroke)) ||
            FAILED(rt->CreateSolidColorBrush(p.text, &brushText)) ||
            FAILED(rt->CreateSolidColorBrush(p.textSecondary, &brushSecondary)) ||
            FAILED(rt->CreateSolidColorBrush(p.controlFill, &brushControl)) ||
            FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Black, 0.0f),
                                             &brushShadow)) ||
            FAILED(rt->CreateSolidColorBrush(indicatorBgColor, &brushIndicatorBg)) ||
            FAILED(rt->CreateSolidColorBrush(indicatorTrackColor, &brushIndicatorTrack)) ||
            FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(0.88f, 0.26f, 0.24f), &brushIndicator)) ||
            FAILED(rt->CreateLayer(&contentLayer))) {
            releaseDrawingResources();
            return false;
        }
        themeDirty = false;
        return true;
    }

    // 文字颜色固定跟随背景明暗，不提供关闭选项。
    void applyBackdropTextContrast(float luminance) {
        auto applyTint = [&luminance](D2D1_COLOR_F tint) {
            const float alpha = std::clamp(tint.a, 0.0f, 1.0f);
            if (alpha <= 0.0f)
                return;
            const uint8_t tintPixel[] = {
                static_cast<uint8_t>(std::lround(std::clamp(tint.b, 0.0f, 1.0f) * 255.0f)),
                static_cast<uint8_t>(std::lround(std::clamp(tint.g, 0.0f, 1.0f) * 255.0f)),
                static_cast<uint8_t>(std::lround(std::clamp(tint.r, 0.0f, 1.0f) * 255.0f)), 255};
            const float baseRoot = std::sqrt(std::clamp(luminance, 0.0f, 1.0f));
            const float tintRoot =
                std::sqrt(std::clamp(backdropLuminance(tintPixel, 1, 1), 0.0f, 1.0f));
            const float blendedRoot = baseRoot * (1.0f - alpha) + tintRoot * alpha;
            luminance = blendedRoot * blendedRoot;
        };
        applyTint(cardFillColor());
        constexpr float kBlackTextLuminanceThreshold = 0.32f;
        const bool useBlack = luminance >= kBlackTextLuminanceThreshold;
        const D2D1_COLOR_F text =
            useBlack ? D2D1::ColorF(D2D1::ColorF::Black) : D2D1::ColorF(D2D1::ColorF::White);
        const D2D1_COLOR_F secondary =
            useBlack ? D2D1::ColorF(D2D1::ColorF::Black, 0.70f)
                     : D2D1::ColorF(D2D1::ColorF::White, 0.72f);
        if (brushText)
            brushText->SetColor(text);
        if (brushSecondary)
            brushSecondary->SetColor(secondary);
    }

    bool captureBackdrop() {
        if (!backdropDirty)
            return true;
        backdropDirty = false;
        releaseCom(backdropBlur);
        releaseCom(backdropBmp);
        if (!hwnd)
            return true;

        const int width = cardWidthPx;
        const int height = cardHeightPx;
        if (width <= 0 || height <= 0)
            return false;

        const bool restoreVisible = IsWindowVisible(hwnd) != FALSE;
        if (restoreVisible) {
            ShowWindow(hwnd, SW_HIDE);
            DwmFlush();
        }

        HDC screenDc = GetDC(nullptr);
        if (!screenDc) {
            if (restoreVisible)
                ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            return false;
        }

        BITMAPINFO bitmapInfo{};
        bitmapInfo.bmiHeader.biSize = sizeof(bitmapInfo.bmiHeader);
        bitmapInfo.bmiHeader.biWidth = width;
        bitmapInfo.bmiHeader.biHeight = -height;
        bitmapInfo.bmiHeader.biPlanes = 1;
        bitmapInfo.bmiHeader.biBitCount = 32;
        bitmapInfo.bmiHeader.biCompression = BI_RGB;

        void* pixels = nullptr;
        HBITMAP dib =
            CreateDIBSection(screenDc, &bitmapInfo, DIB_RGB_COLORS, &pixels, nullptr, 0);
        HDC memoryDc = dib ? CreateCompatibleDC(screenDc) : nullptr;
        HGDIOBJ oldBitmap = nullptr;
        bool copied = false;
        if (memoryDc && dib) {
            oldBitmap = SelectObject(memoryDc, dib);
            if (oldBitmap && oldBitmap != HGDI_ERROR)
                copied = BitBlt(memoryDc, 0, 0, width, height, screenDc, cardScreenX, cardScreenY,
                                SRCCOPY | CAPTUREBLT) != FALSE;
        }
        if (oldBitmap && oldBitmap != HGDI_ERROR)
            SelectObject(memoryDc, oldBitmap);
        if (memoryDc)
            DeleteDC(memoryDc);
        ReleaseDC(nullptr, screenDc);
        if (restoreVisible)
            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        if (!copied || !pixels) {
            if (dib)
                DeleteObject(dib);
            return false;
        }

        const int shadowPx =
            std::max(0, static_cast<int>(std::lround(kShadowPaddingDip * scale())));
        const int cardWidth = width - shadowPx * 2;
        const int cardHeight = height - shadowPx * 2;
        float sampledLuminance = 0.0f;
        if (cardWidth > 0 && cardHeight > 0) {
            const auto* cardPixels = static_cast<const uint8_t*>(pixels) +
                                     (static_cast<size_t>(shadowPx) * width + shadowPx) * 4;
            sampledLuminance = backdropLuminance(cardPixels, cardWidth, cardHeight, width);
        } else {
            sampledLuminance = backdropLuminance(pixels, width, height);
        }
        lastBackdropLuminance = sampledLuminance;
        hasBackdropLuminance = true;

        auto* rt = renderer.renderTarget();
        if (!rt) {
            DeleteObject(dib);
            return false;
        }
        const auto props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
            static_cast<float>(dpi), static_cast<float>(dpi));
        ID2D1Bitmap1* captured = nullptr;
        if (FAILED(rt->CreateBitmap(D2D1::SizeU(static_cast<UINT>(width), static_cast<UINT>(height)),
                                    pixels, static_cast<UINT>(width * 4), &props, &captured)) ||
            !captured) {
            DeleteObject(dib);
            return false;
        }
        DeleteObject(dib);
        backdropBmp = captured;
        applyBackdropTextContrast(sampledLuminance);

        ID2D1Effect* blur = nullptr;
        HRESULT hr = rt->CreateEffect(kGaussianBlurClsid, &blur);
        if (SUCCEEDED(hr))
            blur->SetInput(0, backdropBmp);
        if (SUCCEEDED(hr))
            hr = blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, 16.0f);
        if (SUCCEEDED(hr))
            hr = blur->SetValue(D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION,
                                D2D1_GAUSSIANBLUR_OPTIMIZATION_BALANCED);
        if (SUCCEEDED(hr))
            hr = blur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
        if (SUCCEEDED(hr))
            backdropBlur = blur;
        else
            releaseCom(blur);
        return true;
    }

    void buildTextLayouts() {
        if (!textDirty)
            return;
        textDirty = false;
        releaseCom(titleLayout);
        releaseCom(subtitleLayout);
        titleWidth = 0.0f;
        titleHeight = 0.0f;
        subtitleWidth = 0.0f;
        subtitleHeight = 0.0f;

        IDWriteFactory* dwrite = renderer.dwrite();
        if (!dwrite || !fmtTitle || !fmtSubtitle)
            return;

        auto build = [&](const std::wstring& text, IDWriteTextFormat* format,
                         IDWriteTextLayout** layout, float& width, float& height) {
            if (text.empty())
                return;
            if (FAILED(dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()),
                                                format, 100000.0f, 64.0f, layout)) ||
                !*layout)
                return;
            (*layout)->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            DWRITE_TEXT_METRICS metrics{};
            if (SUCCEEDED((*layout)->GetMetrics(&metrics))) {
                width = metrics.width;
                height = metrics.height;
            }
        };
        // 标题显示当前电量数字，例如「电量 20%」。
        const std::wstring title =
            L"电量 " + std::to_wstring(std::clamp(info.percent, 0, 100)) + L"%";
        build(title, fmtTitle, &titleLayout, titleWidth, titleHeight);
        build(info.subtitle, fmtSubtitle, &subtitleLayout, subtitleWidth, subtitleHeight);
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
        MONITORINFO monitorInfo{};
        monitorInfo.cbSize = sizeof(monitorInfo);
        if (!targetMonitor || !GetMonitorInfoW(targetMonitor, &monitorInfo))
            return false;
        dpi = GetDpiForWindow(hwnd);
        if (dpi == 0)
            return false;
        const UINT layoutDpi = dpi;
        buildTextLayouts();
        if (!visible) {
            const float nextWidth = std::clamp(
                kTextLeftDip + std::max(titleWidth, subtitleWidth) + kTextRightPaddingDip,
                kToastMinWidthDip, kToastMaxWidthDip);
            if (nextWidth != toastWidthDip) {
                toastWidthDip = nextWidth;
                themeDirty = true;
            }
        }
        const float s = scale();
        const int widthPx =
            static_cast<int>(std::lround((toastWidthDip + kShadowPaddingDip * 2.0f) * s));
        const int heightPx =
            static_cast<int>(std::lround((kToastHeightDip + kShadowPaddingDip * 2.0f) * s));
        const int margin =
            static_cast<int>(std::lround((kBottomMarginDip - kShadowPaddingDip) * s));
        const RECT work = monitorInfo.rcWork;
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

    void drawText(ID2D1DeviceContext* rt, const std::wstring& text, IDWriteTextFormat* format,
                  const D2D1_RECT_F& rect, ID2D1Brush* brush) {
        if (text.empty() || !format || !brush)
            return;
        rt->DrawTextW(text.c_str(), static_cast<UINT32>(text.size()), format, rect, brush,
                      D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    // 左侧圆形电量指示器：底圆 + 轨道环 + 按电量分档的进度弧 + 设备类型图标。
    void drawIndicator(ID2D1DeviceContext* rt, float cx, float cy) const {
        if (!rt)
            return;
        rt->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(cx, cy), kIndicatorSizeDip * 0.5f, kIndicatorSizeDip * 0.5f),
            brushIndicatorBg);
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), kRingRadiusDip, kRingRadiusDip),
                        brushIndicatorTrack, kRingStrokeDip);

        const float percent = static_cast<float>(std::clamp(info.percent, 0, 100));
        if (brushIndicator) {
            brushIndicator->SetColor(levelColor(info.percent));
            if (percent >= 99.5f) {
                rt->DrawEllipse(
                    D2D1::Ellipse(D2D1::Point2F(cx, cy), kRingRadiusDip, kRingRadiusDip),
                    brushIndicator, kRingStrokeDip);
            } else if (percent > 0.0f) {
                const float sweepDeg = 360.0f * percent / 100.0f;
                const float startDeg = -90.0f;
                const float endDeg = startDeg + sweepDeg;
                const float endRad = endDeg * kPi / 180.0f;
                ID2D1PathGeometry* arc = nullptr;
                ID2D1GeometrySink* sink = nullptr;
                auto* factory = renderer.d2d();
                if (factory && SUCCEEDED(factory->CreatePathGeometry(&arc)) && arc &&
                    SUCCEEDED(arc->Open(&sink)) && sink) {
                    sink->BeginFigure(D2D1::Point2F(cx, cy - kRingRadiusDip),
                                      D2D1_FIGURE_BEGIN_HOLLOW);
                    sink->AddArc(D2D1::ArcSegment(
                        D2D1::Point2F(cx + kRingRadiusDip * std::cos(endRad),
                                      cy + kRingRadiusDip * std::sin(endRad)),
                        D2D1::SizeF(kRingRadiusDip, kRingRadiusDip), sweepDeg * kPi / 180.0f,
                        D2D1_SWEEP_DIRECTION_CLOCKWISE,
                        sweepDeg > 180.0f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
                    sink->EndFigure(D2D1_FIGURE_END_OPEN);
                    sink->Close();
                    rt->DrawGeometry(arc, brushIndicator, kRingStrokeDip);
                }
                releaseCom(sink);
                releaseCom(arc);
            }
        }
        drawDeviceIcon(rt, iconKindFor(info), cx, cy, brushText);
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
        if (!renderer.bind(hwnd, pxW, pxH))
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
        renderer.setDpi(dpi);
        if (!createResources())
            return false;
        themeRefreshPending = false;
        captureBackdrop();
        if (hasBackdropLuminance)
            applyBackdropTextContrast(lastBackdropLuminance);
        buildTextLayouts();

        auto* rt = renderer.renderTarget();
        if (!rt)
            return false;
        const float w = toastWidthDip;
        const float h = kToastHeightDip;
        const float radius = kToastRadiusDip;

        ID2D1RoundedRectangleGeometry* capsule = nullptr;
        ID2D1Layer* capsuleLayer = nullptr;
        if (auto* factory = renderer.d2d()) {
            factory->CreateRoundedRectangleGeometry(
                D2D1::RoundedRect(D2D1::RectF(0.0f, 0.0f, w, h), radius, radius), &capsule);
        }
        if (capsule)
            rt->CreateLayer(&capsuleLayer);

        rt->BeginDraw();
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
        rt->SetTransform(D2D1::Matrix3x2F::Translation(kShadowPaddingDip, kShadowPaddingDip));
        for (int ring = 3; ring >= 1; --ring) {
            const float spread = static_cast<float>(ring) * 1.5f;
            brushShadow->SetColor(D2D1::ColorF(D2D1::ColorF::Black, 0.025f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(
                                         D2D1::RectF(-spread, 2.0f - spread, w + spread,
                                                     h + 2.0f + spread),
                                         radius + spread, radius + spread),
                                     brushShadow);
        }

        const bool clipped = capsule && capsuleLayer;
        if (clipped) {
            rt->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), capsule,
                                                 D2D1_ANTIALIAS_MODE_PER_PRIMITIVE),
                          capsuleLayer);
        }
        if (backdropBlur) {
            const D2D1_POINT_2F offset = D2D1::Point2F(0.0f, 0.0f);
            const D2D1_RECT_F source = D2D1::RectF(kShadowPaddingDip, kShadowPaddingDip,
                                                   kShadowPaddingDip + w, kShadowPaddingDip + h);
            rt->DrawImage(backdropBlur, &offset, &source, D2D1_INTERPOLATION_MODE_LINEAR,
                          D2D1_COMPOSITE_MODE_SOURCE_OVER);
        } else if (backdropBmp) {
            const D2D1_RECT_F source = D2D1::RectF(kShadowPaddingDip, kShadowPaddingDip,
                                                   kShadowPaddingDip + w, kShadowPaddingDip + h);
            rt->DrawBitmap(backdropBmp, D2D1::RectF(0.0f, 0.0f, w, h), 1.0f,
                           D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &source);
        }
        if (clipped)
            rt->PopLayer();

        const auto card = D2D1::RoundedRect(D2D1::RectF(0.0f, 0.0f, w, h), radius, radius);
        rt->FillRoundedRectangle(card, brushBackground);
        rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, w - 0.5f, h - 0.5f), radius, radius),
            brushStroke, 1.0f);

        const bool animateContent = contentStartMs != 0;
        if (animateContent) {
            const float progress = std::clamp(
                static_cast<float>(GetTickCount64() - contentStartMs) / kContentAnimationMs, 0.0f,
                1.0f);
            const float opacity = progress * progress * (3.0f - 2.0f * progress);
            rt->PushLayer(D2D1::LayerParameters1(
                              D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                              D2D1::Matrix3x2F::Identity(), opacity),
                          contentLayer);
        }

        drawIndicator(rt, kIndicatorLeftDip + kIndicatorSizeDip * 0.5f, h * 0.5f);

        // 标题 + 副标题：整体垂直居中；无副标题时标题单独居中。
        const float textRight = std::max(kTextLeftDip + 1.0f, w - kTextRightPaddingDip);
        float titleTop = 0.0f;
        float subtitleTop = 0.0f;
        if (subtitleHeight > 0.0f && titleHeight > 0.0f) {
            const float total = titleHeight + kTextGapDip + subtitleHeight;
            titleTop = std::max(0.0f, (h - total) * 0.5f);
            subtitleTop = titleTop + titleHeight + kTextGapDip;
        } else if (titleHeight > 0.0f) {
            titleTop = std::max(0.0f, (h - titleHeight) * 0.5f);
        } else if (subtitleHeight > 0.0f) {
            subtitleTop = std::max(0.0f, (h - subtitleHeight) * 0.5f);
        }
        if (titleLayout) {
            rt->DrawTextLayout(D2D1::Point2F(kTextLeftDip, titleTop), titleLayout, brushText,
                               D2D1_DRAW_TEXT_OPTIONS_NONE);
        }
        if (subtitleLayout) {
            rt->DrawTextLayout(D2D1::Point2F(kTextLeftDip, subtitleTop), subtitleLayout,
                               brushSecondary, D2D1_DRAW_TEXT_OPTIONS_NONE);
        }

        if (animateContent)
            rt->PopLayer();
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        const HRESULT hr = rt->EndDraw();
        releaseCom(capsule);
        releaseCom(capsuleLayer);
        if (FAILED(hr)) {
            runtime_log::writef(
                L"[battery-alert-toast] EndDraw failed: 0x%08X, releasing drawing resources",
                static_cast<unsigned>(hr));
            releaseDrawingResources();
            return false;
        }
        if (!renderer.present()) {
            releaseDrawingResources();
            return false;
        }
        return true;
    }

    void hideWindowNow() {
        visible = false;
        if (!hwnd)
            return;
        killTimers();
        ShowWindow(hwnd, SW_HIDE);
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

    void showNext() {
        if (!hwnd || !enabled || queue.empty())
            return;
        if (visible || closing)
            return;
        while (!queue.empty() && queue.front().subtitle.empty())
            queue.pop_front();
        if (queue.empty())
            return;
        info = queue.front();
        queue.pop_front();

        const HMONITOR nextMonitor = selectedMonitor();
        if (!nextMonitor)
            return;
        KillTimer(hwnd, kDeviceIdleTimer);
        deviceReleaseAt = 0;
        const bool monitorChanged = targetMonitor != nextMonitor;
        targetMonitor = nextMonitor;
        if (monitorChanged)
            backdropDirty = true;
        textDirty = true;
        backdropDirty = true;
        killTimers();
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
                                                      static_cast<float>(kEnterAnimationMs) /
                                                          1000.0f)) {
            entering = false;
            renderer.resetRoot();
        }
        renderer.commit();
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        visible = true;
        if (entering) {
            SetTimer(hwnd, kEnterTimer, kEnterAnimationMs, nullptr);
        } else {
            contentStartMs = 0;
        }
        SetTimer(hwnd, kAutoHideTimer,
                 static_cast<UINT>(std::clamp(durationSec, 1, 10)) * 1000, nullptr);
    }

    void hideAnimated() {
        if (!visible || closing || !hwnd)
            return;
        if (!clientAnimations) {
            hideWindowNow();
            if (enabled)
                showNext();
            return;
        }
        KillTimer(hwnd, kContentTimer);
        contentStartMs = 0;
        KillTimer(hwnd, kEnterTimer);
        KillTimer(hwnd, kAutoHideTimer);
        entering = false;
        closing = true;
        const float travel = (placementTop ? -kExitTravelDip : kExitTravelDip) * scale();
        if (!renderer.animateRoot(0.0f, 0.0f, 0.0f, travel, 1.0f, 0.0f,
                                  static_cast<float>(kCloseAnimationMs) / 1000.0f) ||
            !renderer.commit() || !SetTimer(hwnd, kCloseTimer, kCloseAnimationMs, nullptr)) {
            hideWindowNow();
            if (enabled)
                showNext();
            return;
        }
        closeStartMs = GetTickCount64();
        closeTravelPx = travel;
    }

    void finishClose() {
        hideWindowNow();
        if (enabled)
            showNext();
    }

    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
        case WM_CREATE:
            return 0;
        case WM_NCHITTEST:
            return HTTRANSPARENT;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_TIMER:
            if (wp == kDeviceIdleTimer) {
                if (!visible && deviceReleaseAt != 0 && GetTickCount64() >= deviceReleaseAt) {
                    KillTimer(hwnd, kDeviceIdleTimer);
                    deviceReleaseAt = 0;
                    releaseDrawingResources();
                    runtime_log::writef(L"[ui][battery-alert-toast] idle device released");
                }
            } else if (wp == kContentTimer) {
                if (GetTickCount64() - contentStartMs >= kContentAnimationMs ||
                    !clientAnimations) {
                    KillTimer(hwnd, kContentTimer);
                    contentStartMs = 0;
                }
                if (visible && !closing)
                    render();
            } else if (wp == kEnterTimer) {
                KillTimer(hwnd, kEnterTimer);
                entering = false;
                if (visible && !closing && (textDirty || themeRefreshPending))
                    render();
            } else if (wp == kAutoHideTimer) {
                KillTimer(hwnd, kAutoHideTimer);
                hideAnimated();
            } else if (wp == kCloseTimer) {
                KillTimer(hwnd, kCloseTimer);
                if (closing)
                    finishClose();
            }
            return 0;
        case WM_DPICHANGED:
            dpi = LOWORD(wp);
            releaseDrawingResources();
            if (positioning)
                return 0;
            if (visible) {
                backdropDirty = true;
                layoutAndPosition();
                render();
            }
            return 0;
        case WM_DISPLAYCHANGE:
            targetMonitor = selectedMonitor();
            if (visible) {
                backdropDirty = true;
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
            hideWindowNow();
            queue.clear();
            return 0;
        case WM_DESTROY:
            killTimers();
            releaseAll();
            queue.clear();
            hwnd = nullptr;
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    void enqueue(const BatteryAlertToastInfo& next) {
        if (!hwnd || !enabled || next.subtitle.empty())
            return;
        queue.push_back(next);
        if (!visible && !closing)
            showNext();
    }
};

BatteryAlertToast::BatteryAlertToast() : thread_(std::make_unique<UiThread>(L"battery-alert-toast")) {
    thread_->invoke([this] {
        impl_ = std::make_unique<Impl>();
        runtime_log::writef(L"[ui][thread] role=battery-alert-toast thread=%lu",
                            GetCurrentThreadId());
    });
}

BatteryAlertToast::~BatteryAlertToast() {
    destroy();
    thread_->invoke([this] { impl_.reset(); });
}

void BatteryAlertToast::post(std::function<void()> action) {
    thread_->post(std::move(action));
}

bool BatteryAlertToast::create(HINSTANCE inst) {
    return thread_->invoke([=, this] {
        if (impl_->hwnd)
            return true;
        impl_->inst = inst;
        impl_->refreshClientAnimations();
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
        impl_->hwnd = CreateWindowExW(exStyle, kWndClassName, L"QQMusicLyricBatteryAlertToast",
                                      WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, inst, impl_.get());
        if (!impl_->hwnd)
            return false;
        if (!SetLayeredWindowAttributes(impl_->hwnd, 0, 255, LWA_ALPHA)) {
            runtime_log::writef(L"[battery-alert-toast] layered window initialization failed: %lu",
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

void BatteryAlertToast::destroy() {
    thread_->invoke([this] {
        if (impl_ && impl_->hwnd)
            DestroyWindow(impl_->hwnd);
    });
}

void BatteryAlertToast::setEnabled(bool enabled) {
    post([this, enabled] {
        impl_->enabled = enabled;
        if (!enabled) {
            impl_->queue.clear();
            impl_->hideWindowNow();
        }
    });
}

void BatteryAlertToast::setDurationSec(int seconds) {
    post([this, seconds] { impl_->durationSec = std::clamp(seconds, 1, 10); });
}

void BatteryAlertToast::setPlacementTop(bool top) {
    post([this, top] {
        if (impl_->placementTop == top)
            return;
        impl_->placementTop = top;
        if (impl_->visible) {
            impl_->backdropDirty = true;
            impl_->layoutAndPosition();
            impl_->render();
        }
    });
}

void BatteryAlertToast::setFollowMouseMonitor(bool follow) {
    post([this, follow] {
        if (impl_->followMouseMonitor == follow)
            return;
        impl_->followMouseMonitor = follow;
        impl_->targetMonitor = impl_->selectedMonitor();
        if (impl_->visible) {
            impl_->backdropDirty = true;
            if (impl_->layoutAndPosition())
                impl_->render();
        }
    });
}

void BatteryAlertToast::showAlert(const BatteryAlertToastInfo& info) {
    post([this, info] { impl_->enqueue(info); });
}

void BatteryAlertToast::hideImmediate() {
    post([this] {
        impl_->queue.clear();
        impl_->hideWindowNow();
    });
}

void BatteryAlertToast::refreshTheme() {
    post([this] {
        if (impl_->hwnd)
            SendMessageW(impl_->hwnd, WM_THEMECHANGED, 0, 0);
    });
}
