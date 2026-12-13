#pragma once

#include <cstdint>

// 酷狗进度插件与 SMTC 子进程之间的通信协议。插件把定长帧写入继承的标准输出管道，
// 管道断开时插件自行退出。插件版本资源中的 PluginId / PluginProtocol 用于安装校验。
namespace kugou_timeline {

inline constexpr wchar_t kPluginId[] = L"kugou-timeline";
inline constexpr wchar_t kExecutableName[] = L"kugou-timeline.exe";
inline constexpr wchar_t kProtocolVersionText[] = L"1";

inline constexpr uint32_t kFrameMagic = 0x4C54474Bu; // "KGTL"
inline constexpr uint16_t kProtocolVersion = 1;

enum class FrameState : uint16_t {
    Searching = 0,   // 未找到酷狗进程或播放器对象
    Attached = 1,    // positionMs / durationMs 有效
    Unsupported = 2, // 找到酷狗进程，但特征码不匹配当前版本
};

#pragma pack(push, 1)
struct Frame {
    uint32_t magic;
    uint16_t version;
    uint16_t state;
    uint32_t processId;
    uint32_t reserved;
    int64_t sampleUtcMs; // 读取时刻，std::chrono::system_clock 的 Unix 毫秒
    int64_t positionMs;
    int64_t durationMs;
};
#pragma pack(pop)

static_assert(sizeof(Frame) == 40, "插件帧为定长 40 字节");

} // namespace kugou_timeline
