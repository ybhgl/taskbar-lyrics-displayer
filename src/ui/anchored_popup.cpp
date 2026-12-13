#include "ui/anchored_popup.h"

#include "ui/fluent_theme.h"
#include "util/com_release.h"

#include <algorithm>
#include <cmath>

namespace anchored_popup {

namespace {

constexpr float kFallbackCornerDip = fluent::metrics::cardRadius;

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
                int gap) {
    HMONITOR monitor = MonitorFromRect(&anchorRect, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    GetMonitorInfoW(monitor, &info);
    const RECT work = info.rcWork;
    const int popupW = static_cast<int>(popup.cx);
    const int popupH = static_cast<int>(popup.cy);

    int x = 0;
    int y = 0;
    if (verticalTaskbar) {
        x = popupOnRight ? anchorRect.right + gap : anchorRect.left - gap - popupW;
        if (popupOnRight && x + popupW > work.right)
            x = anchorRect.left - gap - popupW;
        else if (!popupOnRight && x < work.left)
            x = anchorRect.right + gap;
        x = std::clamp(x, static_cast<int>(work.left),
                       std::max(static_cast<int>(work.left), static_cast<int>(work.right) - popupW));
        const int anchorCenterY = (anchorRect.top + anchorRect.bottom) / 2;
        y = anchorCenterY - popupH / 2;
        y = std::clamp(y, static_cast<int>(work.top),
                       std::max(static_cast<int>(work.top), static_cast<int>(work.bottom) - popupH));
    } else {
        const int anchorCenterX = (anchorRect.left + anchorRect.right) / 2;
        x = anchorCenterX - popupW / 2;
        x = std::clamp(x, static_cast<int>(work.left),
                       std::max(static_cast<int>(work.left), static_cast<int>(work.right) - popupW));
        y = anchorRect.top - gap - popupH;
        if (y < work.top)
            y = anchorRect.bottom + gap;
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
    releaseBrushes();
}

bool Surface::initialize() {
    return renderer_.initialize();
}

bool Surface::syncBackdrop(HWND hwnd) {
    if (!hwnd)
        return false;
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

ID2D1RenderTarget* Surface::beginDraw(HWND hwnd, D2D1_SIZE_F& size) {
    drawing_ = nullptr;
    if (!hwnd)
        return nullptr;
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const int pxW = rc.right - rc.left;
    const int pxH = rc.bottom - rc.top;
    if (pxW <= 0 || pxH <= 0)
        return nullptr;
    renderer_.setDpi(dpi_);
    if (!renderer_.bind(hwnd, pxW, pxH))
        return nullptr;
    if (!ensureBrushes()) {
        releaseResources();
        return nullptr;
    }

    ID2D1RenderTarget* rt = renderer_.renderTarget();
    const float w = dip(pxW);
    const float h = dip(pxH);
    size = D2D1::SizeF(w, h);
    rt->BeginDraw();
    rt->SetTransform(D2D1::Matrix3x2F::Identity());
    rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    // 启用原生 Acrylic 时保留透明底面；Windows 10 等不支持的环境自绘圆角卡片与描边。
    if (!nativeAcrylic_) {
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

bool Surface::endDraw() {
    ID2D1RenderTarget* rt = drawing_;
    drawing_ = nullptr;
    if (!rt)
        return false;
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
    releaseBrushes();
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
    const auto& p = fluent::palette(fluent::ThemeTarget::Window);
    brushes_.background->SetColor(p.windowBg);
    brushes_.stroke->SetColor(p.controlStroke);
    brushes_.text->SetColor(p.text);
    brushes_.secondary->SetColor(p.textSecondary);
    brushes_.track->SetColor(p.text);
    brushes_.accent->SetColor(p.accent);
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
