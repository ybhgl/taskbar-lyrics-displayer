#include "ui/taskbar/lyric_panel_layout.h"

#include <d2d1_1helper.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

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

// 物理弹簧滚动参数：接近临界阻尼的轻度欠阻尼，切行顺滑且几乎无多余回弹晃动。
constexpr float kSpringOmega = 12.0f;       // 自然角频率（rad/s）
constexpr float kSpringZeta = 0.90f;        // 阻尼比（< 1 欠阻尼）
constexpr float kSpringMaxSeconds = 1.4f;   // 兜底上限时长，避免极小残差久不收敛
constexpr float kSpringPosEpsilon = 0.002f; // 静止位置阈值（行）
constexpr float kSpringVelEpsilon = 0.008f; // 静止速度阈值（行/秒）

// 景深模糊参数：焦点保护区保持锐利，远离焦点后按距离平滑加深。
constexpr float kBlurDeadZone = 0.35f;
constexpr float kBlurFullDistance = 2.65f;
constexpr float kBlurMinMaxSigma = 0.6f;
constexpr float kBlurMaxSigma = 3.8f;
constexpr float kPanelHitMinOpacity = 0.08f;
constexpr float kPanelRowHoverPadX = 6.0f;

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
    mode_ = Mode::Follow;
    target_ = line;
    from_ = static_cast<float>(line);
    velocity_ = 0.0f;
    startMs_ = 0;
    deadlineMs_ = 0;
    seekBaselineFocus_ = -1;
}

void LyricPanelScroll::evaluate(ULONGLONG now, float& pos, float& vel) const {
    const float target = static_cast<float>(target_);
    if (startMs_ == 0 || now <= startMs_) {
        pos = startMs_ == 0 ? target : from_;
        vel = startMs_ == 0 ? 0.0f : velocity_;
        return;
    }
    const float t = static_cast<float>(now - startMs_) * 0.001f;
    if (t >= kSpringMaxSeconds) {
        pos = target;
        vel = 0.0f;
        return;
    }
    const float x0 = from_ - target;
    const float v0 = velocity_;
    const float decay = kSpringZeta * kSpringOmega;
    const float omegaD = kSpringOmega * std::sqrt(1.0f - kSpringZeta * kSpringZeta);
    const float b = (v0 + decay * x0) / omegaD;
    const float env = std::exp(-decay * t);
    const float c = std::cos(omegaD * t);
    const float s = std::sin(omegaD * t);
    const float x = env * (x0 * c + b * s);
    const float v = env * ((b * omegaD - x0 * decay) * c - (x0 * omegaD + b * decay) * s);
    if (std::abs(x) < kSpringPosEpsilon && std::abs(v) < kSpringVelEpsilon) {
        pos = target;
        vel = 0.0f;
        return;
    }
    pos = target + x;
    vel = v;
}

void LyricPanelScroll::retargetSmooth(int line, ULONGLONG now, bool animate, float maxSpan) {
    if (line < 0) {
        target_ = line;
        from_ = static_cast<float>(line);
        velocity_ = 0.0f;
        startMs_ = 0;
        return;
    }
    if (line == target_)
        return;
    float current = static_cast<float>(target_);
    float currentVel = 0.0f;
    evaluate(now, current, currentVel);
    if (!animate || target_ < 0) {
        target_ = line;
        from_ = static_cast<float>(line);
        velocity_ = 0.0f;
        startMs_ = 0;
        return;
    }
    const float target = static_cast<float>(line);
    const float diff = current - target;
    if (maxSpan > 0.0f && std::abs(diff) > maxSpan) {
        // 跨度过大时收敛起步距离，既保留平滑阻尼回弹感，也避免单帧扫过数十行触发布局重建。
        current = target + (diff > 0.0f ? maxSpan : -maxSpan);
        currentVel = std::clamp(currentVel, -12.0f, 12.0f);
    } else {
        currentVel = std::clamp(currentVel, -24.0f, 24.0f);
    }
    from_ = current;
    velocity_ = currentVel;
    target_ = line;
    startMs_ = now;
}

void LyricPanelScroll::retarget(int line, ULONGLONG now, bool animate) {
    if (line == target_)
        return;
    float current = static_cast<float>(target_);
    float currentVel = 0.0f;
    evaluate(now, current, currentVel);
    if (!animate || target_ < 0 || line < 0 ||
        std::abs(static_cast<float>(line) - current) > static_cast<float>(kMaxAnimatedLines)) {
        reset(line);
        return;
    }
    from_ = current;
    velocity_ = std::clamp(currentVel, -24.0f, 24.0f);
    target_ = line;
    startMs_ = now;
}

bool LyricPanelScroll::scrollBy(int deltaLines, int lineCount, ULONGLONG now, bool animate) {
    if (lineCount <= 0 || deltaLines == 0)
        return false;
    const int maxLine = lineCount - 1;
    // 前奏期间首次滚动直接从第 0 行起展开全曲，不跳过首句。
    const int nextTarget =
        (mode_ == Mode::Follow && target_ < 0)
            ? 0
            : std::clamp(std::clamp(target_, 0, maxLine) + deltaLines, 0, maxLine);
    mode_ = Mode::Browse;
    deadlineMs_ = now + kBrowseReturnMs;
    seekBaselineFocus_ = -1;
    retargetSmooth(nextTarget, now, animate, kMaxReturnAnimatedLines);
    return true;
}

bool LyricPanelScroll::beginSeekPending(int line, int currentFocusLine, int lineCount,
                                        ULONGLONG now, bool animate) {
    if (lineCount <= 0 || line < 0 || line >= lineCount || line == currentFocusLine) {
        returnToFollow(currentFocusLine, now, animate);
        return false;
    }
    mode_ = Mode::SeekPending;
    seekBaselineFocus_ = currentFocusLine;
    deadlineMs_ = now + kSeekPendingTimeoutMs;
    retargetSmooth(line, now, animate, kMaxReturnAnimatedLines);
    return true;
}

bool LyricPanelScroll::returnToFollow(int focusLine, ULONGLONG now, bool animate) {
    if (mode_ == Mode::Follow) {
        retarget(focusLine, now, animate);
        return false;
    }
    mode_ = Mode::Follow;
    deadlineMs_ = 0;
    seekBaselineFocus_ = -1;
    if (focusLine < 0) {
        reset(-1);
        return true;
    }
    retargetSmooth(focusLine, now, animate, kMaxReturnAnimatedLines);
    return true;
}

bool LyricPanelScroll::syncFocus(int focusLine, ULONGLONG now, bool animate) {
    if (mode_ == Mode::Follow) {
        retarget(focusLine, now, animate);
        return false;
    }
    if (mode_ == Mode::Browse)
        return false;
    // 等待跳转态：播放进度切到目标行附近即确认成功并无缝切回跟随；超时未生效则回弹回真实当前句。
    const bool seekArrived =
        focusLine == target_ ||
        (focusLine >= 0 && focusLine != seekBaselineFocus_ && std::abs(focusLine - target_) <= 1);
    if (seekArrived) {
        mode_ = Mode::Follow;
        deadlineMs_ = 0;
        seekBaselineFocus_ = -1;
        retarget(focusLine, now, animate);
        return true;
    }
    if (deadlineMs_ != 0 && now >= deadlineMs_) {
        returnToFollow(focusLine, now, animate);
        return true;
    }
    return false;
}

UINT LyricPanelScroll::extendBrowseDeadline(ULONGLONG now, UINT minRemainingMs) {
    if (mode_ != Mode::Browse || minRemainingMs == 0)
        return 0;
    const ULONGLONG floorDeadline = now + minRemainingMs;
    if (deadlineMs_ >= floorDeadline)
        return 0;
    deadlineMs_ = floorDeadline;
    return minRemainingMs;
}

UINT LyricPanelScroll::remainingDeadlineMs(ULONGLONG now) const {
    if (mode_ == Mode::Follow || deadlineMs_ == 0 || now >= deadlineMs_)
        return 0;
    return static_cast<UINT>(deadlineMs_ - now);
}

float LyricPanelScroll::position(ULONGLONG now) const {
    float pos = static_cast<float>(target_);
    float vel = 0.0f;
    evaluate(now, pos, vel);
    return pos;
}

bool LyricPanelScroll::animating(ULONGLONG now) const {
    if (startMs_ == 0 || now < startMs_)
        return false;
    const float t = static_cast<float>(now - startMs_) * 0.001f;
    if (t >= kSpringMaxSeconds)
        return false;
    float pos = static_cast<float>(target_);
    float vel = 0.0f;
    evaluate(now, pos, vel);
    return std::abs(pos - static_cast<float>(target_)) >= kSpringPosEpsilon ||
           std::abs(vel) >= kSpringVelEpsilon;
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

float lyricPanelBlurSigma(float distance, int strengthPercent) {
    if (distance <= kBlurDeadZone)
        return 0.0f;
    const float t = std::clamp((distance - kBlurDeadZone) / kBlurFullDistance, 0.0f, 1.0f);
    const float curve = t * (0.65f + 0.35f * t);
    const float strength =
        static_cast<float>(
            std::clamp(strengthPercent, kFloatingPanelDepthBlurMin, kFloatingPanelDepthBlurMax) -
            kFloatingPanelDepthBlurMin) /
        static_cast<float>(kFloatingPanelDepthBlurMax - kFloatingPanelDepthBlurMin);
    const float maxSigma = kBlurMinMaxSigma + (kBlurMaxSigma - kBlurMinMaxSigma) * strength;
    return curve * maxSigma;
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

void layoutLyricPanelRows(std::span<const float> heights, int firstLine, float position,
                          const LyricPanelLayoutParams& params,
                          std::span<LyricPanelRowGeometry> outRows, LyricPanelFan* outFan) {
    const size_t count = std::min(heights.size(), outRows.size());
    const float centerY = params.areaTop + params.areaHeight * 0.5f;
    const LyricPanelFan fan = lyricPanelFan(params.areaX, params.areaWidth, centerY,
                                            params.alignment, params.fanCurvature);
    if (outFan)
        *outFan = fan;
    if (count == 0)
        return;
    std::vector<float> offsets(count);
    lyricPanelRowOffsets(heights.first(count), firstLine, position, offsets);
    const float halfAreaHeight = params.areaHeight * 0.5f;
    for (size_t i = 0; i < count; ++i) {
        LyricPanelRowGeometry& row = outRows[i];
        row = {};
        const int line = firstLine + static_cast<int>(i);
        row.line = line;
        row.height = heights[i];
        row.distance = std::abs(static_cast<float>(line) - position);
        float offset = offsets[i];
        if (params.fan) {
            const auto fanRow = lyricPanelFanRow(fan, offsets[i]);
            if (!fanRow.visible)
                continue;
            offset = fanRow.offsetY;
            row.rowCenter = centerY;
            row.angleDeg = fanRow.angleDeg;
        } else {
            row.rowCenter = centerY + offset;
            row.angleDeg = 0.0f;
        }
        row.style = lyricPanelRowStyle(row.distance, offset, halfAreaHeight, row.height);
        row.visible = row.style.opacity > 0.01f;
    }
}

int hitTestLyricPanelRow(std::span<const LyricPanelRowGeometry> rows,
                         const LyricPanelLayoutParams& params, const LyricPanelFan& fan,
                         float xDip, float yDip) {
    if (rows.empty() || params.areaWidth <= 0.0f || params.areaHeight <= 0.0f)
        return -1;
    const float minX = params.areaX - kPanelRowHoverPadX;
    const float maxX = params.areaX + params.areaWidth + kPanelRowHoverPadX;
    if (xDip < minX || xDip > maxX || yDip < params.areaTop ||
        yDip > params.areaTop + params.areaHeight)
        return -1;
    int bestLine = -1;
    float bestDistance = (std::numeric_limits<float>::max)();
    for (const auto& row : rows) {
        if (!row.visible || row.line < 0 || row.style.opacity <= kPanelHitMinOpacity)
            continue;
        float localX = xDip;
        float localY = yDip;
        if (params.fan) {
            const float rad = row.angleDeg / kRadToDeg;
            const float c = std::cos(rad);
            const float s = std::sin(rad);
            const float dx = xDip - fan.pivot.x;
            const float dy = yDip - fan.pivot.y;
            // D2D 顺时针旋转矩阵的逆变换。
            localX = fan.pivot.x + dx * c + dy * s;
            localY = fan.pivot.y - dx * s + dy * c;
        }
        if (localX < minX || localX > maxX)
            continue;
        const float dyRow = std::abs(localY - row.rowCenter);
        if (dyRow <= row.height * 0.5f && dyRow < bestDistance) {
            bestDistance = dyRow;
            bestLine = row.line;
        }
    }
    return bestLine;
}

} // namespace taskbar_detail
