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
constexpr DWORD kWdaExcludeFromCapture = 0x00000011; // WDA_EXCLUDEFROMCAPTURE (Win10 2004+)
constexpr uint64_t kMaterialRecaptureIntervalMs = 150;

D2D1_COLOR_F colorFromRef(COLORREF color, float alpha) {
    return D2D1::ColorF(GetRValue(color) / 255.0f, GetGValue(color) / 255.0f,
                        GetBValue(color) / 255.0f, alpha);
}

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
    backdropDirty_ = true;
    hasLastCaptureRect_ = false;
}

void Surface::setCardBackground(const PopupCardTheme& theme) {
    if (cardTheme_ == theme)
        return;
    cardTheme_ = theme;
    backdropDirty_ = true;
    hasLastCaptureRect_ = false;
    lastMaterialCaptureMs_ = 0;
    materialCaptured_ = false;
    albumPaletteApplied_ = false;
    hasPendingReveal_ = false;
    rootAnimationEndMs_ = 0;
}

bool Surface::syncBackdrop(HWND hwnd) {
    if (!hwnd)
        return false;
    if (cardTheme_.enabled) {
        // 自绘卡片背景时不再启用 DWM Acrylic/Mica：先清掉创建阶段可能套上的窗口级底板，
        // 否则纯色/凝光卡片隐藏后 DWM 会在原位置残留灰色占位块。
        fluent::clearBackdrop(hwnd);
        // 关闭系统边框与系统圆角偏好，避免卡片四周出现 DWM 1px 边框；圆角由根裁剪负责。
        fluent::suppressBorder(hwnd);
        const int noRoundCorner = 1; // DWMWCP_DONOTROUND
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &noRoundCorner,
                              sizeof(noRoundCorner));
        // 仅三种材质背景需要把窗口从抓屏排除，周期刷新可直接抓取背后内容；纯色/凝光不碰抓屏。
        if (card_style::isMaterialBackground(cardTheme_.mode)) {
            excludeFromCaptureSet_ =
                SetWindowDisplayAffinity(hwnd, kWdaExcludeFromCapture) != FALSE;
            // 可见状态下切换到材质模式时等一帧让排除生效，避免本次抓屏把浮窗自身拍进去。
            if (excludeFromCaptureSet_ && IsWindowVisible(hwnd))
                DwmFlush();
        } else if (excludeFromCaptureSet_) {
            SetWindowDisplayAffinity(hwnd, 0);
            excludeFromCaptureSet_ = false;
        }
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
    if (excludeFromCaptureSet_) {
        SetWindowDisplayAffinity(hwnd, 0); // WDA_NONE
        excludeFromCaptureSet_ = false;
    }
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

void Surface::clearCaptureExclusion(HWND hwnd) {
    if (excludeFromCaptureSet_ && hwnd) {
        SetWindowDisplayAffinity(hwnd, 0);
        excludeFromCaptureSet_ = false;
    }
    hasLastCaptureRect_ = false;
    lastMaterialCaptureMs_ = 0;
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
            backdrop_.releaseAll();
            albumGlow_.discardDeviceResources();
            backdropGeometryReady_ = false;
            backdropDirty_ = true;
            hasLastCaptureRect_ = false;
            lastMaterialCaptureMs_ = 0;
            materialCaptured_ = false;
            albumPaletteApplied_ = false;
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
        backdrop_.releaseAll();
        albumGlow_.discardDeviceResources();
        backdropGeometryReady_ = false;
        backdropDirty_ = true;
        hasLastCaptureRect_ = false;
        lastMaterialCaptureMs_ = 0;
        materialCaptured_ = false;
        albumPaletteApplied_ = false;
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

D2D1_COLOR_F Surface::solidCardFill(bool dark) const {
    (void)dark;
    if (cardTheme_.followAlbum && cardTheme_.albumColorAvailable)
        return colorFromRef(cardTheme_.albumColor, 1.0f);
    if (cardTheme_.colorCustomized)
        return colorFromRef(cardTheme_.color, 1.0f);
    return fluent::palette(fluent::ThemeTarget::Window).windowBg;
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

    if (card_style::isMaterialBackground(cardTheme_.mode)) {
        if (!backdropGeometryReady_ || backdropWidth_ != widthDip ||
            backdropHeight_ != heightDip) {
            backdrop_.createGeometryAndLayer(renderer_.d2d(), rt, widthDip, heightDip,
                                            kThemedCardCornerDip);
            backdropWidth_ = widthDip;
            backdropHeight_ = heightDip;
            backdropGeometryReady_ = true;
            backdropDirty_ = true;
        }
        RECT rect{};
        const bool haveRect = hwnd && GetWindowRect(hwnd, &rect);
        if (haveRect) {
            // 材质抓屏使用卡片矩形（不含窗口四周的阴影留白）。
            const int pad = shadowPaddingPx();
            rect.left += pad;
            rect.top += pad;
            rect.right -= pad;
            rect.bottom -= pad;
        }
        const bool rectChanged =
            haveRect && (!hasLastCaptureRect_ || !EqualRect(&rect, &lastCaptureRect_));
        const uint64_t nowMs = GetTickCount64();
        const uint64_t recaptureInterval =
            excludeFromCaptureSet_ ? kMaterialRecaptureIntervalMs : 500;
        // 只有抓屏排除生效时才周期重抓，避免不支持 WDA 的环境通过反复隐藏/显示窗口产生闪烁。
        const bool refreshDue =
            materialCaptured_ && excludeFromCaptureSet_ && haveRect &&
            (lastMaterialCaptureMs_ == 0 ||
             nowMs - lastMaterialCaptureMs_ >= recaptureInterval);
        if (backdropDirty_ || rectChanged || refreshDue) {
            if (haveRect)
                backdrop_.markDirty();
            const bool ok =
                haveRect && backdrop_.capture(hwnd, nullptr, rect, dpi_, rt, false, true, false,
                                              excludeFromCaptureSet_,
                                              card_style::blurSigmaDip(cardTheme_.mode));
            if (haveRect) {
                lastCaptureRect_ = rect;
                hasLastCaptureRect_ = true;
            }
            lastMaterialCaptureMs_ = nowMs;
            backdropDirty_ = false;
            materialCaptured_ = ok && backdrop_.hasBackdrop();
        }
        if (materialCaptured_ && cardTheme_.autoTextContrast && backdrop_.hasContrastReady()) {
            applyContrast(card_style::materialLuminance(backdrop_.lastLuminance(),
                                                        cardTheme_.mode, dark));
        }
    } else if (cardTheme_.mode == MediaPopupBackground::AlbumGlow) {
        const AlbumPalette palette = cardTheme_.albumPaletteAvailable
                                         ? cardTheme_.albumPalette
                                         : deriveAlbumPalette(accent);
        if (!albumPaletteApplied_ || appliedAlbumPalette_ != palette) {
            albumGlow_.setPalette(palette, false);
            appliedAlbumPalette_ = palette;
            albumPaletteApplied_ = true;
        }
        albumGlow_.advance(cardTheme_.flowEnabled);
        if (cardTheme_.autoTextContrast)
            applyContrast(card_style::albumGlowLuminance(palette, !dark));
    } else if (cardTheme_.autoTextContrast) {
        applyContrast(card_style::colorLuminance(solidCardFill(dark)));
    }
}

void Surface::drawThemedCard(ID2D1DeviceContext* rt, float widthDip, float heightDip) {
    if (!rt)
        return;
    const bool dark = fluent::isDarkMode(fluent::ThemeTarget::Window);
    const auto& p = fluent::palette(fluent::ThemeTarget::Window);
    const auto card = D2D1::RoundedRect(D2D1::RectF(0.0f, 0.0f, widthDip, heightDip),
                                        kThemedCardCornerDip, kThemedCardCornerDip);
    if (card_style::isMaterialBackground(cardTheme_.mode) && materialCaptured_) {
        backdrop_.drawBackdrop(rt, widthDip, heightDip, true, false);
        if (brushes_.background) {
            brushes_.background->SetColor(card_style::materialTint(cardTheme_.mode, dark));
            rt->FillRoundedRectangle(card, brushes_.background);
            if (card_style::materialAccentAlpha(cardTheme_.mode, dark) > 0.0f) {
                brushes_.background->SetColor(card_style::materialAccentTint(cardTheme_.mode, dark));
                rt->FillRoundedRectangle(card, brushes_.background);
            }
            brushes_.background->SetColor(p.windowBg);
        }
    } else if (cardTheme_.mode == MediaPopupBackground::AlbumGlow) {
        if (brushes_.background) {
            brushes_.background->SetColor(p.windowBg);
            rt->FillRoundedRectangle(card, brushes_.background);
        }
        if (!albumGlow_.hasPalette())
            albumGlow_.setPalette(deriveAlbumPalette(fluent::accentColor()), false);
        albumGlow_.draw(rt, graphics::AlbumGlowShape{card},
                        graphics::AlbumGlowStyle{!dark, 1.0f, 1.0f});
    } else {
        if (brushes_.background) {
            // 纯色使用自定义颜色/专辑色/主题底色；材质抓屏未就绪时退回主题不透明底色。
            brushes_.background->SetColor(card_style::isMaterialBackground(cardTheme_.mode)
                                              ? p.cardFillSolid
                                              : solidCardFill(dark));
            rt->FillRoundedRectangle(card, brushes_.background);
            brushes_.background->SetColor(p.windowBg);
        }
    }
    // 卡片外缘不再画描边：与媒体卡片统一为“无外描边 + 根阴影”。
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
    backdrop_.releaseAll();
    albumGlow_.discardDeviceResources();
    backdropGeometryReady_ = false;
    backdropDirty_ = true;
    hasLastCaptureRect_ = false;
    lastMaterialCaptureMs_ = 0;
    materialCaptured_ = false;
    albumPaletteApplied_ = false;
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
