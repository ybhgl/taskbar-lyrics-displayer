#include "ui/taskbar/paused_content.h"

namespace taskbar_detail {
void PausedContent::update(const PausedContentInput& input, ULONGLONG now) {
    if (!input.eligible) {
        paused_ = false;
        collapsed_ = false;
        return;
    }
    if (input.playing) {
        paused_ = false;
        collapsed_ = false;
        return;
    }
    if (!paused_) {
        paused_ = true;
        collapseAtMs_ = now + kCollapseDelayMs;
    }
    if (!input.interacting && now >= collapseAtMs_)
        collapsed_ = true;
}
} // namespace taskbar_detail
