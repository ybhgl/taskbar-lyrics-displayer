#pragma once
#include "model/taskbar_appearance.h"
#include <windows.h>

namespace taskbar_detail {
struct PausedContentInput {
    bool eligible = false;    // 内嵌模式且处于播放类场景
    bool playing = false;
    bool interacting = false; // 指针停在窗口上，或由窗口打开的浮窗仍在显示：只推迟收起，不影响恢复
};

// 只判定暂停后何时收起、何时恢复；各项内容的实际显示结果、窗口定位与绘制由宿主负责。
class PausedContent {
public:
    // 切歌与缓冲会短暂上报非播放状态，持续超过该时长才视为暂停。
    static constexpr ULONGLONG kCollapseDelayMs = 1500;

    void setHiddenContent(const PauseHiddenContent& hidden) { hidden_ = hidden; }
    void update(const PausedContentInput& input, ULONGLONG now);

    bool hidesLyrics() const { return collapsed_ && hidden_.lyrics; }
    bool hidesCover() const { return collapsed_ && hidden_.cover; }
    bool hidesSongInfo() const { return collapsed_ && hidden_.songInfo; }

private:
    PauseHiddenContent hidden_;
    bool paused_ = false;
    bool collapsed_ = false;
    ULONGLONG collapseAtMs_ = 0;
};
} // namespace taskbar_detail
