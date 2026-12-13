#include "ui/taskbar/cover_effects.h"

#include "ui/fluent_theme.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace taskbar_detail {
namespace {

constexpr float kPi = 3.14159265358979f;
constexpr float kGlowPeriodMs = 3200.0f;
constexpr ULONGLONG kMaxGlowStepMs = 100; // 暂停或帧定时器休眠后恢复时不跳相位
constexpr ULONGLONG kShuffleDurationMs = 420;
constexpr int kGlowLayers = 4;
constexpr float kStackFrontRatio = 0.84f;
constexpr float kStackBack1Alpha = 0.62f;
constexpr float kStackBack2Alpha = 0.34f;
constexpr float kRingOffset = 2.0f; // 描边中心与封面边缘的距离，整圈落在 4 DIP 封面留白内
constexpr float kRingStroke = 1.5f;
constexpr float kRingStepPx = 0.5f;

float lerp(float from, float to, float t) { return from + (to - from) * t; }

D2D1_RECT_F squareAt(float x, float y, float size) {
    return D2D1::RectF(x, y, x + size, y + size);
}

float ringPerimeter(const D2D1_RECT_F& rect, float radius) {
    const float w = rect.right - rect.left;
    const float h = rect.bottom - rect.top;
    return 2.0f * (w + h) - 8.0f * radius + 2.0f * kPi * radius;
}

// 按剩余长度依次追加直线和四分之一圆弧，长度用尽时截断在当前段内。
struct RingWalker {
    ID2D1GeometrySink* sink = nullptr;
    float remaining = 0.0f;

    bool line(D2D1_POINT_2F from, D2D1_POINT_2F to) {
        const float length = std::hypot(to.x - from.x, to.y - from.y);
        if (remaining < length) {
            const float t = length > 0.0f ? remaining / length : 0.0f;
            to = D2D1::Point2F(lerp(from.x, to.x, t), lerp(from.y, to.y, t));
        }
        sink->AddLine(to);
        remaining -= std::min(remaining, length);
        return remaining > 0.0f;
    }

    bool arc(D2D1_POINT_2F center, float radius, float startAngle) {
        const float length = radius * kPi * 0.5f;
        const float sweep = remaining < length ? remaining / radius : kPi * 0.5f;
        const float angle = startAngle + sweep;
        sink->AddArc(D2D1::ArcSegment(
            D2D1::Point2F(center.x + radius * std::cos(angle), center.y + radius * std::sin(angle)),
            D2D1::SizeF(radius, radius), 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE,
            D2D1_ARC_SIZE_SMALL));
        remaining -= std::min(remaining, length);
        return remaining > 0.0f;
    }
};

// 深色任务栏上暗色主色几乎不可见，先向白色提亮到最低亮度。
D2D1_COLOR_F effectColor(COLORREF color, bool lightTheme) {
    D2D1_COLOR_F tint = fluent::toD2D(color);
    const float minPeak = lightTheme ? 0.35f : 0.60f;
    const float peak = std::max({tint.r, tint.g, tint.b});
    if (peak < minPeak) {
        const float lift = (minPeak - peak) / std::max(0.001f, 1.0f - peak);
        tint.r += (1.0f - tint.r) * lift;
        tint.g += (1.0f - tint.g) * lift;
        tint.b += (1.0f - tint.b) * lift;
    }
    return tint;
}

} // namespace

bool CoverEffectAnimation::advance(ULONGLONG now, bool playing, bool glowAnimated) {
    if (tickMs_ == 0 || now < tickMs_)
        tickMs_ = now;
    const ULONGLONG elapsed = std::min(now - tickMs_, kMaxGlowStepMs);
    tickMs_ = now;
    if (glowAnimated && playing) {
        glowPhase_ = std::fmod(glowPhase_ + static_cast<float>(elapsed) / kGlowPeriodMs, 1.0f);
    }

    if (shuffleStartMs_ == 0)
        return false;
    shuffleProgress_ = now <= shuffleStartMs_
                           ? 0.0f
                           : std::min(1.0f, static_cast<float>(now - shuffleStartMs_) /
                                                static_cast<float>(kShuffleDurationMs));
    if (shuffleProgress_ >= 1.0f)
        shuffleStartMs_ = 0;
    return true;
}

void CoverEffectAnimation::startShuffle(ULONGLONG now) {
    shuffleStartMs_ = std::max<ULONGLONG>(1, now);
    shuffleProgress_ = 0.0f;
}

void CoverEffectAnimation::stopShuffle() {
    shuffleStartMs_ = 0;
    shuffleProgress_ = 1.0f;
}

float CoverEffectAnimation::glowLevel() const {
    return 0.5f - 0.5f * std::cos(glowPhase_ * 2.0f * kPi);
}

CoverStackLayout coverStackLayout(float coverX, float coverY, float coverSize, float progress) {
    CoverStackLayout layout;
    const float size = coverSize * kStackFrontRatio;
    const float step = (coverSize - size) * 0.5f;
    const float remaining = 1.0f - std::clamp(progress, 0.0f, 1.0f);
    const float eased = 1.0f - remaining * remaining * remaining;

    // 前卡在左下、后卡依次向右上错开；换卡时整叠前移一格，最后一张淡入补位。
    const float frontX = lerp(coverX + step, coverX, eased);
    const float frontY = lerp(coverY + step, coverY + step * 2.0f, eased);
    const float back1X = lerp(coverX + step * 2.0f, coverX + step, eased);
    const float back1Y = lerp(coverY, coverY + step, eased);
    layout.cards[0] = squareAt(frontX, frontY, size);
    layout.cards[1] = squareAt(back1X, back1Y, size);
    layout.cards[2] = squareAt(coverX + step * 2.0f, coverY, size);
    layout.alpha[0] = 1.0f;
    layout.alpha[1] = lerp(kStackBack2Alpha, kStackBack1Alpha, eased);
    layout.alpha[2] = kStackBack2Alpha * eased;
    layout.frontSize = size;
    layout.frontOpacity = lerp(0.45f, 1.0f, eased);
    return layout;
}

void TaskbarCoverEffectRenderer::createBrushes(ID2D1DeviceContext* rt) {
    if (!rt)
        return;
    rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f), brush_.ReleaseAndGetAddressOf());
    Microsoft::WRL::ComPtr<ID2D1Factory> factory;
    rt->GetFactory(factory.GetAddressOf());
    if (factory)
        factory->CreateStrokeStyle(
            D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                        D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND),
            nullptr, 0, ringStroke_.ReleaseAndGetAddressOf());
    ringPath_.Reset();
    ringFraction_ = -1.0f;
}

void TaskbarCoverEffectRenderer::releaseResources() {
    brush_.Reset();
    ringStroke_.Reset();
    ringPath_.Reset();
    ringFraction_ = -1.0f;
    ringPerimeterPx_ = 0.0f;
    progressRingDrawn_ = false;
}

void TaskbarCoverEffectRenderer::drawGlow(ID2D1DeviceContext* rt, const D2D1_RECT_F& cover,
                                          float radius, float level, COLORREF color,
                                          bool lightTheme) const {
    if (!rt || !brush_.Get())
        return;
    const float side = std::min(cover.right - cover.left, cover.bottom - cover.top);
    if (side <= 0.0f)
        return;

    // 光晕只占封面槽四周的留白；多层半透明圆角矩形叠出由内向外的衰减。
    const float strength = std::clamp(level, 0.0f, 1.0f);
    const float spread = std::min(3.5f, side * 0.12f) * (0.55f + 0.45f * strength);
    const float peakAlpha = (lightTheme ? 0.26f : 0.34f) + 0.32f * strength;
    D2D1_COLOR_F tint = effectColor(color, lightTheme);
    tint.a = peakAlpha / static_cast<float>(kGlowLayers);
    brush_->SetColor(tint);
    for (int i = kGlowLayers; i >= 1; --i) {
        const float inflate = spread * static_cast<float>(i) / static_cast<float>(kGlowLayers);
        const float cornerRadius = radius + inflate;
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cover.left - inflate, cover.top - inflate,
                                          cover.right + inflate, cover.bottom + inflate),
                              cornerRadius, cornerRadius),
            brush_.Get());
    }
}

void TaskbarCoverEffectRenderer::drawStackBackCards(ID2D1DeviceContext* rt,
                                                    const CoverStackLayout& layout, float radius,
                                                    COLORREF color, bool lightTheme) const {
    if (!rt || !brush_.Get())
        return;
    const D2D1_COLOR_F base = effectColor(color, lightTheme);
    const D2D1_COLOR_F edge = lightTheme ? D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.12f)
                                         : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f);
    for (int i = 2; i >= 1; --i) {
        if (layout.alpha[i] <= 0.0f)
            continue;
        const auto card = D2D1::RoundedRect(layout.cards[i], radius, radius);
        D2D1_COLOR_F fill = base;
        fill.a = layout.alpha[i];
        brush_->SetColor(fill);
        rt->FillRoundedRectangle(card, brush_.Get());
        D2D1_COLOR_F stroke = edge;
        stroke.a *= std::min(1.0f, layout.alpha[i] / kStackBack1Alpha);
        brush_->SetColor(stroke);
        rt->DrawRoundedRectangle(card, brush_.Get(), 0.6f);
    }
}

bool TaskbarCoverEffectRenderer::progressRingOutdated(float fraction) const {
    if (!progressRingDrawn_)
        return false;
    return std::abs(std::clamp(fraction, 0.0f, 1.0f) - ringFraction_) * ringPerimeterPx_ >=
           kRingStepPx;
}

bool TaskbarCoverEffectRenderer::rebuildProgressRing(ID2D1DeviceContext* rt,
                                                     const D2D1_RECT_F& ring, float radius,
                                                     float fraction) {
    Microsoft::WRL::ComPtr<ID2D1Factory> factory;
    rt->GetFactory(factory.GetAddressOf());
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> path;
    if (!factory || FAILED(factory->CreatePathGeometry(path.GetAddressOf())) || !path)
        return false;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(path->Open(sink.GetAddressOf())) || !sink)
        return false;

    const float left = ring.left;
    const float top = ring.top;
    const float right = ring.right;
    const float bottom = ring.bottom;
    const D2D1_POINT_2F start = D2D1::Point2F((left + right) * 0.5f, top);
    RingWalker walker{sink.Get(), ringPerimeter(ring, radius) * fraction};
    sink->BeginFigure(start, D2D1_FIGURE_BEGIN_HOLLOW);
    // 自顶部中点顺时针：上半边、右上角、右边、右下角、底边、左下角、左边、左上角、回到起点。
    walker.line(start, D2D1::Point2F(right - radius, top)) &&
        walker.arc(D2D1::Point2F(right - radius, top + radius), radius, -kPi * 0.5f) &&
        walker.line(D2D1::Point2F(right, top + radius), D2D1::Point2F(right, bottom - radius)) &&
        walker.arc(D2D1::Point2F(right - radius, bottom - radius), radius, 0.0f) &&
        walker.line(D2D1::Point2F(right - radius, bottom), D2D1::Point2F(left + radius, bottom)) &&
        walker.arc(D2D1::Point2F(left + radius, bottom - radius), radius, kPi * 0.5f) &&
        walker.line(D2D1::Point2F(left, bottom - radius), D2D1::Point2F(left, top + radius)) &&
        walker.arc(D2D1::Point2F(left + radius, top + radius), radius, kPi) &&
        walker.line(D2D1::Point2F(left + radius, top), start);
    sink->EndFigure(fraction >= 1.0f ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
    if (FAILED(sink->Close()))
        return false;
    ringPath_ = std::move(path);
    return true;
}

void TaskbarCoverEffectRenderer::drawProgressRing(ID2D1DeviceContext* rt,
                                                  const D2D1_RECT_F& cover, float radius,
                                                  float fraction, float dpiScale, COLORREF color,
                                                  bool lightTheme) {
    if (!rt || !brush_.Get())
        return;
    const float side = std::min(cover.right - cover.left, cover.bottom - cover.top);
    if (side <= 0.0f)
        return;

    const D2D1_RECT_F ring = D2D1::RectF(cover.left - kRingOffset, cover.top - kRingOffset,
                                         cover.right + kRingOffset, cover.bottom + kRingOffset);
    const float ringRadius =
        std::clamp(radius + kRingOffset, 0.5f, (side + kRingOffset * 2.0f) * 0.5f);
    const float perimeterPx = ringPerimeter(ring, ringRadius) * std::max(0.01f, dpiScale);
    const float clamped = std::clamp(fraction, 0.0f, 1.0f);
    const bool geometryChanged = ring.left != ringRect_.left || ring.top != ringRect_.top ||
                                 ring.right != ringRect_.right ||
                                 ring.bottom != ringRect_.bottom || ringRadius != ringRadius_;
    if (geometryChanged || ringFraction_ < 0.0f ||
        std::abs(clamped - ringFraction_) * perimeterPx >= kRingStepPx) {
        ringRect_ = ring;
        ringRadius_ = ringRadius;
        ringFraction_ = clamped;
        ringPerimeterPx_ = perimeterPx;
        if (clamped * perimeterPx < kRingStepPx || !rebuildProgressRing(rt, ring, ringRadius, clamped))
            ringPath_.Reset();
    }
    progressRingDrawn_ = true;

    brush_->SetColor(lightTheme ? D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.14f)
                                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.18f));
    rt->DrawRoundedRectangle(D2D1::RoundedRect(ring, ringRadius, ringRadius), brush_.Get(),
                             kRingStroke);
    if (!ringPath_)
        return;
    brush_->SetColor(effectColor(color, lightTheme));
    rt->DrawGeometry(ringPath_.Get(), brush_.Get(), kRingStroke, ringStroke_.Get());
}

} // namespace taskbar_detail
