#pragma once

#include "model/display_types.h"
#include "ui/taskbar/layout.h"
#include "ui/taskbar/lyric_panel_layout.h"
#include "ui/taskbar/placement.h"

#include <d2d1.h>
#include <windows.h>

#include <array>
#include <utility>

namespace taskbar_detail {

struct FloatingSizeMetrics {
    bool songInfoVisible = true;
    bool albumCoverVisible = true;
    bool idleScene = false;
    bool mediaScene = false;
    float coverSlotWidthDip = 0.0f;
    float spectrumExtraDip = 0.0f;
    float pinnedControlsWidthDip = 0.0f;
    float lyricHeightDip = 0.0f;
    float secondaryHeightDip = 0.0f;
    bool hasSecondaryLayout = false;
};

struct FloatingLayoutChange {
    bool changed = false;
    bool styleChanged = false;
    bool orientationChanged = false;
    bool barScaleChanged = false;
    bool barSecondaryScaleChanged = false;
    bool barSecondaryEffectsChanged = false;
    bool invertBackgroundChanged = false;
    bool lockedChanged = false;
    bool topmostChanged = false;
    // 歌词面板缩放改变字号；行数、倾斜角、头部显隐与行排列只改变几何；景深模糊只触发重绘。
    bool panelScaleChanged = false;
    bool panelGeometryChanged = false;
    bool panelBlurChanged = false;
};

// 歌词面板内容区（未倾斜前，DIP，相对内容左上角）的分区。
struct FloatingPanelContentLayout {
    float width = 0.0f;
    float height = 0.0f;
    bool header = false;
    float headerTop = 0.0f;
    float headerHeight = 0.0f;
    bool cover = false;
    float coverX = 0.0f;
    float coverY = 0.0f;
    float coverSize = 0.0f;
    float infoX = 0.0f;
    float infoWidth = 0.0f;
    float lyricX = 0.0f;
    float lyricTop = 0.0f;
    float lyricWidth = 0.0f;
    float lyricHeight = 0.0f;
};

struct FloatingIslandStartResult {
    bool changed = false;
    bool collapsing = false;
    bool animating = false;
    bool finishedImmediately = false;
    bool expanded = false;
};

struct FloatingIslandStep {
    bool changed = false;
    bool finished = false;
    bool expanded = false;
};

struct FloatingIslandPollAction {
    bool needMouseLeave = false;
    bool startAnimation = false;
    bool expand = false;
};

struct FloatingPeekPollAction {
    bool toolHotChanged = false;
    bool toolHot = false;
    bool cancelHide = false;
    bool beginHide = false;
};

// 悬浮模式（透明歌词条、胶囊及贴边折叠灵动岛、歌词面板）的几何、交互与状态机控制器。
class FloatingController {
public:
    static constexpr float kBarWidthDip = 520.0f;
    static constexpr float kBarHeightDip = 60.0f;
    static constexpr float kBarLyricScale = 1.35f;
    static constexpr float kBarCornerRadius = 10.0f;
    static constexpr float kBarHoverPanelAlpha = 0.72f;
    static constexpr float kCapsuleWidthDip = 340.0f;
    static constexpr float kCapsuleHeightDip = 40.0f;
    static constexpr float kCapsuleVerticalWidthDip = 44.0f;
    static constexpr float kCapsuleRadius = 8.0f;
    static constexpr float kIslandWidthDip = 240.0f;
    static constexpr float kIslandHeightDip = 34.0f;
    static constexpr float kIslandSlantRatio = 0.5f;
    static constexpr float kIslandFarRadius = 12.0f;
    static constexpr float kPanelWidthDip = 420.0f;
    static constexpr float kPanelLyricScale = 1.15f;
    static constexpr float kPanelPaddingDip = 14.0f;
    static constexpr float kPanelHeaderDip = 44.0f;
    static constexpr float kPanelHeaderGapDip = 8.0f;
    static constexpr float kPanelCoverDip = 36.0f;
    static constexpr float kPanelCoverGapDip = 10.0f;
    static constexpr float kPanelRowGapDip = 10.0f;
    static constexpr float kPanelCornerRadius = 12.0f;
    static constexpr UINT kPollMs = 50;
    static constexpr UINT kIslandExpandDelayMs = 120;
    static constexpr UINT kIslandCollapseDelayMs = 450;
    static constexpr int kToolLock = 0;
    static constexpr int kToolSettings = 1;
    static constexpr int kToolCount = 2;
    static constexpr float kToolSizeDip = 22.0f;
    static constexpr float kToolGapDip = 2.0f;
    static constexpr float kToolMarginDip = 4.0f;
    static constexpr float kIslandToolSizeDip = 18.0f;
    static constexpr float kLockedToolOpacity = 0.6f;

    const FloatingLayout& layout() const { return layout_; }
    bool isBar(bool floatingActive) const;
    bool isPanel(bool floatingActive) const;
    bool isVerticalCapsule(bool floatingActive) const;
    bool verticalPopupOnRight() const { return layout_.capsuleCenterX < 0.5; }
    bool locked() const { return layout_.locked; }
    bool topmost() const { return layout_.topmost; }
    bool invertBackground() const { return layout_.invertBackground; }
    bool wantsPollTimer(bool floatingActive) const;
    float barScale() const;
    float panelScale() const;
    float heightDip(bool floatingActive) const;
    float lyricFontScale(bool floatingActive) const;
    // 透明歌词条第二行相对默认字号的倍率；其他样式与模式为 1。
    float secondaryFontScale(bool floatingActive) const;
    bool secondaryEffects(bool floatingActive) const;
    // 第二行放大后歌词条增加的高度（DIP），由宿主按字号格式测量后写入；返回是否变化。
    bool setBarSecondaryExtraDip(float extraDip);
    // 歌词面板计算高度用的行高：主行、辅助歌词与行距，无论是否开启辅助歌词都计入辅助歌词，
    // 保证面板高度不随开关变化；由宿主按字号格式测量后写入，返回是否变化。
    bool setPanelRowPitchDip(float pitchDip);
    float panelRowPitchDip() const;
    // 歌词面板顶部是否留出封面与歌曲信息区：宿主按有效外观的封面与歌曲信息开关写入，
    // 任一显示即保留；返回是否变化。
    bool setPanelHeaderVisible(bool visible);
    FloatingPanelContentLayout panelContentLayout(bool coverVisible) const;
    LyricPanelProjection panelProjection(float scale) const;
    float toolsReserveDip(bool floatingActive) const;
    float verticalLengthDip(bool floatingActive, bool songInfoVisible, bool mediaScene) const;
    float contentWidthDip(bool floatingActive, const FloatingSizeMetrics& m) const;
    float islandHeightDip(float lyricHeightDip, float secondaryHeightDip, bool hasSecondary) const;
    float panelAlpha(bool floatingActive, bool mouseOver, bool dragging) const;
    float cornerRadius(bool floatingActive, float wDip, float hDip) const;

    FloatingDockEdge islandDockEdge() const { return islandDockEdge_; }
    float islandProgress() const { return islandProgress_; }
    bool islandCursorInside() const { return islandCursorInside_; }
    bool islandEnabled(bool floatingActive) const;
    bool islandAnimating(bool floatingActive) const;
    bool islandShrunk(bool floatingActive) const;
    bool islandCollapsedHalf(bool floatingActive) const;
    float islandFadeOutAlpha() const;
    float islandFadeInAlpha(bool floatingActive) const;
    float islandLyricInset(bool floatingActive, float wDip, float hDip) const;
    float islandToolReserve() const;
    float islandLyricStart(bool floatingActive, float wDip, float hDip) const;
    float islandLyricWidth(bool floatingActive, float wDip, float hDip) const;

    WindowPlacement calculateFullPlacement(bool floatingActive, const RECT& work, float scale,
                                           const FloatingSizeMetrics& m) const;
    WindowPlacement calculatePlacement(bool floatingActive, const RECT& work, float scale,
                                       const FloatingSizeMetrics& m) const;

    int toolRects(bool floatingActive, float wDip, float hDip,
                  std::array<D2D1_RECT_F, kToolCount>& rects) const;
    int hitTool(bool floatingActive, float clientX, float clientY, float wDip, float hDip,
                float scale) const;
    bool toolZoneContains(bool floatingActive, float clientX, float clientY, float wDip,
                          float hDip, float scale) const;
    RECT toolClientRect(bool floatingActive, int tool, float wDip, float hDip, float scale) const;
    const wchar_t* toolLabel(int tool) const;

    FloatingLayoutChange applyLayout(const FloatingLayout& next, bool floatingActive);
    bool commitDraggedLayout(const RECT& work, const WindowPlacement& current);
    bool syncDockEdge(bool floatingActive, const RECT& work, const WindowPlacement& full,
                      int tolerancePx, bool cursorInsideWindow, ULONGLONG now);
    FloatingIslandStartResult startIslandAnimation(bool floatingActive, bool expand, bool animate,
                                                   ULONGLONG now);
    FloatingIslandStep advanceIsland(bool floatingActive, ULONGLONG now, bool dragging,
                                     float durationMs);
    FloatingIslandPollAction pollIsland(bool floatingActive, ULONGLONG now, bool overWindow,
                                        bool overPopup, bool mouseOver);
    // 锁定态：inToolZone 为宿主判定的可点击热区（快捷按钮区或专辑封面），位于热区时撤掉
    // 鼠标穿透并取消淡出。
    FloatingPeekPollAction pollPeek(bool floatingActive, ULONGLONG now, bool visible,
                                    bool hiddenPhase, bool yieldAllowed, bool insideWindow,
                                    bool inToolZone, UINT yieldDelayMs);

    int toolHover() const { return toolHover_; }
    int toolPressed() const { return toolPressed_; }
    bool toolHot() const { return toolHot_; }
    bool setToolHover(int tool);
    void setToolPressed(int tool) { toolPressed_ = tool; }
    int consumeToolPressed() { return std::exchange(toolPressed_, -1); }
    bool setToolHot(bool hot);
    void beginDrag(POINT offset) { dragOffset_ = offset; }
    POINT dragOffset() const { return dragOffset_; }
    bool pollTimerRunning() const { return pollTimerRunning_; }
    void setPollTimerRunning(bool running) { pollTimerRunning_ = running; }
    HWND lastForeground() const { return lastForeground_; }
    void setLastForeground(HWND hwnd) { lastForeground_ = hwnd; }
    void clearPeekTimer() { peekSinceMs_ = 0; }
    void resetIsland();
    void resetToolInteraction();
    void resetRuntime();

private:
    FloatingLayout layout_;
    float barSecondaryExtraDip_ = 0.0f;
    float panelRowPitchDip_ = 0.0f;
    bool panelHeaderVisible_ = true;
    int toolHover_ = -1;
    int toolPressed_ = -1;
    bool toolHot_ = false;
    HWND lastForeground_ = nullptr;
    POINT dragOffset_{};
    float islandProgress_ = 0.0f;
    float islandFrom_ = 0.0f;
    bool islandTargetExpanded_ = false;
    ULONGLONG islandAnimStartMs_ = 0;
    bool islandCursorInside_ = false;
    ULONGLONG islandCursorChangeMs_ = 0;
    bool pollTimerRunning_ = false;
    FloatingDockEdge islandDockEdge_ = FloatingDockEdge::None;
    ULONGLONG peekSinceMs_ = 0;
};

} // namespace taskbar_detail
