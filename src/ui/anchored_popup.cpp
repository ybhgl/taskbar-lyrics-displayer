#include "ui/anchored_popup.h"

#include "ui/fluent_theme.h"
#include "graphics/pixel_luminance.h"
#include "util/com_release.h"
#include "util/dominant_color.h"

#include <dwmapi.h>

#include <algorithm>
#include <cmath>

namespace anchored_popup {

namespace {

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif

constexpr float kFallbackCornerDip = fluent::metrics::cardRadius;
constexpr float kThemedCardCornerDip = 10.0f; // 与媒体卡片 kPopupCornerDip 保持一致
constexpr float kAlbumTintAlpha = 0.08f;

} // namespace

HWND createWindow(HINSTANCE inst, const wchar_t* className, WNDPROC proc, void* createParam) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = proc;
    wc.hInstance = inst;
    wc.lpszClassName = className;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);

    const DWORD exStyle = WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE |
                          WS_EX_NOREDIRECTIONBITMAP;
    return CreateWindowExW(exStyle, className, className, WS_POPUP | WS_THICKFRAME, 0, 0, 1, 1,
                           nullptr, nullptr, inst, createParam);
}

bool handleFrameMessage(UINT msg, WPARAM wp, LRESULT& result) {
    switch (msg) {
    case WM_NCCALCSIZE:
        if (!wp)
            return false;
        result = 0; // 保留系统边框样式供 DWM 绘制圆角和阴影，客户区占满窗口。
        return true;
    case WM_NCHITTEST:
        result = HTCLIENT;
        return true;
    case WM_MOUSEACTIVATE:
        result = MA_NOACTIVATE;
        return true;
    case WM_ERASEBKGND:
        result = 1;
        return true;
    default:
        return false;
    }
}

POINT placeNear(const RECT& anchorRect, bool verticalTaskbar, bool popupOnRight, SIZE popup,
                int gap, int edgeMargin) {
    HMONITOR monitor = MonitorFromRect(&anchorRect, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    GetMonitorInfoW(monitor, &info);
    const RECT work = info.rcWork;
    const int popupW = static_cast<int>(popup.cx);
    const int popupH = static_cast<int>(popup.cy);
    // 浮窗与工作区四周保留安全边距，避免贴住屏幕左右边缘或任务栏。
    const int edge = std::max(0, edgeMargin);
    const int minX = static_cast<int>(work.left) + edge;
    const int maxX = std::max(minX, static_cast<int>(work.right) - edge - popupW);
    const int minY = static_cast<int>(work.top) + edge;
    const int maxY = std::max(minY, static_cast<int>(work.bottom) - edge - popupH);
    const int insetRight = static_cast<int>(work.right) - edge;
    const int insetBottom = static_cast<int>(work.bottom) - edge;

    int x = 0;
    int y = 0;
    if (verticalTaskbar) {
        x = popupOnRight ? anchorRect.right + gap : anchorRect.left - gap - popupW;
        if (popupOnRight && x + popupW > insetRight)
            x = anchorRect.left - gap - popupW;
        else if (!popupOnRight && x < minX)
            x = anchorRect.right + gap;
        x = std::clamp(x, minX, maxX);
        const int anchorCenterY = (anchorRect.top + anchorRect.bottom) / 2;
        y = anchorCenterY - popupH / 2;
        y = std::clamp(y, minY, maxY);
    } else {
        const int anchorCenterX = (anchorRect.left + anchorRect.right) / 2;
        x = anchorCenterX - popupW / 2;
        x = std::clamp(x, minX, maxX);
        y = anchorRect.top - gap - popupH;
        if (y < minY) {
            const int below = anchorRect.bottom + gap;
            if (below + popupH <= insetBottom)
                y = below;
            else
                y = std::min(std::max(minY, y), maxY);
        }
        y = std::clamp(y, minY, maxY);
    }
    return {x, y};
}

bool holdsPointer(HWND hwnd, POINT screenPoint) {
    if (!hwnd)
        return false;
    RECT bounds{};
    return GetCapture() == hwnd ||
           (GetWindowRect(hwnd, &bounds) && PtInRect(&bounds, screenPoint));
}

Surface::~Surface() {
    releaseAll();
}

bool Surface::initialize() {
    return renderer_.initialize();
}

void Surface::setDpi(UINT dpi) {
    if (dpi_ == dpi)
        return;
    dpi_ = dpi;
    cardBackground_.setDpi(dpi);
}

void Surface::setCardBackground(const PopupCardTheme& theme) {
    if (cardTheme_ == theme)
        return;
    cardTheme_ = theme;
    cardBackground_.setTheme(theme);
    hasPendingReveal_ = false;
    rootAnimationEndMs_ = 0;
}

bool Surface::syncBackdrop(HWND hwnd) {
    if (!hwnd)
        return false;
    hwnd_ = hwnd;
    if (cardTheme_.enabled) {
        // 自绘卡片背景时不再启用 DWM Acrylic/Mica：先清掉创建阶段可能套上的窗口级底板，
        // 否则纯色/凝光卡片隐藏后 DWM 会在原位置残留灰色占位块。
        fluent::clearBackdrop(hwnd);
        // 关闭系统边框与系统圆角偏好，避免卡片四周出现 DWM 1px 边框；圆角由根裁剪负责。
        fluent::suppressBorder(hwnd);
        const int noRoundCorner = 1; // DWMWCP_DONOTROUND
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &noRoundCorner,
                              sizeof(noRoundCorner));
        // 仅亚克力实时抓屏需要把窗口从抓屏排除；Mica/MicaAlt 来自壁纸采样，纯色/凝光不碰抓屏。
        cardBackground_.syncCaptureExclusion(hwnd);
        const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        const LONG_PTR desiredStyle = style & ~WS_THICKFRAME;
        if (desiredStyle != style) {
            SetWindowLongPtrW(hwnd, GWL_STYLE, desiredStyle);
            SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE |
                             SWP_FRAMECHANGED);
        }
        nativeAcrylic_ = false;
        return false;
    }
    cardBackground_.clearCaptureExclusion(hwnd);
    const bool acrylic = fluent::applyAcrylicBackdrop(hwnd);
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const LONG_PTR desiredStyle = acrylic ? (style | WS_THICKFRAME) : (style & ~WS_THICKFRAME);
    if (desiredStyle != style) {
        SetWindowLongPtrW(hwnd, GWL_STYLE, desiredStyle);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    nativeAcrylic_ = acrylic;
    return acrylic;
}

void Surface::clearCaptureExclusion(HWND hwnd) { cardBackground_.clearCaptureExclusion(hwnd); }

ID2D1RenderTarget* Surface::beginDraw(HWND hwnd, D2D1_SIZE_F& size) {
    drawing_ = nullptr;
    if (!hwnd)
        return nullptr;
    hwnd_ = hwnd;
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const int pxW = rc.right - rc.left;
    const int pxH = rc.bottom - rc.top;
    if (pxW <= 0 || pxH <= 0)
        return nullptr;
    renderer_.setDpi(dpi_);
    if (cardTheme_.enabled) {
        // 卡片模式：窗口比卡片四周各多出阴影留白，内容画到合成表面，
        // 由 DirectComposition 负责根圆角裁剪、根阴影与根动画。
        const int pad = shadowPaddingPx();
        const int cardW = pxW - pad * 2;
        const int cardH = pxH - pad * 2;
        if (cardW <= 0 || cardH <= 0)
            return nullptr;
        ID2D1DeviceContext* dc = renderer_.beginSurfaceDraw(hwnd, cardW, cardH, nullptr, true);
        if (!dc)
            return nullptr;
        const uint64_t deviceGeneration = renderer_.deviceGeneration();
        if (cardDeviceGeneration_ != deviceGeneration) {
            cardBackground_.releaseDeviceResources();
            cardDeviceGeneration_ = deviceGeneration;
        }
        if (!ensureBrushes()) {
            renderer_.endSurfaceDraw(dc);
            releaseResources();
            return nullptr;
        }
        // 保留 beginSurfaceDraw 给出的表面分配偏移，其余绘制使用卡片 DIP 坐标。
        D2D1_MATRIX_3X2_F surfaceTransform{};
        dc->GetTransform(&surfaceTransform);
        dc->SetTransform(surfaceTransform);
        const float w = dip(cardW);
        const float h = dip(cardH);
        size = D2D1::SizeF(w, h);
        prepareCardBackground(hwnd, dc, w, h);
        drawThemedCard(dc, w, h);
        surfaceDc_ = dc;
        surfaceCardPxW_ = cardW;
        surfaceCardPxH_ = cardH;
        drawing_ = dc;
        return dc;
    }

    if (!renderer_.bind(hwnd, pxW, pxH))
        return nullptr;
    const uint64_t deviceGeneration = renderer_.deviceGeneration();
    if (cardDeviceGeneration_ != deviceGeneration) {
        // 设备链重建后旧的位图/效果/画刷已失效，需一起丢弃等待重新创建。
        cardBackground_.releaseDeviceResources();
        cardDeviceGeneration_ = deviceGeneration;
    }
    if (!ensureBrushes()) {
        releaseResources();
        return nullptr;
    }

    ID2D1DeviceContext* dc = renderer_.renderTarget();
    ID2D1RenderTarget* rt = dc;
    const float w = dip(pxW);
    const float h = dip(pxH);
    size = D2D1::SizeF(w, h);
    rt->BeginDraw();
    rt->SetTransform(D2D1::Matrix3x2F::Identity());
    rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    if (!nativeAcrylic_) {
        // 启用原生 Acrylic 时保留透明底面；Windows 10 等不支持的环境自绘圆角卡片与描边。
        const float strokeWidth = 1.0f / scale();
        const float inset = strokeWidth * 0.5f;
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(0.0f, 0.0f, w, h), kFallbackCornerDip,
                              kFallbackCornerDip),
            brushes_.background);
        rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(inset, inset, w - inset, h - inset),
                              kFallbackCornerDip, kFallbackCornerDip),
            brushes_.stroke, strokeWidth);
    }
    drawing_ = rt;
    return rt;
}

void Surface::prepareCardBackground(HWND hwnd, ID2D1DeviceContext* rt, float widthDip,
                                    float heightDip) {
    const bool dark = fluent::isDarkMode(fluent::ThemeTarget::Window);
    const COLORREF accent = fluent::accentColor();
    // 先复位主题配色，避免上一帧自动对比度的黑白字残留。
    resetBrushPalette(dark, accent);
    const auto applyContrast = [&](float luminance) {
        const bool useBlack = card_style::usesBlackText(luminance);
        const D2D1_COLOR_F text =
            useBlack ? D2D1::ColorF(D2D1::ColorF::Black) : D2D1::ColorF(D2D1::ColorF::White);
        const D2D1_COLOR_F secondary =
            useBlack ? D2D1::ColorF(D2D1::ColorF::Black, 0.70f)
                     : D2D1::ColorF(D2D1::ColorF::White, 0.72f);
        const D2D1_COLOR_F stroke = useBlack ? D2D1::ColorF(D2D1::ColorF::Black, 0.22f)
                                             : D2D1::ColorF(D2D1::ColorF::White, 0.30f);
        if (brushes_.text)
            brushes_.text->SetColor(text);
        if (brushes_.secondary)
            brushes_.secondary->SetColor(secondary);
        if (brushes_.track)
            brushes_.track->SetColor(text);
        if (brushes_.stroke)
            brushes_.stroke->SetColor(stroke);
    };
    if (!cardTheme_.enabled)
        return;
    cardBackground_.setDpi(dpi_);
    RECT cardRect{};
    if (hwnd && GetWindowRect(hwnd, &cardRect)) {
        const int pad = shadowPaddingPx();
        cardRect.left += pad;
        cardRect.top += pad;
        cardRect.right -= pad;
        cardRect.bottom -= pad;
    }
    cardBackground_.prepare(hwnd, rt, cardRect, widthDip, heightDip, kThemedCardCornerDip);
    if (cardTheme_.autoTextContrast && cardBackground_.hasTextContrastLuminance())
        applyContrast(cardBackground_.textLuminance(dark));
}

void Surface::drawThemedCard(ID2D1DeviceContext* rt, float widthDip, float heightDip) {
    if (!rt || !cardTheme_.enabled)
        return;
    cardBackground_.draw(rt, widthDip, heightDip, kThemedCardCornerDip, brushes_.background);
}

bool Surface::endDraw() {
    ID2D1RenderTarget* rt = drawing_;
    drawing_ = nullptr;
    if (!rt)
        return false;
    if (surfaceDc_) {
        ID2D1DeviceContext* dc = surfaceDc_;
        surfaceDc_ = nullptr;
        const int pad = shadowPaddingPx();
        const int cardW = surfaceCardPxW_;
        const int cardH = surfaceCardPxH_;
        if (!renderer_.endSurfaceDraw(dc)) {
            releaseResources();
            return false;
        }
        const float radius = kThemedCardCornerDip * scale();
        const float opacity = dark_ ? 0.018f : 0.012f;
        if (!renderer_.setRootRoundedClip(0.0f, static_cast<float>(cardH), radius) ||
            !renderer_.setRootShadow(pad, 0.0f, static_cast<float>(cardH), radius, opacity, pad,
                                     pad)) {
            releaseResources();
            return false;
        }
        if (hasPendingReveal_) {
            const float fromX = pendingRevealX_;
            const float fromY = pendingRevealY_;
            const int durationMs = pendingRevealMs_;
            hasPendingReveal_ = false;
            if (durationMs <= 0 ||
                !renderer_.animateRoot(fromX, 0.0f, fromY, 0.0f, 1.0f, 1.0f,
                                       static_cast<float>(durationMs) / 1000.0f)) {
                rootAnimationEndMs_ = 0;
                renderer_.resetRoot();
            } else {
                rootAnimationEndMs_ = GetTickCount64() + static_cast<uint64_t>(durationMs);
            }
        } else if (!rootAnimationActive(GetTickCount64())) {
            rootAnimationEndMs_ = 0;
            renderer_.resetRoot();
        }
        // 合成表面已按新内容局部/整体更新，根动画仍在进行时保持现有偏移与透明度。
        if (!renderer_.commit()) {
            releaseResources();
            return false;
        }
        return true;
    }
    if (FAILED(rt->EndDraw())) {
        releaseResources();
        return false;
    }
    if (!renderer_.present()) {
        releaseResources();
        return false;
    }
    return true;
}

void Surface::setNextRevealAnimation(float fromX, float fromY, int durationMs) {
    hasPendingReveal_ = durationMs > 0;
    pendingRevealX_ = fromX;
    pendingRevealY_ = fromY;
    pendingRevealMs_ = durationMs;
}

bool Surface::animateCardTo(float toX, float toY, int durationMs) {
    if (!cardTheme_.enabled || durationMs <= 0)
        return false;
    if (!renderer_.animateRoot(0.0f, toX, 0.0f, toY, 1.0f, 1.0f,
                               static_cast<float>(durationMs) / 1000.0f)) {
        rootAnimationEndMs_ = 0;
        return false;
    }
    rootAnimationEndMs_ = GetTickCount64() + static_cast<uint64_t>(durationMs);
    return renderer_.commit();
}

void Surface::clearRootContent() {
    if (!cardTheme_.enabled)
        return;
    renderer_.clearRootContent();
}

void Surface::hideWindow(HWND hwnd) {
    clearCaptureExclusion(hwnd);
    if (cardTheme_.enabled) {
        // 撤除合成根与阴影表面并提交，再隐藏窗口，避免隐藏后留下边框/残影。
        renderer_.resetRoot();
        renderer_.releaseWindowResources();
        renderer_.commit();
        drawing_ = nullptr;
        surfaceDc_ = nullptr;
        hasPendingReveal_ = false;
        rootAnimationEndMs_ = 0;
    }
    if (hwnd)
        ShowWindow(hwnd, SW_HIDE);
}

void Surface::drawSlider(ID2D1RenderTarget* rt, const SliderTrack& track, float cy,
                         float fraction, bool enabled, bool filled, bool hovered,
                         bool active) const {
    const float trackTop = cy - 2.0f;
    const float trackBottom = cy + 2.0f;
    brushes_.track->SetOpacity(!enabled ? 0.18f
                               : dark_  ? (hovered || active ? 0.65f : 0.55f)
                                        : (hovered || active ? 0.38f : 0.30f));
    rt->FillRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(track.left, trackTop, track.right, trackBottom), 2.0f,
                          2.0f),
        brushes_.track);
    const float fillRight =
        track.left + (track.right - track.left) * std::clamp(fraction, 0.0f, 1.0f);
    if (enabled && filled && fillRight > track.left) {
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(track.left, trackTop, fillRight, trackBottom), 2.0f,
                              2.0f),
            brushes_.accent);
    }
    if (!enabled)
        return;
    const auto center = D2D1::Point2F(fillRight, cy);
    rt->FillEllipse(D2D1::Ellipse(center, track.knobRadius, track.knobRadius), brushes_.knob);
    if (!nativeAcrylic_ && !dark_) {
        rt->DrawEllipse(D2D1::Ellipse(center, track.knobRadius, track.knobRadius),
                        brushes_.stroke, 1.0f / scale());
    }
    const float innerRadius = active ? 3.0f : hovered ? 4.5f : 3.8f;
    rt->FillEllipse(D2D1::Ellipse(center, innerRadius, innerRadius), brushes_.accent);
}

void Surface::releaseResources() {
    drawing_ = nullptr;
    surfaceDc_ = nullptr;
    hasPendingReveal_ = false;
    rootAnimationEndMs_ = 0;
    releaseBrushes();
    cardBackground_.releaseDeviceResources();
    renderer_.discard();
}

void Surface::releaseAll() {
    releaseResources();
    renderer_.releaseAll();
}

bool Surface::ensureBrushes() {
    const bool dark = fluent::isDarkMode(fluent::ThemeTarget::Window);
    const COLORREF accent = fluent::accentColor();
    if (brushGeneration_ == renderer_.deviceGeneration() && brushes_.background) {
        if (dark != dark_ || accent != accent_)
            updateBrushColors(dark, accent);
        return true;
    }
    releaseBrushes();
    auto* rt = renderer_.renderTarget();
    if (!rt)
        return false;
    const auto& p = fluent::palette(fluent::ThemeTarget::Window);
    if (FAILED(rt->CreateSolidColorBrush(p.windowBg, &brushes_.background)) ||
        FAILED(rt->CreateSolidColorBrush(p.controlStroke, &brushes_.stroke)) ||
        FAILED(rt->CreateSolidColorBrush(p.text, &brushes_.text)) ||
        FAILED(rt->CreateSolidColorBrush(p.textSecondary, &brushes_.secondary)) ||
        FAILED(rt->CreateSolidColorBrush(p.text, &brushes_.track)) ||
        FAILED(rt->CreateSolidColorBrush(p.accent, &brushes_.accent)) ||
        FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), &brushes_.knob))) {
        releaseBrushes();
        return false;
    }
    brushGeneration_ = renderer_.deviceGeneration();
    dark_ = dark;
    accent_ = accent;
    return true;
}

void Surface::updateBrushColors(bool dark, COLORREF accent) {
    resetBrushPalette(dark, accent);
}

void Surface::resetBrushPalette(bool dark, COLORREF accent) {
    const auto& p = fluent::palette(fluent::ThemeTarget::Window);
    if (brushes_.background)
        brushes_.background->SetColor(p.windowBg);
    if (brushes_.stroke)
        brushes_.stroke->SetColor(cardTheme_.enabled ? p.cardStroke : p.controlStroke);
    if (brushes_.text)
        brushes_.text->SetColor(p.text);
    if (brushes_.secondary)
        brushes_.secondary->SetColor(p.textSecondary);
    if (brushes_.track)
        brushes_.track->SetColor(p.text);
    if (brushes_.accent)
        brushes_.accent->SetColor(p.accent);
    if (brushes_.knob)
        brushes_.knob->SetColor(D2D1::ColorF(D2D1::ColorF::White));
    dark_ = dark;
    accent_ = accent;
}

void Surface::releaseBrushes() {
    releaseCom(brushes_.background);
    releaseCom(brushes_.stroke);
    releaseCom(brushes_.text);
    releaseCom(brushes_.secondary);
    releaseCom(brushes_.track);
    releaseCom(brushes_.accent);
    releaseCom(brushes_.knob);
    brushGeneration_ = 0;
}

} // namespace anchored_popup
