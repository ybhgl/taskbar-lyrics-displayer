#pragma once

#include "media/generic_smtc_filter.h"
#include "media/kugou_timeline_types.h"
#include "media/smtc/smtc_player_adapter.h"

#include <windows.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// SMTC 子进程与主进程之间的消息定义和二进制编解码。
// 帧格式：u32 长度（含类型字节）+ u8 消息类型 + 负载，字段按小端顺序写入。
namespace smtc_ipc {

// 单帧上限：封面最大 4 MiB，其余字段远小于该值。
inline constexpr uint32_t kMaxFrameBytes = 8u * 1024u * 1024u;

enum class MessageType : uint8_t {
    // 主进程 → 子进程
    SelectionConfig = 1,
    SelectSource = 2,
    Control = 3,
    ThumbnailRequest = 4,
    KugouTimelineConfig = 5,
    // 子进程 → 主进程
    Ready = 64,
    SessionAttached = 65,
    PlaybackReport = 66,
    FullReport = 67,
    SourceList = 68,
    ObservedGenericSources = 69,
    Thumbnail = 70,
    ControlResult = 71,
    Log = 72,
    KugouTimelineStatus = 73,
};

enum class ControlAction : uint8_t { PlayPause, SkipNext, SkipPrevious, CycleRepeat, Seek };

struct ControlCommand {
    ControlAction action = ControlAction::PlayPause;
    uint64_t hostSession = 0; // 主进程校验时子进程绑定的会话序号，不一致时子进程丢弃
    int64_t positionMs = 0;   // Seek 目标位置，主进程已按时长钳制
    int32_t repeatMode = 0;   // CycleRepeat 目标 AutoRepeatMode
    bool shuffle = false;     // CycleRepeat 目标随机开关
    int32_t playMode = -1;    // CycleRepeat 目标播放模式，失败时原样回报
    int32_t baseMode = -1;    // CycleRepeat 切换前的播放模式，仅用于日志
    // 以下为主进程快照字段，仅用于子进程诊断日志。
    SmtcPlayerType player = SmtcPlayerType::Unknown;
    PlaybackStatus status = PlaybackStatus::Stopped;
    bool canPrev = false;
    bool canPlayPause = false;
    bool canNext = false;
};

struct ThumbnailRequest {
    uint64_t generation = 0;
    std::wstring source;
    std::wstring title;
    std::wstring artist;
    std::wstring album;
};

struct SessionAttached {
    uint64_t hostSession = 0;
    bool alive = false;
};

// 第一段刷新：播放状态先行回报，暂停和恢复不必等待媒体属性读取。
struct PlaybackReport {
    uint64_t hostSession = 0;
    int64_t readUtcMs = 0;
    smtc::PlaybackSample playback;
    smtc::TimelineSample timeline; // 仅状态变化时读取
};

// 第二段刷新：识别结果、媒体属性、时间线与循环模式的原始读取值。
struct FullReport {
    uint64_t hostSession = 0;
    int64_t readUtcMs = 0;
    smtc::SmtcSessionIdentity identity;
    bool mediaPropertiesChanged = false;
    bool metadataRead = false;       // 取得了媒体属性对象，可用于封面读取
    bool metadataFieldsRead = false; // 标题等字段完整读取
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    std::wstring albumArtist;
    bool hasNeteaseSongId = false;
    std::wstring neteaseSongId;
    bool samplesRead = false; // 时间线与播放信息读取未抛出异常
    smtc::TimelineSample timeline;
    smtc::PlaybackSample playback;
    bool playbackInfoPresent = false;
    bool repeatRead = false;     // 循环模式字段读取未抛出异常
    int32_t reportedRepeat = -1; // -1 表示播放器未上报 AutoRepeatMode
    bool shuffleReported = false;
    bool shuffle = false;
};

enum class ThumbnailOutcome : uint8_t { Missing, Failed, Loaded };

struct ThumbnailResult {
    uint64_t generation = 0;
    uint64_t sequence = 0;
    ThumbnailOutcome outcome = ThumbnailOutcome::Missing;
    std::shared_ptr<const std::vector<uint8_t>> bytes;
};

struct ControlResult {
    int32_t failedPlayMode = -1;
};

class Writer {
public:
    explicit Writer(MessageType type);

    void u8(uint8_t value);
    void u32(uint32_t value);
    void u64(uint64_t value);
    void i32(int32_t value);
    void i64(int64_t value);
    void boolean(bool value);
    void text(const std::wstring& value);
    void bytes(const std::vector<uint8_t>& value);

    // 回填长度前缀后返回完整帧。
    const std::vector<uint8_t>& frame();

private:
    void raw(const void* data, size_t size);
    std::vector<uint8_t> buffer_;
};

// 所有读取都做边界检查；任何字段越界或取值非法都返回 false。
class Reader {
public:
    Reader(const uint8_t* data, size_t size) : data_(data), size_(size) {}

    bool u8(uint8_t& value);
    bool u32(uint32_t& value);
    bool u64(uint64_t& value);
    bool i32(int32_t& value);
    bool i64(int64_t& value);
    bool boolean(bool& value);
    bool text(std::wstring& value);
    bool bytes(std::vector<uint8_t>& value);
    bool done() const { return offset_ == size_; }

private:
    bool raw(void* out, size_t size);
    const uint8_t* data_ = nullptr;
    size_t size_ = 0;
    size_t offset_ = 0;
};

Writer encodeSelectionConfig(const SmtcSelectionConfig& config);
Writer encodeSelectSource(const std::wstring& appUserModelId);
Writer encodeControl(const ControlCommand& command);
Writer encodeThumbnailRequest(const ThumbnailRequest& request);
Writer encodeReady();
Writer encodeSessionAttached(const SessionAttached& message);
Writer encodePlaybackReport(const PlaybackReport& report);
Writer encodeFullReport(const FullReport& report);
Writer encodeSourceList(const SmtcSourceSelection& selection);
Writer encodeObservedGenericSources(const std::vector<std::wstring>& sources);
Writer encodeThumbnail(const ThumbnailResult& result);
Writer encodeControlResult(const ControlResult& result);
Writer encodeLog(const std::wstring& line);
// 插件可执行文件路径为空表示停用插件。
Writer encodeKugouTimelineConfig(const std::wstring& executablePath);
Writer encodeKugouTimelineStatus(KugouTimelineState state);

// 解码负载（不含类型字节），要求恰好读完全部负载。
bool decodeSelectionConfig(const std::vector<uint8_t>& payload, SmtcSelectionConfig& config);
bool decodeSelectSource(const std::vector<uint8_t>& payload, std::wstring& appUserModelId);
bool decodeControl(const std::vector<uint8_t>& payload, ControlCommand& command);
bool decodeThumbnailRequest(const std::vector<uint8_t>& payload, ThumbnailRequest& request);
bool decodeSessionAttached(const std::vector<uint8_t>& payload, SessionAttached& message);
bool decodePlaybackReport(const std::vector<uint8_t>& payload, PlaybackReport& report);
bool decodeFullReport(const std::vector<uint8_t>& payload, FullReport& report);
bool decodeSourceList(const std::vector<uint8_t>& payload, SmtcSourceSelection& selection);
bool decodeObservedGenericSources(const std::vector<uint8_t>& payload,
                                  std::vector<std::wstring>& sources);
bool decodeThumbnail(const std::vector<uint8_t>& payload, ThumbnailResult& result);
bool decodeControlResult(const std::vector<uint8_t>& payload, ControlResult& result);
bool decodeLog(const std::vector<uint8_t>& payload, std::wstring& line);
bool decodeKugouTimelineConfig(const std::vector<uint8_t>& payload, std::wstring& executablePath);
bool decodeKugouTimelineStatus(const std::vector<uint8_t>& payload, KugouTimelineState& state);

// 阻塞写入一整帧；管道断开时返回 false。
bool writeFrame(HANDLE pipe, const std::vector<uint8_t>& frame);
// 阻塞读取一整帧；管道关闭、长度非法时返回 false。
bool readFrame(HANDLE pipe, MessageType& type, std::vector<uint8_t>& payload);
// 直接解析已在内存中的完整帧，供测试与 readFrame 共用同一套校验。
bool parseFrame(const std::vector<uint8_t>& frame, MessageType& type, std::vector<uint8_t>& payload);

} // namespace smtc_ipc
