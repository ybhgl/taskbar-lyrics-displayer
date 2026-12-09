#include "ui/taskbar/cover_effects.h"

#include "ui/fluent_theme.h"

#include <algorithm>
#include <cmath>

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

float lerp(float from, float to, float t) { return from + (to - from) * t; }

D2D1_RECT_F squareAt(float x, float y, float size) {
    return D2D1::RectF(x, y, x + size, y + size);
}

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
}

void TaskbarCoverEffectRenderer::releaseResources() {
    brush_.Reset();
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

} // namespace taskbar_detail
