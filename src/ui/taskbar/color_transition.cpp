#include "ui/taskbar/color_transition.h"
#include "graphics/color_contrast.h"
#include <algorithm>
#include <cmath>

namespace taskbar_detail {
namespace {

bool nearlySameColor(const D2D1_COLOR_F& a, const D2D1_COLOR_F& b) {
    constexpr float kEpsilon = 1e-4f;
    return std::fabs(a.r - b.r) < kEpsilon && std::fabs(a.g - b.g) < kEpsilon &&
           std::fabs(a.b - b.b) < kEpsilon && std::fabs(a.a - b.a) < kEpsilon;
}

} // namespace

D2D1_COLOR_F ColorTransition::fromColorRef(COLORREF color, float alpha) {
    return graphics::colorFromRef(color, alpha);
}

COLORREF ColorTransition::toColorRef(const D2D1_COLOR_F& color) {
    return graphics::colorToRef(color);
}

D2D1_COLOR_F ColorTransition::interpolateOklab(const D2D1_COLOR_F& from, const D2D1_COLOR_F& to,
                                               float t) {
    if (t <= 0.0f)
        return from;
    if (t >= 1.0f)
        return to;
    const graphics::Oklab start = graphics::srgbToOklab(from);
    const graphics::Oklab end = graphics::srgbToOklab(to);
    const graphics::Oklab mixed{
        start.l + (end.l - start.l) * t,
        start.a + (end.a - start.a) * t,
        start.b + (end.b - start.b) * t,
    };
    return graphics::oklabToSrgbGamutMapped(mixed, from.a + (to.a - from.a) * t);
}

void ColorTransition::snap(COLORREF target) {
    initialized_ = true;
    active_ = false;
    targetRef_ = target;
    const D2D1_COLOR_F color = fromColorRef(target);
    from_ = color;
    target_ = color;
    current_ = color;
    startMs_ = 0;
}

bool ColorTransition::setTarget(COLORREF target, bool animate, ULONGLONG nowMs, float durationMs) {
    if (!initialized_) {
        snap(target);
        return true;
    }
    if (target == targetRef_) {
        if (!animate && active_) {
            snap(target);
            return true;
        }
        return false;
    }
    if (active_)
        advance(nowMs);
    if (!animate || durationMs <= 0.0f) {
        snap(target);
        return true;
    }
    from_ = current_;
    targetRef_ = target;
    target_ = fromColorRef(target);
    startMs_ = nowMs;
    durationMs_ = durationMs;
    active_ = !nearlySameColor(from_, target_);
    if (!active_) {
        current_ = target_;
        from_ = target_;
    }
    return true;
}

bool ColorTransition::snapToTarget() {
    if (!active_)
        return false;
    current_ = target_;
    from_ = target_;
    active_ = false;
    return true;
}

ColorTransition::StepResult ColorTransition::advance(ULONGLONG nowMs) {
    if (!active_)
        return {};
    const float t = nowMs <= startMs_
                        ? 0.0f
                        : std::clamp(static_cast<float>(nowMs - startMs_) / durationMs_, 0.0f, 1.0f);
    if (t >= 1.0f) {
        const bool changed = !nearlySameColor(current_, target_);
        current_ = target_;
        from_ = target_;
        active_ = false;
        return {changed, true};
    }
    const float inv = 1.0f - t;
    const float eased = 1.0f - inv * inv * inv;
    const D2D1_COLOR_F next = interpolateOklab(from_, target_, eased);
    if (nearlySameColor(current_, next))
        return {};
    current_ = next;
    return {true, false};
}

} // namespace taskbar_detail
