#include "ui/taskbar/karaoke_tracker.h"
#include <algorithm>
#include <cmath>

void KaraokeTracker::build(const std::vector<LyricLine>& lines, int lineIndex,
                           IDWriteTextLayout* layout) {
    clearGeometry();
    if (lineIndex < 0 || (size_t)lineIndex >= lines.size() || !layout)
        return;
    const LyricLine& line = lines[(size_t)lineIndex];
    if (line.chars.empty())
        return;
    spans_ = karaoke_timeline::buildSpans(line, layout);
    geometryLine_ = lineIndex;
    geometryLayout_ = layout;
}

float KaraokeTracker::target(int currentLine, IDWriteTextLayout* layout, int64_t positionMs,
                             int64_t& durOut) const {
    durOut = 0;
    if (geometryLine_ != currentLine || geometryLayout_ != layout || spans_.empty())
        return 0.0f;

    const KaraokeSpan* active = karaoke_timeline::activeSpan(spans_, positionMs);
    if (!active)
        return 0.0f;
    durOut = std::max<int64_t>(active->endMs - active->startMs, 1);
    return active->startX +
           (active->endX - active->startX) * karaoke_timeline::spanFraction(*active, positionMs);
}

float KaraokeTracker::advance(int currentLine, IDWriteTextLayout* layout, int64_t positionMs,
                              bool animations, bool transitioning, ULONGLONG now) {
    if (holdingProgress_ && line_ == currentLine && geometryLayout_ == layout)
        return progress_;

    int64_t charDur = 0;
    float target = this->target(currentLine, layout, positionMs, charDur);
    if (!animations) {
        tick_ = now;
        line_ = currentLine;
        smooth_ = target;
        progress_ = target;
        settled_ = true;
        entering_ = false;
        return target;
    }
    float dt = tick_ ? (float)(now - tick_) : 16.7f;
    tick_ = now;
    float gap = target - smooth_;
    const bool lineChanged = line_ != currentLine;
    if (lineChanged) {
        line_ = currentLine;
        entering_ = transitioning;
        smooth_ = entering_ ? 0.0f : target;
    } else if (std::fabs(gap) > 100.0f && !entering_) {
        smooth_ = target;
    } else {
        float tau = std::clamp((float)charDur * 0.25f, 40.0f, 200.0f);
        float alpha = 1.0f - std::exp(-dt / tau);
        smooth_ += gap * alpha;
    }
    progress_ = smooth_;
    settled_ = std::fabs(target - smooth_) < 0.5f;
    if (settled_ && !transitioning)
        entering_ = false;
    return progress_;
}

void KaraokeTracker::clearGeometry() {
    spans_.clear();
    geometryLine_ = -1;
    geometryLayout_ = nullptr;
    holdingProgress_ = false;
}

void KaraokeTracker::holdProgress() {
    holdingProgress_ = line_ >= 0 && geometryLine_ == line_ && geometryLayout_ != nullptr;
    if (holdingProgress_) {
        settled_ = true;
        entering_ = false;
    }
}

void KaraokeTracker::invalidateProgress() {
    if (holdingProgress_)
        tick_ = 0;
    holdingProgress_ = false;
    settled_ = false;
}

void KaraokeTracker::reset() {
    clearGeometry();
    progress_ = smooth_ = 0.0f;
    line_ = -1;
    entering_ = false;
    tick_ = 0;
    settled_ = true;
}
void KaraokeTracker::retarget(ULONGLONG now) {
    line_ = -1;
    holdingProgress_ = false;
    settled_ = false;
    tick_ = now;
    entering_ = false;
}
void KaraokeTracker::finishTransition(int line, IDWriteTextLayout* layout, int64_t position,
                                      bool hasKaraoke, ULONGLONG now) {
    tick_ = now;
    if (holdingProgress_ && hasKaraoke && line_ == line && geometryLayout_ == layout)
        return;
    holdingProgress_ = false;
    const bool preserve = entering_ && line_ == line;
    line_ = line;
    if (hasKaraoke) {
        int64_t duration = 0;
        const float next = target(line, layout, position, duration);
        if (preserve) {
            progress_ = smooth_;
            settled_ = std::fabs(next - smooth_) < 0.5f;
        } else {
            smooth_ = progress_ = next;
            settled_ = true;
            entering_ = false;
        }
    } else {
        smooth_ = progress_ = 0.0f;
        settled_ = true;
        entering_ = false;
    }
}
