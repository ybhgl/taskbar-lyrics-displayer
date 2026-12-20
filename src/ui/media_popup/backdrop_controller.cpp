#include "ui/media_popup/backdrop_controller.h"

#include "graphics/pixel_luminance.h"

#include <d2d1effects.h>
#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace media_popup_detail {
namespace {

constexpr float kBackdropBlurDip = 16.0f;
constexpr float kMinBackdropCapturePaddingDip = 48.0f;

// d2d1effects.h 只声明这个 GUID；当前工程的链接配置不提供其外部定义，
// 这里保留 Direct2D 标准 Gaussian Blur CLSID 的内部定义。
constexpr CLSID kGaussianBlurClsid = {
    0x1feb6d69, 0x2fe6, 0x4ac9, {0x8c, 0x58, 0x1d, 0x7f, 0x93, 0xe7, 0xa6, 0xa5}};

} // namespace

void MediaPopupBackdrop::releaseGdiCapture() {
    if (memoryDc_ && oldBitmap_ && oldBitmap_ != HGDI_ERROR)
        SelectObject(memoryDc_, oldBitmap_);
    oldBitmap_ = nullptr;
    if (memoryDc_) {
        DeleteDC(memoryDc_);
        memoryDc_ = nullptr;
    }
    if (dib_) {
        DeleteObject(dib_);
        dib_ = nullptr;
    }
    pixels_ = nullptr;
    captureWidthPx_ = 0;
    captureHeightPx_ = 0;
}

void MediaPopupBackdrop::releaseCaptureResources() {
    bmp_.Reset();
    blur_.Reset();
    releaseGdiCapture();
    bitmapWidthPx_ = 0;
    bitmapHeightPx_ = 0;
    bitmapDpi_ = 0;
    blurSigmaDip_ = 0.0f;
    captureOffsetDip_ = D2D1::Point2F(0.0f, 0.0f);
    captureSizeDip_ = D2D1::SizeF(0.0f, 0.0f);
    lastLuminance_ = -1.0f;
    dirty_ = true;
}

void MediaPopupBackdrop::releaseGeometryAndLayer() {
    clip_.Reset();
    layer_.Reset();
}

void MediaPopupBackdrop::releaseDynamicBackground() {
    dynamicTintBrush_.Reset();
    dynamicBackgroundDirty_ = true;
}

void MediaPopupBackdrop::releaseAll() {
    releaseCaptureResources();
    releaseGeometryAndLayer();
    releaseDynamicBackground();
}

bool MediaPopupBackdrop::createGeometryAndLayer(ID2D1Factory* factory, ID2D1DeviceContext* rt,
                                                float widthDip, float heightDip,
                                                float cornerDip) {
    if (!factory || !rt)
        return false;
    clip_.Reset();
    layer_.Reset();
    if (FAILED(factory->CreateRoundedRectangleGeometry(
            D2D1::RoundedRect(D2D1::RectF(0.0f, 0.0f, widthDip, heightDip),
                              cornerDip, cornerDip),
            &clip_)) ||
        FAILED(rt->CreateLayer(&layer_))) {
        releaseGeometryAndLayer();
        return false;
    }
    return true;
}

bool MediaPopupBackdrop::ensureDynamicTintBrush(ID2D1DeviceContext* rt, D2D1_COLOR_F tintColor) {
    if (!dynamicBackgroundDirty_ && dynamicTintBrush_)
        return true;

    dynamicTintBrush_.Reset();
    if (!rt)
        return false;

    if (FAILED(rt->CreateSolidColorBrush(tintColor, &dynamicTintBrush_)) || !dynamicTintBrush_) {
        dynamicTintBrush_.Reset();
        return false;
    }
    dynamicBackgroundDirty_ = false;
    return true;
}

bool MediaPopupBackdrop::capture(HWND hwnd, HWND anchor, const RECT& cardRect, UINT dpi,
                                   ID2D1DeviceContext* rt, bool categoryTransitionActive,
                                   bool frostedActive, bool force, bool skipSelfHide,
                                   float blurSigmaDip) {
    if (!dirty_)
        return true;
    // 页面互切不改变窗口后方的场景；已有快照时直接复用，即使其他设置
    // 把 dirty 标记置上，也不能在可见转场中通过隐藏窗口重新抓屏。
    if (categoryTransitionActive && bmp_ && lastLuminance_ >= 0.0f) {
        dirty_ = false;
        return true;
    }

    dirty_ = false;
    if ((!force && !frostedActive) || !hwnd)
        return true;

    const int cardWidthPx = cardRect.right - cardRect.left;
    const int cardHeightPx = cardRect.bottom - cardRect.top;
    if (cardWidthPx <= 0 || cardHeightPx <= 0)
        return false;

    const float dipScale = static_cast<float>(dpi) / 96.0f;
    auto toDip = [dipScale](int px) { return static_cast<float>(px) / dipScale; };

    if (!(blurSigmaDip > 0.0f))
        blurSigmaDip = kBackdropBlurDip;
    // 采集范围按实际模糊半径外扩，Mica 的大半径模糊不会在卡片边缘出现硬边。
    const float paddingDip = std::max(kMinBackdropCapturePaddingDip, blurSigmaDip * 2.5f);
    const int padding = static_cast<int>(std::ceil(paddingDip * dipScale));
    const LONG desktopLeft = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const LONG desktopTop = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const LONG desktopRight = desktopLeft + GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const LONG desktopBottom = desktopTop + GetSystemMetrics(SM_CYVIRTUALSCREEN);
    // 在实际桌面范围内多采集三倍模糊半径，最终只显示中央的卡片区域。
    RECT captureRect{
        std::max(cardRect.left - padding, desktopLeft),
        std::max(cardRect.top - padding, desktopTop),
        std::min(cardRect.right + padding, desktopRight),
        std::min(cardRect.bottom + padding, desktopBottom)};
    RECT anchorRect{};
    const bool anchorVisible = anchor && anchor != hwnd && IsWindow(anchor) &&
                               IsWindowVisible(anchor) && GetWindowRect(anchor, &anchorRect);
    const bool anchorOverlapsCard = anchorVisible &&
                                    anchorRect.left < cardRect.right &&
                                    anchorRect.right > cardRect.left &&
                                    anchorRect.top < cardRect.bottom &&
                                    anchorRect.bottom > cardRect.top;
    // 额外采样只取卡片所在的一侧，不能为了取得外围像素而隐藏歌词窗口。
    // 靠近任务栏的一边由模糊的硬边界延伸，其余方向保留原有采样余量。
    if (anchorVisible && !anchorOverlapsCard &&
        anchorRect.left < captureRect.right && anchorRect.right > captureRect.left &&
        anchorRect.top < captureRect.bottom && anchorRect.bottom > captureRect.top) {
        if (anchorRect.top >= cardRect.bottom)
            captureRect.bottom = std::min(captureRect.bottom, anchorRect.top);
        else if (anchorRect.bottom <= cardRect.top)
            captureRect.top = std::max(captureRect.top, anchorRect.bottom);
        else if (anchorRect.left >= cardRect.right)
            captureRect.right = std::min(captureRect.right, anchorRect.left);
        else if (anchorRect.right <= cardRect.left)
            captureRect.left = std::max(captureRect.left, anchorRect.right);
    }

    const int width = captureRect.right - captureRect.left;
    const int height = captureRect.bottom - captureRect.top;
    if (width <= 0 || height <= 0)
        return false;
    const int cardLeft = cardRect.left - captureRect.left;
    const int cardTop = cardRect.top - captureRect.top;
    // 卡片部分拖出虚拟桌面时仍抓取与桌面的可见交集；屏幕外部分由圆角裁剪隐藏。

    // 首次显示时窗口本来是隐藏的；切换设置或主题时可能已经可见，
    // 临时隐藏它再抓取，避免把自己的卡片拍进背景图形成递归灰层。
    // 已设置 WDA_EXCLUDEFROMCAPTURE 的周期刷新路径无需隐藏，直接抓取背后内容。
    const bool restoreVisible = !skipSelfHide && IsWindowVisible(hwnd) != FALSE;
    if (restoreVisible)
        ShowWindow(hwnd, SW_HIDE);

    // 仅卡片本体确实覆盖歌词时才沿用原有的避让采样，外围采样不改变歌词显隐。
    if (anchorOverlapsCard)
        ShowWindow(anchor, SW_HIDE);

    // 只有实际隐藏过窗口才需要等合成器移除旧画面，避免无条件等待刷新周期。
    if (restoreVisible || anchorOverlapsCard)
        DwmFlush();

    auto restoreWindows = [&]() {
        if (anchorOverlapsCard)
            ShowWindow(anchor, SW_SHOWNA);
        if (restoreVisible)
            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    };

    if (!memoryDc_ || !dib_ || !pixels_ || captureWidthPx_ != width ||
        captureHeightPx_ != height) {
        releaseGdiCapture();
        HDC screenDc = GetDC(nullptr);
        if (!screenDc) {
            restoreWindows();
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
        dib_ = CreateDIBSection(screenDc, &bitmapInfo, DIB_RGB_COLORS, &pixels, nullptr, 0);
        memoryDc_ = dib_ ? CreateCompatibleDC(screenDc) : nullptr;
        if (memoryDc_ && dib_) {
            oldBitmap_ = SelectObject(memoryDc_, dib_);
            pixels_ = pixels;
            captureWidthPx_ = width;
            captureHeightPx_ = height;
        } else {
            releaseGdiCapture();
        }
        ReleaseDC(nullptr, screenDc);
        if (!memoryDc_ || !pixels_) {
            restoreWindows();
            return false;
        }
    }

    HDC screenDc = GetDC(nullptr);
    bool copied = false;
    if (screenDc) {
        copied = BitBlt(memoryDc_, 0, 0, width, height, screenDc, captureRect.left,
                        captureRect.top, SRCCOPY | CAPTUREBLT) != FALSE;
        ReleaseDC(nullptr, screenDc);
    }
    restoreWindows();
    if (!copied)
        return false;

    const auto* pixels = static_cast<const uint8_t*>(pixels_);
    // 只采样抓屏缓冲内可见的卡片交集，避免卡片越出屏幕后越界读取或误判亮度。
    const int visibleLeft = std::max(0, cardLeft);
    const int visibleTop = std::max(0, cardTop);
    const int visibleRight = std::min(width, cardLeft + cardWidthPx);
    const int visibleBottom = std::min(height, cardTop + cardHeightPx);
    const int visibleWidth = visibleRight - visibleLeft;
    const int visibleHeight = visibleBottom - visibleTop;
    if (visibleWidth > 0 && visibleHeight > 0) {
        const auto* visiblePixels =
            pixels + (static_cast<size_t>(visibleTop) * width + visibleLeft) * 4;
        constexpr int kSamplesX = 8;
        constexpr int kSamplesY = 8;
        uint8_t samples[kSamplesX * kSamplesY * 4]{};
        const int sampleW = std::min(kSamplesX, visibleWidth);
        const int sampleH = std::min(kSamplesY, visibleHeight);
        for (int y = 0; y < sampleH; ++y) {
            const int sy = std::min(visibleHeight - 1, (y * visibleHeight) / sampleH);
            for (int x = 0; x < sampleW; ++x) {
                const int sx = std::min(visibleWidth - 1, (x * visibleWidth) / sampleW);
                const uint8_t* src = visiblePixels + (static_cast<size_t>(sy) * width + sx) * 4;
                uint8_t* dst = samples + (y * sampleW + x) * 4;
                dst[0] = src[0];
                dst[1] = src[1];
                dst[2] = src[2];
                dst[3] = 255;
            }
        }
        lastLuminance_ = graphics::backdropLuminance(samples, sampleW, sampleH);
    }

    if (!rt)
        return false;
    const bool bitmapNeedsCreate = !bmp_ || bitmapWidthPx_ != width ||
                                   bitmapHeightPx_ != height || bitmapDpi_ != dpi;
    if (bitmapNeedsCreate) {
        bmp_.Reset();
        blur_.Reset();
        const auto props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
            static_cast<float>(dpi), static_cast<float>(dpi));
        if (FAILED(rt->CreateBitmap(
                D2D1::SizeU(static_cast<UINT>(width), static_cast<UINT>(height)), pixels,
                static_cast<UINT>(width * 4), &props, &bmp_)) ||
            !bmp_)
            return false;
        bitmapWidthPx_ = width;
        bitmapHeightPx_ = height;
        bitmapDpi_ = dpi;
        blurSigmaDip_ = 0.0f;
    } else {
        const D2D1_RECT_U fullRect{0, 0, static_cast<UINT>(width),
                                   static_cast<UINT>(height)};
        if (FAILED(bmp_->CopyFromMemory(&fullRect, pixels, static_cast<UINT32>(width * 4)))) {
            releaseCaptureResources();
            return false;
        }
    }

    if (!blur_ || blurSigmaDip_ != blurSigmaDip) {
        blur_.Reset();
        Microsoft::WRL::ComPtr<ID2D1Effect> blur;
        HRESULT hr = rt->CreateEffect(kGaussianBlurClsid, &blur);
        if (SUCCEEDED(hr) && blur) {
            blur->SetInput(0, bmp_.Get());
            hr = blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, blurSigmaDip);
            if (SUCCEEDED(hr))
                hr = blur->SetValue(D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION,
                                    D2D1_GAUSSIANBLUR_OPTIMIZATION_BALANCED);
            if (SUCCEEDED(hr))
                hr = blur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
            if (SUCCEEDED(hr))
                blur_ = std::move(blur);
        }
        if (blur_)
            blurSigmaDip_ = blurSigmaDip;
    }
    captureOffsetDip_ =
        D2D1::Point2F(toDip(captureRect.left - cardRect.left),
                      toDip(captureRect.top - cardRect.top));
    captureSizeDip_ = D2D1::SizeF(toDip(width), toDip(height));
    return true;
}

void MediaPopupBackdrop::drawBackdrop(ID2D1DeviceContext* rt, float widthDip, float heightDip,
                                      bool enabled, bool useCachedLayer) const {
    if (!enabled || !rt || (!blur_ && !bmp_))
        return;

    Microsoft::WRL::ComPtr<ID2D1Layer> temporaryLayer;
    ID2D1Layer* clipLayer = useCachedLayer ? layer_.Get() : nullptr;
    if (clip_ && !clipLayer && FAILED(rt->CreateLayer(&temporaryLayer)))
        return;
    clipLayer = clipLayer ? clipLayer : temporaryLayer.Get();
    const bool clipped = clip_ && clipLayer;
    if (clipped) {
        rt->PushLayer(D2D1::LayerParameters1(
                          D2D1::InfiniteRect(), clip_.Get(),
                          D2D1_ANTIALIAS_MODE_PER_PRIMITIVE),
                      clipLayer);
    } else {
        rt->PushAxisAlignedClip(D2D1::RectF(0.0f, 0.0f, widthDip, heightDip),
                                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    }
    if (blur_) {
        const D2D1_POINT_2F offset = captureOffsetDip_;
        rt->DrawImage(blur_.Get(), &offset, nullptr, D2D1_INTERPOLATION_MODE_LINEAR,
                      D2D1_COMPOSITE_MODE_SOURCE_OVER);
    } else if (bmp_) {
        rt->DrawBitmap(bmp_.Get(),
                       D2D1::RectF(captureOffsetDip_.x, captureOffsetDip_.y,
                                   captureOffsetDip_.x + captureSizeDip_.width,
                                   captureOffsetDip_.y + captureSizeDip_.height),
                       1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }
    if (clipped)
        rt->PopLayer();
    else
        rt->PopAxisAlignedClip();
}

void MediaPopupBackdrop::drawDynamicTint(ID2D1DeviceContext* rt, float widthDip, float heightDip,
                                         float cornerDip, bool enabled) const {
    if (!enabled || !rt || !dynamicTintBrush_)
        return;

    const auto card = D2D1::RoundedRect(D2D1::RectF(0.0f, 0.0f, widthDip, heightDip),
                                         cornerDip, cornerDip);
    rt->FillRoundedRectangle(card, dynamicTintBrush_.Get());
}

} // namespace media_popup_detail
