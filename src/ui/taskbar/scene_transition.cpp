#include "ui/taskbar/scene_transition.h"
#include <algorithm>
#include <cmath>

namespace taskbar_detail {

bool SceneTransition::isMediaScene(DisplayScene scene) {
    return scene == DisplayScene::Searching || scene == DisplayScene::Lyrics ||
           scene == DisplayScene::Spectrum || scene == DisplayScene::Message;
}

bool SceneTransition::switchesPage(DisplayScene from, DisplayScene to) {
    return (from == DisplayScene::Idle && isMediaScene(to)) ||
           (isMediaScene(from) && to == DisplayScene::Idle);
}

void SceneTransition::beginContent(DisplayScene outgoing, int width, int height) {
    outgoingScene_ = outgoing;
    fromWidth_ = width;
    fromHeight_ = height;
    needsRelayout_ = false;
}

void SceneTransition::resetContent() {
    outgoingScene_ = DisplayScene::NoPlayback;
    fromWidth_ = 0;
    fromHeight_ = 0;
    needsRelayout_ = false;
}

namespace {
WindowPlacement unionPlacement(const WindowPlacement& a, const WindowPlacement& b) {
    const int left = std::min(a.x, b.x);
    const int top = std::min(a.y, b.y);
    const int right = std::max(a.x + a.width, b.x + b.width);
    const int bottom = std::max(a.y + a.height, b.y + b.height);
    WindowPlacement result = b;
    result.x = left;
    result.y = top;
    result.width = std::max(1, right - left);
    result.height = std::max(1, bottom - top);
    return result;
}
} // namespace

bool SceneTransition::beginResize(const WindowPlacement& from, const WindowPlacement& to,
                                  ULONGLONG now, bool followsContent) {
    if (sameWindowGeometry(from, to)) {
        cancelResize();
        return false;
    }
    resize_ = Resize{from, to, unionPlacement(from, to), from, now, followsContent, false};
    return true;
}

bool SceneTransition::targets(const WindowPlacement& placement) const {
    return resize_ && sameWindowGeometry(resize_->to, placement);
}

void SceneTransition::synchronizeResizeStart(ULONGLONG now) {
    if (resizeFollowsContent())
        resize_->startMs = now;
}

std::optional<WindowPlacement> SceneTransition::advanceResize(ULONGLONG now) {
    if (!resize_)
        return std::nullopt;
    auto& resize = *resize_;
    const auto elapsed = now > resize.startMs ? now - resize.startMs : 0;
    const float progress = std::clamp(static_cast<float>(elapsed) / kDurationMs, 0.0f, 1.0f);
    const float t = progress * progress * (3.0f - 2.0f * progress);
    const WindowPlacement placement = interpolateWindowPlacement(resize.from, resize.to, t);
    const bool changed = !sameWindowGeometry(placement, resize.current);
    resize.current = placement;
    if (progress >= 1.0f)
        cancelResize();
    return changed ? std::optional<WindowPlacement>(placement) : std::nullopt;
}
} // namespace taskbar_detail
