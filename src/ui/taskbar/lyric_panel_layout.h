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

// 歌词面板的滚动位置，以行号为单位。换行时使用解析二阶阻尼弹簧平滑过渡到目标行，
// 被打断时继承当前位置与速度连续起步；被动跟随跨度过大时直接跳到目标，临时浏览与自动回弹则保持平滑。
class LyricPanelScroll {
public:
    enum class Mode { Follow, Browse, SeekPending };

    static constexpr int kMaxAnimatedLines = 3;
    static constexpr float kMaxReturnAnimatedLines = 12.0f;
    static constexpr UINT kBrowseReturnMs = 3000;
    static constexpr UINT kBrowseHoverExtendMs = 1000;
    static constexpr UINT kSeekPendingTimeoutMs = 1500;

    void reset(int line);
    void retarget(int line, ULONGLONG now, bool animate);
    // 滚轮临时浏览：以行号为目标连续步进并刷新自动回弹截止时间。
    bool scrollBy(int deltaLines, int lineCount, ULONGLONG now, bool animate);
    // 点击任意行发起跳转：将视图平滑对齐到目标行并短暂等待播放进度追上；点当前行直接恢复跟随。
    bool beginSeekPending(int line, int currentFocusLine, int lineCount, ULONGLONG now,
                          bool animate);
    // 结束临时浏览或等待态，借阻尼弹簧平滑回弹到当前播放行。
    bool returnToFollow(int focusLine, ULONGLONG now, bool animate);
    // 同步当前播放行：浏览态保持用户位置，等待态在进度追上或超时后恢复跟随。返回是否刚退出手动/等待态。
    bool syncFocus(int focusLine, ULONGLONG now, bool animate);
    // 浏览态下主动移动指针瞄准行时，若距离回弹不足 minRemainingMs 则补足，返回新的剩余等待时长或 0。
    UINT extendBrowseDeadline(ULONGLONG now, UINT minRemainingMs = kBrowseHoverExtendMs);
    UINT remainingDeadlineMs(ULONGLONG now) const;
    float position(ULONGLONG now) const;
    bool animating(ULONGLONG now) const;
    int target() const { return target_; }
    Mode mode() const { return mode_; }
    bool browsing() const { return mode_ == Mode::Browse; }
    bool seeking() const { return mode_ == Mode::SeekPending; }
    bool manualActive() const { return mode_ != Mode::Follow; }

private:
    void evaluate(ULONGLONG now, float& pos, float& vel) const;
    void retargetSmooth(int line, ULONGLONG now, bool animate, float maxSpan);

    Mode mode_ = Mode::Follow;
    int target_ = -1;
    float from_ = -1.0f;
    float velocity_ = 0.0f; // 行/秒
    ULONGLONG startMs_ = 0;
    ULONGLONG deadlineMs_ = 0;
    int seekBaselineFocus_ = -1;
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

// 远离焦点行的景深模糊标准差（DIP）：焦点保护区内为 0，随后按距离与强度百分比平滑递增。
float lyricPanelBlurSigma(float distance, int strengthPercent);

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

struct LyricPanelLayoutParams {
    float areaX = 0.0f;
    float areaTop = 0.0f;
    float areaWidth = 0.0f;
    float areaHeight = 0.0f;
    LyricAlignment alignment = LyricAlignment::Center;
    bool fan = false;
    int fanCurvature = 50;
};

struct LyricPanelRowGeometry {
    int line = -1;
    float rowCenter = 0.0f; // 平行排列下为 centerY + offset，扇形排列下为 centerY（绘制前再绕 pivot 旋转）
    float height = 0.0f;    // 行占位高度（含行距）
    float angleDeg = 0.0f;  // 平行排列为 0，扇形排列为绕 pivot 的转角
    float distance = 0.0f;  // |line - position|
    LyricPanelRowStyle style{};
    bool visible = false;
};

// 绘制与命中测试共用的可见行几何计算，保证平行与扇形排列下所见即所点。
void layoutLyricPanelRows(std::span<const float> heights, int firstLine, float position,
                          const LyricPanelLayoutParams& params,
                          std::span<LyricPanelRowGeometry> outRows,
                          LyricPanelFan* outFan = nullptr);

// 面板内容坐标（DIP，已还原 3D 倾斜）命中测试；返回命中的歌词行号，未命中返回 -1。
int hitTestLyricPanelRow(std::span<const LyricPanelRowGeometry> rows,
                         const LyricPanelLayoutParams& params, const LyricPanelFan& fan,
                         float xDip, float yDip);

} // namespace taskbar_detail
