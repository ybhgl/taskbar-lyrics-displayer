#include "graphics/album_glow.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iterator>
#include <utility>

namespace graphics {
namespace {

constexpr double kFadeMs = 600.0;
// 帧调度暂停或刚恢复播放时的单次最大推进量，避免光斑一次跳过一大段轨迹。
constexpr double kMaxAdvanceStepMs = 100.0;
constexpr double kTwoPi = 6.283185307179586;
constexpr double kHighlightLoopSec = 6.0;

struct BlobMotion {
    float baseX, baseY;     // 轨迹中心，相对宽高
    float swingX, swingY;   // 摆动幅度，相对宽高
    float periodX, periodY; // 摆动周期，秒
    float phase;
    float radiusX, radiusY; // 光斑半径，相对宽高
};

constexpr BlobMotion kBlobMotions[] = {
    {0.20f, 0.35f, 0.24f, 0.32f, 7.0f, 5.5f, 0.0f, 0.46f, 1.00f},
    {0.78f, 0.62f, 0.26f, 0.34f, 8.0f, 6.5f, 1.7f, 0.42f, 0.95f},
    {0.50f, 0.22f, 0.32f, 0.36f, 9.5f, 4.5f, 3.1f, 0.38f, 0.90f},
    {0.36f, 0.80f, 0.30f, 0.30f, 5.5f, 8.5f, 4.4f, 0.36f, 0.85f},
};

double nowMs() {
    return std::chrono::duration<double, std::milli>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

D2D1_COLOR_F toColor(COLORREF color, float alpha) {
    return D2D1::ColorF(GetRValue(color) / 255.0f, GetGValue(color) / 255.0f,
                        GetBValue(color) / 255.0f, alpha);
}

D2D1_COLOR_F mixToward(COLORREF color, float target, float amount, float alpha) {
    const D2D1_COLOR_F base = toColor(color, alpha);
    return D2D1::ColorF(base.r + (target - base.r) * amount, base.g + (target - base.g) * amount,
                        base.b + (target - base.b) * amount, alpha);
}

void fillShape(ID2D1DeviceContext* rt, const AlbumGlowShape& shape, ID2D1Brush* brush) {
    if (shape.geometry)
        rt->FillGeometry(shape.geometry, brush);
    else
        rt->FillRoundedRectangle(shape.rounded, brush);
}

// u 为沿外接矩形周长的归一化位置，从左上角顺时针前进。
D2D1_POINT_2F perimeterPoint(const D2D1_RECT_F& box, double u) {
    const double w = box.right - box.left;
    const double h = box.bottom - box.top;
    double d = (u - std::floor(u)) * 2.0 * (w + h);
    if (d < w)
        return D2D1::Point2F(static_cast<float>(box.left + d), box.top);
    d -= w;
    if (d < h)
        return D2D1::Point2F(box.right, static_cast<float>(box.top + d));
    d -= h;
    if (d < w)
        return D2D1::Point2F(static_cast<float>(box.right - d), box.bottom);
    d -= w;
    return D2D1::Point2F(box.left, static_cast<float>(box.bottom - d));
}

} // namespace

void AlbumGlowPainter::Layer::release() {
    for (auto& blob : blobs)
        blob.Reset();
    highlight.Reset();
}

void AlbumGlowPainter::setPalette(const AlbumPalette& palette, bool animate) {
    if (hasPalette_ && current_.palette == palette)
        return;
    previous_.release();
    hasPrevious_ = animate && hasPalette_;
    if (hasPrevious_) {
        previous_ = std::move(current_);
        fadeStartMs_ = nowMs();
    }
    current_ = Layer{};
    current_.palette = palette;
    hasPalette_ = true;
}

void AlbumGlowPainter::advance(bool flowing) {
    const double now = nowMs();
    if (flowing && lastAdvanceMs_ > 0.0)
        flowMs_ += std::clamp(now - lastAdvanceMs_, 0.0, kMaxAdvanceStepMs);
    lastAdvanceMs_ = now;
}

double AlbumGlowPainter::fadeProgress() const {
    return std::clamp((nowMs() - fadeStartMs_) / kFadeMs, 0.0, 1.0);
}

bool AlbumGlowPainter::fading() const { return hasPrevious_ && fadeProgress() < 1.0; }

void AlbumGlowPainter::discardDeviceResources() {
    current_.release();
    previous_.release();
    fill_.Reset();
}

bool AlbumGlowPainter::ensureLayer(ID2D1DeviceContext* rt, Layer& layer) {
    if (layer.ready())
        return true;
    const auto properties = D2D1::RadialGradientBrushProperties(
        D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(0.0f, 0.0f), 1.0f, 1.0f);
    for (size_t i = 0; i < kBlobCount; ++i) {
        const COLORREF color = layer.palette[i];
        const D2D1_GRADIENT_STOP stops[] = {
            {0.0f, toColor(color, 0.95f)},
            {0.5f, toColor(color, 0.5f)},
            {1.0f, toColor(color, 0.0f)},
        };
        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> collection;
        if (FAILED(rt->CreateGradientStopCollection(stops, _countof(stops), &collection)) ||
            FAILED(rt->CreateRadialGradientBrush(properties, collection.Get(),
                                                 layer.blobs[i].ReleaseAndGetAddressOf()))) {
            layer.release();
            return false;
        }
    }
    const COLORREF accent = layer.palette[1];
    const D2D1_GRADIENT_STOP highlightStops[] = {
        {0.0f, mixToward(accent, 1.0f, 0.35f, 1.0f)},
        {1.0f, mixToward(accent, 1.0f, 0.35f, 0.0f)},
    };
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> collection;
    if (FAILED(rt->CreateGradientStopCollection(highlightStops, _countof(highlightStops),
                                                &collection)) ||
        FAILED(rt->CreateRadialGradientBrush(properties, collection.Get(),
                                             layer.highlight.ReleaseAndGetAddressOf()))) {
        layer.release();
        return false;
    }
    return true;
}

void AlbumGlowPainter::draw(ID2D1DeviceContext* rt, const AlbumGlowShape& shape,
                            const AlbumGlowStyle& style) {
    const D2D1_RECT_F& box = shape.rounded.rect;
    if (!rt || !hasPalette_ || box.right <= box.left || box.bottom <= box.top)
        return;
    if (!fill_ &&
        FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f),
                                         fill_.GetAddressOf())))
        return;
    if (!ensureLayer(rt, current_))
        return;
    const double progress = hasPrevious_ ? fadeProgress() : 1.0;
    if (progress >= 1.0 || !ensureLayer(rt, previous_)) {
        if (progress >= 1.0) {
            previous_.release();
            hasPrevious_ = false;
        }
        drawLayer(rt, current_, shape, style);
        return;
    }
    drawLayer(rt, previous_, shape, style);
    const float t = static_cast<float>(progress);
    const float eased = t * t * (3.0f - 2.0f * t);
    rt->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr,
                                         D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                         D2D1::IdentityMatrix(), eased),
                  nullptr);
    drawLayer(rt, current_, shape, style);
    rt->PopLayer();
}

void AlbumGlowPainter::drawLayer(ID2D1DeviceContext* rt, Layer& layer,
                                 const AlbumGlowShape& shape, const AlbumGlowStyle& style) {
    static_assert(std::size(kBlobMotions) == kBlobCount);
    const D2D1_RECT_F& box = shape.rounded.rect;
    const float w = box.right - box.left;
    const float h = box.bottom - box.top;
    const bool light = style.lightTheme;
    const float opacity = std::clamp(style.opacity, 0.0f, 1.0f);
    const double angle = flowMs_ / 1000.0 * kTwoPi;

    // 底色取面积最大的专辑色并压向主题明暗，保证光斑之间没有透明空洞。
    fill_->SetColor(mixToward(layer.palette[0], light ? 1.0f : 0.0f, light ? 0.55f : 0.6f,
                              opacity));
    fillShape(rt, shape, fill_.Get());

    const float blobAlpha = (light ? 0.70f : 0.85f) * opacity;
    for (size_t i = 0; i < kBlobCount; ++i) {
        const BlobMotion& motion = kBlobMotions[i];
        const float swingX = static_cast<float>(std::sin(angle / motion.periodX + motion.phase));
        const float swingY = static_cast<float>(std::cos(angle / motion.periodY + motion.phase));
        const float breath = 1.0f + 0.15f * static_cast<float>(std::sin(
                                            angle / (motion.periodX + motion.periodY) +
                                            motion.phase * 0.5f));
        auto* blob = layer.blobs[i].Get();
        blob->SetCenter(D2D1::Point2F(box.left + w * (motion.baseX + motion.swingX * swingX),
                                      box.top + h * (motion.baseY + motion.swingY * swingY)));
        blob->SetRadiusX(std::max(1.0f, w * motion.radiusX * breath));
        blob->SetRadiusY(std::max(1.0f, h * motion.radiusY * breath));
        blob->SetOpacity(blobAlpha);
        fillShape(rt, shape, blob);
    }

    // 主题遮罩让任务栏与卡片原有的深浅色文字保持可读。
    fill_->SetColor(light ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.36f * opacity)
                          : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.22f * opacity));
    fillShape(rt, shape, fill_.Get());

    // 边缘高光：两处光点沿周长缓慢移动，只点亮描边附近的一段。
    const float stroke = std::max(0.5f, style.strokeDip);
    const float radius = std::clamp((w + h) * 2.0f * 0.08f, 24.0f, 200.0f);
    const float highlightAlpha = (light ? 0.65f : 0.8f) * opacity;
    auto* highlight = layer.highlight.Get();
    highlight->SetRadiusX(radius);
    highlight->SetRadiusY(radius);
    D2D1_ROUNDED_RECT inner = shape.rounded;
    const float inset = stroke * 0.5f;
    inner.rect = D2D1::RectF(box.left + inset, box.top + inset, box.right - inset,
                             box.bottom - inset);
    inner.radiusX = std::max(0.0f, inner.radiusX - inset);
    inner.radiusY = std::max(0.0f, inner.radiusY - inset);
    if (shape.geometry)
        rt->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), shape.geometry), nullptr);
    const double loop = flowMs_ / 1000.0 / kHighlightLoopSec;
    for (int spot = 0; spot < 2; ++spot) {
        highlight->SetCenter(perimeterPoint(box, loop + spot * 0.5));
        highlight->SetOpacity(spot == 0 ? highlightAlpha : highlightAlpha * 0.55f);
        if (shape.geometry)
            rt->DrawGeometry(shape.geometry, highlight, stroke * 2.0f);
        else
            rt->DrawRoundedRectangle(inner, highlight, stroke);
    }
    if (shape.geometry)
        rt->PopLayer();
}

} // namespace graphics
