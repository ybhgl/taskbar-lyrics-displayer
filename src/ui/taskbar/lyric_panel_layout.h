#pragma once

#include <windows.h>
#include <d2d1_1.h>

#include "model/display_types.h"

#include <array>
#include <span>

namespace taskbar_detail {

// 歌词面板倾斜后的窗口几何。内容按原始尺寸画进交换链中央，再由合成器按 transform 投影；
// 窗口尺寸取投影外接矩形，所有坐标均为窗口物理像素。
struct LyricPanelProjection {
    int windowWidth = 0;
    int windowHeight = 0;
    int contentX = 0;
    int contentY = 0;
    int contentWidth = 0;
    int contentHeight = 0;
    bool tilted = false;
    D2D1_MATRIX_4X4_F transform{};
    // 投影后的面板四角：左上、右上、右下、左下。
    std::array<POINT, 4> quad{};
    // 平面单应矩阵的逆矩阵（行优先 3×3），供命中测试把窗口坐标还原到面板平面。
    std::array<float, 9> inverse{};

    // 窗口坐标 → 相对内容左上角的未投影坐标；不判断是否落在内容范围内。
    bool toContent(float windowX, float windowY, float& x, float& y) const;
    // 相对内容左上角的坐标 → 投影后的窗口坐标。
    D2D1_POINT_2F toWindow(float x, float y) const;
};

LyricPanelProjection projectLyricPanel(int contentWidth, int contentHeight, int pitchDeg,
                                       int yawDeg);

// 歌词面板的滚动位置，以行号为单位。换行时从当前位置缓动到目标行，被打断时从当前位置
// 重新起步；跨度过大（拖动进度、快速切行）或目标无效时直接跳到目标。
class LyricPanelScroll {
public:
    static constexpr float kDurationMs = 460.0f;
    static constexpr int kMaxAnimatedLines = 3;

    void reset(int line);
    void retarget(int line, ULONGLONG now, bool animate);
    float position(ULONGLONG now) const;
    bool animating(ULONGLONG now) const;
    int target() const { return target_; }

private:
    int target_ = -1;
    float from_ = -1.0f;
    ULONGLONG startMs_ = 0;
};

// heights[i] 为第 firstLine + i 行的占位高度；offsets[i] 写入该行中心相对滚动位置的纵向偏移。
// 行按实际高度紧凑排列，滚动位置落在两行之间时按两行中心插值。
void lyricPanelRowOffsets(std::span<const float> heights, int firstLine, float position,
                          std::span<float> offsets);

struct LyricPanelRowStyle {
    float scale = 1.0f;
    float opacity = 1.0f;
};

// distance 为行号与滚动位置之差的绝对值；越靠近焦点越大越清晰，接近可视区上下边缘时淡出。
LyricPanelRowStyle lyricPanelRowStyle(float distance, float offsetY, float halfAreaHeight,
                                      float rowHeight);

// 扇形排列：各行绕同一圆心像指针一样展开，焦点行保持水平。圆心位于歌词区外侧，
// 左对齐与居中时在左侧（播放推进时逆时针转动），右对齐时在右侧（顺时针转动）。
struct LyricPanelFan {
    D2D1_POINT_2F pivot{};
    float radius = 1.0f;    // 圆心到歌词区近端的距离，近端行距与平行排列一致
    float direction = 1.0f; // 1 圆心在左侧，-1 圆心在右侧
    float fadeRadius = 1.0f; // 计算淡出所用的半径，取歌词区中线
};

LyricPanelFan lyricPanelFan(float areaX, float areaWidth, float centerY, LyricAlignment alignment,
                            int curvaturePercent);

struct LyricPanelFanRow {
    bool visible = false;
    float angleDeg = 0.0f; // 绕圆心的转角，D2D 旋转约定（正值顺时针）
    float offsetY = 0.0f;  // 歌词区中线处的纵向偏移，供淡出计算
};

// offsetY 为平行排列下该行中心相对焦点行的纵向偏移，按弧长换算为转角。
LyricPanelFanRow lyricPanelFanRow(const LyricPanelFan& fan, float offsetY);

} // namespace taskbar_detail
