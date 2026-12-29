#pragma once
#include <d2d1.h>
#include <windows.h>

namespace taskbar_detail {

// 歌词主色调的平滑过渡状态机：在 Oklab 感知均匀色彩空间内沿缓动曲线插值，
// 只维护色彩时间轴与当前浮点色，不直接操作画刷或请求重绘。
class ColorTransition {
public:
    static constexpr float kDurationMs = 400.0f;

    struct StepResult {
        bool changed = false;
        bool finished = false;
    };

    static D2D1_COLOR_F fromColorRef(COLORREF color, float alpha = 1.0f);
    static COLORREF toColorRef(const D2D1_COLOR_F& color);
    static D2D1_COLOR_F interpolateOklab(const D2D1_COLOR_F& from, const D2D1_COLOR_F& to, float t);

    // 设置目标色：未初始化或 animate 为假时直接落位；过渡中途改目标时从当前插值色无缝接续。
    bool setTarget(COLORREF target, bool animate, ULONGLONG nowMs, float durationMs = kDurationMs);
    bool snapToTarget();
    StepResult advance(ULONGLONG nowMs);

    bool initialized() const { return initialized_; }
    bool active() const { return active_; }
    D2D1_COLOR_F currentColor() const { return current_; }
    COLORREF currentColorRef() const { return toColorRef(current_); }
    COLORREF targetColorRef() const { return targetRef_; }

private:
    void snap(COLORREF target);

    bool initialized_ = false;
    bool active_ = false;
    COLORREF targetRef_ = RGB(49, 194, 124);
    D2D1_COLOR_F from_ = fromColorRef(RGB(49, 194, 124));
    D2D1_COLOR_F target_ = fromColorRef(RGB(49, 194, 124));
    D2D1_COLOR_F current_ = fromColorRef(RGB(49, 194, 124));
    ULONGLONG startMs_ = 0;
    float durationMs_ = kDurationMs;
};

} // namespace taskbar_detail
