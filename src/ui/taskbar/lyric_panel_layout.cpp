#include "ui/taskbar/lyric_panel_layout.h"

#include <d2d1_1helper.h>

#include <algorithm>
#include <cmath>

namespace taskbar_detail {
namespace {

// 透视距离相对面板长边的倍数：越小透视越强。
constexpr float kPerspectiveFactor = 2.2f;
// 投影外接矩形四周留出的像素，保证倾斜边缘的抗锯齿不被窗口裁掉。
constexpr int kProjectionMarginPx = 2;
constexpr float kDimScale = 0.88f;
constexpr float kNearOpacity = 0.62f;
constexpr float kOpacityFalloff = 0.14f;
constexpr float kMinOpacity = 0.22f;
// 弯曲程度为 100% 时圆心到歌词区近端的距离相对歌词区宽度的倍数；程度越低半径越大、越平。
constexpr float kFanRadiusAtFullCurvature = 0.6f;
// 超过该转角的行接近竖直，不再绘制。
constexpr float kFanMaxAngleDeg = 80.0f;
constexpr float kRadToDeg = 57.29577951f;

D2D1_POINT_2F project(const D2D1_MATRIX_4X4_F& m, float x, float y) {
    const float px = x * m._11 + y * m._21 + m._41;
    const float py = x * m._12 + y * m._22 + m._42;
    const float pw = x * m._14 + y * m._24 + m._44;
    if (std::abs(pw) < 1e-6f)
        return D2D1::Point2F(px, py);
    return D2D1::Point2F(px / pw, py / pw);
}

// 面板位于 z = 0 平面，4×4 变换退化为 3×3 单应矩阵（列向量形式）。
std::array<float, 9> inverseHomography(const D2D1_MATRIX_4X4_F& m) {
    const float a = m._11, b = m._21, c = m._41;
    const float d = m._12, e = m._22, f = m._42;
    const float g = m._14, h = m._24, i = m._44;
    const float det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (std::abs(det) < 1e-9f)
        return {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
    const float inv = 1.0f / det;
    return {(e * i - f * h) * inv, (c * h - b * i) * inv, (b * f - c * e) * inv,
            (f * g - d * i) * inv, (a * i - c * g) * inv, (c * d - a * f) * inv,
            (d * h - e * g) * inv, (b * g - a * h) * inv, (a * e - b * d) * inv};
}

float smoothStep(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

} // namespace

bool LyricPanelProjection::toContent(float windowX, float windowY, float& x, float& y) const {
    const auto& m = inverse;
    const float px = m[0] * windowX + m[1] * windowY + m[2];
    const float py = m[3] * windowX + m[4] * windowY + m[5];
    const float pw = m[6] * windowX + m[7] * windowY + m[8];
    if (std::abs(pw) < 1e-6f)
        return false;
    x = px / pw - static_cast<float>(contentX);
    y = py / pw - static_cast<float>(contentY);
    return true;
}

D2D1_POINT_2F LyricPanelProjection::toWindow(float x, float y) const {
    return project(transform, x + static_cast<float>(contentX), y + static_cast<float>(contentY));
}

LyricPanelProjection projectLyricPanel(int contentWidth, int contentHeight, int pitchDeg,
                                       int yawDeg) {
    LyricPanelProjection result;
    const int width = std::max(1, contentWidth);
    const int height = std::max(1, contentHeight);
    result.contentWidth = width;
    result.contentHeight = height;
    const float pitch = static_cast<float>(pitchDeg);
    const float yaw = static_cast<float>(yawDeg);
    result.tilted = pitchDeg != 0 || yawDeg != 0;
    if (!result.tilted) {
        result.windowWidth = width;
        result.windowHeight = height;
        result.transform = D2D1::Matrix4x4F(1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f,
                                            0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f);
    } else {
        const float depth = kPerspectiveFactor * static_cast<float>(std::max(width, height));
        const D2D1::Matrix4x4F local = D2D1::Matrix4x4F::RotationX(pitch) *
                                       D2D1::Matrix4x4F::RotationY(yaw) *
                                       D2D1::Matrix4x4F::PerspectiveProjection(depth);
        const float halfW = static_cast<float>(width) * 0.5f;
        const float halfH = static_cast<float>(height) * 0.5f;
        float extentX = halfW;
        float extentY = halfH;
        for (const float cornerX : {-halfW, halfW}) {
            for (const float cornerY : {-halfH, halfH}) {
                const D2D1_POINT_2F point = project(local, cornerX, cornerY);
                extentX = std::max(extentX, std::abs(point.x));
                extentY = std::max(extentY, std::abs(point.y));
            }
        }
        const int padX = static_cast<int>(std::ceil(extentX - halfW)) + kProjectionMarginPx;
        const int padY = static_cast<int>(std::ceil(extentY - halfH)) + kProjectionMarginPx;
        result.contentX = padX;
        result.contentY = padY;
        result.windowWidth = width + padX * 2;
        result.windowHeight = height + padY * 2;
        const float centerX = static_cast<float>(result.windowWidth) * 0.5f;
        const float centerY = static_cast<float>(result.windowHeight) * 0.5f;
        result.transform = D2D1::Matrix4x4F::Translation(-centerX, -centerY, 0.0f) * local *
                           D2D1::Matrix4x4F::Translation(centerX, centerY, 0.0f);
    }
    result.inverse = inverseHomography(result.transform);
    const float w = static_cast<float>(width);
    const float h = static_cast<float>(height);
    const D2D1_POINT_2F corners[4] = {result.toWindow(0.0f, 0.0f), result.toWindow(w, 0.0f),
                                      result.toWindow(w, h), result.toWindow(0.0f, h)};
    for (size_t i = 0; i < 4; ++i)
        result.quad[i] = POINT{static_cast<LONG>(std::lround(corners[i].x)),
                               static_cast<LONG>(std::lround(corners[i].y))};
    return result;
}

void LyricPanelScroll::reset(int line) {
    target_ = line;
    from_ = static_cast<float>(line);
    startMs_ = 0;
}

void LyricPanelScroll::retarget(int line, ULONGLONG now, bool animate) {
    if (line == target_)
        return;
    const float current = position(now);
    if (!animate || target_ < 0 || line < 0 ||
        std::abs(static_cast<float>(line) - current) > static_cast<float>(kMaxAnimatedLines)) {
        reset(line);
        return;
    }
    from_ = current;
    target_ = line;
    startMs_ = now;
}

float LyricPanelScroll::position(ULONGLONG now) const {
    if (!animating(now))
        return static_cast<float>(target_);
    const float t = std::clamp(static_cast<float>(now - startMs_) / kDurationMs, 0.0f, 1.0f);
    const float eased = 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
    return from_ + (static_cast<float>(target_) - from_) * eased;
}

bool LyricPanelScroll::animating(ULONGLONG now) const {
    return startMs_ != 0 && now >= startMs_ &&
           static_cast<float>(now - startMs_) < kDurationMs;
}

void lyricPanelRowOffsets(std::span<const float> heights, int firstLine, float position,
                          std::span<float> offsets) {
    const size_t count = std::min(heights.size(), offsets.size());
    if (count == 0)
        return;
    float top = 0.0f;
    for (size_t i = 0; i < count; ++i) {
        offsets[i] = top + heights[i] * 0.5f;
        top += heights[i];
    }
    const float base = std::floor(position);
    const int anchor = std::clamp(static_cast<int>(base) - firstLine, 0,
                                  static_cast<int>(count) - 1);
    const float fraction = std::clamp(position - base, 0.0f, 1.0f);
    float anchorY = offsets[static_cast<size_t>(anchor)];
    if (static_cast<size_t>(anchor) + 1 < count)
        anchorY += (offsets[static_cast<size_t>(anchor) + 1] - anchorY) * fraction;
    for (size_t i = 0; i < count; ++i)
        offsets[i] -= anchorY;
}

LyricPanelRowStyle lyricPanelRowStyle(float distance, float offsetY, float halfAreaHeight,
                                      float rowHeight) {
    const float focus = std::clamp(1.0f - distance, 0.0f, 1.0f);
    const float base =
        std::max(kMinOpacity, kNearOpacity - kOpacityFalloff * std::max(0.0f, distance - 1.0f));
    LyricPanelRowStyle style;
    style.scale = kDimScale + (1.0f - kDimScale) * focus;
    style.opacity = base + (1.0f - base) * focus;
    const float visible = halfAreaHeight - std::abs(offsetY);
    style.opacity *= smoothStep(visible / std::max(1.0f, rowHeight));
    return style;
}

LyricPanelFan lyricPanelFan(float areaX, float areaWidth, float centerY, LyricAlignment alignment,
                            int curvaturePercent) {
    LyricPanelFan fan;
    const float width = std::max(1.0f, areaWidth);
    const float curvature =
        static_cast<float>(std::clamp(curvaturePercent, kFloatingPanelFanCurvatureMin,
                                      kFloatingPanelFanCurvatureMax)) /
        100.0f;
    fan.radius = width * kFanRadiusAtFullCurvature / curvature;
    fan.direction = alignment == LyricAlignment::Right ? -1.0f : 1.0f;
    fan.pivot = D2D1::Point2F(fan.direction > 0.0f ? areaX - fan.radius
                                                   : areaX + width + fan.radius,
                              centerY);
    fan.fadeRadius = fan.radius + width * 0.5f;
    return fan;
}

LyricPanelFanRow lyricPanelFanRow(const LyricPanelFan& fan, float offsetY) {
    LyricPanelFanRow row;
    const float angle = offsetY / std::max(1.0f, fan.radius);
    const float angleDeg = angle * kRadToDeg;
    if (std::abs(angleDeg) > kFanMaxAngleDeg)
        return row;
    row.visible = true;
    row.angleDeg = angleDeg * fan.direction;
    row.offsetY = fan.fadeRadius * std::sin(angle);
    return row;
}

} // namespace taskbar_detail
