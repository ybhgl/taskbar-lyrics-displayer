#include "ui/taskbar/lyric_easter_eggs.h"
#include "ui/taskbar/lyric_easter_egg_math.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <iterator>
#include <utility>

namespace {
using lyric_egg_math::cubic;
using lyric_egg_math::kPi;
using lyric_egg_math::variation;

float easeOut(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
}

D2D1_COLOR_F withAlpha(D2D1_COLOR_F color, float alpha) {
    color.a = std::clamp(alpha, 0.0f, 1.0f);
    return color;
}

D2D1_COLOR_F darker(D2D1_COLOR_F color, float factor, float alpha) {
    return D2D1::ColorF(color.r * factor, color.g * factor, color.b * factor,
                        std::clamp(alpha, 0.0f, 1.0f));
}

using Geometry = Microsoft::WRL::ComPtr<ID2D1PathGeometry>;

template <typename Build>
Geometry buildGeometry(ID2D1Factory* factory, Build&& build) {
    Geometry shape;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(shape.GetAddressOf())) ||
        FAILED(shape->Open(sink.GetAddressOf())))
        return {};
    build(sink.Get());
    if (FAILED(sink->Close()))
        return {};
    return shape;
}

Geometry polygon(ID2D1Factory* factory, std::initializer_list<D2D1_POINT_2F> points) {
    return buildGeometry(factory, [&](ID2D1GeometrySink* sink) {
        auto it = points.begin();
        sink->BeginFigure(*it, D2D1_FIGURE_BEGIN_FILLED);
        for (++it; it != points.end(); ++it)
            sink->AddLine(*it);
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    });
}

Geometry bezierShape(ID2D1Factory* factory, D2D1_POINT_2F start,
                     std::initializer_list<D2D1_BEZIER_SEGMENT> curves) {
    return buildGeometry(factory, [&](ID2D1GeometrySink* sink) {
        sink->BeginFigure(start, D2D1_FIGURE_BEGIN_FILLED);
        for (const auto& curve : curves)
            sink->AddBezier(curve);
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    });
}

// 在窗口 DIP 中采样三次曲线，描边粗细不随缩放变化。
void strokeCubic(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush, D2D1_POINT_2F a,
                 D2D1_POINT_2F b, D2D1_POINT_2F c, D2D1_POINT_2F d, float width,
                 int samples = 10, ID2D1StrokeStyle* style = nullptr) {
    D2D1_POINT_2F from = a;
    for (int sample = 1; sample <= samples; ++sample) {
        const auto to = cubic(a, b, c, d, static_cast<float>(sample) / samples);
        target->DrawLine(from, to, brush, width, style);
        from = to;
    }
}
} // namespace

bool LyricEasterEggs::ensureNatureShapes(ID2D1DeviceContext* target) {
    if (crescent_ && maple_ && heart_ && boatHull_ && beam_ && arc_)
        return true;
    Microsoft::WRL::ComPtr<ID2D1Factory> factory;
    target->GetFactory(factory.GetAddressOf());
    if (!factory)
        return false;
    // 外圆半径 1，内圆半径 1 且圆心右移 0.55，两圆交点为 (0.275, ±0.9614)。
    auto crescent = buildGeometry(factory.Get(), [](ID2D1GeometrySink* sink) {
        sink->BeginFigure({0.275f, -0.9614f}, D2D1_FIGURE_BEGIN_FILLED);
        sink->AddArc(D2D1::ArcSegment({0.275f, 0.9614f}, D2D1::SizeF(1, 1), 0,
                                      D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                                      D2D1_ARC_SIZE_LARGE));
        sink->AddArc(D2D1::ArcSegment({0.275f, -0.9614f}, D2D1::SizeF(1, 1), 0,
                                      D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    });
    auto maple = polygon(factory.Get(), {
        {0.0f, -1.0f}, {0.12f, -0.62f}, {0.36f, -0.78f}, {0.30f, -0.40f}, {0.78f, -0.48f},
        {0.56f, -0.20f}, {0.92f, 0.02f}, {0.40f, 0.12f}, {0.48f, 0.38f}, {0.08f, 0.24f},
        {0.04f, 0.55f}, {-0.04f, 0.55f}, {-0.08f, 0.24f}, {-0.48f, 0.38f}, {-0.40f, 0.12f},
        {-0.92f, 0.02f}, {-0.56f, -0.20f}, {-0.78f, -0.48f}, {-0.30f, -0.40f},
        {-0.36f, -0.78f}, {-0.12f, -0.62f},
    });
    auto heart = bezierShape(factory.Get(), {0.0f, 0.90f}, {
        {{-0.10f, 0.80f}, {-1.00f, 0.25f}, {-1.00f, -0.25f}},
        {{-1.00f, -0.75f}, {-0.35f, -0.95f}, {0.0f, -0.45f}},
        {{0.35f, -0.95f}, {1.00f, -0.75f}, {1.00f, -0.25f}},
        {{1.00f, 0.25f}, {0.10f, 0.80f}, {0.0f, 0.90f}},
    });
    // 龙舟船身：船沿略向中间下凹，船头船尾上翘，吃水线为 y = 0。
    auto hull = bezierShape(factory.Get(), {-1.0f, -0.16f}, {
        {{-0.80f, 0.10f}, {-0.40f, 0.14f}, {0.0f, 0.14f}},
        {{0.45f, 0.14f}, {0.80f, 0.10f}, {0.95f, -0.12f}},
        {{0.60f, -0.08f}, {-0.60f, -0.08f}, {-1.0f, -0.16f}},
    });
    auto beam = polygon(factory.Get(), {{0.0f, 0.0f}, {1.0f, -0.5f}, {1.0f, 0.5f}});
    auto arc = buildGeometry(factory.Get(), [](ID2D1GeometrySink* sink) {
        sink->BeginFigure({-1.0f, 0.0f}, D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddArc(D2D1::ArcSegment({0.0f, -1.0f}, D2D1::SizeF(1, 1), 0,
                                      D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        sink->AddArc(D2D1::ArcSegment({1.0f, 0.0f}, D2D1::SizeF(1, 1), 0,
                                      D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
    });
    if (!crescent || !maple || !heart || !hull || !beam || !arc)
        return false;
    crescent_ = std::move(crescent);
    maple_ = std::move(maple);
    heart_ = std::move(heart);
    boatHull_ = std::move(hull);
    beam_ = std::move(beam);
    arc_ = std::move(arc);
    return true;
}

void LyricEasterEggs::drawMoon(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                               D2D1_RECT_F viewport, float age, float opacity, uint32_t seed,
                               bool full) {
    D2D1_MATRIX_3X2_F previous;
    target->GetTransform(&previous);
    const float h = viewport.bottom - viewport.top;
    const float w = viewport.right - viewport.left;
    const float unit = std::min(h, 72.0f);
    const float alpha = fade(age) * opacity;
    const float r = unit * 0.19f;
    const float cx = viewport.left + w * (0.70f + variation(seed, 0) * 0.16f);
    const float cy = viewport.top + h * 0.40f + (1.0f - easeOut(age / 600.0f)) * unit * 0.18f;
    const D2D1_POINT_2F center{cx, cy};
    for (const float scale : {2.1f, 1.6f, 1.25f}) {
        brush->SetColor(D2D1::ColorF(1.0f, 0.93f, 0.66f, alpha * 0.07f));
        target->FillEllipse(D2D1::Ellipse(center, r * scale, r * scale), brush);
    }
    if (full) {
        // 中秋满月：月面加环形山与玉兔剪影。
        brush->SetColor(D2D1::ColorF(0.99f, 0.91f, 0.62f, alpha * 0.95f));
        target->FillEllipse(D2D1::Ellipse(center, r, r), brush);
        brush->SetColor(D2D1::ColorF(0.90f, 0.80f, 0.52f, alpha * 0.45f));
        target->FillEllipse(D2D1::Ellipse({cx - r * 0.42f, cy - r * 0.38f}, r * 0.13f, r * 0.12f),
                            brush);
        target->FillEllipse(D2D1::Ellipse({cx - r * 0.12f, cy - r * 0.60f}, r * 0.07f, r * 0.07f),
                            brush);
        const auto rabbit = D2D1::ColorF(0.76f, 0.62f, 0.36f, alpha * 0.78f);
        brush->SetColor(rabbit);
        target->FillEllipse(D2D1::Ellipse({cx + r * 0.18f, cy + r * 0.30f}, r * 0.30f, r * 0.21f),
                            brush);
        target->FillEllipse(D2D1::Ellipse({cx - r * 0.12f, cy + r * 0.10f}, r * 0.15f, r * 0.14f),
                            brush);
        for (const float offset : {-0.20f, -0.07f}) {
            const D2D1_POINT_2F ear{cx + r * offset, cy - r * 0.12f};
            target->SetTransform(D2D1::Matrix3x2F::Rotation(offset < -0.1f ? -18.0f : 8.0f, ear) *
                                 previous);
            target->FillEllipse(D2D1::Ellipse(ear, r * 0.05f, r * 0.19f), brush);
        }
        target->SetTransform(previous);
        brush->SetColor(D2D1::ColorF(0.72f, 0.58f, 0.30f, alpha * 0.60f));
        target->DrawEllipse(D2D1::Ellipse(center, r, r), brush, 0.8f);
        return;
    }
    target->SetTransform(D2D1::Matrix3x2F::Scale(r, r) *
                         D2D1::Matrix3x2F::Rotation(-25.0f + variation(seed, 1) * 20.0f) *
                         D2D1::Matrix3x2F::Translation(cx, cy) * previous);
    brush->SetColor(D2D1::ColorF(0.99f, 0.92f, 0.64f, alpha * 0.95f));
    target->FillGeometry(crescent_.Get(), brush);
    brush->SetColor(D2D1::ColorF(0.72f, 0.58f, 0.30f, alpha * 0.65f));
    target->DrawGeometry(crescent_.Get(), brush, 0.8f / r);
    target->SetTransform(previous);
    for (uint32_t i = 0; i < 3; ++i) {
        const float twinkle = std::sin(age / 260.0f + i * 2.1f) * 0.5f + 0.5f;
        const D2D1_POINT_2F dot{cx - r * (1.6f + i * 0.7f), cy - r * (0.6f - i * 0.55f)};
        brush->SetColor(D2D1::ColorF(0.99f, 0.93f, 0.70f, alpha * twinkle * 0.85f));
        target->FillEllipse(D2D1::Ellipse(dot, 1.1f, 1.1f), brush);
    }
}

void LyricEasterEggs::drawSunshine(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                                   D2D1_RECT_F viewport, float age, float opacity,
                                   uint32_t seed) {
    D2D1_MATRIX_3X2_F previous;
    target->GetTransform(&previous);
    const float h = viewport.bottom - viewport.top;
    const float w = viewport.right - viewport.left;
    const float unit = std::min(h, 72.0f);
    const float alpha = fade(age) * opacity;
    // 太阳本体完整留在歌词区内，只有外圈光晕允许被上边缘裁切。
    const float fullR = unit * 0.16f;
    const float r = fullR * (0.6f + 0.4f * easeOut(age / 400.0f));
    const D2D1_POINT_2F center{viewport.left + unit * 0.40f, viewport.top + fullR * 1.35f};
    const float length = std::min(w * 0.55f, unit * 3.2f);
    // 光束从左上角向右下方斜射，缓慢转动并交替明暗。
    for (uint32_t i = 0; i < 6; ++i) {
        const float angle = 14.0f + i * 12.0f + age / 1000.0f * 6.0f;
        const float spread = length * 0.10f * (0.7f + variation(seed, i) * 0.6f);
        const float pulse = 0.10f + 0.08f * std::sin(age / 400.0f + i * 1.3f);
        target->SetTransform(D2D1::Matrix3x2F::Scale(length, spread) *
                             D2D1::Matrix3x2F::Rotation(angle) *
                             D2D1::Matrix3x2F::Translation(center.x, center.y) * previous);
        brush->SetColor(D2D1::ColorF(1.0f, 0.88f, 0.52f, alpha * pulse));
        target->FillGeometry(beam_.Get(), brush);
    }
    target->SetTransform(previous);
    for (const float scale : {2.0f, 1.5f}) {
        brush->SetColor(D2D1::ColorF(1.0f, 0.86f, 0.45f, alpha * 0.10f));
        target->FillEllipse(D2D1::Ellipse(center, r * scale, r * scale), brush);
    }
    brush->SetColor(D2D1::ColorF(1.0f, 0.80f, 0.36f, alpha * 0.92f));
    target->FillEllipse(D2D1::Ellipse(center, r, r), brush);
    brush->SetColor(D2D1::ColorF(0.80f, 0.55f, 0.20f, alpha * 0.60f));
    target->DrawEllipse(D2D1::Ellipse(center, r, r), brush, 0.8f);
}

void LyricEasterEggs::drawRainbow(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                                  D2D1_RECT_F viewport, float age, float opacity,
                                  uint32_t seed) {
    D2D1_MATRIX_3X2_F previous;
    target->GetTransform(&previous);
    const float h = viewport.bottom - viewport.top;
    const float w = viewport.right - viewport.left;
    const float unit = std::min(h, 72.0f);
    const float alpha = fade(age) * opacity;
    const float radius = std::min(w * 0.30f, unit * 1.6f);
    const float cx = viewport.left + w * (0.35f + variation(seed, 0) * 0.30f);
    const float cy = viewport.top + h * 0.16f + radius;
    const float band = unit * 0.032f;
    constexpr D2D1_COLOR_F colors[] = {
        {0.90f, 0.36f, 0.33f, 1}, {0.95f, 0.62f, 0.30f, 1}, {0.96f, 0.84f, 0.38f, 1},
        {0.45f, 0.74f, 0.45f, 1}, {0.36f, 0.60f, 0.86f, 1}, {0.56f, 0.45f, 0.78f, 1},
    };
    // 由左向右画出整道弧线，之后保持到淡出。
    const float left = cx - radius - band;
    const float reveal = easeOut(age / 700.0f) * (radius + band) * 2.0f;
    target->PushAxisAlignedClip(D2D1::RectF(left, viewport.top, left + reveal, viewport.bottom),
                                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    for (size_t i = 0; i < std::size(colors); ++i) {
        const float bandRadius = radius - static_cast<float>(i) * band;
        if (bandRadius <= band)
            break;
        target->SetTransform(D2D1::Matrix3x2F::Scale(bandRadius, bandRadius) *
                             D2D1::Matrix3x2F::Translation(cx, cy) * previous);
        brush->SetColor(withAlpha(colors[i], alpha * 0.55f));
        target->DrawGeometry(arc_.Get(), brush, band * 1.05f / bandRadius);
    }
    target->SetTransform(previous);
    target->PopAxisAlignedClip();
}

void LyricEasterEggs::drawLeaves(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                                 D2D1_RECT_F viewport, float age, float opacity, uint32_t seed) {
    D2D1_MATRIX_3X2_F previous;
    target->GetTransform(&previous);
    const float h = viewport.bottom - viewport.top;
    const float w = viewport.right - viewport.left;
    const float unit = std::min(h, 72.0f);
    constexpr D2D1_COLOR_F palette[] = {
        {0.86f, 0.47f, 0.20f, 1}, {0.78f, 0.28f, 0.20f, 1}, {0.90f, 0.66f, 0.25f, 1},
    };
    for (uint32_t i = 0; i < 7; ++i) {
        const float elapsed = age - i * 110.0f;
        if (elapsed < 0)
            continue;
        const float t = elapsed / (1500.0f + variation(seed, i + 10) * 400.0f);
        if (t > 1)
            continue;
        const float x = viewport.left + w * (0.06f + variation(seed, i) * 0.88f) +
                        std::sin(t * kPi * 2 + i) * unit * 0.14f + t * unit * 0.25f;
        const float y = viewport.top - unit * 0.15f + t * (h + unit * 0.30f);
        const float size = unit * (0.10f + variation(seed, i + 20) * 0.05f);
        // 绕竖轴翻转形成飘落时的翻面感。
        const float flip = std::cos(elapsed / 260.0f + i);
        const float flipX = std::fabs(flip) < 0.15f ? (flip < 0 ? -0.15f : 0.15f) : flip;
        const float alpha = fade(age) * opacity * std::clamp((1.0f - t) * 5.0f, 0.0f, 1.0f);
        target->SetTransform(D2D1::Matrix3x2F::Scale(size * flipX, size) *
                             D2D1::Matrix3x2F::Rotation(elapsed * (i % 2 == 0 ? 0.12f : -0.10f) +
                                                        i * 40.0f) *
                             D2D1::Matrix3x2F::Translation(x, y) * previous);
        const auto color = palette[(seed + i) % std::size(palette)];
        brush->SetColor(withAlpha(color, alpha * 0.92f));
        target->FillGeometry(maple_.Get(), brush);
        brush->SetColor(darker(color, 0.62f, alpha * 0.75f));
        target->DrawGeometry(maple_.Get(), brush, 0.6f / size);
        target->DrawLine({0.0f, 0.55f}, {0.0f, -0.62f}, brush, 0.6f / size);
    }
    target->SetTransform(previous);
}

void LyricEasterEggs::drawFireflies(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                                    D2D1_RECT_F viewport, float age, float opacity,
                                    uint32_t seed) {
    const float h = viewport.bottom - viewport.top;
    const float w = viewport.right - viewport.left;
    const float unit = std::min(h, 72.0f);
    for (uint32_t i = 0; i < 10; ++i) {
        const float phase = variation(seed, i + 20) * 2.0f * kPi;
        const float baseX = viewport.left + w * (0.08f + variation(seed, i) * 0.84f);
        const float baseY = viewport.top + h * (0.25f + variation(seed, i + 10) * 0.55f);
        const D2D1_POINT_2F center{
            baseX + std::sin(age / 700.0f + phase) * unit * 0.22f +
                std::sin(age / 310.0f + phase * 2.0f) * unit * 0.05f,
            baseY + std::cos(age / 820.0f + phase) * unit * 0.12f};
        const float wave =
            std::sin(age / (380.0f + variation(seed, i + 30) * 220.0f) + phase) * 0.5f + 0.5f;
        const float alpha = fade(age) * opacity * (0.35f + 0.65f * wave * wave);
        brush->SetColor(D2D1::ColorF(0.86f, 0.95f, 0.42f, alpha * 0.16f));
        target->FillEllipse(D2D1::Ellipse(center, unit * 0.07f, unit * 0.07f), brush);
        brush->SetColor(D2D1::ColorF(0.92f, 0.98f, 0.55f, alpha * 0.35f));
        target->FillEllipse(D2D1::Ellipse(center, unit * 0.035f, unit * 0.035f), brush);
        const float core = std::max(1.1f, unit * 0.016f);
        brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 0.80f, alpha));
        target->FillEllipse(D2D1::Ellipse(center, core, core), brush);
    }
}

void LyricEasterEggs::drawMeteors(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                                  D2D1_RECT_F viewport, float age, float opacity, uint32_t seed) {
    const float h = viewport.bottom - viewport.top;
    const float w = viewport.right - viewport.left;
    const float unit = std::min(h, 72.0f);
    const float travel = std::min(w * 0.45f, unit * 3.0f);
    const D2D1_POINT_2F direction{-0.92f, 0.40f};
    for (uint32_t i = 0; i < 3; ++i) {
        const float elapsed = age - (i * 520.0f + variation(seed, i + 10) * 120.0f);
        constexpr float duration = 700.0f;
        if (elapsed < 0 || elapsed > duration)
            continue;
        const float t = elapsed / duration;
        const float progress = 1.0f - (1.0f - t) * (1.0f - t);
        const D2D1_POINT_2F start{viewport.left + w * (0.45f + variation(seed, i) * 0.50f),
                                  viewport.top - unit * 0.05f};
        const D2D1_POINT_2F head{start.x + direction.x * travel * progress,
                                 start.y + direction.y * travel * progress};
        const float tail = unit * 0.9f * (std::sin(t * kPi) * 0.7f + 0.3f);
        const float alpha = fade(age) * opacity * std::clamp((1.0f - t) * 3.0f, 0.0f, 1.0f);
        constexpr int segments = 10;
        for (int layer = 0; layer < 2; ++layer) {
            for (int k = 0; k < segments; ++k) {
                const float k0 = static_cast<float>(k) / segments;
                const float k1 = static_cast<float>(k + 1) / segments;
                const D2D1_POINT_2F from{head.x - direction.x * tail * k0,
                                         head.y - direction.y * tail * k0};
                const D2D1_POINT_2F to{head.x - direction.x * tail * k1,
                                       head.y - direction.y * tail * k1};
                const float strength = std::pow(1.0f - k0, 1.5f);
                const float width = 1.6f * (1.0f - k0) + 0.4f;
                // 暗色底衬保证浅色任务栏上也能看清尾迹。
                brush->SetColor(layer == 0
                    ? D2D1::ColorF(0.35f, 0.45f, 0.65f, alpha * strength * 0.45f)
                    : D2D1::ColorF(0.92f, 0.96f, 1.0f, alpha * strength));
                target->DrawLine(from, to, brush, layer == 0 ? width + 1.0f : width);
            }
        }
        brush->SetColor(D2D1::ColorF(0.92f, 0.96f, 1.0f, alpha * 0.25f));
        target->FillEllipse(D2D1::Ellipse(head, 3.5f, 3.5f), brush);
        brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, alpha));
        target->FillEllipse(D2D1::Ellipse(head, 1.6f, 1.6f), brush);
    }
}

void LyricEasterEggs::drawBirds(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                                D2D1_RECT_F viewport, float age, float opacity, uint32_t seed) {
    const float h = viewport.bottom - viewport.top;
    const float w = viewport.right - viewport.left;
    const float unit = std::min(h, 72.0f);
    const float lift = (variation(seed, 0) - 0.5f) * unit * 0.12f;
    for (uint32_t i = 0; i < 4; ++i) {
        const float elapsed = age - i * 120.0f;
        if (elapsed < 0)
            continue;
        const float t = std::clamp(elapsed / 2100.0f, 0.0f, 1.0f);
        // 人字形队列自左向右飞过，领头鸟在最前。
        const float x = viewport.left - unit * 0.6f + t * (w + unit * 1.2f) - i * unit * 0.38f;
        const float y = viewport.top + h * 0.34f + lift +
                        std::fabs(static_cast<float>(i) - 1.5f) * unit * 0.08f +
                        std::sin(elapsed / 300.0f + i) * unit * 0.03f;
        const float size = unit * (0.13f - i * 0.01f);
        const float flap = std::sin(elapsed / 110.0f + i * 0.9f);
        const float alpha = fade(elapsed) * opacity;
        brush->SetColor(D2D1::ColorF(0.26f, 0.30f, 0.36f, alpha * 0.90f));
        for (const float side : {-1.0f, 1.0f}) {
            auto point = [&](float px, float py) {
                return D2D1::Point2F(x + side * px * size, y + py * size);
            };
            strokeCubic(target, brush, point(0.0f, 0.12f), point(0.25f, -0.45f * flap),
                        point(0.60f, -0.55f * flap), point(1.0f, 0.10f * flap), 1.35f, 8);
        }
    }
}

void LyricEasterEggs::drawBalloons(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                                   D2D1_RECT_F viewport, float age, float opacity,
                                   uint32_t seed) {
    const float h = viewport.bottom - viewport.top;
    const float w = viewport.right - viewport.left;
    const float unit = std::min(h, 72.0f);
    constexpr D2D1_COLOR_F palette[] = {
        {0.88f, 0.36f, 0.38f, 1}, {0.95f, 0.75f, 0.32f, 1},
        {0.40f, 0.62f, 0.86f, 1}, {0.58f, 0.78f, 0.48f, 1},
    };
    const float rx = unit * 0.13f;
    const float ry = unit * 0.16f;
    for (uint32_t i = 0; i < 3; ++i) {
        const float elapsed = age - i * 150.0f;
        if (elapsed < 0)
            continue;
        const float t = std::clamp(elapsed / 2200.0f, 0.0f, 1.0f);
        const float x = viewport.left + w * (0.20f + i * 0.30f + (variation(seed, i) - 0.5f) * 0.12f) +
                        std::sin(elapsed / 450.0f + i) * unit * 0.07f;
        const float y = viewport.bottom + unit * 0.5f - t * (h + unit * 1.0f);
        const float alpha = fade(elapsed) * opacity;
        const auto color = palette[(seed + i) % std::size(palette)];
        brush->SetColor(D2D1::ColorF(0.45f, 0.45f, 0.48f, alpha * 0.70f));
        D2D1_POINT_2F from{x, y + ry};
        for (int k = 1; k <= 6; ++k) {
            const D2D1_POINT_2F to{
                x + std::sin(k * 0.9f + elapsed / 200.0f) * unit * 0.03f,
                y + ry + unit * 0.40f * k / 6.0f};
            target->DrawLine(from, to, brush, 0.7f);
            from = to;
        }
        brush->SetColor(withAlpha(color, alpha * 0.92f));
        target->FillEllipse(D2D1::Ellipse({x, y}, rx, ry), brush);
        brush->SetColor(darker(color, 0.65f, alpha * 0.80f));
        target->DrawEllipse(D2D1::Ellipse({x, y}, rx, ry), brush, 0.8f);
        target->FillEllipse(D2D1::Ellipse({x, y + ry + 0.8f}, 1.3f, 1.0f), brush);
        brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, alpha * 0.45f));
        target->FillEllipse(D2D1::Ellipse({x - rx * 0.35f, y - ry * 0.40f}, rx * 0.22f, ry * 0.30f),
                            brush);
    }
}

void LyricEasterEggs::drawHearts(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                                 D2D1_RECT_F viewport, float age, float opacity, uint32_t seed) {
    D2D1_MATRIX_3X2_F previous;
    target->GetTransform(&previous);
    const float h = viewport.bottom - viewport.top;
    const float w = viewport.right - viewport.left;
    const float unit = std::min(h, 72.0f);
    constexpr D2D1_COLOR_F palette[] = {
        {0.91f, 0.40f, 0.50f, 1}, {0.95f, 0.55f, 0.62f, 1}, {0.84f, 0.30f, 0.42f, 1},
    };
    for (uint32_t i = 0; i < 6; ++i) {
        const float elapsed = age - i * 160.0f;
        constexpr float life = 1500.0f;
        if (elapsed < 0 || elapsed > life)
            continue;
        const float t = elapsed / life;
        const float seconds = elapsed / 1000.0f;
        // 弹出时轻微过冲再回到原尺寸，之后上浮淡出。
        const float pop = 1.0f - std::exp(-7.0f * seconds) * std::cos(14.0f * seconds);
        const float size = unit * (0.09f + variation(seed, i + 10) * 0.04f) * pop;
        if (size <= 0.1f)
            continue;
        const float x = viewport.left + w * (0.15f + variation(seed, i) * 0.70f);
        const float y = viewport.top + h * (0.70f + variation(seed, i + 20) * 0.15f) -
                        t * unit * 0.55f;
        const float alpha = fade(age) * opacity * std::clamp(t * 6.0f, 0.0f, 1.0f) *
                            std::clamp((1.0f - t) * 3.0f, 0.0f, 1.0f);
        const float rotation =
            (variation(seed, i + 30) - 0.5f) * 24.0f + std::sin(elapsed / 300.0f) * 6.0f;
        target->SetTransform(D2D1::Matrix3x2F::Scale(size, size) *
                             D2D1::Matrix3x2F::Rotation(rotation) *
                             D2D1::Matrix3x2F::Translation(x, y) * previous);
        const auto color = palette[(seed + i) % std::size(palette)];
        brush->SetColor(withAlpha(color, alpha * 0.92f));
        target->FillGeometry(heart_.Get(), brush);
        brush->SetColor(D2D1::ColorF(0.62f, 0.20f, 0.30f, alpha * 0.70f));
        target->DrawGeometry(heart_.Get(), brush, 0.8f / size);
        brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, alpha * 0.50f));
        target->FillEllipse(D2D1::Ellipse({-0.45f, -0.35f}, 0.16f, 0.12f), brush);
    }
    target->SetTransform(previous);
}

void LyricEasterEggs::drawFireworks(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                                    D2D1_RECT_F viewport, float age, float opacity,
                                    uint32_t seed, bool festive) {
    const float h = viewport.bottom - viewport.top;
    const float w = viewport.right - viewport.left;
    const float unit = std::min(h, 72.0f);
    constexpr D2D1_COLOR_F colorful[] = {
        {0.95f, 0.45f, 0.40f, 1}, {0.45f, 0.70f, 0.95f, 1}, {0.95f, 0.82f, 0.40f, 1},
        {0.70f, 0.55f, 0.92f, 1}, {0.50f, 0.85f, 0.60f, 1},
    };
    // 元旦、春节和国庆期间改用红金配色。
    constexpr D2D1_COLOR_F redGold[] = {
        {0.92f, 0.22f, 0.18f, 1}, {0.98f, 0.78f, 0.30f, 1},
        {0.95f, 0.40f, 0.25f, 1}, {1.0f, 0.88f, 0.55f, 1},
    };
    const D2D1_COLOR_F* palette = festive ? redGold : colorful;
    const size_t paletteSize = festive ? std::size(redGold) : std::size(colorful);
    for (uint32_t b = 0; b < 3; ++b) {
        const float elapsed = age - (b * 420.0f + variation(seed, b) * 120.0f);
        if (elapsed < 0)
            continue;
        const D2D1_POINT_2F center{
            viewport.left + w * (0.20f + b * 0.30f + (variation(seed, b + 5) - 0.5f) * 0.12f),
            viewport.top + h * (0.30f + variation(seed, b + 9) * 0.20f)};
        const float alphaBase = fade(age) * opacity;
        constexpr float riseMs = 320.0f;
        if (elapsed < riseMs) {
            const float y = viewport.bottom + (center.y - viewport.bottom) * easeOut(elapsed / riseMs);
            brush->SetColor(D2D1::ColorF(1.0f, 0.85f, 0.55f, alphaBase * 0.80f));
            target->DrawLine({center.x, y + unit * 0.18f}, {center.x, y}, brush, 1.1f);
            continue;
        }
        constexpr float life = 1100.0f;
        const float burst = (elapsed - riseMs) / life;
        if (burst > 1)
            continue;
        const float expand = easeOut(burst);
        const float radius = unit * (0.30f + variation(seed, b + 12) * 0.10f) * expand;
        const float drop = burst * burst * unit * 0.18f;
        const float alpha = alphaBase * std::pow(1.0f - burst, 1.2f);
        const auto primary = palette[(seed + b) % paletteSize];
        const auto secondary = palette[(seed + b + 1) % paletteSize];
        constexpr int particles = 14;
        for (int p = 0; p < particles; ++p) {
            const float angle = p * 2.0f * kPi / particles + variation(seed, b + 20) * kPi;
            const D2D1_POINT_2F dir{std::cos(angle), std::sin(angle)};
            const D2D1_POINT_2F tip{center.x + dir.x * radius, center.y + dir.y * radius + drop};
            const D2D1_POINT_2F tail{center.x + dir.x * radius * 0.6f,
                                     center.y + dir.y * radius * 0.6f + drop * 0.8f};
            const auto color = p % 2 == 0 ? primary : secondary;
            brush->SetColor(withAlpha(color, alpha * 0.90f));
            target->DrawLine(tail, tip, brush, 1.3f);
            brush->SetColor(withAlpha(color, alpha));
            target->FillEllipse(D2D1::Ellipse(tip, 1.2f, 1.2f), brush);
        }
        if (burst < 0.15f) {
            const float flash = unit * 0.08f * (1.0f - burst / 0.15f);
            brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 0.95f, alphaBase));
            target->FillEllipse(D2D1::Ellipse(center, flash, flash), brush);
        }
    }
}

void LyricEasterEggs::drawLanterns(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                                   D2D1_RECT_F viewport, float age, float opacity,
                                   uint32_t seed) {
    D2D1_MATRIX_3X2_F previous;
    target->GetTransform(&previous);
    const float h = viewport.bottom - viewport.top;
    const float unit = std::min(h, 72.0f);
    const float alpha = fade(age) * opacity;
    const float rx = unit * 0.17f;
    const float ry = unit * 0.14f;
    const float cap = unit * 0.035f;
    const auto red = D2D1::ColorF(0.83f, 0.16f, 0.14f, alpha * 0.95f);
    const auto gold = D2D1::ColorF(0.90f, 0.68f, 0.28f, alpha * 0.95f);
    for (int side = 0; side < 2; ++side) {
        const float pivotX = side == 0 ? viewport.left + unit * 0.55f : viewport.right - unit * 0.55f;
        const D2D1_POINT_2F pivot{pivotX, viewport.top};
        const float seconds = std::max(0.0f, age - side * 90.0f) / 1000.0f;
        // 从上方落下后轻微回弹，再按单摆左右摇晃。
        const float drop = 1.0f - std::exp(-6.0f * seconds) * std::cos(10.0f * seconds);
        const float swing = std::sin(age / 520.0f + side * 1.3f + variation(seed, side) * kPi) * 7.0f;
        const float cy = viewport.top + unit * 0.40f * drop;
        target->SetTransform(D2D1::Matrix3x2F::Rotation(swing, pivot) * previous);
        brush->SetColor(D2D1::ColorF(0.55f, 0.35f, 0.20f, alpha * 0.80f));
        target->DrawLine(pivot, {pivotX, cy - ry - cap}, brush, 0.8f);
        brush->SetColor(D2D1::ColorF(1.0f, 0.55f, 0.25f, alpha * 0.14f));
        target->FillEllipse(D2D1::Ellipse({pivotX, cy}, rx * 1.6f, ry * 1.6f), brush);
        brush->SetColor(gold);
        target->FillRectangle(D2D1::RectF(pivotX - rx * 0.45f, cy - ry - cap,
                                          pivotX + rx * 0.45f, cy - ry + cap * 0.4f), brush);
        target->FillRectangle(D2D1::RectF(pivotX - rx * 0.45f, cy + ry - cap * 0.4f,
                                          pivotX + rx * 0.45f, cy + ry + cap), brush);
        brush->SetColor(red);
        target->FillEllipse(D2D1::Ellipse({pivotX, cy}, rx, ry), brush);
        brush->SetColor(D2D1::ColorF(0.58f, 0.08f, 0.08f, alpha * 0.70f));
        target->DrawEllipse(D2D1::Ellipse({pivotX, cy}, rx, ry), brush, 0.8f);
        target->DrawEllipse(D2D1::Ellipse({pivotX, cy}, rx * 0.55f, ry), brush, 0.7f);
        target->DrawEllipse(D2D1::Ellipse({pivotX, cy}, rx * 0.15f, ry), brush, 0.7f);
        brush->SetColor(gold);
        for (int k = -1; k <= 1; ++k) {
            const float x = pivotX + k * rx * 0.18f;
            const float sway = std::sin(age / 300.0f + k + side) * unit * 0.02f;
            target->DrawLine({x, cy + ry + cap}, {x + sway, cy + ry + cap + unit * 0.12f}, brush,
                             0.8f);
        }
    }
    target->SetTransform(previous);
}

void LyricEasterEggs::drawDragonBoat(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                                     D2D1_RECT_F viewport, float age, float opacity,
                                     uint32_t seed, bool compact) {
    D2D1_MATRIX_3X2_F previous;
    target->GetTransform(&previous);
    const float h = viewport.bottom - viewport.top;
    const float w = viewport.right - viewport.left;
    const float unit = std::min(h, 72.0f);
    const float alpha = fade(age) * opacity;
    Microsoft::WRL::ComPtr<ID2D1Factory> factory;
    target->GetFactory(factory.GetAddressOf());
    if (!factory || alpha <= 0.0f)
        return;
    ID2D1StrokeStyle* const round = roundStroke(target);
    const float s = unit * (compact ? 0.40f : 0.56f);
    const float t = age / static_cast<float>(kDurationMs);
    const float x = viewport.left - s * 1.5f + t * (w + s * 3.0f);
    const float waterY = viewport.bottom - unit * (compact ? 0.13f : 0.16f) +
                         std::sin(age / 260.0f + variation(seed, 3) * kPi) * unit * 0.012f;
    const float tilt = std::sin(age / 340.0f) * 1.5f;
    const auto boat = D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Rotation(tilt) *
                      D2D1::Matrix3x2F::Translation(x, waterY);
    // 局部坐标中船长约 2，px 把屏幕像素换算为局部单位，保持细节线条粗细稳定。
    const float px = 1.0f / s;
    auto ink = [&](float r, float g, float b, float a = 1.0f) {
        brush->SetColor(D2D1::ColorF(r, g, b, alpha * a));
    };
    auto goldInk = [&](float a = 0.95f) { ink(0.95f, 0.74f, 0.30f, a); };
    auto darkRedInk = [&](float a = 0.85f) { ink(0.45f, 0.10f, 0.08f, a); };
    // 全船统一划桨节拍：pull 为 -1 时入水、1 时出水。
    const float beat = age / 160.0f;
    const float pull = std::sin(beat);
    target->SetTransform(boat * previous);

    // 船身之后的内容会被船身遮住下半部分：舵桨、旗帜、桨、桨手和鼓。
    if (!compact) {
        ink(0.52f, 0.34f, 0.18f, 0.95f);
        target->DrawLine({-0.80f, -0.36f}, {-1.12f, 0.10f}, brush, 2.0f * px, round);
    }
    {
        const float poleX = -0.86f;
        ink(0.38f, 0.26f, 0.16f, 0.95f);
        target->DrawLine({poleX, -0.12f}, {poleX, -0.70f}, brush, 1.2f * px, round);
        const float flutter = std::sin(age / 150.0f) * 0.035f;
        const float flutter2 = std::sin(age / 150.0f + 1.4f) * 0.03f;
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> flag;
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(factory->CreatePathGeometry(flag.GetAddressOf())) &&
            SUCCEEDED(flag->Open(sink.GetAddressOf()))) {
            sink->BeginFigure({poleX, -0.70f}, D2D1_FIGURE_BEGIN_FILLED);
            sink->AddBezier(D2D1::BezierSegment({poleX - 0.10f, -0.70f + flutter},
                                                {poleX - 0.20f, -0.64f - flutter2},
                                                {poleX - 0.30f, -0.61f + flutter}));
            sink->AddBezier(D2D1::BezierSegment({poleX - 0.20f, -0.56f + flutter2},
                                                {poleX - 0.10f, -0.53f - flutter},
                                                {poleX, -0.52f}));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(sink->Close())) {
                ink(0.98f, 0.82f, 0.28f, 0.95f);
                target->FillGeometry(flag.Get(), brush);
                ink(0.82f, 0.22f, 0.16f, 0.90f);
                target->DrawGeometry(flag.Get(), brush, 0.9f * px, round);
            }
        }
    }
    constexpr float fullRowers[] = {-0.50f, -0.22f, 0.06f, 0.34f};
    constexpr float compactRowers[] = {-0.42f, -0.05f, 0.32f};
    const float* rowerX = compact ? compactRowers : fullRowers;
    const size_t rowerCount = compact ? std::size(compactRowers) : std::size(fullRowers);
    auto drawFigure = [&](float cx, float lean, D2D1_COLOR_F shirt) {
        const D2D1_POINT_2F hip{cx, -0.08f};
        target->SetTransform(D2D1::Matrix3x2F::Rotation(lean, hip) * boat * previous);
        const auto body = D2D1::RoundedRect(D2D1::RectF(cx - 0.05f, -0.27f, cx + 0.05f, -0.04f),
                                            0.035f, 0.035f);
        brush->SetColor(D2D1::ColorF(shirt.r, shirt.g, shirt.b, alpha * 0.97f));
        target->FillRoundedRectangle(body, brush);
        ink(shirt.r * 0.55f, shirt.g * 0.55f, shirt.b * 0.55f, 0.80f);
        target->DrawRoundedRectangle(body, brush, 0.7f * px);
        const D2D1_POINT_2F head{cx + 0.01f, -0.335f};
        ink(0.96f, 0.80f, 0.64f, 0.97f);
        target->FillEllipse(D2D1::Ellipse(head, 0.055f, 0.055f), brush);
        ink(0.32f, 0.22f, 0.16f, 0.85f);
        target->DrawEllipse(D2D1::Ellipse(head, 0.055f, 0.055f), brush, 0.7f * px);
        ink(0.86f, 0.18f, 0.14f, 0.95f);
        target->DrawLine({head.x - 0.052f, head.y - 0.018f}, {head.x + 0.052f, head.y - 0.018f},
                         brush, 1.3f * px, round);
    };
    const auto shirt = D2D1::ColorF(0.98f, 0.80f, 0.26f);
    for (size_t k = 0; k < rowerCount; ++k) {
        const float rx = rowerX[k];
        const float lean = -pull * 9.0f;
        // 桨只露出船沿以上的部分，入水的一段被船身遮住，避免看起来像腿。
        target->SetTransform(D2D1::Matrix3x2F::Rotation(lean, {rx, -0.08f}) * boat * previous);
        const D2D1_POINT_2F grip{rx + 0.07f + pull * 0.03f, -0.30f};
        const D2D1_POINT_2F blade{rx - 0.06f + pull * 0.12f, 0.08f};
        ink(0.66f, 0.47f, 0.26f, 0.95f);
        target->DrawLine(grip, blade, brush, 1.4f * px, round);
        drawFigure(rx, lean, shirt);
    }
    if (!compact) {
        // 船头鼓手面向桨手击鼓，鼓槌与划桨同一节拍。
        const D2D1_POINT_2F drum{0.56f, -0.15f};
        target->SetTransform(boat * previous);
        ink(0.82f, 0.18f, 0.14f, 0.97f);
        target->FillEllipse(D2D1::Ellipse(drum, 0.065f, 0.055f), brush);
        goldInk();
        target->DrawEllipse(D2D1::Ellipse(drum, 0.065f, 0.055f), brush, 1.0f * px);
        drawFigure(0.70f, 4.0f, D2D1::ColorF(0.96f, 0.96f, 0.92f));
        target->SetTransform(boat * previous);
        const float hit = std::max(0.0f, std::sin(beat * 2.0f));
        ink(0.52f, 0.34f, 0.18f, 0.95f);
        target->DrawLine({0.66f, -0.20f}, {0.58f, -0.24f + hit * 0.05f}, brush, 1.1f * px, round);
        drawFigure(-0.76f, -3.0f, D2D1::ColorF(0.86f, 0.24f, 0.18f));
    }

    target->SetTransform(boat * previous);
    ink(0.80f, 0.20f, 0.16f, 0.97f);
    target->FillGeometry(boatHull_.Get(), brush);
    darkRedInk();
    target->DrawGeometry(boatHull_.Get(), brush, 0.9f * px, round);
    // 船侧金色鳞片纹与船沿金边。
    goldInk(0.85f);
    for (float sx = -0.74f; sx <= 0.70f; sx += 0.12f) {
        target->SetTransform(D2D1::Matrix3x2F::Scale(0.055f, -0.045f) *
                             D2D1::Matrix3x2F::Translation(sx, 0.0f) * boat * previous);
        target->DrawGeometry(arc_.Get(), brush, 0.8f * px / 0.05f);
    }
    target->SetTransform(boat * previous);
    goldInk();
    strokeCubic(target, brush, {0.95f, -0.12f}, {0.60f, -0.08f}, {-0.60f, -0.08f},
                {-1.0f, -0.16f}, 1.5f * px, 16, round);
    strokeCubic(target, brush, {-0.88f, 0.06f}, {-0.40f, 0.12f}, {0.40f, 0.12f},
                {0.84f, 0.05f}, 0.9f * px, 14, round);

    // 船尾龙尾：由粗到细向上卷起，末端是金色尾鳍。
    {
        const D2D1_POINT_2F a{-0.98f, -0.15f}, b{-1.10f, -0.24f}, c{-1.18f, -0.40f},
            d{-1.07f, -0.52f};
        constexpr int segments = 12;
        for (int pass = 0; pass < 2; ++pass) {
            for (int k = 0; k < segments; ++k) {
                const float u0 = static_cast<float>(k) / segments;
                const float u1 = static_cast<float>(k + 1) / segments;
                const float width = 0.085f * (1.0f - u0 * 0.75f);
                if (pass == 0)
                    darkRedInk(0.80f);
                else
                    ink(0.80f, 0.20f, 0.16f, 0.97f);
                target->DrawLine(cubic(a, b, c, d, u0), cubic(a, b, c, d, u1), brush,
                                 pass == 0 ? width + 1.4f * px : width, round);
            }
        }
        goldInk();
        target->DrawLine(d, {-0.99f, -0.61f}, brush, 1.3f * px, round);
        target->DrawLine(d, {-1.15f, -0.59f}, brush, 1.3f * px, round);
        target->DrawLine(d, {-1.06f, -0.64f}, brush, 1.3f * px, round);
    }

    // 船头龙颈与龙头：龙角、眼睛、张口、鬃毛和随风摆动的龙须。
    {
        const D2D1_POINT_2F a{0.86f, -0.10f}, b{0.99f, -0.18f}, c{0.98f, -0.40f},
            d{1.06f, -0.50f};
        goldInk(0.90f);
        for (const float u : {0.30f, 0.52f, 0.74f}) {
            const auto p = cubic(a, b, c, d, u);
            target->DrawLine(p, {p.x - 0.09f, p.y - 0.02f}, brush, 1.2f * px, round);
        }
        darkRedInk(0.80f);
        strokeCubic(target, brush, a, b, c, d, 0.10f + 1.4f * px, 12, round);
        ink(0.80f, 0.20f, 0.16f, 0.97f);
        strokeCubic(target, brush, a, b, c, d, 0.10f, 12, round);
        goldInk();
        target->DrawLine({1.04f, -0.58f}, {0.95f, -0.72f}, brush, 1.6f * px, round);
        target->DrawLine({0.99f, -0.65f}, {1.03f, -0.72f}, brush, 1.2f * px, round);
        const D2D1_POINT_2F headCenter{1.13f, -0.53f};
        target->SetTransform(D2D1::Matrix3x2F::Rotation(-12.0f, headCenter) * boat * previous);
        const auto head = D2D1::Ellipse(headCenter, 0.105f, 0.065f);
        ink(0.82f, 0.21f, 0.16f, 0.97f);
        target->FillEllipse(head, brush);
        darkRedInk();
        target->DrawEllipse(head, brush, 0.9f * px);
        goldInk();
        target->DrawLine({1.10f, -0.49f}, {1.25f, -0.46f}, brush, 1.5f * px, round);
        target->FillEllipse(D2D1::Ellipse({1.235f, -0.535f}, 0.022f, 0.02f), brush);
        ink(1.0f, 1.0f, 1.0f, 0.97f);
        target->FillEllipse(D2D1::Ellipse({1.12f, -0.555f}, 0.024f, 0.024f), brush);
        ink(0.10f, 0.08f, 0.08f, 1.0f);
        target->FillEllipse(D2D1::Ellipse({1.127f, -0.555f}, 0.012f, 0.012f), brush);
        target->SetTransform(boat * previous);
        const float sway = std::sin(age / 210.0f) * 0.03f;
        goldInk(0.85f);
        strokeCubic(target, brush, {1.20f, -0.50f}, {1.27f, -0.49f + sway},
                    {1.29f, -0.42f - sway}, {1.34f, -0.40f + sway}, 0.8f * px, 8, round);
    }

    // 水面：船头翻起的浪花、划桨溅起的水花和船尾拖出的尾迹。
    target->SetTransform(previous);
    const D2D1_POINT_2F bow{x + s * 0.96f, waterY};
    for (int k = 0; k < 4; ++k) {
        const float spray = std::sin(age / 120.0f + k * 1.6f) * 0.5f + 0.5f;
        const D2D1_POINT_2F dot{bow.x + s * (0.02f + k * 0.05f),
                                bow.y - s * (0.02f + 0.06f * spray) + k * s * 0.015f};
        ink(0.93f, 0.98f, 1.0f, 0.85f * spray);
        target->FillEllipse(D2D1::Ellipse(dot, 1.3f, 1.1f), brush);
    }
    const float splash = std::max(0.0f, -pull);
    if (splash > 0.05f) {
        for (size_t k = 0; k < rowerCount; ++k) {
            const float sx = x + s * (rowerX[k] - 0.10f);
            ink(0.93f, 0.98f, 1.0f, 0.80f * splash);
            target->FillEllipse(D2D1::Ellipse({sx, waterY + s * 0.15f - splash * s * 0.06f},
                                              1.4f * splash + 0.4f, 1.0f), brush);
        }
    }
    for (int line = 0; line < 2; ++line) {
        const float startX = x - s * 0.95f;
        const float length = s * (0.9f + line * 0.5f);
        const float y0 = waterY + s * (0.10f + line * 0.07f);
        D2D1_POINT_2F from{startX, y0};
        for (int k = 1; k <= 10; ++k) {
            const float u = static_cast<float>(k) / 10.0f;
            const D2D1_POINT_2F to{startX - length * u,
                                   y0 + std::sin(u * kPi * 3.0f + age / 140.0f) * s * 0.02f +
                                       u * s * 0.03f * (line == 0 ? -1.0f : 1.0f)};
            ink(0.90f, 0.97f, 1.0f, 0.70f * (1.0f - u));
            target->DrawLine(from, to, brush, 1.1f, round);
            from = to;
        }
    }
    if (!compact) {
        // 单独触发时没有海面，在船下补两道水波作为水面参照。
        for (int line = 0; line < 2; ++line) {
            const float y0 = waterY + s * (0.16f + line * 0.09f);
            const float half = s * (1.35f - line * 0.2f);
            D2D1_POINT_2F from{x - half, y0};
            for (int k = 1; k <= 16; ++k) {
                const float u = static_cast<float>(k) / 16.0f;
                const D2D1_POINT_2F to{x - half + half * 2.0f * u,
                                       y0 + std::sin(u * kPi * 5.0f + age / 160.0f + line) * s * 0.025f};
                const float edge = std::sin(kPi * u);
                ink(0.32f, 0.58f, 0.76f, 0.70f * edge);
                target->DrawLine(from, to, brush, 1.2f, round);
                from = to;
            }
        }
    }
    target->SetTransform(previous);
}

void LyricEasterEggs::drawWillow(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                                 D2D1_RECT_F viewport, float age, float opacity) {
    D2D1_MATRIX_3X2_F previous;
    target->GetTransform(&previous);
    const float h = viewport.bottom - viewport.top;
    const float unit = std::min(h, 72.0f);
    const float alpha = fade(age) * opacity;
    const float grow = easeOut(age / 500.0f);
    for (int k = 0; k < 3; ++k) {
        const D2D1_POINT_2F anchor{viewport.left + unit * (0.15f + k * 0.32f), viewport.top - 2.0f};
        const float length = unit * (0.62f + k * 0.08f) * grow;
        const float sway = std::sin(age / 700.0f + k) * unit * 0.06f;
        const D2D1_POINT_2F b{anchor.x + unit * 0.10f, anchor.y + length * 0.35f};
        const D2D1_POINT_2F c{anchor.x + sway * 0.5f, anchor.y + length * 0.70f};
        const D2D1_POINT_2F d{anchor.x + sway, anchor.y + length};
        brush->SetColor(D2D1::ColorF(0.38f, 0.52f, 0.30f, alpha * 0.85f));
        strokeCubic(target, brush, anchor, b, c, d, 0.9f);
        brush->SetColor(D2D1::ColorF(0.50f, 0.66f, 0.36f, alpha * 0.90f));
        for (int sample = 2; sample <= 10; sample += 2) {
            const auto point = cubic(anchor, b, c, d, sample / 10.0f);
            const bool left = sample % 4 == 0;
            const D2D1_POINT_2F leaf{point.x + (left ? -1.0f : 1.0f) * unit * 0.03f, point.y};
            target->SetTransform(D2D1::Matrix3x2F::Rotation(left ? 55.0f : -55.0f, leaf) *
                                 previous);
            target->FillEllipse(D2D1::Ellipse(leaf, unit * 0.035f, unit * 0.012f), brush);
        }
        target->SetTransform(previous);
    }
}
