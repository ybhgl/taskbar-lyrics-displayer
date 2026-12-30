#include "battery_alert_toast.h"
#include "ui/font_sizes.h"

#include "graphics/composition_renderer.h"
#include "logging/runtime_logger.h"
#include "model/battery_alert.h"
#include "ui/card_background.h"
#include "ui/card_material.h"
#include "ui/fluent_theme.h"
#include "ui/toast_position.h"
#include "util/com_release.h"

#include <dwrite.h>
#include <dwmapi.h>
#include <objbase.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <vector>

namespace {
constexpr wchar_t kWndClassName[] = L"QQMusicLyricBatteryAlertToast";
constexpr UINT_PTR kEnterTimer = 1;
constexpr UINT_PTR kAutoHideTimer = 2;
constexpr UINT_PTR kCloseTimer = 3;
constexpr UINT_PTR kContentTimer = 4;
constexpr UINT_PTR kDeviceIdleTimer = 5;
constexpr UINT_PTR kCardTimer = 6;
constexpr UINT kDeviceIdleMs = 5000;
constexpr UINT kContentAnimationMs = 160;
constexpr UINT kEnterAnimationMs = 240;
constexpr UINT kCloseAnimationMs = 180;

constexpr float kToastHeightDip = 64.0f;
constexpr float kToastMinWidthDip = 248.0f;
constexpr float kToastMaxWidthDip = 320.0f;
constexpr float kToastRadiusDip = 10.0f;
constexpr float kShadowPaddingDip = 12.0f;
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

PopupCardTheme defaultToastCardTheme() {
    PopupCardTheme theme;
    theme.enabled = true;
    theme.mode = MediaPopupBackground::Solid;
    return theme;
}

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
    ToastPosition position = ToastPosition::BottomCenter;
    bool followMouseMonitor = false;
    HMONITOR targetMonitor = nullptr;
    bool positioning = false;
    bool visible = false;
    bool entering = false;
    bool closing = false;
    ULONGLONG closeStartMs = 0;
    bool themeDirty = true;
    bool themeRefreshPending = false;
    bool materialNeedsApply = true;
    bool textDirty = true;
    bool cardTimerRunning = false;
    int cardTimerIntervalMs = 0;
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
    PopupCardTheme cardTheme = defaultToastCardTheme();
    card_ui::CardBackground cardBackground;
    ID2D1SolidColorBrush* brushBackground = nullptr;
    ID2D1SolidColorBrush* brushText = nullptr;
    ID2D1SolidColorBrush* brushSecondary = nullptr;
    ID2D1SolidColorBrush* brushControl = nullptr;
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
        KillTimer(hwnd, kCardTimer);
        deviceReleaseAt = 0;
        contentStartMs = 0;
        closeStartMs = 0;
        themeRefreshPending = false;
        cardTimerRunning = false;
        cardTimerIntervalMs = 0;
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
        releaseCom(brushBackground);
        releaseCom(brushText);
        releaseCom(brushSecondary);
        releaseCom(brushControl);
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
        cardBackground.releaseDeviceResources();
        themeDirty = true;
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

    void updateThemeBrushColors() {
        if (!brushBackground || !brushText || !brushSecondary || !brushControl)
            return;
        const auto& p = fluent::palette(fluent::ThemeTarget::Window);
        const bool dark = fluent::isDarkMode(fluent::ThemeTarget::Window);
        brushBackground->SetColor(p.cardFillSolid);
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

    void setCardTheme(const PopupCardTheme& theme) {
        cardTheme = theme;
        cardTheme.enabled = true;
        cardBackground.setTheme(cardTheme);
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
        const bool dark = fluent::isDarkMode(fluent::ThemeTarget::Window);
        const D2D1_COLOR_F indicatorBgColor =
            dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.07f);
        const D2D1_COLOR_F indicatorTrackColor =
            dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.24f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.16f);
        if (FAILED(rt->CreateSolidColorBrush(p.cardFillSolid, &brushBackground)) ||
            FAILED(rt->CreateSolidColorBrush(p.text, &brushText)) ||
            FAILED(rt->CreateSolidColorBrush(p.textSecondary, &brushSecondary)) ||
            FAILED(rt->CreateSolidColorBrush(p.controlFill, &brushControl)) ||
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
        int x = static_cast<int>(work.left) + (workWidth - widthPx) / 2;
        if (toast_position::isLeft(position))
            x = static_cast<int>(work.left) + margin;
        else if (toast_position::isRight(position))
            x = static_cast<int>(work.right) - margin - widthPx;
        const int y = toast_position::isTop(position) ? static_cast<int>(work.top) + margin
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

        cardBackground.draw(rt, w, h, radius, brushBackground);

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

    void hideWindowNow() {
        visible = false;
        if (!hwnd)
            return;
        killTimers();
        cardBackground.clearCaptureExclusion(hwnd);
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
            cardBackground.resetLayout();
        textDirty = true;
        cardBackground.resetLayout();
        killTimers();
        entering = clientAnimations;
        if (!layoutAndPosition() || !render()) {
            entering = false;
            return;
        }
        // 窗口保持固定位置，只让 DirectComposition 根视觉滑入 + 淡入；
        // 中上/中下沿垂直方向进出，四角沿水平方向从屏幕外侧滑入。
        renderer.resetRoot();
        const D2D1_POINT_2F travelDip =
            toast_position::travelVectorDip(position, kEnterTravelDip);
        const float travelX = travelDip.x * scale();
        const float travelY = travelDip.y * scale();
        if (clientAnimations && !renderer.animateRoot(travelX, 0.0f, travelY, 0.0f, 0.0f, 1.0f,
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
        updateCardTimer();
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
        const D2D1_POINT_2F travelDip =
            toast_position::travelVectorDip(position, kExitTravelDip);
        const float travelX = travelDip.x * scale();
        const float travelY = travelDip.y * scale();
        if (!renderer.animateRoot(0.0f, travelX, 0.0f, travelY, 1.0f, 0.0f,
                                  static_cast<float>(kCloseAnimationMs) / 1000.0f) ||
            !renderer.commit() || !SetTimer(hwnd, kCloseTimer, kCloseAnimationMs, nullptr)) {
            hideWindowNow();
            if (enabled)
                showNext();
            return;
        }
        closeStartMs = GetTickCount64();
        updateCardTimer();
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
                    finishClose();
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

void BatteryAlertToast::setPosition(ToastPosition position) {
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

void BatteryAlertToast::setFollowMouseMonitor(bool follow) {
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

void BatteryAlertToast::setCardTheme(const PopupCardTheme& theme) {
    post([this, theme] { impl_->setCardTheme(theme); });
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
