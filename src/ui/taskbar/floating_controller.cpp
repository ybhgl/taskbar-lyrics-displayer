#include "ui/taskbar/floating_controller.h"

#include <algorithm>
#include <cmath>

namespace taskbar_detail {

namespace {
// 宿主尚未测量字高时的行高估计，避免首帧按零高度定位。
constexpr float kPanelRowFallbackDip = 36.0f;
} // namespace

bool FloatingController::isBar(bool floatingActive) const {
    return floatingActive && layout_.style == FloatingStyle::LyricBar;
}

bool FloatingController::isPanel(bool floatingActive) const {
    return floatingActive && layout_.style == FloatingStyle::LyricPanel;
}

bool FloatingController::isVerticalCapsule(bool floatingActive) const {
    return floatingActive && layout_.style == FloatingStyle::Capsule && layout_.capsuleVertical;
}

bool FloatingController::wantsPollTimer(bool floatingActive) const {
    return floatingActive &&
           (layout_.locked || (layout_.style == FloatingStyle::Capsule && layout_.capsuleAutoHide));
}

float FloatingController::barScale() const {
    return std::clamp(layout_.barScalePercent, kFloatingBarScaleMin, kFloatingBarScaleMax) /
           100.0f;
}

float FloatingController::panelScale() const {
    return std::clamp(layout_.panelScalePercent, kFloatingPanelScaleMin,
                      kFloatingPanelScaleMax) /
           100.0f;
}

float FloatingController::heightDip(bool floatingActive) const {
    if (isPanel(floatingActive))
        return panelContentLayout(false).height;
    return isBar(floatingActive) ? kBarHeightDip * barScale() + barSecondaryExtraDip_
                                 : kCapsuleHeightDip;
}

float FloatingController::lyricFontScale(bool floatingActive) const {
    if (isPanel(floatingActive))
        return kPanelLyricScale * panelScale();
    return isBar(floatingActive) ? kBarLyricScale * barScale() : 1.0f;
}

float FloatingController::secondaryFontScale(bool floatingActive) const {
    if (!isBar(floatingActive))
        return 1.0f;
    return std::clamp(layout_.barSecondaryScalePercent, kFloatingBarSecondaryScaleMin,
                      kFloatingBarSecondaryScaleMax) /
           100.0f;
}

bool FloatingController::secondaryEffects(bool floatingActive) const {
    return isBar(floatingActive) && layout_.barSecondaryEffects;
}

bool FloatingController::setBarSecondaryExtraDip(float extraDip) {
    const float next = std::max(0.0f, extraDip);
    if (next == barSecondaryExtraDip_)
        return false;
    barSecondaryExtraDip_ = next;
    return true;
}

bool FloatingController::setPanelRowPitchDip(float pitchDip) {
    const float next = std::max(0.0f, pitchDip);
    if (next == panelRowPitchDip_)
        return false;
    panelRowPitchDip_ = next;
    return true;
}

float FloatingController::panelRowPitchDip() const {
    return panelRowPitchDip_ > 0.0f ? panelRowPitchDip_ : kPanelRowFallbackDip;
}

bool FloatingController::setPanelHeaderVisible(bool visible) {
    if (panelHeaderVisible_ == visible)
        return false;
    panelHeaderVisible_ = visible;
    return true;
}

FloatingPanelContentLayout FloatingController::panelContentLayout(bool coverVisible) const {
    FloatingPanelContentLayout result;
    const int lines =
        std::clamp(layout_.panelVisibleLines, kFloatingPanelLinesMin, kFloatingPanelLinesMax);
    result.width = kPanelWidthDip * panelScale();
    result.header = panelHeaderVisible_;
    float top = kPanelPaddingDip;
    if (result.header) {
        result.headerTop = top;
        result.headerHeight = kPanelHeaderDip;
        result.cover = coverVisible;
        result.coverSize = kPanelCoverDip;
        result.coverX = kPanelPaddingDip;
        result.coverY = top + (kPanelHeaderDip - kPanelCoverDip) * 0.5f;
        result.infoX =
            coverVisible ? kPanelPaddingDip + kPanelCoverDip + kPanelCoverGapDip : kPanelPaddingDip;
        // 快捷按钮位于右上角，歌曲信息始终为它留出位置，悬停时不重排。
        result.infoWidth =
            std::max(1.0f, result.width - result.infoX - kPanelPaddingDip - toolsReserveDip(true));
        top += kPanelHeaderDip + kPanelHeaderGapDip;
    }
    result.lyricX = kPanelPaddingDip;
    result.lyricTop = top;
    result.lyricWidth = std::max(1.0f, result.width - kPanelPaddingDip * 2.0f);
    result.lyricHeight = panelRowPitchDip() * static_cast<float>(lines);
    result.height = top + result.lyricHeight + kPanelPaddingDip;
    return result;
}

LyricPanelProjection FloatingController::panelProjection(float scale) const {
    const FloatingPanelContentLayout content = panelContentLayout(false);
    return projectLyricPanel(static_cast<int>(std::lround(content.width * scale)),
                             static_cast<int>(std::lround(content.height * scale)),
                             std::clamp(layout_.panelPitch, -kFloatingPanelTiltMax,
                                        kFloatingPanelTiltMax),
                             std::clamp(layout_.panelYaw, -kFloatingPanelTiltMax,
                                        kFloatingPanelTiltMax));
}

float FloatingController::toolsReserveDip(bool floatingActive) const {
    return floatingActive ? kToolSizeDip * kToolCount + kToolGapDip + kToolMarginDip : 0.0f;
}

float FloatingController::verticalLengthDip(bool floatingActive, bool songInfoVisible,
                                            bool mediaScene) const {
    float length = kVerticalBaseLengthDip;
    if (songInfoVisible && mediaScene)
        length += kVerticalSongInfoLengthDip;
    return length + toolsReserveDip(floatingActive);
}

float FloatingController::contentWidthDip(bool floatingActive,
                                          const FloatingSizeMetrics& m) const {
    if (isPanel(floatingActive))
        return panelContentLayout(false).width;
    float width = isBar(floatingActive) ? kBarWidthDip * barScale() : kCapsuleWidthDip;
    if (!isBar(floatingActive) && !m.songInfoVisible && !m.idleScene) {
        const float compactLeftDip = m.albumCoverVisible ? m.coverSlotWidthDip : 0.0f;
        width = width * (1.0f - kLeftRatio) + compactLeftDip;
    }
    width += m.spectrumExtraDip;
    width += m.pinnedControlsWidthDip;
    return width;
}

float FloatingController::islandHeightDip(float lyricHeightDip, float secondaryHeightDip,
                                          bool hasSecondary) const {
    const float secondaryH = hasSecondary ? 1.0f + secondaryHeightDip : 0.0f;
    return std::max(kIslandHeightDip, lyricHeightDip + secondaryH + 6.0f);
}

float FloatingController::panelAlpha(bool floatingActive, bool mouseOver, bool dragging) const {
    if (isBar(floatingActive) || isPanel(floatingActive)) {
        const int opacity = isPanel(floatingActive) ? layout_.panelBackgroundOpacity
                                                    : layout_.barBackgroundOpacity;
        const float alpha = opacity / 100.0f;
        return mouseOver || dragging ? std::max(alpha, kBarHoverPanelAlpha) : alpha;
    }
    return layout_.capsuleBackgroundOpacity / 100.0f;
}

float FloatingController::cornerRadius(bool floatingActive, float wDip, float hDip) const {
    const float radius = isPanel(floatingActive) ? kPanelCornerRadius * panelScale()
                         : isBar(floatingActive) ? kBarCornerRadius * barScale()
                                                 : kCapsuleRadius;
    return std::min({radius, wDip * 0.5f, hDip * 0.5f});
}

bool FloatingController::islandEnabled(bool floatingActive) const {
    return floatingActive && layout_.style == FloatingStyle::Capsule && layout_.capsuleAutoHide &&
           islandDockEdge_ != FloatingDockEdge::None;
}

bool FloatingController::islandAnimating(bool floatingActive) const {
    return islandEnabled(floatingActive) && islandAnimStartMs_ != 0;
}

bool FloatingController::islandShrunk(bool floatingActive) const {
    return islandEnabled(floatingActive) && (islandProgress_ < 1.0f || islandAnimStartMs_ != 0);
}

bool FloatingController::islandCollapsedHalf(bool floatingActive) const {
    return islandShrunk(floatingActive) && islandProgress_ < 0.5f;
}

float FloatingController::islandFadeOutAlpha() const {
    return std::clamp(1.0f - islandProgress_ * 2.0f, 0.0f, 1.0f);
}

float FloatingController::islandFadeInAlpha(bool floatingActive) const {
    return islandShrunk(floatingActive) ? std::clamp((islandProgress_ - 0.5f) * 2.0f, 0.0f, 1.0f)
                                        : 1.0f;
}

float FloatingController::islandLyricInset(bool floatingActive, float wDip, float hDip) const {
    const bool vertical = isVerticalCapsule(floatingActive);
    const float along = vertical ? hDip : wDip;
    const float thickness = vertical ? wDip : hDip;
    const float inset = std::min(along * 0.25f, thickness * kIslandSlantRatio) *
                        (1.0f - std::clamp(islandProgress_, 0.0f, 1.0f));
    return inset + kIslandFarRadius * 0.5f + kTextPadding;
}

float FloatingController::islandToolReserve() const {
    return layout_.locked ? kIslandToolSizeDip : 0.0f;
}

float FloatingController::islandLyricStart(bool floatingActive, float wDip, float hDip) const {
    return islandLyricInset(floatingActive, wDip, hDip) + islandToolReserve();
}

float FloatingController::islandLyricWidth(bool floatingActive, float wDip, float hDip) const {
    const float along = isVerticalCapsule(floatingActive) ? hDip : wDip;
    return std::max(1.0f, along - islandLyricStart(floatingActive, wDip, hDip) * 2.0f);
}

WindowPlacement FloatingController::calculateFullPlacement(bool floatingActive, const RECT& work,
                                                           float scale,
                                                           const FloatingSizeMetrics& m) const {
    FloatingPlacementInput input;
    input.work = work;
    input.layout = layout_;
    if (isPanel(floatingActive)) {
        // 倾斜后窗口取投影外接矩形，内容由合成器投影到窗口中央。
        const LyricPanelProjection projection = panelProjection(scale);
        input.width = projection.windowWidth;
        input.height = projection.windowHeight;
    } else if (isVerticalCapsule(floatingActive)) {
        input.width = static_cast<int>(std::lround(kCapsuleVerticalWidthDip * scale));
        input.height = static_cast<int>(
            std::lround(verticalLengthDip(floatingActive, m.songInfoVisible, m.mediaScene) * scale));
    } else {
        const float hDip = heightDip(floatingActive);
        input.width = static_cast<int>(std::lround(contentWidthDip(floatingActive, m) * scale));
        input.height = static_cast<int>(std::lround(hDip * scale));
    }
    input.dockEdge = FloatingDockEdge::None;
    return floatingPlacement(input);
}

WindowPlacement FloatingController::calculatePlacement(bool floatingActive, const RECT& work,
                                                       float scale,
                                                       const FloatingSizeMetrics& m) const {
    WindowPlacement placement = calculateFullPlacement(floatingActive, work, scale, m);
    if (!islandEnabled(floatingActive) || islandProgress_ >= 1.0f)
        return placement;

    FloatingPlacementInput input;
    input.work = work;
    input.layout = layout_;
    if (isVerticalCapsule(floatingActive)) {
        input.width = placement.width;
        input.height = static_cast<int>(std::lround(kIslandWidthDip * scale));
    } else {
        input.width = static_cast<int>(std::lround(kIslandWidthDip * scale));
        input.height = static_cast<int>(std::lround(
            islandHeightDip(m.lyricHeightDip, m.secondaryHeightDip, m.hasSecondaryLayout) *
            scale));
    }
    input.dockEdge = islandDockEdge_;
    const WindowPlacement collapsed = floatingPlacement(input);
    return interpolateWindowPlacement(collapsed, placement, islandProgress_);
}

int FloatingController::toolRects(bool floatingActive, float wDip, float hDip,
                                  std::array<D2D1_RECT_F, kToolCount>& rects) const {
    if (!floatingActive || wDip <= 0.0f || hDip <= 0.0f)
        return 0;
    const bool vertical = isVerticalCapsule(floatingActive);
    if (islandShrunk(floatingActive)) {
        if (!layout_.locked || islandProgress_ >= 0.5f)
            return 0;
        const float edge = islandLyricInset(floatingActive, wDip, hDip) - kTextPadding;
        if (vertical) {
            const float size = std::min(kIslandToolSizeDip, wDip - 4.0f);
            const float left = (wDip - size) * 0.5f;
            rects[kToolLock] = D2D1::RectF(left, edge, left + size, edge + size);
            rects[kToolSettings] = D2D1::RectF(left, hDip - edge - size, left + size, hDip - edge);
        } else {
            const float size = std::min(kIslandToolSizeDip, hDip - 4.0f);
            const float top = (hDip - size) * 0.5f;
            rects[kToolLock] = D2D1::RectF(edge, top, edge + size, top + size);
            rects[kToolSettings] = D2D1::RectF(wDip - edge - size, top, wDip - edge, top + size);
        }
        return 2;
    }
    if (vertical) {
        const float size = std::min(kToolSizeDip, wDip - 4.0f);
        const float left = (wDip - size) * 0.5f;
        const float bottom = hDip - kToolMarginDip;
        rects[kToolSettings] = D2D1::RectF(left, bottom - size, left + size, bottom);
        const float lockBottom = bottom - size - kToolGapDip;
        rects[kToolLock] = D2D1::RectF(left, lockBottom - size, left + size, lockBottom);
        return 2;
    }
    const float size = std::min(kToolSizeDip, hDip - 4.0f);
    // 歌词面板的按钮固定在右上角，其余横向样式垂直居中。
    const float top = isPanel(floatingActive) ? kToolMarginDip : (hDip - size) * 0.5f;
    const float right = wDip - kToolMarginDip;
    rects[kToolSettings] = D2D1::RectF(right - size, top, right, top + size);
    const float lockRight = right - size - kToolGapDip;
    rects[kToolLock] = D2D1::RectF(lockRight - size, top, lockRight, top + size);
    return 2;
}

int FloatingController::hitTool(bool floatingActive, float clientX, float clientY, float wDip,
                                float hDip, float scale) const {
    std::array<D2D1_RECT_F, kToolCount> rects{};
    const int count = toolRects(floatingActive, wDip, hDip, rects);
    const float s = std::max(scale, 0.01f);
    const float x = clientX / s;
    const float y = clientY / s;
    for (int i = 0; i < count; ++i) {
        const auto& r = rects[static_cast<size_t>(i)];
        if (x >= r.left - 2.0f && x < r.right + 2.0f && y >= r.top - 2.0f && y < r.bottom + 2.0f)
            return i;
    }
    return -1;
}

bool FloatingController::toolZoneContains(bool floatingActive, float clientX, float clientY,
                                          float wDip, float hDip, float scale) const {
    std::array<D2D1_RECT_F, kToolCount> rects{};
    const int count = toolRects(floatingActive, wDip, hDip, rects);
    if (count == 0)
        return false;
    const float s = std::max(scale, 0.01f);
    const float x = clientX / s;
    const float y = clientY / s;
    if (islandShrunk(floatingActive)) {
        for (int i = 0; i < count; ++i) {
            const auto& r = rects[static_cast<size_t>(i)];
            if (x >= r.left - 4.0f && x < r.right + 4.0f && y >= r.top - 4.0f &&
                y < r.bottom + 4.0f)
                return true;
        }
        return false;
    }
    const auto& lock = rects[kToolLock];
    if (isPanel(floatingActive))
        return x >= lock.left - 2.0f && x < wDip && y >= 0.0f && y < lock.bottom + 2.0f;
    return isVerticalCapsule(floatingActive) ? y >= lock.top - 2.0f : x >= lock.left - 2.0f;
}

RECT FloatingController::toolClientRect(bool floatingActive, int tool, float wDip, float hDip,
                                        float scale) const {
    std::array<D2D1_RECT_F, kToolCount> rects{};
    if (tool < 0 || tool >= toolRects(floatingActive, wDip, hDip, rects))
        return {};
    const auto& r = rects[static_cast<size_t>(tool)];
    return RECT{static_cast<LONG>(std::floor(r.left * scale)),
                static_cast<LONG>(std::floor(r.top * scale)),
                static_cast<LONG>(std::ceil(r.right * scale)),
                static_cast<LONG>(std::ceil(r.bottom * scale))};
}

const wchar_t* FloatingController::toolLabel(int tool) const {
    if (tool == kToolSettings)
        return L"打开设置";
    return layout_.locked ? L"解除锁定" : L"锁定（鼠标穿透）";
}

FloatingLayoutChange FloatingController::applyLayout(const FloatingLayout& next,
                                                     bool floatingActive) {
    FloatingLayoutChange change;
    if (layout_ == next)
        return change;
    change.changed = true;
    const bool wasVertical = isVerticalCapsule(floatingActive);
    const FloatingLayout previous = layout_;
    layout_ = next;
    change.styleChanged = previous.style != next.style;
    change.orientationChanged = floatingActive && wasVertical != isVerticalCapsule(floatingActive);
    change.barScaleChanged =
        next.style == FloatingStyle::LyricBar && previous.barScalePercent != next.barScalePercent;
    change.barSecondaryScaleChanged = next.style == FloatingStyle::LyricBar &&
                                      previous.barSecondaryScalePercent !=
                                          next.barSecondaryScalePercent;
    change.barSecondaryEffectsChanged = next.style == FloatingStyle::LyricBar &&
                                        previous.barSecondaryEffects != next.barSecondaryEffects;
    change.invertBackgroundChanged = previous.invertBackground != next.invertBackground;
    change.lockedChanged = previous.locked != next.locked;
    change.topmostChanged = previous.topmost != next.topmost;
    change.panelScaleChanged = next.style == FloatingStyle::LyricPanel &&
                               previous.panelScalePercent != next.panelScalePercent;
    change.panelGeometryChanged = next.style == FloatingStyle::LyricPanel &&
                                  (previous.panelVisibleLines != next.panelVisibleLines ||
                                   previous.panelPitch != next.panelPitch ||
                                   previous.panelYaw != next.panelYaw ||
                                   previous.panelArrangement != next.panelArrangement ||
                                   previous.panelFanCurvature != next.panelFanCurvature);
    change.panelBlurChanged = next.style == FloatingStyle::LyricPanel &&
                              (previous.panelDepthBlur != next.panelDepthBlur ||
                               previous.panelDepthBlurStrength != next.panelDepthBlurStrength);
    if (change.lockedChanged)
        resetToolInteraction();
    return change;
}

bool FloatingController::commitDraggedLayout(const RECT& work, const WindowPlacement& current) {
    const FloatingLayout next = floatingLayoutAt(work, current, layout_);
    if (next == layout_)
        return false;
    layout_ = next;
    return true;
}

bool FloatingController::syncDockEdge(bool floatingActive, const RECT& work,
                                      const WindowPlacement& full, int tolerancePx,
                                      bool cursorInsideWindow, ULONGLONG now) {
    auto edge = FloatingDockEdge::None;
    if (floatingActive && layout_.style == FloatingStyle::Capsule && layout_.capsuleAutoHide) {
        edge = floatingEdgeContact(work, full, std::max(1, tolerancePx),
                                   isVerticalCapsule(floatingActive));
    }
    if (edge == islandDockEdge_)
        return false;
    const bool wasDocked = islandDockEdge_ != FloatingDockEdge::None;
    islandDockEdge_ = edge;
    if (edge == FloatingDockEdge::None) {
        resetIsland();
        islandProgress_ = 1.0f;
    } else if (!wasDocked) {
        resetIsland();
        islandProgress_ = islandFrom_ = cursorInsideWindow ? 1.0f : 0.0f;
        islandTargetExpanded_ = cursorInsideWindow;
        islandCursorInside_ = cursorInsideWindow;
        islandCursorChangeMs_ = now;
    }
    return true;
}

FloatingIslandStartResult FloatingController::startIslandAnimation(bool floatingActive, bool expand,
                                                                   bool animate, ULONGLONG now) {
    FloatingIslandStartResult result;
    if (islandTargetExpanded_ == expand)
        return result;
    result.changed = true;
    result.collapsing = !expand;
    result.expanded = expand;
    islandTargetExpanded_ = expand;
    islandFrom_ = islandProgress_;
    if (animate && islandEnabled(floatingActive)) {
        islandAnimStartMs_ = now;
        result.animating = true;
    } else {
        islandProgress_ = expand ? 1.0f : 0.0f;
        islandAnimStartMs_ = 0;
        result.finishedImmediately = true;
    }
    return result;
}

FloatingIslandStep FloatingController::advanceIsland(bool floatingActive, ULONGLONG now,
                                                     bool dragging, float durationMs) {
    FloatingIslandStep step;
    if (!islandAnimating(floatingActive) || dragging)
        return step;
    const float elapsed =
        static_cast<float>(now > islandAnimStartMs_ ? now - islandAnimStartMs_ : 0);
    const float t = std::clamp(elapsed / std::max(1.0f, durationMs), 0.0f, 1.0f);
    const float eased = t * t * (3.0f - 2.0f * t);
    const float target = islandTargetExpanded_ ? 1.0f : 0.0f;
    islandProgress_ = islandFrom_ + (target - islandFrom_) * eased;
    step.changed = true;
    if (t >= 1.0f) {
        islandProgress_ = target;
        islandAnimStartMs_ = 0;
        step.finished = true;
        step.expanded = islandProgress_ >= 1.0f;
    }
    return step;
}

FloatingIslandPollAction FloatingController::pollIsland(bool floatingActive, ULONGLONG now,
                                                        bool overWindow, bool overPopup,
                                                        bool mouseOver) {
    FloatingIslandPollAction action;
    if (!islandEnabled(floatingActive) || layout_.locked)
        return action;
    const bool inside = overWindow || overPopup;
    if (!overWindow && mouseOver)
        action.needMouseLeave = true;
    if (inside != islandCursorInside_) {
        islandCursorInside_ = inside;
        islandCursorChangeMs_ = now;
    }
    const UINT delay = inside ? kIslandExpandDelayMs : kIslandCollapseDelayMs;
    if (inside != islandTargetExpanded_ && now - islandCursorChangeMs_ >= delay) {
        action.startAnimation = true;
        action.expand = inside;
    }
    return action;
}

FloatingPeekPollAction FloatingController::pollPeek(bool floatingActive, ULONGLONG now,
                                                    bool visible, bool hiddenPhase,
                                                    bool yieldAllowed, bool insideWindow,
                                                    bool inToolZone, UINT yieldDelayMs) {
    FloatingPeekPollAction action;
    if (!floatingActive || !layout_.locked)
        return action;
    if (hiddenPhase) {
        action.toolHotChanged = setToolHot(false);
        action.toolHot = toolHot_;
        return action;
    }
    if (!visible) {
        peekSinceMs_ = 0;
        action.toolHotChanged = setToolHot(false);
        action.toolHot = toolHot_;
        return action;
    }
    const bool hot = inToolZone || toolPressed_ >= 0;
    action.toolHotChanged = setToolHot(hot);
    action.toolHot = toolHot_;
    if (hot || !insideWindow) {
        peekSinceMs_ = 0;
        action.cancelHide = true;
        return action;
    }
    if (!yieldAllowed)
        return action;
    if (peekSinceMs_ == 0) {
        peekSinceMs_ = now;
        return action;
    }
    if (now - peekSinceMs_ >= yieldDelayMs) {
        peekSinceMs_ = 0;
        action.beginHide = true;
    }
    return action;
}

bool FloatingController::setToolHover(int tool) {
    if (toolHover_ == tool)
        return false;
    toolHover_ = tool;
    return true;
}

bool FloatingController::setToolHot(bool hot) {
    if (toolHot_ == hot)
        return false;
    toolHot_ = hot;
    return true;
}

void FloatingController::resetIsland() {
    islandProgress_ = islandFrom_ = 0.0f;
    islandTargetExpanded_ = false;
    islandAnimStartMs_ = 0;
    islandCursorInside_ = false;
    islandCursorChangeMs_ = 0;
}

void FloatingController::resetToolInteraction() {
    toolHot_ = false;
    toolHover_ = -1;
    toolPressed_ = -1;
}

void FloatingController::resetRuntime() {
    resetToolInteraction();
    lastForeground_ = nullptr;
    dragOffset_ = {};
    pollTimerRunning_ = false;
    islandDockEdge_ = FloatingDockEdge::None;
    peekSinceMs_ = 0;
    resetIsland();
}

} // namespace taskbar_detail
