#pragma once

#include <cstdint>

// 酷狗进度插件的运行状态：由 SMTC 子进程回报，主进程只用于设置界面展示。
enum class KugouTimelineState : uint8_t {
    Disabled,    // 未配置插件，插件进程未运行
    Waiting,     // 已配置，等待酷狗音乐会话
    Searching,   // 插件运行中，正在查找酷狗的播放进度
    Attached,    // 正在读取播放进度
    Unsupported, // 当前酷狗版本不受支持
    Failed,      // 插件启动失败或异常退出，等待退避重启
};
