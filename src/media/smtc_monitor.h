#pragma once

#include "media/audio_target.h"
#include "media/generic_smtc_filter.h"
#include "media/kugou_timeline_types.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

enum class PlaybackStatus { Stopped, Playing, Paused, Other };

// Generic：白名单外任意 SMTC 会话的兜底类型，走通用采样与元数据歌词路径。
// KuGou：酷狗音乐不上报 SMTC 进度，安装进度插件后由插件补齐时间线；歌词与缓存键沿用 Generic。
// Generic 必须保持为最后一项，IPC 以它作为合法取值上界。
enum class SmtcPlayerType { Unknown, QQMusic, NetEase, Soda, Spotify, SaltPlayer, KuGou, Generic };

// SMTC 统一快照：锚点进度 + 本机时间，渲染侧据此插值
struct SmtcSnapshot {
    uint64_t sessionGeneration = 0; // 每次重新绑定会话递增，同一应用重启也会改变。
    SmtcPlayerType player = SmtcPlayerType::Unknown;
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    std::wstring albumArtist;
    std::wstring neteaseSongId;          // 网易云增强会话通过 Genres 传递的歌曲 ID
    std::wstring sourceAppUserModelId;   // 会话来源标识
    bool enhancedSmtc = false;           // 是否为带歌曲 ID/进度的增强会话
    int64_t durationMs = 0;
    int64_t positionMs = 0;   // 锚点进度（snapshot() 返回时已按播放状态插值）
    int64_t anchorUtcMs = 0;  // 锚点对应的本机系统时间
    // snapshot() 计算 positionMs 的时刻（runtime_log::uiTimeMs 单调时钟）；展示层据此推进进度，
    // 不能以之后填帧或宿主收到的时刻为准。
    uint64_t sampledAtMs = 0;
    // QQ 切歌窗口内时间线仍是旧歌残留：durationMs/positionMs 不可信，
    // 此时不应按它们发起歌词请求（时长过滤会把正确候选全部淘汰）。
    // 仅 QQ 适配器会置位。
    bool timelineStale = false;
    PlaybackStatus status = PlaybackStatus::Stopped;
    bool sessionAlive = false; // 当前是否存在可消费的已适配播放器会话
    std::shared_ptr<const std::vector<uint8_t>> thumbnail; // 专辑封面图片字节（共享避免快照拷贝）
    bool canPrev = false;
    bool canPlayPause = false;
    bool canNext = false;
    bool canSeek = false;
    bool canRepeat = false;
    bool canSwitchSource = false;
    // 原始 SMTC 循环维度：0 关闭、1 单曲循环、2 列表循环（AutoRepeatMode）。
    int repeatMode = 0;
    bool shuffle = false; // 随机播放是独立开关（IsShuffleActive），不在 AutoRepeatMode 里
    // 合并成用户视角的四种播放模式：0 顺序、1 列表循环、2 单曲循环、3 随机播放。
    int playMode() const {
        if (shuffle)
            return 3;
        if (repeatMode == 2)
            return 1;
        if (repeatMode == 1)
            return 2;
        return 0;
    }
    static constexpr int nextPlayMode(int mode) noexcept {
        return mode == 2 ? 3 : (mode == 3 ? 0 : 2);
    }
    // 除插值进度、锚点与采样时刻外全部相同：播放器周期性上报进度时只有这些变化。新增字段需同步加入比较。
    bool sameExceptTimeline(const SmtcSnapshot& other) const {
        return sessionGeneration == other.sessionGeneration && player == other.player &&
               title == other.title && artist == other.artist && album == other.album &&
               albumArtist == other.albumArtist && neteaseSongId == other.neteaseSongId &&
               sourceAppUserModelId == other.sourceAppUserModelId &&
               enhancedSmtc == other.enhancedSmtc && durationMs == other.durationMs &&
               timelineStale == other.timelineStale && status == other.status &&
               sessionAlive == other.sessionAlive && thumbnail == other.thumbnail &&
               canPrev == other.canPrev && canPlayPause == other.canPlayPause &&
               canNext == other.canNext && canSeek == other.canSeek &&
               canRepeat == other.canRepeat && canSwitchSource == other.canSwitchSource &&
               repeatMode == other.repeatMode && shuffle == other.shuffle;
    }
};

struct SmtcPlaybackSource {
    std::wstring appUserModelId;
    SmtcPlayerType player;
};

struct SmtcSourceSelection {
    std::vector<SmtcPlaybackSource> available;
    std::wstring preferredAppUserModelId; // 空值表示自动选择
};

struct SmtcSelectionConfig {
    GenericSmtcFilterConfig genericFilter;
    std::vector<std::wstring> highPrioritySources; // 按优先级由高到低排列。
};

struct SmtcHostDiagnostics {
    bool running = false;
    uint32_t pid = 0;
    unsigned restartCount = 0;
    uint32_t lastExitCode = 0;
    uint64_t lastUptimeMs = 0;
    uint64_t commandOverflowCount = 0;
};

// 监听受支持的系统媒体会话。WinRT 会话访问在独立的 SMTC 子进程中完成，
// 系统组件异常只结束子进程；子进程重启期间保留最后一份快照。
class SmtcMonitor {
public:
    using ChangeCallback = std::function<void()>; // 快照变化后触发（子进程消息读取线程）

    SmtcMonitor();
    ~SmtcMonitor();

    SmtcMonitor(const SmtcMonitor&) = delete;
    SmtcMonitor& operator=(const SmtcMonitor&) = delete;

    // onKugouTimelineStatus 在酷狗进度插件状态变化后触发（子进程消息读取线程）。
    void start(ChangeCallback onChange, ChangeCallback onKugouTimelineStatus);
    // 会话识别规则和自动选择优先级在运行期实时生效。
    void setSelectionConfig(SmtcSelectionConfig config);
    // 仅开关白名单外通用 SMTC 会话识别的便捷入口。
    void setGenericSmtcEnabled(bool enabled);
    // 设置酷狗进度插件可执行文件路径；传空值停用插件。子进程重启后自动补发。
    void setKugouTimelinePlugin(std::wstring executablePath);
    KugouTimelineState kugouTimelineState() const;
    // 返回运行期间检测到的所有非内置 SMTC 会话来源标识（去重、按最近活跃优先）。
    std::vector<std::wstring> observedGenericSources() const;
    SmtcSourceSelection sourceSelection() const;
    SmtcHostDiagnostics hostDiagnostics() const;
    void selectSource(std::wstring appUserModelId); // 传空值恢复自动选择
    void cycleSource(int steps);
    SmtcSnapshot snapshot() const; // 当前快照（Playing 时进度已插值）

    // 播放控制（无会话或调用失败时不改变 UI，并记录诊断日志）
    void playPause(uint64_t sessionGeneration);
    void seek(uint64_t sessionGeneration, int64_t positionMs);
    void skipNext(uint64_t sessionGeneration);
    void skipPrevious(uint64_t sessionGeneration);
    // 切换播放模式：顺序播放 → 单曲循环 → 随机播放 → 顺序播放（由播放器通过 SMTC 执行）。
    void cycleRepeatMode(uint64_t sessionGeneration);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
