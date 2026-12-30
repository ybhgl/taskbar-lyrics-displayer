#pragma once

#include "model/display_types.h"

#include <d2d1.h>

// 切歌弹窗与低电量提醒共用的六方位停靠判断：中上/中下纵向滑入，四角从屏幕外侧横向滑入。
namespace toast_position {

inline constexpr bool isTop(ToastPosition pos) {
    return pos == ToastPosition::TopLeft || pos == ToastPosition::TopCenter ||
           pos == ToastPosition::TopRight;
}

inline constexpr bool isLeft(ToastPosition pos) {
    return pos == ToastPosition::TopLeft || pos == ToastPosition::BottomLeft;
}

inline constexpr bool isRight(ToastPosition pos) {
    return pos == ToastPosition::TopRight || pos == ToastPosition::BottomRight;
}

inline D2D1_POINT_2F travelVectorDip(ToastPosition pos, float distance) {
    if (isLeft(pos))
        return D2D1::Point2F(-distance, 0.0f);
    if (isRight(pos))
        return D2D1::Point2F(distance, 0.0f);
    return D2D1::Point2F(0.0f, isTop(pos) ? -distance : distance);
}

} // namespace toast_position
