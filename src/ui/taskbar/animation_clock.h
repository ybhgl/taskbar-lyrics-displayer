#pragma once
#include "logging/ui_timing.h"
namespace taskbar_detail {
// 同一单调时间来源；各动画分别保留暂停、恢复和推进状态。与 SmtcSnapshot::sampledAtMs
// 共用 runtime_log::uiTimeMs，宿主据此按主线程采样时刻推进播放进度。
inline ULONGLONG monotonicNowMs() {
    return static_cast<ULONGLONG>(runtime_log::uiTimeMs());
}
} // namespace taskbar_detail
