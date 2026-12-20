#pragma once

#include "model/display_types.h"

#include <windows.h>

// 卡片材质（Mica 实时映射、亚克力抓屏、动态凝光）共用的刷新率与省电档位计时策略。
namespace card_timing {

// 查询窗口所在显示器的当前刷新率（Hz），失败时回退 60。
UINT displayRefreshHz(HWND hwnd);

// 按渲染/省电档位限制最高刷新率：
// 正常 = 跟随显示器刷新率；极简 = 最高 60Hz；低渲染/完全停止 = 最高 30Hz。
UINT maxFrameRateHz(int renderMode, UINT displayHz);

// 当前窗口、当前渲染档位下每帧的定时器间隔（毫秒），最小 4ms。
UINT frameIntervalMs(HWND hwnd, int renderMode);

} // namespace card_timing
