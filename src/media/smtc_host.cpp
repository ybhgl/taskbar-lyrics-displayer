#include "media/smtc_host.h"

#include "logging/runtime_logger.h"
#include "media/kugou_timeline_runner.h"
#include "media/player_source.h"
#include "media/smtc_ipc.h"
#include "media/smtc/kugou_smtc_adapter.h"
#include "media/smtc/netease_smtc_adapter.h"
#include "media/smtc/qq_music_smtc_adapter.h"
#include "media/smtc/sampled_smtc_adapter.h"
#include "media/smtc/smtc_common.h"

#include <tlhelp32.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.h>
#include <winrt/Windows.Media.Control.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cwchar>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

using Session = smtc::Session;
using namespace winrt;
using namespace winrt::Windows::Media::Control;

namespace {

// 没有系统事件时的健康检查间隔；会话事件到达时立即刷新。
constexpr auto kHealthCheckInterval = std::chrono::milliseconds(1000);

// 子进程各线程共用的事件管道；按整帧加锁写入，主进程断开后静默丢弃。
class EventChannel {
public:
    void bind(HANDLE pipe) {
        std::lock_guard<std::mutex> lock(mutex_);
        pipe_ = pipe;
    }

    void send(smtc_ipc::Writer& message) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!pipe_ || broken_)
            return;
        if (!smtc_ipc::writeFrame(pipe_, message.frame()))
            broken_ = true;
    }

private:
    std::mutex mutex_;
    HANDLE pipe_ = nullptr;
    bool broken_ = false;
};

EventChannel& eventChannel() {
    static EventChannel channel;
    return channel;
}

void sendEvent(smtc_ipc::Writer message) {
    eventChannel().send(message);
}

void forwardLog(const std::wstring& message) {
    sendEvent(smtc_ipc::encodeLog(message));
}

bool processAlive(const wchar_t* executableName) {
    if (!executableName || !*executableName)
        return false;

    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return false;

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, executableName) == 0) {
                found = true;
                break;
            }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return found;
}

bool playerProcessAlive(SmtcPlayerType player) {
    const auto* source = player_source::find(player);
    return source && !source->processNames.empty() &&
           processAlive(source->processNames.front());
}

const wchar_t* playerName(SmtcPlayerType player) noexcept {
    switch (player) {
    case SmtcPlayerType::QQMusic:
        return L"QQMusic";
    case SmtcPlayerType::NetEase:
        return L"NetEase";
    case SmtcPlayerType::Soda:
        return L"Soda Music";
    case SmtcPlayerType::Spotify:
        return L"Spotify";
    case SmtcPlayerType::SaltPlayer:
        return L"Salt Player";
    case SmtcPlayerType::KuGou:
        return L"KuGou";
    case SmtcPlayerType::Generic:
        return L"Generic";
    default:
        return L"Unknown";
    }
}

const wchar_t* playbackStatusName(PlaybackStatus status) noexcept {
    switch (status) {
    case PlaybackStatus::Stopped:
        return L"Stopped";
    case PlaybackStatus::Playing:
        return L"Playing";
    case PlaybackStatus::Paused:
        return L"Paused";
    default:
        return L"Other";
    }
}

const wchar_t* asyncStatusName(winrt::Windows::Foundation::AsyncStatus status) noexcept {
    using AsyncStatus = winrt::Windows::Foundation::AsyncStatus;
    switch (status) {
    case AsyncStatus::Started:
        return L"Started";
    case AsyncStatus::Completed:
        return L"Completed";
    case AsyncStatus::Canceled:
        return L"Canceled";
    case AsyncStatus::Error:
        return L"Error";
    default:
        return L"Unknown";
    }
}

const wchar_t* controlActionName(smtc_ipc::ControlAction action) noexcept {
    switch (action) {
    case smtc_ipc::ControlAction::PlayPause:
        return L"play-pause";
    case smtc_ipc::ControlAction::SkipNext:
        return L"next";
    case smtc_ipc::ControlAction::SkipPrevious:
        return L"previous";
    case smtc_ipc::ControlAction::CycleRepeat:
        return L"play-mode";
    default:
        return L"seek";
    }
}

void writeSmtcControlLog(const std::wstring& message) noexcept {
    try {
        runtime_log::writef(L"[smtc-control] %s", message.c_str());
    } catch (...) {
    }
}

std::wstring sessionSourceAppUserModelId(const Session& session) {
    if (!session)
        return L"<none>";
    try {
        return session.SourceAppUserModelId().c_str();
    } catch (...) {
        return L"<unavailable>";
    }
}

bool sameSelection(const SmtcSourceSelection& left, const SmtcSourceSelection& right) {
    if (left.preferredAppUserModelId != right.preferredAppUserModelId ||
        left.available.size() != right.available.size())
        return false;
    for (size_t i = 0; i < left.available.size(); ++i) {
        if (left.available[i].appUserModelId != right.available[i].appUserModelId ||
            left.available[i].player != right.available[i].player)
            return false;
    }
    return true;
}

struct Host {
    using ControlAction = smtc_ipc::ControlAction;
    using Status = GlobalSystemMediaTransportControlsSessionPlaybackStatus;
    using PlaybackClock = std::chrono::steady_clock;

    struct RefreshSignal {
        std::mutex mtx;
        std::condition_variable cv;
        bool stopping = false;
        bool requested = false;
        bool rebuildWatchers = false;
        bool mediaPropertiesChanged = false;
        std::optional<SmtcSelectionConfig> pendingSelectionConfig;
        std::optional<std::wstring> pendingSourceSelection;
        std::deque<smtc_ipc::ControlCommand> pendingControls;
        std::optional<smtc_ipc::ThumbnailRequest> pendingThumbnail;
    };

    struct ThumbnailJob {
        GlobalSystemMediaTransportControlsSessionMediaProperties props{ nullptr };
        uint64_t generation = 0;
        uint64_t sequence = 0;
        std::wstring title;
        std::wstring artist;
        std::wstring album;
        std::wstring source;
    };

    class PlaybackActivity {
    public:
        struct Snapshot {
            Status status = Status::Closed;
            PlaybackClock::time_point startedAt;
            bool betweenTracks = false;
        };

        explicit PlaybackActivity(bool rankInitialPlayback)
            : rankInitialPlayback_(rankInitialPlayback) {}

        Snapshot sample(const Session& session, PlaybackClock::time_point now = PlaybackClock::now()) {
            Status status;
            try {
                const auto info = session.GetPlaybackInfo();
                if (!info)
                    return {};
                status = info.PlaybackStatus();
            } catch (...) {
                return {};
            }

            // 事件回调和健康检查可能同时取样，只接受时间较新的观测。
            std::lock_guard<std::mutex> lk(mtx_);
            if (now > observedAt_) {
                // QQ 音乐切歌时可能短暂上报 Stopped。只将持续停止视为上一次播放结束。
                const bool stopped = stoppedAt_ != PlaybackClock::time_point{} &&
                                     now - stoppedAt_ >= kHealthCheckInterval;
                switch (status) {
                case Status::Playing:
                    if ((!playing_ || stopped) &&
                        (rankInitialPlayback_ || observedAt_ != PlaybackClock::time_point{}))
                        startedAt_ = now;
                    playing_ = true;
                    stoppedAt_ = {};
                    break;
                case Status::Stopped:
                    if (playing_ && stoppedAt_ == PlaybackClock::time_point{})
                        stoppedAt_ = now;
                    break;
                case Status::Opened:
                case Status::Changing:
                    break;
                default:
                    playing_ = false;
                    stoppedAt_ = {};
                    break;
                }
                status_ = status;
                observedAt_ = now;
            }
            const bool inTransition = status_ == Status::Opened || status_ == Status::Changing ||
                                      status_ == Status::Stopped;
            const bool betweenTracks = playing_ && inTransition &&
                                       (stoppedAt_ == PlaybackClock::time_point{} ||
                                        observedAt_ - stoppedAt_ < kHealthCheckInterval);
            return {status_, startedAt_, betweenTracks};
        }

    private:
        const bool rankInitialPlayback_;
        std::mutex mtx_;
        Status status_ = Status::Closed;
        bool playing_ = false;
        PlaybackClock::time_point observedAt_;
        PlaybackClock::time_point startedAt_;
        PlaybackClock::time_point stoppedAt_;
    };

    struct SessionWatcher {
        Session session{ nullptr };
        std::shared_ptr<PlaybackActivity> activity;
        std::optional<Session::PlaybackInfoChanged_revoker> playbackRevoker;
        std::optional<Session::MediaPropertiesChanged_revoker> propsRevoker;
    };

    explicit Host(smtc_host::SourceTargetResolver resolver)
        : sourceTargetResolver(std::move(resolver)) {
        adapters.emplace_back(std::make_unique<smtc::QqMusicSmtcAdapter>());
        adapters.emplace_back(std::make_unique<smtc::NeteaseSmtcAdapter>());
        adapters.emplace_back(std::make_unique<smtc::SampledSmtcAdapter>(SmtcPlayerType::Soda));
        adapters.emplace_back(std::make_unique<smtc::SampledSmtcAdapter>(SmtcPlayerType::Spotify));
        adapters.emplace_back(std::make_unique<smtc::SampledSmtcAdapter>(SmtcPlayerType::SaltPlayer));
        adapters.emplace_back(std::make_unique<smtc::KugouSmtcAdapter>());
        // Generic 兜底必须注册在最后：identifySession 按顺序取第一个识别结果。
        // 子进程只用适配器识别会话，进度与状态适配由主进程完成。
        adapters.emplace_back(std::make_unique<smtc::SampledSmtcAdapter>(SmtcPlayerType::Generic));
    }

    // 以下会话状态只由轮询线程读写。
    GlobalSystemMediaTransportControlsSessionManager manager{ nullptr };
    Session session{ nullptr };
    // 每次重新绑定会话递增，主进程用它丢弃针对旧会话的控制命令。
    uint64_t hostSession = 0;
    // 当前会话的识别结果与最近一次回报的播放状态，对应主进程快照的 sessionAlive、
    // player、sourceAppUserModelId 与 status。
    bool identified = false;
    smtc::SmtcSessionIdentity identity;
    PlaybackStatus lastStatus = PlaybackStatus::Stopped;
    // 最近一次完整刷新取得的媒体属性，供主进程请求封面时读取。
    GlobalSystemMediaTransportControlsSessionMediaProperties latestProps{ nullptr };
    SmtcSourceSelection sourceSelection;
    SmtcSourceSelection publishedSelection;
    bool selectionPublished = false;
    std::vector<std::wstring> observedGenericSourceIds;
    std::vector<std::wstring> publishedObservedSourceIds;
    uint64_t thumbnailReadSequence = 0;
    uint64_t thumbnailDiagnosticsGeneration = 0;
    int thumbnailReferenceState = -1;

    GlobalSystemMediaTransportControlsSessionManager::SessionsChanged_revoker sessionsRevoker;
    GlobalSystemMediaTransportControlsSessionManager::CurrentSessionChanged_revoker
        currentSessionRevoker;
    Session::TimelinePropertiesChanged_revoker timelineRevoker;
    Session::MediaPropertiesChanged_revoker selectedPropsRevoker;

    // 所有媒体会话都保留轻量监听，避免只监听当前选中会话导致切换丢失。
    std::vector<SessionWatcher> sessionWatchers;
    bool observedSessions = false;
    std::vector<std::unique_ptr<smtc::SmtcPlayerAdapter>> adapters;

    SmtcSelectionConfig selectionConfig;
    const smtc_host::SourceTargetResolver sourceTargetResolver;

    std::shared_ptr<RefreshSignal> refreshSignal = std::make_shared<RefreshSignal>();
    std::thread pollThread;
    std::mutex thumbnailMtx;
    std::condition_variable thumbnailCv;
    bool thumbnailStopping = false;
    ThumbnailJob thumbnailJob;
    std::thread thumbnailThread;

    // 酷狗进度插件：插件路径由命令线程写入，其余状态只由轮询线程访问。
    std::mutex kugouTimelineMtx;
    std::wstring kugouTimelinePath;
    KugouTimelineRunner kugouTimeline{[signal = refreshSignal] { requestRefresh(signal); }};
    bool kugouStatusSent = false;
    KugouTimelineState kugouSentState = KugouTimelineState::Disabled;

    // Windows 在其他 SMTC 应用成为当前会话时，可能从枚举结果中漏掉
    // 已暂停的音乐会话。只要该会话所属的音乐播放器仍在运行，就保留暂停快照；
    // 播放器退出后再等待一个稳定窗口，避免生命周期边界的瞬时空列表。
    std::chrono::steady_clock::time_point sessionLossCandidateSince;
    std::chrono::steady_clock::time_point preferredSourceLossSince;
    std::chrono::steady_clock::time_point nextSourceListRefresh;
    static constexpr auto kSessionLossStabilityWindow = std::chrono::milliseconds(1500);

    void start() {
        startThumbnailReader();
        startPolling();
    }

    void stop() {
        {
            std::lock_guard<std::mutex> lk(refreshSignal->mtx);
            refreshSignal->stopping = true;
            refreshSignal->pendingControls.clear();
        }
        refreshSignal->cv.notify_all();
        // 先结束轮询线程（其内部会在 MTA 退出前撤销所有 SMTC 事件和会话对象），
        // 再停止封面线程，确保不存在跨套间的 WinRT 析构。
        if (pollThread.joinable())
            pollThread.join();
        kugouTimeline.stop();
        {
            std::lock_guard<std::mutex> lk(thumbnailMtx);
            thumbnailStopping = true;
        }
        thumbnailCv.notify_all();
        if (thumbnailThread.joinable())
            thumbnailThread.join();
    }

    // 命令由主线程读取管道后转交，播放命令由轮询线程执行。
    bool handleCommand(smtc_ipc::MessageType type, const std::vector<uint8_t>& payload) {
        switch (type) {
        case smtc_ipc::MessageType::SelectionConfig: {
            SmtcSelectionConfig config;
            if (!smtc_ipc::decodeSelectionConfig(payload, config))
                return false;
            {
                std::lock_guard<std::mutex> lk(refreshSignal->mtx);
                refreshSignal->pendingSelectionConfig = std::move(config);
                refreshSignal->requested = true;
            }
            refreshSignal->cv.notify_one();
            return true;
        }
        case smtc_ipc::MessageType::SelectSource: {
            std::wstring source;
            if (!smtc_ipc::decodeSelectSource(payload, source))
                return false;
            {
                std::lock_guard<std::mutex> lk(refreshSignal->mtx);
                refreshSignal->pendingSourceSelection = std::move(source);
                refreshSignal->pendingControls.clear();
                refreshSignal->requested = true;
            }
            refreshSignal->cv.notify_one();
            return true;
        }
        case smtc_ipc::MessageType::Control: {
            smtc_ipc::ControlCommand command;
            if (!smtc_ipc::decodeControl(payload, command))
                return false;
            {
                std::lock_guard<std::mutex> lk(refreshSignal->mtx);
                refreshSignal->pendingControls.push_back(command);
            }
            refreshSignal->cv.notify_one();
            return true;
        }
        case smtc_ipc::MessageType::ThumbnailRequest: {
            smtc_ipc::ThumbnailRequest request;
            if (!smtc_ipc::decodeThumbnailRequest(payload, request))
                return false;
            {
                std::lock_guard<std::mutex> lk(refreshSignal->mtx);
                refreshSignal->pendingThumbnail = std::move(request);
            }
            refreshSignal->cv.notify_one();
            return true;
        }
        case smtc_ipc::MessageType::KugouTimelineConfig: {
            std::wstring path;
            if (!smtc_ipc::decodeKugouTimelineConfig(payload, path))
                return false;
            {
                std::lock_guard<std::mutex> lk(kugouTimelineMtx);
                kugouTimelinePath = std::move(path);
            }
            requestRefresh(refreshSignal);
            return true;
        }
        default:
            return false;
        }
    }

    static void requestRefresh(const std::shared_ptr<RefreshSignal>& signal,
                               bool rebuildWatchers = false,
                               bool mediaPropertiesChanged = false) {
        {
            std::lock_guard<std::mutex> lk(signal->mtx);
            if (signal->stopping)
                return;
            signal->requested = true;
            signal->rebuildWatchers = signal->rebuildWatchers || rebuildWatchers;
            signal->mediaPropertiesChanged = signal->mediaPropertiesChanged || mediaPropertiesChanged;
        }
        signal->cv.notify_one();
    }

    void startThumbnailReader() {
        thumbnailThread = std::thread([this] {
            try {
                winrt::init_apartment(winrt::apartment_type::multi_threaded);
            } catch (const winrt::hresult_error& error) {
                runtime_log::writef(L"[cover][smtc] reader-init-failed hresult=0x%08X reason=\"%s\"",
                                   static_cast<unsigned int>(error.code().value), error.message().c_str());
                return;
            } catch (...) {
                runtime_log::writef(L"[cover][smtc] reader-init-failed reason=unknown");
                return;
            }
            for (;;) {
                ThumbnailJob job;
                {
                    std::unique_lock<std::mutex> lk(thumbnailMtx);
                    thumbnailCv.wait(lk, [this] {
                        return thumbnailStopping || thumbnailJob.props;
                    });
                    if (thumbnailStopping) {
                        thumbnailJob = {};
                        break;
                    }
                    job = std::move(thumbnailJob);
                    thumbnailJob = {};
                }
                runtime_log::writef(
                    L"[cover][smtc] read-started sequence=%llu generation=%llu source=\"%s\" "
                    L"title=\"%s\" artist=\"%s\" album=\"%s\"",
                    static_cast<unsigned long long>(job.sequence),
                    static_cast<unsigned long long>(job.generation), job.source.c_str(),
                    job.title.c_str(), job.artist.c_str(), job.album.c_str());
                smtc_ipc::ThumbnailResult result;
                result.generation = job.generation;
                result.sequence = job.sequence;
                result.bytes = smtc::readThumbnail(job.props, job.sequence);
                result.outcome = result.bytes ? smtc_ipc::ThumbnailOutcome::Loaded
                                              : smtc_ipc::ThumbnailOutcome::Failed;
                job.props = nullptr;
                sendEvent(smtc_ipc::encodeThumbnail(result));
            }
            winrt::uninit_apartment();
        });
    }

    void sendThumbnailMissing(uint64_t generation) {
        smtc_ipc::ThumbnailResult result;
        result.generation = generation;
        result.outcome = smtc_ipc::ThumbnailOutcome::Missing;
        sendEvent(smtc_ipc::encodeThumbnail(result));
    }

    // 在轮询线程访问 WinRT 缩略图引用，再单独入队给封面线程。
    void enqueueThumbnailCheck(const smtc_ipc::ThumbnailRequest& request) {
        const auto props = latestProps;
        const uint64_t generation = request.generation;
        if (!props) {
            sendThumbnailMissing(generation);
            return;
        }
        bool queued = false;
        try {
            const bool hasThumbnail = static_cast<bool>(props.Thumbnail());
            if (thumbnailDiagnosticsGeneration != generation ||
                thumbnailReferenceState != static_cast<int>(hasThumbnail)) {
                thumbnailDiagnosticsGeneration = generation;
                thumbnailReferenceState = static_cast<int>(hasThumbnail);
                runtime_log::writef(
                    L"[cover][smtc] thumbnail-%s generation=%llu source=\"%s\" title=\"%s\" artist=\"%s\" album=\"%s\"",
                    hasThumbnail ? L"provided" : L"missing",
                    static_cast<unsigned long long>(generation), request.source.c_str(),
                    request.title.c_str(), request.artist.c_str(), request.album.c_str());
            }
            if (!hasThumbnail) {
                sendThumbnailMissing(generation);
                return;
            }
            const uint64_t sequence = ++thumbnailReadSequence;
            {
                std::lock_guard<std::mutex> lk(thumbnailMtx);
                if (thumbnailStopping) {
                    sendThumbnailMissing(generation);
                    return;
                }
                if (thumbnailJob.props) {
                    runtime_log::writef(
                        L"[cover][smtc] read-discarded sequence=%llu generation=%llu title=\"%s\" reason=request-replaced-before-read",
                        static_cast<unsigned long long>(thumbnailJob.sequence),
                        static_cast<unsigned long long>(thumbnailJob.generation), thumbnailJob.title.c_str());
                }
                thumbnailJob = { props, generation, sequence, request.title, request.artist,
                                 request.album, request.source };
                queued = true;
                runtime_log::writef(L"[cover][smtc] read-queued sequence=%llu generation=%llu title=\"%s\"",
                                   static_cast<unsigned long long>(sequence),
                                   static_cast<unsigned long long>(generation), request.title.c_str());
            }
            thumbnailCv.notify_one();
        } catch (const winrt::hresult_error& error) {
            if (!queued)
                sendThumbnailMissing(generation);
            if (thumbnailDiagnosticsGeneration != generation || thumbnailReferenceState != -2) {
                thumbnailDiagnosticsGeneration = generation;
                thumbnailReferenceState = -2;
                runtime_log::writef(
                    L"[cover][smtc] request-failed generation=%llu title=\"%s\" hresult=0x%08X reason=\"%s\"",
                    static_cast<unsigned long long>(generation), request.title.c_str(),
                    static_cast<unsigned int>(error.code().value), error.message().c_str());
            }
        } catch (...) {
            if (!queued)
                sendThumbnailMissing(generation);
            if (thumbnailDiagnosticsGeneration != generation || thumbnailReferenceState != -2) {
                thumbnailDiagnosticsGeneration = generation;
                thumbnailReferenceState = -2;
                runtime_log::writef(L"[cover][smtc] request-failed generation=%llu title=\"%s\" reason=unknown",
                                   static_cast<unsigned long long>(generation), request.title.c_str());
            }
        }
    }

    void recordObservedGenericSession(const Session& candidate, Status status) {
        if (status == Status::Closed)
            return;
        try {
            const std::wstring sourceId = candidate.SourceAppUserModelId().c_str();
            if (sourceId.empty() || player_source::find(sourceId) != nullptr)
                return;
            for (auto it = observedGenericSourceIds.begin(); it != observedGenericSourceIds.end();
                 ++it) {
                if (_wcsicmp(it->c_str(), sourceId.c_str()) == 0) {
                    if (it != observedGenericSourceIds.begin())
                        std::rotate(observedGenericSourceIds.begin(), it, it + 1);
                    return;
                }
            }
            observedGenericSourceIds.insert(observedGenericSourceIds.begin(), sourceId);
            if (observedGenericSourceIds.size() > kMaxGenericSmtcRules)
                observedGenericSourceIds.resize(kMaxGenericSmtcRules);
        } catch (...) {
        }
    }

    void publishObservedSources() {
        if (observedGenericSourceIds == publishedObservedSourceIds)
            return;
        publishedObservedSourceIds = observedGenericSourceIds;
        sendEvent(smtc_ipc::encodeObservedGenericSources(publishedObservedSourceIds));
    }

    void publishSourceSelection() {
        if (selectionPublished && sameSelection(sourceSelection, publishedSelection))
            return;
        publishedSelection = sourceSelection;
        selectionPublished = true;
        sendEvent(smtc_ipc::encodeSourceList(publishedSelection));
    }

    bool isKugouSession() const {
        return identified && identity.player == SmtcPlayerType::KuGou;
    }

    // 只在轮询线程调用：按配置与当前会话启停插件，状态变化时回报主进程。
    void syncKugouTimeline() {
        std::wstring path;
        {
            std::lock_guard<std::mutex> lk(kugouTimelineMtx);
            path = kugouTimelinePath;
        }
        kugouTimeline.update(path, isKugouSession());
        const KugouTimelineState state = kugouTimeline.state();
        if (kugouStatusSent && state == kugouSentState)
            return;
        kugouStatusSent = true;
        kugouSentState = state;
        sendEvent(smtc_ipc::encodeKugouTimelineStatus(state));
    }

    // 酷狗 SMTC 时间线恒为 0：插件读到进度时用插件的原始采样替换，并记录为跳变判断基准。
    // 切歌与拖动后的进度处理由主进程的酷狗适配器完成。
    void applyKugouTimeline(smtc::TimelineSample& timeline, bool playing) {
        const auto sample = kugouTimeline.sample();
        if (!sample)
            return;
        timeline.valid = true;
        timeline.positionMs = sample->positionMs;
        timeline.durationMs = sample->durationMs;
        timeline.anchorUtcMs = sample->sampleUtcMs;
        timeline.settled = sample->settled;
        kugouTimeline.markReported(*sample, playing);
    }

    static bool matchesGenericRule(const std::wstring& sourceId,
                                   const AudioSessionTarget& resolvedTarget,
                                   const GenericSmtcAppRule& rule) {
        if (!rule.sourceId.empty() && _wcsicmp(sourceId.c_str(), rule.sourceId.c_str()) == 0)
            return true;
        if (!rule.packageFamilyName.empty() && !resolvedTarget.packageFamilyName.empty() &&
            _wcsicmp(resolvedTarget.packageFamilyName.c_str(), rule.packageFamilyName.c_str()) == 0)
            return true;
        if (!rule.processName.empty()) {
            for (const auto& proc : resolvedTarget.processNames) {
                if (_wcsicmp(proc.c_str(), rule.processName.c_str()) == 0)
                    return true;
            }
            if (_wcsicmp(sourceId.c_str(), rule.processName.c_str()) == 0)
                return true;
        }
        return false;
    }

    bool isGenericSourceAllowed(const std::wstring& sourceId) const {
        if (sourceId.empty())
            return false;
        const auto& config = selectionConfig.genericFilter;
        if (!config.enabled)
            return false;
        if (config.mode == GenericSmtcFilterMode::All)
            return true;

        const auto& rules = config.mode == GenericSmtcFilterMode::AllowList ? config.allowList
                                                                            : config.blockList;
        if (rules.empty())
            return config.mode == GenericSmtcFilterMode::BlockList;

        AudioSessionTarget resolvedTarget;
        if (sourceTargetResolver)
            resolvedTarget = sourceTargetResolver(sourceId);
        const bool matched = std::any_of(rules.begin(), rules.end(), [&](const auto& rule) {
            return matchesGenericRule(sourceId, resolvedTarget, rule);
        });
        return config.mode == GenericSmtcFilterMode::AllowList ? matched : !matched;
    }

    size_t playbackPriority(const Session& candidate) const {
        const auto& sources = selectionConfig.highPrioritySources;
        if (sources.empty())
            return 0;
        const auto key = player_source::playbackPriorityKey(sessionSourceAppUserModelId(candidate));
        const auto index = player_source::playbackPriorityIndex(sources, key);
        return index ? sources.size() - *index : 0;
    }

    smtc::SmtcSessionIdentity identifySession(const Session& candidate) const {
        for (const auto& adapter : adapters) {
            if (!adapter)
                continue;
            auto result = adapter->identifySession(candidate);
            if (result.player == SmtcPlayerType::Unknown)
                continue;
            if (result.player == SmtcPlayerType::Generic &&
                !isGenericSourceAllowed(result.sourceAppUserModelId))
                continue;
            return result;
        }
        return {};
    }

    // 控制请求在 MTA 轮询线程执行，避免跨套间操作 WinRT 会话，
    // 完成回调只记录异步结果，不阻塞轮询消息调度。
    void logControlSession(const wchar_t* action, const wchar_t* api,
                           const Session& target, const smtc_ipc::ControlCommand& request) {
        Session systemCurrent{ nullptr };
        int targetIndex = -1;
        int currentIndex = -1;
        int sessionCount = -1;
        const wchar_t* managerQuery = manager ? L"ok" : L"unavailable";

        if (manager) {
            try {
                systemCurrent = manager.GetCurrentSession();
                auto sessions = manager.GetSessions();
                if (sessions) {
                    sessionCount = static_cast<int>(sessions.Size());
                    for (uint32_t i = 0; i < sessions.Size(); ++i) {
                        const Session candidate = sessions.GetAt(i);
                        if (target && targetIndex < 0 && smtc::sameSession(target, candidate))
                            targetIndex = static_cast<int>(i);
                        if (systemCurrent && currentIndex < 0 &&
                            smtc::sameSession(systemCurrent, candidate))
                            currentIndex = static_cast<int>(i);
                    }
                }
            } catch (...) {
                managerQuery = L"error";
            }
        }

        std::wostringstream line;
        line << L"phase=dispatch action=" << action << L" api=" << api
             << L" player=" << playerName(request.player)
             << L" selectedSource=" << sessionSourceAppUserModelId(target)
             << L" selectedListed=" << (targetIndex >= 0 ? 1 : 0)
             << L" selectedIndex=" << targetIndex
             << L" cachedStatus=" << playbackStatusName(request.status)
             << L" controls(prev=" << (request.canPrev ? 1 : 0)
             << L",playPause=" << (request.canPlayPause ? 1 : 0)
             << L",next=" << (request.canNext ? 1 : 0) << L")"
             << L" systemCurrentSource=" << sessionSourceAppUserModelId(systemCurrent)
             << L" currentListed=" << (currentIndex >= 0 ? 1 : 0)
             << L" currentIndex=" << currentIndex
             << L" sameSession=" << (target && systemCurrent &&
                                           smtc::sameSession(target, systemCurrent) ? 1 : 0)
             << L" sessionCount=" << sessionCount << L" managerQuery=" << managerQuery;
        writeSmtcControlLog(line.str());
    }

    template <typename StartOperation>
    void startControlOperation(const wchar_t* action, const wchar_t* api,
                               const Session& target, const smtc_ipc::ControlCommand& request,
                               StartOperation&& start) {
        try {
            logControlSession(action, api, target, request);
        } catch (...) {
            // 诊断日志异常不能阻止实际控制请求。
        }
        if (!target) {
            std::wostringstream line;
            line << L"phase=operation-skipped action=" << action << L" api=" << api
                 << L" reason=no-selected-session";
            writeSmtcControlLog(line.str());
            return;
        }

        try {
            auto operation = start();
            if (!operation) {
                std::wostringstream line;
                line << L"phase=operation-start action=" << action << L" api=" << api
                     << L" result=no-operation";
                writeSmtcControlLog(line.str());
                return;
            }

            {
                std::wostringstream line;
                line << L"phase=operation-start action=" << action << L" api=" << api
                     << L" result=started";
                writeSmtcControlLog(line.str());
            }

            const std::wstring actionCopy(action);
            const std::wstring apiCopy(api);
            operation.Completed([actionCopy, apiCopy, signal = refreshSignal](
                                    auto&& completedOperation, auto status) {
                using AsyncStatus = winrt::Windows::Foundation::AsyncStatus;
                if (status != AsyncStatus::Completed) {
                    std::wostringstream line;
                    line << L"phase=operation-complete action=" << actionCopy
                         << L" api=" << apiCopy << L" asyncStatus="
                         << asyncStatusName(status) << L"(" << static_cast<int>(status) << L")";
                    writeSmtcControlLog(line.str());
                    return;
                }

                try {
                    const bool succeeded = completedOperation.GetResults();
                    std::wostringstream line;
                    line << L"phase=operation-complete action=" << actionCopy
                         << L" api=" << apiCopy << L" asyncStatus=Completed result="
                         << (succeeded ? L"true" : L"false");
                    writeSmtcControlLog(line.str());
                    if (succeeded)
                        requestRefresh(signal);
                } catch (const winrt::hresult_error& error) {
                    std::wostringstream line;
                    line << L"phase=operation-complete action=" << actionCopy
                         << L" api=" << apiCopy << L" asyncStatus=Completed result=exception hresult=0x"
                         << std::hex << static_cast<uint32_t>(error.code());
                    writeSmtcControlLog(line.str());
                } catch (...) {
                    std::wostringstream line;
                    line << L"phase=operation-complete action=" << actionCopy
                         << L" api=" << apiCopy << L" asyncStatus=Completed result=unknown-exception";
                    writeSmtcControlLog(line.str());
                }
            });
        } catch (const winrt::hresult_error& error) {
            std::wostringstream line;
            line << L"phase=operation-start action=" << action << L" api=" << api
                 << L" result=exception hresult=0x" << std::hex
                 << static_cast<uint32_t>(error.code());
            writeSmtcControlLog(line.str());
        } catch (...) {
            std::wostringstream line;
            line << L"phase=operation-start action=" << action << L" api=" << api
                 << L" result=unknown-exception";
            writeSmtcControlLog(line.str());
        }
    }

    // 只读取原始值并回报，进度适配、播放模式覆盖与封面代次都由主进程处理。
    void refreshAll(bool mediaPropertiesChanged) {
        if (!session)
            return;
        const Session currentSession = session;

        smtc_ipc::PlaybackReport phase1;
        phase1.hostSession = hostSession;
        try {
            if (auto info = currentSession.GetPlaybackInfo()) {
                phase1.playback = smtc::readPlaybackSample(info);
                if (phase1.playback.valid && identified && phase1.playback.status != lastStatus) {
                    phase1.timeline = smtc::readTimelineSample(
                        currentSession.GetTimelineProperties());
                }
            }
        } catch (...) {
        }
        phase1.readUtcMs = smtc::nowUtcMs();
        if (phase1.timeline.valid && isKugouSession())
            applyKugouTimeline(phase1.timeline, phase1.playback.status == PlaybackStatus::Playing);
        if (phase1.playback.valid && identified)
            lastStatus = phase1.playback.status;
        sendEvent(smtc_ipc::encodePlaybackReport(phase1));

        if (!identified) {
            identity = identifySession(currentSession);
            identified = identity.player != SmtcPlayerType::Unknown;
        }
        smtc_ipc::FullReport report;
        report.hostSession = hostSession;
        report.identity = identity;
        report.mediaPropertiesChanged = mediaPropertiesChanged;
        if (!identified) {
            report.readUtcMs = smtc::nowUtcMs();
            sendEvent(smtc_ipc::encodeFullReport(report));
            return;
        }

        GlobalSystemMediaTransportControlsSessionMediaProperties props{ nullptr };
        try {
            auto operation = currentSession.TryGetMediaPropertiesAsync();
            if (operation.wait_for(std::chrono::seconds(1)) ==
                winrt::Windows::Foundation::AsyncStatus::Completed)
                props = operation.GetResults();
            else
                operation.Cancel();
            if (props) {
                report.metadataRead = true;
                report.title = props.Title().c_str();
                report.artist = props.Artist().c_str();
                report.album = props.AlbumTitle().c_str();
                if (player_source::usesMetadataLyricPath(identity.player))
                    report.albumArtist = props.AlbumArtist().c_str();
                if (identity.player == SmtcPlayerType::NetEase) {
                    for (const auto& genre : props.Genres()) {
                        const std::wstring value = genre.c_str();
                        if (value.starts_with(L"NCM-") && value.size() > 4 &&
                            value.find_first_not_of(L"0123456789", 4) == std::wstring::npos) {
                            report.hasNeteaseSongId = true;
                            report.neteaseSongId = value.substr(4);
                            break;
                        }
                    }
                }
                report.metadataFieldsRead = true;
            }
        } catch (...) {
        }

        try {
            auto timeline = currentSession.GetTimelineProperties();
            auto info = currentSession.GetPlaybackInfo();
            report.timeline = smtc::readTimelineSample(timeline);
            report.playback = smtc::readPlaybackSample(info);
            report.samplesRead = true;
            report.playbackInfoPresent = static_cast<bool>(info);
            if (info) {
                // 循环模式由播放器上报，可能为空（不支持时）。
                if (auto mode = info.AutoRepeatMode()) {
                    report.reportedRepeat = static_cast<int32_t>(mode.Value());
                    if (auto shuffleActive = info.IsShuffleActive()) {
                        report.shuffleReported = true;
                        report.shuffle = shuffleActive.Value();
                    }
                }
            }
            report.repeatRead = true;
        } catch (...) {
        }
        if (report.timeline.valid && isKugouSession())
            applyKugouTimeline(report.timeline, report.playback.status == PlaybackStatus::Playing);
        report.readUtcMs = smtc::nowUtcMs();
        if (report.timeline.valid && report.playback.valid)
            lastStatus = report.playback.status;
        latestProps = props;
        sendEvent(smtc_ipc::encodeFullReport(report));
    }

    static bool isResponsivePlaybackStatus(
        GlobalSystemMediaTransportControlsSessionPlaybackStatus status) noexcept {
        using Status = GlobalSystemMediaTransportControlsSessionPlaybackStatus;
        // QQ 音乐切歌时会先短暂上报 Stopped，再提交下一首的媒体属性。
        // 只要 PlaybackInfo 仍可读取，Stopped 表示会话仍在，而不是会话已撤销。
        return status == Status::Opened || status == Status::Changing ||
               status == Status::Playing || status == Status::Paused ||
               status == Status::Stopped;
    }

    void attach(const Session& selected) {
        try {
            timelineRevoker.revoke();
        } catch (...) {
            // 旧会话刚结束时撤销事件也可能返回 HRESULT；旧会话已经失效，
            // 不能让异常穿过 SMTC 事件回调。
        }
        try {
            selectedPropsRevoker.revoke();
        } catch (...) {
            // 媒体属性监听与时间线监听分别释放，避免单次撤销失败保留旧监听。
        }
        session = selected;
        ++hostSession;
        identified = false;
        identity = {};
        lastStatus = PlaybackStatus::Stopped;
        latestProps = nullptr;
        sendEvent(smtc_ipc::encodeSessionAttached({hostSession, static_cast<bool>(selected)}));
        if (!selected)
            return;

        try {
            timelineRevoker = selected.TimelinePropertiesChanged(winrt::auto_revoke,
                [signal = refreshSignal](auto&&, auto&&) { requestRefresh(signal); });
        } catch (...) {
            // 会话可能在绑定监听前已经被播放器撤销；下一次系统事件或后台健康检查
            // 会重新尝试绑定。
        }
        try {
            selectedPropsRevoker = selected.MediaPropertiesChanged(winrt::auto_revoke,
                [signal = refreshSignal](auto&&, auto&&) { requestRefresh(signal, false, true); });
        } catch (...) {
            // 会话可能在绑定监听前已被撤销，属性读取仍由刷新线程完成。
        }
    }

    PlaybackActivity& watchSession(const Session& candidate, bool rebuildWatchers) {
        auto existing = std::find_if(sessionWatchers.begin(), sessionWatchers.end(),
            [&](const SessionWatcher& watcher) { return smtc::sameSession(watcher.session, candidate); });
        if (existing != sessionWatchers.end() && !rebuildWatchers)
            return *existing->activity;

        if (existing == sessionWatchers.end()) {
            auto activity = std::make_shared<PlaybackActivity>(observedSessions);
            sessionWatchers.push_back({candidate, std::move(activity), {}, {}});
            existing = sessionWatchers.end() - 1;
        }
        if (!existing->playbackRevoker) {
            try {
                existing->playbackRevoker.emplace(candidate.PlaybackInfoChanged(winrt::auto_revoke,
                    [signal = refreshSignal, activity = existing->activity](const Session& sender, auto&&) {
                        activity->sample(sender);
                        requestRefresh(signal);
                    }));
            } catch (...) {
                // 单个会话无法注册事件时，仍在刷新时读取它的播放状态。
            }
        }
        if (!existing->propsRevoker) {
            try {
                existing->propsRevoker.emplace(candidate.MediaPropertiesChanged(winrt::auto_revoke,
                    [signal = refreshSignal](auto&&, auto&&) { requestRefresh(signal); }));
            } catch (...) {
                // 媒体属性监听失败不影响播放状态监听。
            }
        }
        return *existing->activity;
    }

    void updateSession(bool rebuildWatchers, const std::optional<std::wstring>& sourceRequest) {
        Session found{ nullptr };
        Session preferred{ nullptr };
        const Session selectedSession = session;
        const bool selectedSessionAlive = identified;
        const SmtcPlayerType selectedPlayer = identity.player;
        const std::wstring selectedSourceId = identity.sourceAppUserModelId;
        if (sourceRequest)
            sourceSelection.preferredAppUserModelId = *sourceRequest;
        std::wstring preferredSourceId = sourceSelection.preferredAppUserModelId;
        const bool selectedGenericDisallowed =
            selectedPlayer == SmtcPlayerType::Generic && !isGenericSourceAllowed(selectedSourceId);
        const bool selectedMatchesPreference =
            selectedSessionAlive && !selectedGenericDisallowed && !preferredSourceId.empty() &&
            _wcsicmp(selectedSourceId.c_str(), preferredSourceId.c_str()) == 0;
        bool selectedPreferenceEnded = false;
        if (sourceRequest)
            preferredSourceLossSince = {};
        if (manager) {
            try {
                const auto current = manager.GetCurrentSession();
                const auto sessions = manager.GetSessions();
                Session currentIdentified{ nullptr };
                Session firstIdentified{ nullptr };
                bool selectedResponsive = false;
                if (sessions) {
                    const auto now = PlaybackClock::now();
                    const bool refreshSourceList = rebuildWatchers || sourceRequest ||
                                                   now >= nextSourceListRefresh;
                    if (refreshSourceList) {
                        std::erase_if(sessionWatchers, [&](const SessionWatcher& watcher) {
                            for (const auto& candidate : sessions) {
                                if (smtc::sameSession(watcher.session, candidate))
                                    return false;
                            }
                            return true;
                        });
                    }
                    struct CandidatePlayback {
                        Session session;
                        PlaybackActivity::Snapshot playback;
                    };
                    std::vector<CandidatePlayback> candidates;
                    candidates.reserve(sessions.Size());
                    // 先记录所有播放状态，再做可能等待媒体属性的播放器识别。
                    for (const auto& candidate : sessions) {
                        if (candidate) {
                            auto& activity = watchSession(candidate, rebuildWatchers);
                            candidates.push_back({candidate, activity.sample(candidate, now)});
                        }
                    }
                    observedSessions = true;

                    std::vector<SmtcPlaybackSource> available;
                    bool preferredPlaying = false;
                    bool preferredIsSelected = false;
                    std::tuple<size_t, PlaybackClock::time_point, int> bestPriority;
                    for (const auto& [candidate, playback] : candidates) {
                        recordObservedGenericSession(candidate, playback.status);
                        if (!isResponsivePlaybackStatus(playback.status))
                            continue;
                        // 只有仍在列表中的 Windows 当前会话才参与选择。
                        const bool isCurrent = smtc::sameSession(candidate, current);
                        const bool isSelected = smtc::sameSession(candidate, selectedSession);
                        const bool isSelectedPreference = isSelected && selectedMatchesPreference;
                        const bool playing = playback.status == Status::Playing;
                        const bool keepDuringTrackChange = playback.betweenTracks && isSelected;
                        // 无法知道已在播放的会话谁先开始时，优先维持当前选择；首次按 Windows 当前会话选择。
                        int tiePriority = isCurrent ? 1 : 0;
                        if (isSelected && !sourceRequest && !selectedMatchesPreference)
                            tiePriority = 2;
                        const bool eligibleForAuto = playing || keepDuringTrackChange;
                        const auto rank = eligibleForAuto ? playbackPriority(candidate) : size_t{0};
                        const auto priority = std::tuple{rank, playback.startedAt, tiePriority};
                        const bool takesPriority = eligibleForAuto && (!found || priority > bestPriority);
                        const bool needsFallback = !found && (isCurrent || !firstIdentified);
                        const bool couldBePreferred = !preferredSourceId.empty() && !preferredIsSelected &&
                            (isSelectedPreference ||
                             _wcsicmp(sessionSourceAppUserModelId(candidate).c_str(),
                                      preferredSourceId.c_str()) == 0);
                        if (!refreshSourceList && !takesPriority && !isSelected && !needsFallback &&
                            !couldBePreferred)
                            continue;

                        auto candidateIdentity = identifySession(candidate);
                        if (candidateIdentity.player == SmtcPlayerType::Unknown &&
                            (!isSelected || !selectedSessionAlive || selectedGenericDisallowed))
                            continue;

                        if (isSelected)
                            selectedResponsive = true;
                        if (candidateIdentity.player != SmtcPlayerType::Unknown) {
                            if (!firstIdentified)
                                firstIdentified = candidate;
                            if (isCurrent)
                                currentIdentified = candidate;
                        } else if (isSelectedPreference || playing || keepDuringTrackChange ||
                                   playback.status == Status::Opened || playback.status == Status::Changing) {
                            // 切歌时同一会话的播放状态可读，但媒体属性可能暂时缺失。
                            candidateIdentity.player = selectedPlayer;
                            candidateIdentity.sourceAppUserModelId = selectedSourceId;
                        }
                        if (candidateIdentity.player == SmtcPlayerType::Unknown)
                            continue;
                        if (takesPriority) {
                            found = candidate;
                            bestPriority = priority;
                        }
                        if (candidateIdentity.sourceAppUserModelId.empty())
                            continue;

                        const auto sameSource = [&](const std::wstring& id) {
                            return _wcsicmp(id.c_str(),
                                            candidateIdentity.sourceAppUserModelId.c_str()) == 0;
                        };
                        if (!preferredSourceId.empty() && sameSource(preferredSourceId) &&
                            (!preferred || isSelected ||
                             (!preferredIsSelected && playing && !preferredPlaying))) {
                            preferred = candidate;
                            preferredPlaying = playing;
                            preferredIsSelected = isSelected;
                        }
                        if (refreshSourceList &&
                            std::none_of(available.begin(), available.end(), [&](const auto& source) {
                                return sameSource(source.appUserModelId);
                            }))
                            available.push_back({std::move(candidateIdentity.sourceAppUserModelId),
                                                 candidateIdentity.player});
                    }
                    bool waitingForPreferred = false;
                    if (preferred) {
                        found = preferred;
                        preferredSourceLossSince = {};
                    } else if (!preferredSourceId.empty()) {
                        const auto preferredPlayer = player_source::resolvePlayerType(preferredSourceId);
                        const bool allowed = preferredPlayer != SmtcPlayerType::Generic ||
                                             isGenericSourceAllowed(preferredSourceId);
                        if (allowed) {
                            const auto checkedAt = std::chrono::steady_clock::now();
                            if (preferredSourceLossSince == std::chrono::steady_clock::time_point{})
                                preferredSourceLossSince = checkedAt;
                            waitingForPreferred =
                                checkedAt - preferredSourceLossSince < kSessionLossStabilityWindow;
                            // 部分播放器运行中会把暂停或切歌的会话暂时移出列表。
                            if (!waitingForPreferred && selectedMatchesPreference &&
                                playerProcessAlive(selectedPlayer)) {
                                waitingForPreferred = true;
                                preferredSourceLossSince = checkedAt;
                            }
                        }
                        if (waitingForPreferred) {
                            if (refreshSourceList)
                                available.push_back({preferredSourceId, preferredPlayer});
                        } else {
                            selectedPreferenceEnded = selectedMatchesPreference;
                            preferredSourceId.clear();
                            preferredSourceLossSince = {};
                            nextSourceListRefresh = {};
                        }
                    }
                    if (refreshSourceList) {
                        std::sort(available.begin(), available.end(), [](const auto& a, const auto& b) {
                            return _wcsicmp(a.appUserModelId.c_str(), b.appUserModelId.c_str()) < 0;
                        });
                    }
                    sourceSelection.preferredAppUserModelId = preferredSourceId;
                    if (refreshSourceList)
                        sourceSelection.available = std::move(available);
                    // 会话增减和手动切换立即刷新菜单；健康检查补足无事件的状态变化。
                    if (refreshSourceList)
                        nextSourceListRefresh = std::chrono::steady_clock::now() +
                                                std::chrono::seconds(1);
                    if (waitingForPreferred) {
                        sessionLossCandidateSince = {};
                        return;
                    }
                }
                // 没有播放候选时保留仍可用的会话，避免显示和控件跳到另一个暂停的播放器。
                if (!found && selectedSessionAlive && !selectedGenericDisallowed &&
                    selectedResponsive)
                    found = selectedSession;

                if (!found)
                    found = currentIdentified;

                // 初次绑定或手动来源已结束时，最后才用列表中第一个可用会话。
                if (!found && (!selectedSessionAlive || selectedPreferenceEnded))
                    found = firstIdentified;
            } catch (...) {
            }
        }

        // 枚举失败时无法确认手动来源已经消失。
        if (!preferredSourceId.empty() && !preferred) {
            preferredSourceLossSince = {};
            return;
        }

        if (!found && selectedSessionAlive && selectedSession && !selectedGenericDisallowed &&
            !selectedPreferenceEnded) {
            // 汽水、Spotify 和椒盐音乐的展示以 SMTC 会话为准，会话消失后不能仅凭进程维持展示。
            // 仍经过下面的稳定窗口，短暂的会话重建不会立即清空展示。
            if (selectedPlayer != SmtcPlayerType::Soda &&
                !player_source::usesMetadataLyricPath(selectedPlayer) &&
                playerProcessAlive(selectedPlayer)) {
                sessionLossCandidateSince = {};
                return;
            }
            const auto now = std::chrono::steady_clock::now();
            if (sessionLossCandidateSince == std::chrono::steady_clock::time_point{})
                sessionLossCandidateSince = now;
            if (now - sessionLossCandidateSince < kSessionLossStabilityWindow)
                return;
            sessionLossCandidateSince = {};
        } else {
            sessionLossCandidateSince = {};
        }

        if (!smtc::sameSession(session, found)) {
            try {
                attach(found);
            } catch (...) {
                // 会话切换与属性读取发生在播放器生命周期边界，失败时保持
                // 当前快照，等待下一次系统媒体会话事件或后台健康检查重试。
            }
        }
    }

    bool isStopping() const {
        std::lock_guard<std::mutex> lk(refreshSignal->mtx);
        return refreshSignal->stopping;
    }

    void initializeManagerOnPollThread() {
        try {
            auto managerOp = GlobalSystemMediaTransportControlsSessionManager::RequestAsync();
            if (!managerOp)
                return;
            while (!isStopping()) {
                const auto status = managerOp.Status();
                if (status == winrt::Windows::Foundation::AsyncStatus::Completed) {
                    manager = managerOp.GetResults();
                    break;
                }
                if (status != winrt::Windows::Foundation::AsyncStatus::Started)
                    return;
                std::unique_lock<std::mutex> lk(refreshSignal->mtx);
                refreshSignal->cv.wait_for(lk, std::chrono::milliseconds(100),
                                           [this] { return refreshSignal->stopping; });
            }
            if (isStopping()) {
                if (managerOp.Status() == winrt::Windows::Foundation::AsyncStatus::Started)
                    managerOp.Cancel();
                return;
            }
            if (!manager)
                return;
            sessionsRevoker = manager.SessionsChanged(winrt::auto_revoke,
                [signal = refreshSignal](auto&&, auto&&) {
                    Host::requestRefresh(signal, true);
                });
            currentSessionRevoker = manager.CurrentSessionChanged(winrt::auto_revoke,
                [signal = refreshSignal](auto&&, auto&&) {
                    Host::requestRefresh(signal);
                });
        } catch (...) {
            // 没有可用媒体会话或系统媒体控制能力时，子进程保持无会话状态，
            // 不让启动阶段的 HRESULT 终止后台线程。
            manager = nullptr;
        }
    }

    void reportPlayModeFailure(int32_t playMode) {
        smtc_ipc::ControlResult result;
        result.failedPlayMode = playMode;
        sendEvent(smtc_ipc::encodeControlResult(result));
    }

    void executeControl(const smtc_ipc::ControlCommand& request) {
        if (request.hostSession != hostSession) {
            std::wostringstream line;
            line << L"phase=operation-skipped action=" << controlActionName(request.action)
                 << L" reason=session-changed";
            writeSmtcControlLog(line.str());
            if (request.action == ControlAction::CycleRepeat)
                reportPlayModeFailure(request.playMode);
            return;
        }
        const Session current = session;
        switch (request.action) {
        case ControlAction::Seek: {
            const int64_t positionMs = request.positionMs;
            startControlOperation(L"seek", L"TryChangePlaybackPositionAsync", current, request,
                                  [current, positionMs] {
                const auto timeline = current.GetTimelineProperties();
                auto ticks = positionMs * 10000;
                if (timeline && timeline.MaxSeekTime() > timeline.MinSeekTime()) {
                    ticks = std::clamp<int64_t>(ticks, timeline.MinSeekTime().count(),
                                               timeline.MaxSeekTime().count());
                }
                return current.TryChangePlaybackPositionAsync(ticks);
            });
            break;
        }
        case ControlAction::PlayPause:
            startControlOperation(L"play-pause", L"TryTogglePlayPauseAsync", current, request,
                                  [current] { return current.TryTogglePlayPauseAsync(); });
            break;
        case ControlAction::SkipNext:
            startControlOperation(L"next", L"TrySkipNextAsync", current, request,
                                  [current] { return current.TrySkipNextAsync(); });
            break;
        case ControlAction::SkipPrevious:
            startControlOperation(L"previous", L"TrySkipPreviousAsync", current, request,
                                  [current] { return current.TrySkipPreviousAsync(); });
            break;
        case ControlAction::CycleRepeat: {
            if (!current) {
                writeSmtcControlLog(L"phase=operation-skipped action=play-mode reason=no-session");
                reportPlayModeFailure(request.playMode);
                break;
            }
            const auto repeatMode =
                static_cast<winrt::Windows::Media::MediaPlaybackAutoRepeatMode>(request.repeatMode);
            const bool wantShuffle = request.shuffle;
            try {
                // 带超时等待异步调用，避免播放器未响应时阻塞 SMTC 轮询线程。
                auto waitControl = [](auto&& op) -> bool {
                    if (!op)
                        return false;
                    const auto status = op.wait_for(std::chrono::milliseconds(1500));
                    if (status != winrt::Windows::Foundation::AsyncStatus::Completed) {
                        if (status == winrt::Windows::Foundation::AsyncStatus::Started)
                            op.Cancel();
                        return false;
                    }
                    op.GetResults();
                    return true;
                };
                // 两个维度按顺序落地，避免并发互相覆盖。
                // 顺序有讲究：开随机时先设循环再开随机；关随机时先关随机再设循环。
                // 反过来做的话，网易云会把刚设好的循环又按"随机"改回去。
                const bool completed =
                    wantShuffle
                        ? (waitControl(current.TryChangeAutoRepeatModeAsync(repeatMode)) &&
                           waitControl(current.TryChangeShuffleActiveAsync(true)))
                        : (waitControl(current.TryChangeShuffleActiveAsync(false)) &&
                           waitControl(current.TryChangeAutoRepeatModeAsync(repeatMode)));
                if (!completed) {
                    reportPlayModeFailure(request.playMode);
                    writeSmtcControlLog(
                        L"phase=operation-failed action=play-mode reason=timeout-or-canceled");
                    break;
                }
                // 回读校验：确认真的落下去了，失败也留痕，方便排查播放器不支持的情况。
                int readRepeat = -1;
                bool readShuffle = false;
                if (auto verify = current.GetPlaybackInfo()) {
                    if (auto rm = verify.AutoRepeatMode())
                        readRepeat = static_cast<int>(rm.Value());
                    if (auto sh = verify.IsShuffleActive())
                        readShuffle = sh.Value();
                }
                std::wostringstream line;
                line << L"phase=operation-complete action=play-mode from=" << request.baseMode
                     << L" mode=" << request.playMode << L" readRepeat=" << readRepeat
                     << L" readShuffle=" << (readShuffle ? 1 : 0)
                     << L" (readback right after call, 网易云异步生效可能仍是旧值)";
                writeSmtcControlLog(line.str());
                requestRefresh(refreshSignal);
            } catch (...) {
                reportPlayModeFailure(request.playMode);
                writeSmtcControlLog(L"phase=operation-failed action=play-mode");
            }
            break;
        }
        }
    }

    void shutdownWinrtOnPollThread() {
        auto safeRevoke = [](auto& revoker) {
            try {
                revoker.revoke();
            } catch (...) {
            }
        };
        safeRevoke(timelineRevoker);
        safeRevoke(selectedPropsRevoker);
        safeRevoke(currentSessionRevoker);
        safeRevoke(sessionsRevoker);
        try {
            sessionWatchers.clear();
        } catch (...) {
        }
        latestProps = nullptr;
        session = nullptr;
        manager = nullptr;
    }

    void startPolling() {
        pollThread = std::thread([this] {
            try {
                winrt::init_apartment(winrt::apartment_type::multi_threaded);
            } catch (...) {
                runtime_log::writef(L"[smtc-host] poll-init-failed");
                return;
            }
            initializeManagerOnPollThread();
            {
                // 先取得识别规则和播放优先级，再选择首个会话。
                std::unique_lock<std::mutex> lk(refreshSignal->mtx);
                refreshSignal->cv.wait(lk, [this] {
                    return refreshSignal->stopping || refreshSignal->pendingSelectionConfig.has_value();
                });
            }
            requestRefresh(refreshSignal, true);
            bool readySent = false;
            for (;;) {
                bool refresh = false;
                bool rebuildWatchers = false;
                bool mediaPropertiesChanged = false;
                std::deque<smtc_ipc::ControlCommand> controls;
                std::optional<SmtcSelectionConfig> config;
                std::optional<std::wstring> sourceRequest;
                std::optional<smtc_ipc::ThumbnailRequest> thumbnailRequest;
                {
                    std::unique_lock<std::mutex> lk(refreshSignal->mtx);
                    const bool signaled = refreshSignal->cv.wait_for(lk, kHealthCheckInterval, [this] {
                        return refreshSignal->stopping || refreshSignal->requested ||
                               !refreshSignal->pendingControls.empty() ||
                               refreshSignal->pendingThumbnail.has_value();
                    });
                    if (refreshSignal->stopping)
                        break;
                    refresh = !signaled || refreshSignal->requested;
                    rebuildWatchers = refreshSignal->rebuildWatchers;
                    mediaPropertiesChanged = refreshSignal->mediaPropertiesChanged;
                    refreshSignal->requested = false;
                    refreshSignal->rebuildWatchers = false;
                    refreshSignal->mediaPropertiesChanged = false;
                    controls.swap(refreshSignal->pendingControls);
                    config.swap(refreshSignal->pendingSelectionConfig);
                    sourceRequest.swap(refreshSignal->pendingSourceSelection);
                    thumbnailRequest.swap(refreshSignal->pendingThumbnail);
                }
                if (config)
                    selectionConfig = std::move(*config);
                const auto dispatchControls = [&] {
                    for (const auto& action : controls)
                        executeControl(action);
                };
                if (!sourceRequest)
                    dispatchControls();
                if (refresh || sourceRequest) {
                    try {
                        updateSession(rebuildWatchers || config.has_value(), sourceRequest);
                        publishObservedSources();
                        publishSourceSelection();
                        refreshAll(mediaPropertiesChanged);
                        if (sourceRequest) {
                            const std::wstring activeSourceId =
                                identified ? identity.sourceAppUserModelId : std::wstring{};
                            if (sourceRequest->empty() ||
                                _wcsicmp(sourceRequest->c_str(), activeSourceId.c_str()) == 0)
                                dispatchControls();
                        }
                    } catch (...) {
                    }
                }
                if (thumbnailRequest)
                    enqueueThumbnailCheck(*thumbnailRequest);
                syncKugouTimeline();
                if (!readySent) {
                    readySent = true;
                    sendEvent(smtc_ipc::encodeReady());
                }
            }
            shutdownWinrtOnPollThread();
            winrt::uninit_apartment();
        });
    }
};

} // namespace

namespace smtc_host {

int run(HANDLE commandPipe, HANDLE eventPipe, SourceTargetResolver resolver) {
    // 子进程异常只由主进程记录退出码，不弹出系统错误对话框。
    SetErrorMode(GetErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    eventChannel().bind(eventPipe);
    runtime_log::setForwardSink(forwardLog);
    {
        Host host(std::move(resolver));
        host.start();
        smtc_ipc::MessageType type{};
        std::vector<uint8_t> payload;
        while (smtc_ipc::readFrame(commandPipe, type, payload)) {
            if (!host.handleCommand(type, payload)) {
                runtime_log::writef(L"[smtc-host] malformed command type=%u",
                                    static_cast<unsigned>(type));
                break;
            }
        }
        host.stop();
    }
    runtime_log::setForwardSink(nullptr);
    eventChannel().bind(nullptr);
    CloseHandle(commandPipe);
    CloseHandle(eventPipe);
    return 0;
}

} // namespace smtc_host
