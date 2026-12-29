#pragma once
#include "ui/taskbar/placement.h"
#include <optional>

namespace taskbar_detail {
// 只拥有场景快照和尺寸时间轴；窗口移动与绘制提交仍由宿主执行。
class SceneTransition {
public:
    static constexpr float kDurationMs = 240.0f;
    static bool isMediaScene(DisplayScene scene);
    static bool switchesPage(DisplayScene from, DisplayScene to);

    void beginContent(DisplayScene outgoing, int width, int height);
    void resetContent();
    DisplayScene outgoingScene() const { return outgoingScene_; }
    int fromWidth() const { return fromWidth_; }
    int fromHeight() const { return fromHeight_; }
    bool needsRelayout() const { return needsRelayout_; }
    void setNeedsRelayout(bool value) { needsRelayout_ = value; }

    // followsContent 为 false 时尺寸动画不依附内容转场，歌词转场结束或重置不会中断它。
    bool beginResize(const WindowPlacement& from, const WindowPlacement& to, ULONGLONG now,
                     bool followsContent = true);
    void cancelResize() { resize_.reset(); }
    bool resizing() const { return resize_.has_value(); }
    bool resizeFollowsContent() const { return resize_ && resize_->followsContent; }
    // 独立尺寸动画的起点与终点；没有进行中的独立动画时为空。
    const WindowPlacement* independentResizeOrigin() const {
        return resize_ && !resize_->followsContent ? &resize_->from : nullptr;
    }
    const WindowPlacement* independentResizeTarget() const {
        return resize_ && !resize_->followsContent ? &resize_->to : nullptr;
    }
    // 尺寸动画期间固定的宿主并集画布、终点及当前动画矩形；画布已应用后方可按相对偏移绘制。
    const WindowPlacement* resizeCanvas() const { return resize_ ? &resize_->canvas : nullptr; }
    const WindowPlacement* resizeTarget() const { return resize_ ? &resize_->to : nullptr; }
    const WindowPlacement* resizeCurrent() const { return resize_ ? &resize_->current : nullptr; }
    const WindowPlacement* resizeViewport() const {
        return resize_ && resize_->canvasApplied ? &resize_->current : nullptr;
    }
    void markResizeCanvasApplied() {
        if (resize_)
            resize_->canvasApplied = true;
    }
    bool targets(const WindowPlacement& placement) const;
    void synchronizeResizeStart(ULONGLONG now);
    std::optional<WindowPlacement> advanceResize(ULONGLONG now);

private:
    struct Resize {
        WindowPlacement from, to, canvas, current;
        ULONGLONG startMs;
        bool followsContent;
        bool canvasApplied = false;
    };
    std::optional<Resize> resize_;
    DisplayScene outgoingScene_ = DisplayScene::NoPlayback;
    int fromWidth_ = 0;
    int fromHeight_ = 0;
    bool needsRelayout_ = false;
};
} // namespace taskbar_detail
