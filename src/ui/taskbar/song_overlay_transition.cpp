#include "ui/taskbar/song_overlay_transition.h"
#include "ui/song_transition.h"

#include <cmath>

namespace taskbar_detail {
namespace {
CompositionRenderer::OutgoingFrameEffect effectFor(SongTransitionStyle style, bool vertical) {
    switch (style) {
    case SongTransitionStyle::Wipe:
        return vertical ? CompositionRenderer::OutgoingFrameEffect::WipeVertical
                        : CompositionRenderer::OutgoingFrameEffect::WipeHorizontal;
    case SongTransitionStyle::CoverFlip:
        return CompositionRenderer::OutgoingFrameEffect::Flip;
    default:
        return CompositionRenderer::OutgoingFrameEffect::Fade;
    }
}
} // namespace

bool SongOverlayTransition::prepare(CompositionRenderer& renderer, SongTransitionStyle style) {
    if (!song_transition::usesOutgoingFrame(style))
        return false;
    // 上一段封面翻转尚未收尾时，最近上屏的根内容省略了封面，新封面只在入场翻转层上。
    const bool coverOmitted =
        state_ && state_->installed && state_->hideCover && !state_->finishPresented;
    state_.reset();
    if (!renderer.captureOutgoingFrame(coverOmitted))
        return false;
    State state;
    state.style = style;
    state.durationMs = song_transition::durationMs(style);
    state.hideCover = style == SongTransitionStyle::CoverFlip;
    state_ = state;
    return true;
}

void SongOverlayTransition::recordCover(const D2D1_RECT_F& rect, float radius) {
    if (!hidesCover())
        return;
    state_->cover = rect;
    state_->coverRadius = radius;
    state_->coverRecorded = true;
}

std::optional<SongOverlayTransition::FlipCover> SongOverlayTransition::flipCover() const {
    if (!pendingInstall() || !state_->hideCover || !state_->coverRecorded)
        return std::nullopt;
    return FlipCover{state_->cover, state_->coverRadius};
}

bool SongOverlayTransition::install(CompositionRenderer& renderer, bool vertical, float scale,
                                    bool flipInReady, ULONGLONG now) {
    if (!pendingInstall())
        return false;
    auto& state = *state_;
    const bool flipIn = flipInReady && flipCover().has_value();
    CompositionRenderer::OutgoingFrameAnimation animation;
    animation.durationSec = state.durationMs / 1000.0f;
    animation.effect = effectFor(state.style, vertical);
    if (flipIn) {
        animation.flipRect = {static_cast<LONG>(std::floor(state.cover.left * scale)),
                              static_cast<LONG>(std::floor(state.cover.top * scale)),
                              static_cast<LONG>(std::ceil(state.cover.right * scale)),
                              static_cast<LONG>(std::ceil(state.cover.bottom * scale))};
    }
    if (!renderer.animateOutgoingFrame(animation))
        return clear(renderer);
    state.installed = true;
    state.startMs = now;
    // 没有封面可翻转时只保留淡化部分；本帧已省略封面，需要补画一帧。
    if (state.hideCover && !flipIn) {
        state.hideCover = false;
        return true;
    }
    return false;
}

void SongOverlayTransition::onPresented() {
    if (state_ && state_->finishing)
        state_->finishPresented = true;
}

bool SongOverlayTransition::advance(CompositionRenderer& renderer, ULONGLONG now) {
    if (!state_ || !state_->installed)
        return false;
    if (state_->finishing) {
        if (!state_->finishPresented)
            return false;
        renderer.clearOutgoingFrame();
        state_.reset();
        return true;
    }
    if (now < state_->startMs ||
        now - state_->startMs < static_cast<ULONGLONG>(std::ceil(state_->durationMs)))
        return false;
    state_->finishing = true;
    return true;
}

bool SongOverlayTransition::clear(CompositionRenderer& renderer) {
    if (!state_)
        return false;
    renderer.clearOutgoingFrame();
    const bool coverHidden = state_->hideCover;
    state_.reset();
    return coverHidden;
}
} // namespace taskbar_detail
