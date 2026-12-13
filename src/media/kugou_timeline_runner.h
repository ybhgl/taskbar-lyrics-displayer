#pragma once

#include "media/kugou_timeline_types.h"

#include <windows.h>

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

// SMTC 子进程内的酷狗进度插件管理：按配置与当前会话启停插件进程，在读取线程接收进度帧。
// 插件进程由 SMTC 子进程创建，随其所属作业对象一同结束；管道断开时插件自行退出。
// update、state、sample 与 markReported 只在 SMTC 轮询线程调用；stop 在轮询线程结束后调用。
// 只转交插件的原始采样，切歌与拖动后的进度处理由主进程的酷狗适配器完成。
class KugouTimelineRunner {
public:
    struct Sample {
        int64_t positionMs = 0;
        int64_t durationMs = 0;
        int64_t sampleUtcMs = 0;
        // 与上一帧相比进度按正常速度前进。拖动或切歌后酷狗会先把进度字段停在目标位置约 1 秒
        // （淡出旧音频并缓冲），这段时间以及刚跳变的一帧为 false；首帧无从比较，视为 true。
        bool settled = true;
    };

    // 插件状态变化，或进度与上次回报明显不符（拖动、切歌、缓冲）时在读取线程调用，
    // 只用于唤醒轮询线程重新回报。
    explicit KugouTimelineRunner(std::function<void()> onChanged);
    ~KugouTimelineRunner();

    KugouTimelineRunner(const KugouTimelineRunner&) = delete;
    KugouTimelineRunner& operator=(const KugouTimelineRunner&) = delete;

    // executablePath 为空表示未启用插件；active 表示当前绑定的是酷狗音乐会话。
    // 同时负责回收异常退出的插件并按退避间隔重启。
    void update(const std::wstring& executablePath, bool active);
    KugouTimelineState state() const;
    // 仅在插件正在读取播放进度时返回最新采样。
    std::optional<Sample> sample() const;
    // 记录已回报给主进程的进度，作为之后判断跳变的基准。
    void markReported(const Sample& reported, bool playing);
    void stop();

private:
    bool launch(const std::wstring& executablePath);
    void stopProcess();
    void readFrames(HANDLE pipe);
    void setState(KugouTimelineState state);
    bool jumpedLocked(const Sample& sample) const;

    const std::function<void()> onChanged_;

    // 以下字段只由轮询线程访问。
    HANDLE process_ = nullptr;
    HANDLE pipe_ = nullptr;
    DWORD processId_ = 0;
    std::thread reader_;
    std::wstring launchedPath_;
    ULONGLONG launchedAtMs_ = 0;
    ULONGLONG nextLaunchAtMs_ = 0;
    DWORD restartDelayMs_;

    // 以下字段由读取线程与轮询线程共享。
    mutable std::mutex mutex_;
    KugouTimelineState state_ = KugouTimelineState::Disabled;
    bool readerExited_ = false;
    std::optional<Sample> latest_;
    std::optional<Sample> reported_;
    bool reportedPlaying_ = false;
    ULONGLONG lastWakeMs_ = 0;
};
