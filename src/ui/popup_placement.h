#pragma once

#include <windows.h>

#include <algorithm>

// 统一卡片/详情浮窗的光标锚定几何（纯逻辑，便于单测）：
// 卡片矩形（不含阴影留白）以触发瞬间的光标位置为中心，再限制在显示器工作区四边内；
// 光标位于任务栏上时，工作区边缘 clamp 会自动让卡片停在任务栏外并保留 edgeMargin 间隙。
namespace popup_placement {

inline POINT centerOnPoint(POINT anchorPoint, const RECT& work, SIZE popup, int edgeMargin) {
    const int edge = std::max(0, edgeMargin);
    const int width = std::max(1, static_cast<int>(popup.cx));
    const int height = std::max(1, static_cast<int>(popup.cy));
    const int minX = static_cast<int>(work.left) + edge;
    const int maxX =
        std::max(minX, static_cast<int>(work.right) - edge - width);
    const int minY = static_cast<int>(work.top) + edge;
    const int maxY =
        std::max(minY, static_cast<int>(work.bottom) - edge - height);
    int x = anchorPoint.x - width / 2;
    int y = anchorPoint.y - height / 2;
    x = std::clamp(x, minX, maxX);
    y = std::clamp(y, minY, maxY);
    return POINT{x, y};
}

} // namespace popup_placement
