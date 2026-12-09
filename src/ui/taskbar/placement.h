#pragma once
#include "model/display_types.h"
#include <windows.h>
#include <string>
#include <vector>
#include <span>
#include <utility>
namespace taskbar_detail {
struct WindowPlacement {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    int availableMajor = 0;
};
struct OccupiedRegions {
    bool vertical = false;
    bool hasNotify = false;
    bool hasStart = false;
    RECT notifyRect{};
    RECT startRect{};
    RECT trafficMonitor{};
    std::span<const RECT> buttons;
    std::span<const RECT> kugouWindows;
};
struct PlacementInput {
    RECT taskbar{};
    UINT edge = 0;
    bool vertical = false;
    bool allowOverlap = false;
    int positionMode = 0;
    double anchorRatio = 1.0;
    TaskbarAnchorEdge anchorEdge = TaskbarAnchorEdge::End;
    int gap = 0;
    int minMajor = 0;
    int compressedMinMajor = 0;
    int maxMajor = 0;
    int crossPixels = 0;
    int crossMargin = 0;
    // 同一个空白区内拆出“靠起始端/靠末端”两个可区分锚点所需的最小主轴位移（px）；<= 0 时取默认值。
    int minDistinctAnchorOffset = 0;
    std::vector<std::pair<int, int>> occupied;
};
struct TaskbarAnchorSlot {
    TaskbarAnchorSpec spec;
    WindowPlacement anchorPlacement;
    WindowPlacement previewPlacement;
    int spanStart = 0;
    int spanEnd = 0;
    int spanIndex = 0;
    int spanCount = 0;
    bool spanHasBothEdges = false;
};
std::vector<std::pair<int, int>> occupiedIntervals(const OccupiedRegions& input);
// 最大空白区扣除两端 gap 后的可用主轴长度；无可用空白区时返回 0。
int largestFreeSpanMajor(const PlacementInput& input);
TaskbarPlacementStatus calculatePlacement(const PlacementInput& input, WindowPlacement& placement);
WindowPlacement dragPreview(const WindowPlacement& anchor, TaskbarAnchorEdge edge, bool vertical,
                            int desiredMajor);
WindowPlacement dragPreview(const WindowPlacement& anchor, int mode, bool vertical,
                            int desiredMajor);
std::vector<TaskbarAnchorSlot> collectAvailableAnchors(const PlacementInput& input,
                                                       int desiredMajor = 0);
int findActiveAnchorIndex(const std::vector<TaskbarAnchorSlot>& anchors,
                          const TaskbarAnchorSpec& preferred,
                          const WindowPlacement& currentPlacement, bool vertical);
int selectDragAnchorIndex(const std::vector<TaskbarAnchorSlot>& anchors, int effectiveMajor,
                          bool vertical, int currentIndex, int hysteresisPx);
std::wstring formatTaskbarAnchorLabel(const std::vector<TaskbarAnchorOption>& options,
                                      size_t index);

enum class FloatingDockEdge {
    None,
    Top,
    Bottom,
    Left,
    Right,
};

// 悬浮模式窗口几何：按当前样式保存的中心比例定位并完整落在工作区内；
// dockEdge 不为 None 时贴住该工作区边缘。尺寸均为物理像素。
struct FloatingPlacementInput {
    RECT work{};
    FloatingLayout layout;
    int width = 0;
    int height = 0;
    FloatingDockEdge dockEdge = FloatingDockEdge::None;
};
WindowPlacement floatingPlacement(const FloatingPlacementInput& input);
// 窗口按保存位置摆放后与工作区边缘的距离不超过 tolerance 时视为贴边；不会移动窗口。
// 横向只检查顶部和底部，竖向只检查左侧和右侧。
FloatingDockEdge floatingEdgeContact(const RECT& work, const WindowPlacement& window,
                                     int tolerance, bool vertical);
// 拖动松手后按窗口中心推导当前样式的新位置偏好。
FloatingLayout floatingLayoutAt(const RECT& work, const WindowPlacement& window,
                                FloatingLayout layout);
bool sameWindowGeometry(const WindowPlacement& a, const WindowPlacement& b);
WindowPlacement interpolateWindowPlacement(const WindowPlacement& from,
                                           const WindowPlacement& to, float t);
} // namespace taskbar_detail
