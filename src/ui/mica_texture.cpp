#include "ui/mica_texture.h"

#include "ui/fluent_theme.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace card_style {
namespace {

std::shared_ptr<const MicaFieldSnapshot> makeSyntheticField(const RECT& monitorRect,
                                                           bool dark) {
    auto field = std::make_shared<MicaFieldSnapshot>();
    field->monitorRect = monitorRect;
    const D2D1_COLOR_F windowBg = fluent::palette(fluent::ThemeTarget::Window).windowBg;
    const COLORREF accent = fluent::accentColor();
    const D2D1_COLOR_F accentColor(GetRValue(accent) / 255.0f, GetGValue(accent) / 255.0f,
                                   GetBValue(accent) / 255.0f, 1.0f);
    const D2D1_COLOR_F base = mixRgb(windowBg, accentColor, 0.14f);
    for (auto& color : field->colors)
        color = base;
    field->revision = 1;
    field->valid = true;
    (void)dark;
    return field;
}

} // namespace

MicaTexture::MicaTexture() = default;
MicaTexture::~MicaTexture() = default;

void MicaTexture::releaseDeviceResources() {
    bitmap_.Reset();
    brush_.Reset();
    device_.Reset();
    field_.reset();
    syntheticField_.reset();
    hasBuilt_ = false;
    valid_ = false;
}

bool MicaTexture::prepare(ID2D1DeviceContext* rt, const RECT& cardRectPx, UINT dpi,
                          MediaPopupBackground mode, bool dark) {
    if (!rt) {
        valid_ = false;
        return false;
    }
    Microsoft::WRL::ComPtr<ID2D1Device> device;
    rt->GetDevice(&device);
    if (device.Get() != device_.Get()) {
        bitmap_.Reset();
        brush_.Reset();
        device_ = device;
        hasBuilt_ = false;
        valid_ = false;
    }

    std::shared_ptr<const MicaFieldSnapshot> field = wallpaperFieldForRect(cardRectPx);
    if (!field || !field->valid) {
        HMONITOR monitor = MonitorFromRect(&cardRectPx, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        RECT monitorRect{};
        if (monitor && GetMonitorInfoW(monitor, &info))
            monitorRect = info.rcMonitor;
        if (!syntheticField_ || syntheticDark_ != dark ||
            !EqualRect(&syntheticMonitor_, &monitorRect)) {
            syntheticField_ = makeSyntheticField(monitorRect, dark);
            syntheticDark_ = dark;
            syntheticMonitor_ = monitorRect;
        }
        field = syntheticField_;
    }
    if (!field)
        return false;

    constexpr int W = MicaFieldSnapshot::kWidth;
    constexpr int H = MicaFieldSnapshot::kHeight;
    const bool needsBuild = !hasBuilt_ || !bitmap_ || !brush_ || field_.get() != field.get() ||
                            builtMode_ != mode || builtDark_ != dark;
    if (needsBuild) {
        std::array<uint8_t, W * H * 4> pixels{};
        for (size_t i = 0; i < field->colors.size(); ++i) {
            const D2D1_COLOR_F color = applyMicaRecipe(field->colors[i], mode, dark);
            luminanceGrid_[i] = colorLuminance(color);
            pixels[i * 4 + 0] = static_cast<uint8_t>(std::lround(std::clamp(color.b, 0.0f, 1.0f) * 255.0f));
            pixels[i * 4 + 1] = static_cast<uint8_t>(std::lround(std::clamp(color.g, 0.0f, 1.0f) * 255.0f));
            pixels[i * 4 + 2] = static_cast<uint8_t>(std::lround(std::clamp(color.r, 0.0f, 1.0f) * 255.0f));
            pixels[i * 4 + 3] = 255;
        }
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap;
        const D2D1_BITMAP_PROPERTIES1 bitmapProps = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);
        if (FAILED(rt->CreateBitmap(D2D1::SizeU(W, H), pixels.data(), W * 4, &bitmapProps,
                                    &bitmap)) ||
            !bitmap) {
            valid_ = false;
            return false;
        }
        Microsoft::WRL::ComPtr<ID2D1BitmapBrush> brush;
        const D2D1_BITMAP_BRUSH_PROPERTIES bitmapBrushProps = D2D1::BitmapBrushProperties(
            D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP,
            D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        if (FAILED(rt->CreateBitmapBrush(bitmap.Get(), &bitmapBrushProps, nullptr, &brush)) ||
            !brush) {
            valid_ = false;
            return false;
        }
        bitmap_ = bitmap;
        brush_ = brush;
        field_ = field;
        builtMode_ = mode;
        builtDark_ = dark;
        hasBuilt_ = true;
    }

    monitorRect_ = field->monitorRect;
    cardRectPx_ = cardRectPx;
    dpi_ = dpi;

    // 从预计算好的亮度网格双线性采样少量点，避免拖拽时逐帧遍历卡片覆盖区域。
    const float monW = static_cast<float>(std::max<LONG>(1, monitorRect_.right - monitorRect_.left));
    const float monH = static_cast<float>(std::max<LONG>(1, monitorRect_.bottom - monitorRect_.top));
    const auto sampleLuminance = [&](float u, float v) {
        const float fx = std::clamp(u, 0.0f, 1.0f) * static_cast<float>(W - 1);
        const float fy = std::clamp(v, 0.0f, 1.0f) * static_cast<float>(H - 1);
        const int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, W - 1);
        const int y0 = std::clamp(static_cast<int>(std::floor(fy)), 0, H - 1);
        const int x1 = std::min(x0 + 1, W - 1);
        const int y1 = std::min(y0 + 1, H - 1);
        const float wx = fx - static_cast<float>(x0);
        const float wy = fy - static_cast<float>(y0);
        const auto at = [&](int x, int y) {
            return luminanceGrid_[static_cast<size_t>(y * W + x)];
        };
        return (at(x0, y0) * (1.0f - wx) + at(x1, y0) * wx) * (1.0f - wy) +
               (at(x0, y1) * (1.0f - wx) + at(x1, y1) * wx) * wy;
    };
    const float u0 = std::clamp(static_cast<float>(cardRectPx.left - monitorRect_.left) / monW,
                                0.0f, 1.0f);
    const float v0 = std::clamp(static_cast<float>(cardRectPx.top - monitorRect_.top) / monH,
                                0.0f, 1.0f);
    const float u1 = std::clamp(static_cast<float>(cardRectPx.right - monitorRect_.left) / monW,
                                0.0f, 1.0f);
    const float v1 = std::clamp(static_cast<float>(cardRectPx.bottom - monitorRect_.top) / monH,
                                0.0f, 1.0f);
    const float um = (u0 + u1) * 0.5f;
    const float vm = (v0 + v1) * 0.5f;
    float sum = sampleLuminance(um, vm) * 2.0f;
    sum += sampleLuminance(u0, v0) + sampleLuminance(u1, v0) + sampleLuminance(u0, v1) +
           sampleLuminance(u1, v1);
    sum += sampleLuminance(um, v0) + sampleLuminance(um, v1) + sampleLuminance(u0, vm) +
           sampleLuminance(u1, vm);
    luminance_ = sum / 10.0f;
    valid_ = bitmap_ && brush_;
    return valid_;
}

void MicaTexture::draw(ID2D1DeviceContext* rt, const D2D1_ROUNDED_RECT& card) const {
    if (!rt || !valid_ || !brush_)
        return;
    const float scale = static_cast<float>(dpi_) / 96.0f;
    const float monW = static_cast<float>(std::max<LONG>(1, monitorRect_.right - monitorRect_.left));
    const float monH = static_cast<float>(std::max<LONG>(1, monitorRect_.bottom - monitorRect_.top));
    const float sx = monW / (static_cast<float>(MicaFieldSnapshot::kWidth) * scale);
    const float sy = monH / (static_cast<float>(MicaFieldSnapshot::kHeight) * scale);
    const float tx = -static_cast<float>(cardRectPx_.left - monitorRect_.left) / scale;
    const float ty = -static_cast<float>(cardRectPx_.top - monitorRect_.top) / scale;
    brush_->SetTransform(D2D1::Matrix3x2F(sx, 0.0f, 0.0f, sy, tx, ty));
    rt->FillRoundedRectangle(card, brush_.Get());
}

} // namespace card_style
