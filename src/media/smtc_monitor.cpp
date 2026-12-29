#include "media/smtc_monitor.h"
#include "media/player_source.h"

#include "media/smtc/kugou_smtc_adapter.h"
#include "media/smtc/netease_smtc_adapter.h"
#include "media/smtc/qq_music_smtc_adapter.h"
#include "media/smtc/sampled_smtc_adapter.h"
#include "media/smtc/smtc_common.h"
#include "media/smtc_host_process.h"
#include "media/smtc_ipc.h"
#include "logging/runtime_logger.h"
#include "logging/ui_timing.h"

#include <algorithm>
#include <cwchar>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

void writeSmtcControlLog(const std::wstring& message) noexcept {
    try {
        runtime_log::writef(L"[smtc-control] %s", message.c_str());
    } catch (...) {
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

// ---- 播放模式（顺序/列表/单曲/随机）----
int playModeFrom(int repeatMode, bool shuffle) {
    if (shuffle)
        return 3;
    if (repeatMode == 2)
        return 1;
    if (repeatMode == 1)
        return 2;
    return 0;
}

int repeatModeFor(int mode) {
    switch (mode) {
    case 1: return 2; // 列表循环
    case 2: return 1; // 单曲循环
    case 3: return 2; // 随机：底层仍是列表，靠 shuffle 区分
    default: return 0;
    }
}

bool shuffleFor(int mode) { return mode == 3; }

} // namespace

// WinRT 会话访问全部在 SMTC 子进程完成；主进程只按到达顺序消费子进程回报的原始值，
// 保留适配器进度处理、快照插值、会话代次与封面代次。
struct SmtcMonitor::Impl {
    using ControlAction = smtc_ipc::ControlAction;

    mutable std::mutex mtx;
    SmtcSnapshot snap;
    SmtcSourceSelection sourceSelection;
    SmtcMonitor::ChangeCallback onChange;
    SmtcMonitor::ChangeCallback onKugouTimelineStatus;

    // 新播放器只需实现一个适配器并在这里注册，监控器本身不再增加播放器分支。
    std::vector<std::unique_ptr<smtc::SmtcPlayerAdapter>> adapters;

    // 子进程当前绑定会话的序号；控制命令携带该序号，子进程换会话后旧命令作废。
    uint64_t hostSession = 0;
    // 子进程重启后，确认仍是同一会话前保留旧快照与适配器状态，避免误判为切歌。
    bool resumePending = false;

    // 选择配置在持锁期间编码发送，保证子进程按调用顺序收到最新配置。
    mutable std::mutex selectionConfigMtx;
    SmtcSelectionConfig selectionConfig;
    std::vector<std::wstring> observedGenericSourceIds;

    // 插件路径在持锁期间编码发送，保证子进程按调用顺序收到最新配置。
    mutable std::mutex kugouTimelineMtx;
    std::wstring kugouTimelinePath;
    KugouTimelineState kugouTimelineState = KugouTimelineState::Disabled;

    std::wstring thumbCacheKey_;
    std::shared_ptr<const std::vector<uint8_t>> thumbCache_;
    uint64_t thumbnailGeneration = 0;
    bool thumbnailPending = false;
    int64_t thumbnailRetryAtMs = 0;
    // 同曲属性刷新后需要重新读取封面；读回前保留已缓存的封面。
    bool thumbnailRefresh_ = false;
    std::wstring thumbnailRequestTitle_;
    int64_t sampledPositionMs = 0;
    int64_t sampledDurationMs = 0;
    int64_t sampledAnchorMs = 0;
    int pendingPlayMode_ = -1;
    int64_t pendingPlayModeUntilMs_ = 0;
    bool repeatInitialLogged_ = false;
    bool repeatMissingLogged_ = false;

    SmtcHostProcess host;

    Impl() {
        adapters.emplace_back(std::make_unique<smtc::QqMusicSmtcAdapter>());
        adapters.emplace_back(std::make_unique<smtc::NeteaseSmtcAdapter>());
        adapters.emplace_back(std::make_unique<smtc::SampledSmtcAdapter>(SmtcPlayerType::Soda));
        adapters.emplace_back(std::make_unique<smtc::SampledSmtcAdapter>(SmtcPlayerType::Spotify));
        adapters.emplace_back(std::make_unique<smtc::SampledSmtcAdapter>(SmtcPlayerType::SaltPlayer));
        adapters.emplace_back(std::make_unique<smtc::KugouSmtcAdapter>());
        adapters.emplace_back(std::make_unique<smtc::SampledSmtcAdapter>(SmtcPlayerType::Generic));
    }

    ~Impl() {
        // 先停止子进程与读取线程，之后不再有消息修改快照或回调应用层。
        host.stop();
    }

    smtc::SmtcPlayerAdapter* adapterFor(SmtcPlayerType player) const {
        for (const auto& adapter : adapters) {
            if (adapter && adapter->playerType() == player)
                return adapter.get();
        }
        return nullptr;
    }

    static std::wstring thumbnailKey(const SmtcSnapshot& snapshot) {
        return snapshot.sourceAppUserModelId + L'\x1f' + snapshot.neteaseSongId +
               L'\x1f' + snapshot.title + L'\x1f' + snapshot.artist +
               L'\x1f' + snapshot.album;
    }

    void notify() {
        if (onChange)
            onChange();
    }

    // 调用方持有 mtx。重新绑定会话时清空快照并开启新代次。
    void resetSessionLocked() {
        const auto generation = snap.sessionGeneration + 1;
        snap = {};
        snap.sessionGeneration = generation;
        thumbCacheKey_.clear();
        thumbCache_.reset();
        thumbnailRefresh_ = false;
        ++thumbnailGeneration;
        thumbnailPending = false;
        thumbnailRetryAtMs = 0;
        sampledPositionMs = 0;
        sampledDurationMs = 0;
        sampledAnchorMs = 0;
        pendingPlayMode_ = -1;
        pendingPlayModeUntilMs_ = 0;
        repeatInitialLogged_ = false;
        repeatMissingLogged_ = false;
        for (auto& adapter : adapters) {
            if (adapter)
                adapter->reset();
        }
    }

    void sendSelectionConfig() {
        std::lock_guard<std::mutex> lk(selectionConfigMtx);
        auto message = smtc_ipc::encodeSelectionConfig(selectionConfig);
        host.send(message);
    }

    void sendKugouTimelineConfig() {
        std::lock_guard<std::mutex> lk(kugouTimelineMtx);
        auto message = smtc_ipc::encodeKugouTimelineConfig(kugouTimelinePath);
        host.send(message);
    }

    void sendSourceSelection(const std::wstring& appUserModelId) {
        auto message = smtc_ipc::encodeSelectSource(appUserModelId);
        if (!host.send(message))
            writeSmtcControlLog(L"phase=dispatch-dropped action=select-source reason=host-unavailable");
    }

    // 子进程每次启动后补发手动来源与选择配置；子进程收到配置后才开始选择会话。
    void onHostLaunched() {
        std::wstring preferred;
        {
            std::lock_guard<std::mutex> lk(mtx);
            resumePending = snap.sessionAlive;
            // 旧子进程未完成的封面请求已经丢失，允许下一次完整刷新重新请求。
            thumbnailPending = false;
            preferred = sourceSelection.preferredAppUserModelId;
        }
        if (!preferred.empty()) {
            auto message = smtc_ipc::encodeSelectSource(preferred);
            host.send(message);
        }
        // 插件配置先于选择配置到达，供第一次会话刷新使用。
        sendKugouTimelineConfig();
        sendSelectionConfig();
    }

    bool onHostMessage(smtc_ipc::MessageType type, const std::vector<uint8_t>& payload) {
        using smtc_ipc::MessageType;
        switch (type) {
        case MessageType::Ready:
            if (!payload.empty())
                return false;
            onHostReady();
            return true;
        case MessageType::SessionAttached: {
            smtc_ipc::SessionAttached message;
            if (!smtc_ipc::decodeSessionAttached(payload, message))
                return false;
            onSessionAttached(message);
            return true;
        }
        case MessageType::PlaybackReport: {
            smtc_ipc::PlaybackReport report;
            if (!smtc_ipc::decodePlaybackReport(payload, report))
                return false;
            applyPlaybackReport(report);
            return true;
        }
        case MessageType::FullReport: {
            smtc_ipc::FullReport report;
            if (!smtc_ipc::decodeFullReport(payload, report))
                return false;
            applyFullReport(report);
            return true;
        }
        case MessageType::SourceList: {
            SmtcSourceSelection selection;
            if (!smtc_ipc::decodeSourceList(payload, selection))
                return false;
            applySourceList(std::move(selection));
            return true;
        }
        case MessageType::ObservedGenericSources: {
            std::vector<std::wstring> sources;
            if (!smtc_ipc::decodeObservedGenericSources(payload, sources))
                return false;
            std::lock_guard<std::mutex> lk(selectionConfigMtx);
            observedGenericSourceIds = std::move(sources);
            return true;
        }
        case MessageType::Thumbnail: {
            smtc_ipc::ThumbnailResult result;
            if (!smtc_ipc::decodeThumbnail(payload, result))
                return false;
            applyThumbnail(result);
            return true;
        }
        case MessageType::ControlResult: {
            smtc_ipc::ControlResult result;
            if (!smtc_ipc::decodeControlResult(payload, result))
                return false;
            std::lock_guard<std::mutex> lk(mtx);
            if (pendingPlayMode_ == result.failedPlayMode) {
                pendingPlayMode_ = -1;
                pendingPlayModeUntilMs_ = 0;
            }
            return true;
        }
        case MessageType::Log: {
            std::wstring line;
            if (!smtc_ipc::decodeLog(payload, line))
                return false;
            runtime_log::writef(L"%s", line.c_str());
            return true;
        }
        case MessageType::KugouTimelineStatus: {
            KugouTimelineState state = KugouTimelineState::Disabled;
            if (!smtc_ipc::decodeKugouTimelineStatus(payload, state))
                return false;
            bool changed = false;
            {
                std::lock_guard<std::mutex> lk(kugouTimelineMtx);
                changed = kugouTimelineState != state;
                kugouTimelineState = state;
            }
            if (changed && onKugouTimelineStatus)
                onKugouTimelineStatus();
            return true;
        }
        default:
            return false;
        }
    }

    void onSessionAttached(const smtc_ipc::SessionAttached& message) {
        bool sessionCleared = false;
        {
            std::lock_guard<std::mutex> lk(mtx);
            hostSession = message.hostSession;
            if (resumePending && message.alive)
                return;
            resumePending = false;
            resetSessionLocked();
            sessionCleared = !message.alive;
        }
        if (sessionCleared)
            notify();
    }

    // 子进程完成首轮会话选择；重启后仍未回报原会话说明它已经消失。
    void onHostReady() {
        bool sessionCleared = false;
        {
            std::lock_guard<std::mutex> lk(mtx);
            if (resumePending) {
                resumePending = false;
                resetSessionLocked();
                sessionCleared = true;
            }
        }
        if (sessionCleared) {
            runtime_log::writef(L"[smtc-host] session not found after restart");
            notify();
        }
    }

    void applyPlaybackReport(const smtc_ipc::PlaybackReport& report) {
        bool playbackChanged = false;
        {
            std::lock_guard<std::mutex> lk(mtx);
            if (resumePending || report.hostSession != hostSession)
                return;
            if (report.playback.valid && snap.sessionAlive) {
                const PlaybackStatus previousStatus = snap.status;
                const bool previousControls[] = {snap.canPrev, snap.canPlayPause, snap.canNext,
                                                 snap.canSeek, snap.canRepeat};
                if (report.playback.status != snap.status) {
                    if (auto* adapter = adapterFor(snap.player))
                        adapter->refreshPlayback(report.playback, report.timeline, snap,
                                                 report.readUtcMs);
                    snap.status = report.playback.status;
                }
                smtc::applyPlaybackControls(report.playback, snap);
                playbackChanged = snap.status != previousStatus ||
                                  snap.canPrev != previousControls[0] ||
                                  snap.canPlayPause != previousControls[1] ||
                                  snap.canNext != previousControls[2] ||
                                  snap.canSeek != previousControls[3] ||
                                  snap.canRepeat != previousControls[4];
            }
        }
        if (playbackChanged)
            notify();
    }

    // 调用方持有 mtx。按子进程上报的原始循环模式更新快照，刚切换过模式时保留本地预期值。
    void applyRepeatModeLocked(const smtc_ipc::FullReport& report, SmtcSnapshot& next) {
        const bool repeatSupported = report.playback.canRepeat &&
                                     next.player != SmtcPlayerType::QQMusic &&
                                     next.player != SmtcPlayerType::Soda;
        if (!repeatSupported) {
            pendingPlayMode_ = -1;
            pendingPlayModeUntilMs_ = 0;
            next.repeatMode = 0;
            next.shuffle = false;
            return;
        }
        if (!report.repeatRead)
            return;
        int reportedRepeat = -1; // 本次上报的原始循环模式（-1 表示播放器没报）
        bool reportedShuffle = false;
        if (report.playbackInfoPresent && report.reportedRepeat >= 0) {
            // 循环模式由播放器上报，可能为空（不支持时），保持上一次的值。
            const int value = report.reportedRepeat;
            if (!repeatInitialLogged_) {
                repeatInitialLogged_ = true;
                runtime_log::writef(L"[smtc] repeat initial=%d (0 关/1 单曲/2 列表)", value);
            }
            next.repeatMode = value;
            reportedRepeat = value;
            if (report.shuffleReported) {
                next.shuffle = report.shuffle;
                reportedShuffle = report.shuffle;
            } else {
                reportedShuffle = next.shuffle;
            }
        }
        {
            // 刚切换过模式时，上报值可能还是旧的：以本地权威值稳定界面。
            // 网易云是异步生效的（实测 1~2 秒才回读到新值），所以不能立刻判死。
            // 注意：判定必须用 reportedRepeat 这份"播放器原始上报值"，
            // 不能用 next.repeatMode —— next 是从上一帧继承来的，里面已经含
            // 本地的覆盖值，用它判断会自己确认自己，第一帧就把预期值清掉。
            const int pending = pendingPlayMode_;
            const bool pendingValid = pending >= 0 && smtc::nowUtcMs() < pendingPlayModeUntilMs_;
            if (pendingValid) {
                const bool confirmed =
                    reportedRepeat >= 0 && playModeFrom(reportedRepeat, reportedShuffle) == pending;
                if (confirmed) {
                    // 播放器真的跟上来了，停止覆盖。
                    pendingPlayMode_ = -1;
                    pendingPlayModeUntilMs_ = 0;
                } else {
                    next.repeatMode = repeatModeFor(pending);
                    next.shuffle = shuffleFor(pending);
                }
            } else if (pending >= 0) {
                // 窗口到期仍未生效：放掉本地值并留痕，界面回到真实状态。
                pendingPlayMode_ = -1;
                pendingPlayModeUntilMs_ = 0;
                const int actualMode = playModeFrom(next.repeatMode, next.shuffle);
                writeSmtcControlLog(L"phase=operation-rejected action=play-mode wanted=" +
                                    std::to_wstring(pending) + L" actual=" +
                                    std::to_wstring(actualMode));
            }
        }
        if (report.playbackInfoPresent && report.reportedRepeat < 0 && !repeatMissingLogged_) {
            repeatMissingLogged_ = true;
            runtime_log::writef(L"[smtc] repeat unsupported: AutoRepeatMode is null");
        }
    }

    void applyFullReport(const smtc_ipc::FullReport& report) {
        bool changed = false;
        bool resumeChecked = false;
        bool resumed = false;
        bool needThumbnailCheck = false;
        smtc_ipc::ThumbnailRequest thumbnailRequest;
        {
            std::lock_guard<std::mutex> lk(mtx);
            if (report.hostSession != hostSession)
                return;
            if (resumePending) {
                // 子进程重启后的首份完整回报：来源与曲目一致时沿用原代次和适配器状态，
                // 新时间线按普通更新校正进度；不一致时按新会话处理。
                resumePending = false;
                resumeChecked = true;
                resumed = snap.sessionAlive && report.identity.player == snap.player &&
                          report.identity.sourceAppUserModelId == snap.sourceAppUserModelId &&
                          report.metadataFieldsRead && report.title == snap.title &&
                          report.artist == snap.artist;
                if (!resumed) {
                    resetSessionLocked();
                    changed = true;
                }
            }

            const SmtcSnapshot previous = snap;
            SmtcSnapshot next = previous;
            if (!next.sessionAlive) {
                next.player = report.identity.player;
                next.neteaseSongId = report.identity.neteaseSongId;
                next.sourceAppUserModelId = report.identity.sourceAppUserModelId;
                next.enhancedSmtc = report.identity.enhancedSmtc;
                next.sessionAlive = report.identity.player != SmtcPlayerType::Unknown;
            }
            if (auto* adapter = adapterFor(next.player)) {
                if (report.metadataFieldsRead) {
                    next.title = report.title;
                    next.artist = report.artist;
                    next.album = report.album;
                    if (player_source::usesMetadataLyricPath(next.player))
                        next.albumArtist = report.albumArtist;
                    if (report.hasNeteaseSongId)
                        next.neteaseSongId = report.neteaseSongId;
                }

                const bool trackChanged = !previous.sessionAlive ||
                                          next.title != previous.title ||
                                          next.artist != previous.artist ||
                                          next.neteaseSongId != previous.neteaseSongId;
                if (report.samplesRead)
                    applyRepeatModeLocked(report, next);

                const auto& timelineSample = report.timeline;
                const auto& playbackSample = report.playback;
                const int64_t eventNowMs = report.readUtcMs;
                if (timelineSample.valid && playbackSample.valid) {
                    if (trackChanged) {
                        next.positionMs = timelineSample.positionMs;
                        next.durationMs = timelineSample.durationMs;
                        next.anchorUtcMs = timelineSample.anchorUtcMs > 0
                                               ? timelineSample.anchorUtcMs
                                               : eventNowMs;
                        next.timelineStale = false;
                        adapter->prepareInitialSnapshot(next);
                        next.status = playbackSample.status;
                    } else {
                        if (playbackSample.status != next.status)
                            adapter->refreshPlayback(playbackSample, timelineSample, next,
                                                     eventNowMs);
                        if (next.timelineStale ||
                            timelineSample.positionMs != sampledPositionMs ||
                            timelineSample.durationMs != sampledDurationMs ||
                            timelineSample.anchorUtcMs != sampledAnchorMs) {
                            adapter->refreshTimeline(playbackSample, timelineSample, next,
                                                     eventNowMs);
                        }
                    }
                    smtc::applyPlaybackControls(playbackSample, next);
                    sampledPositionMs = timelineSample.positionMs;
                    sampledDurationMs = timelineSample.durationMs;
                    sampledAnchorMs = timelineSample.anchorUtcMs;
                }

                const std::wstring key = thumbnailKey(next);
                if (key != thumbCacheKey_) {
                    thumbCacheKey_ = key;
                    thumbCache_.reset();
                    thumbnailRefresh_ = false;
                    ++thumbnailGeneration;
                    thumbnailPending = false;
                    thumbnailRetryAtMs = 0;
                } else if (report.mediaPropertiesChanged) {
                    // 歌名可能先更新，封面稍后通过同曲目的属性事件补齐，属性更新必须开启新读取代次。
                    // QQ 音乐约每分钟重发一次同曲属性：读回前保留已显示的封面，避免快照短暂变为
                    // 无封面；读回的图片与缓存相同时沿用原对象，不触发展示更新。
                    thumbnailRefresh_ = true;
                    ++thumbnailGeneration;
                    thumbnailPending = false;
                    thumbnailRetryAtMs = 0;
                }
                next.thumbnail = thumbCache_;
                changed = changed || next.sessionAlive != snap.sessionAlive ||
                          next.player != snap.player || next.title != snap.title ||
                          next.artist != snap.artist || next.album != snap.album ||
                          next.albumArtist != snap.albumArtist ||
                          next.neteaseSongId != snap.neteaseSongId ||
                          next.status != snap.status || next.durationMs != snap.durationMs ||
                          next.positionMs != snap.positionMs ||
                          next.anchorUtcMs != snap.anchorUtcMs ||
                          next.timelineStale != snap.timelineStale ||
                          next.thumbnail != snap.thumbnail || next.canPrev != snap.canPrev ||
                          next.canPlayPause != snap.canPlayPause || next.canNext != snap.canNext ||
                          next.canSeek != snap.canSeek || next.canRepeat != snap.canRepeat ||
                          next.repeatMode != snap.repeatMode || next.shuffle != snap.shuffle;
                if (next.repeatMode != snap.repeatMode || next.shuffle != snap.shuffle)
                    runtime_log::writef(L"[smtc] play-mode=%d (0 顺序/1 列表/2 单曲/3 随机)",
                                        next.playMode());
                snap = std::move(next);
                if (report.metadataRead && (!thumbCache_ || thumbnailRefresh_) &&
                    !thumbnailPending && smtc::nowUtcMs() >= thumbnailRetryAtMs) {
                    needThumbnailCheck = true;
                    thumbnailPending = true;
                    thumbnailRequestTitle_ = snap.title;
                    thumbnailRequest.generation = thumbnailGeneration;
                    thumbnailRequest.source = snap.sourceAppUserModelId;
                    thumbnailRequest.title = snap.title;
                    thumbnailRequest.artist = snap.artist;
                    thumbnailRequest.album = snap.album;
                }
            }
        }
        if (resumeChecked)
            runtime_log::writef(resumed ? L"[smtc-host] session resumed after restart"
                                        : L"[smtc-host] session replaced after restart");
        if (needThumbnailCheck)
            requestThumbnail(thumbnailRequest);
        if (changed)
            notify();
    }

    void requestThumbnail(const smtc_ipc::ThumbnailRequest& request) {
        auto message = smtc_ipc::encodeThumbnailRequest(request);
        if (host.send(message))
            return;
        std::lock_guard<std::mutex> lk(mtx);
        if (thumbnailGeneration == request.generation)
            thumbnailPending = false;
    }

    void applyThumbnail(const smtc_ipc::ThumbnailResult& result) {
        if (result.outcome == smtc_ipc::ThumbnailOutcome::Missing) {
            std::lock_guard<std::mutex> lk(mtx);
            if (thumbnailGeneration == result.generation) {
                thumbnailPending = false;
                // 同曲刷新时会话暂未提供封面：保留已显示的封面，不再反复请求。
                thumbnailRefresh_ = false;
            }
            return;
        }
        const size_t bytes = result.bytes ? result.bytes->size() : 0;
        bool changed = false;
        bool unchanged = false;
        uint64_t currentGeneration = 0;
        std::wstring title;
        {
            std::lock_guard<std::mutex> lk(mtx);
            currentGeneration = thumbnailGeneration;
            title = thumbnailRequestTitle_;
            if (result.generation == thumbnailGeneration) {
                thumbnailPending = false;
                thumbnailRetryAtMs = smtc::nowUtcMs() + 1000;
                if (result.bytes) {
                    thumbnailRefresh_ = false;
                    if (thumbCache_ && *thumbCache_ == *result.bytes) {
                        unchanged = true;
                    } else {
                        thumbCache_ = result.bytes;
                        snap.thumbnail = thumbCache_;
                        changed = true;
                    }
                }
            }
        }
        if (result.generation != currentGeneration) {
            runtime_log::writef(
                L"[cover][smtc] read-discarded sequence=%llu generation=%llu current-generation=%llu "
                L"bytes=%zu reason=track-or-session-changed",
                static_cast<unsigned long long>(result.sequence),
                static_cast<unsigned long long>(result.generation),
                static_cast<unsigned long long>(currentGeneration), bytes);
        } else {
            runtime_log::writef(
                L"[cover][smtc] %s sequence=%llu generation=%llu title=\"%s\" bytes=%zu retry-after=%dms",
                changed ? L"read-committed" : unchanged ? L"read-unchanged" : L"retry-scheduled",
                static_cast<unsigned long long>(result.sequence),
                static_cast<unsigned long long>(result.generation), title.c_str(), bytes,
                changed || unchanged ? 0 : 1000);
        }
        if (changed)
            notify();
    }

    void applySourceList(SmtcSourceSelection selection) {
        bool changed = false;
        {
            std::lock_guard<std::mutex> lk(mtx);
            const bool couldSwitch = sourceSelection.available.size() > 1;
            sourceSelection = std::move(selection);
            changed = couldSwitch != (sourceSelection.available.size() > 1);
        }
        if (changed)
            notify();
    }

    void requestControl(ControlAction action, uint64_t sessionGeneration, int64_t positionMs = 0) {
        smtc_ipc::ControlCommand command;
        command.action = action;
        bool unsupported = false;
        {
            std::lock_guard<std::mutex> lk(mtx);
            if (!snap.sessionAlive || sessionGeneration != snap.sessionGeneration)
                return;
            if (!sourceSelection.preferredAppUserModelId.empty() &&
                _wcsicmp(sourceSelection.preferredAppUserModelId.c_str(),
                         snap.sourceAppUserModelId.c_str()) != 0)
                return;
            command.hostSession = hostSession;
            command.player = snap.player;
            command.status = snap.status;
            command.canPrev = snap.canPrev;
            command.canPlayPause = snap.canPlayPause;
            command.canNext = snap.canNext;
            if (action == ControlAction::Seek) {
                if (!snap.canSeek || snap.timelineStale || snap.durationMs <= 0)
                    return;
                command.positionMs = std::clamp(positionMs, int64_t{0}, snap.durationMs);
            } else if (action == ControlAction::CycleRepeat) {
                if (!snap.canRepeat) {
                    unsupported = true;
                } else {
                    // 只保留三档：顺序播放(0) → 单曲循环(2) → 随机播放(3) → 顺序播放。
                    // 列表循环(1) 不再是独立档位；播放器自己上报列表循环时按顺序播放处理。
                    // 基准优先取本地权威模式：播放器上报滞后时，仍能保证每次点击前进一档。
                    const int curMode = snap.playMode();
                    const int pending = pendingPlayMode_;
                    const bool pendingValid =
                        pending >= 0 && smtc::nowUtcMs() < pendingPlayModeUntilMs_;
                    const int base = pendingValid ? pending : curMode;
                    const int nextMode = SmtcSnapshot::nextPlayMode(base);
                    // 先把本地权威值定下来，后续上报即使滞后也不会影响下一次点击。
                    // 网易云写入后 1~2 秒才回读得到新值，窗口给到 3.5 秒足够覆盖；
                    // 一旦回读到目标值会提前撤掉覆盖（见完整回报处理）。
                    pendingPlayMode_ = nextMode;
                    pendingPlayModeUntilMs_ = smtc::nowUtcMs() + 3500;
                    command.repeatMode = repeatModeFor(nextMode);
                    command.shuffle = shuffleFor(nextMode);
                    command.playMode = nextMode;
                    command.baseMode = base;
                }
            }
        }
        if (unsupported) {
            writeSmtcControlLog(L"phase=operation-skipped action=play-mode reason=unsupported");
            return;
        }
        auto message = smtc_ipc::encodeControl(command);
        if (host.send(message))
            return;
        writeSmtcControlLog(std::wstring(L"phase=dispatch-dropped action=") +
                            controlActionName(action) + L" reason=host-unavailable");
        if (action == ControlAction::CycleRepeat) {
            std::lock_guard<std::mutex> lk(mtx);
            if (pendingPlayMode_ == command.playMode) {
                pendingPlayMode_ = -1;
                pendingPlayModeUntilMs_ = 0;
            }
        }
    }

    // 调用方持有 mtx。
    std::optional<std::wstring> advanceSourceRequestLocked(int steps) const {
        if (steps == 0)
            return std::nullopt;
        const auto& sources = sourceSelection.available;
        const int count = static_cast<int>(sources.size());
        if (count < 2)
            return std::nullopt;

        const auto& preferredId = sourceSelection.preferredAppUserModelId;
        const auto& sourceId = preferredId.empty() ? snap.sourceAppUserModelId : preferredId;
        const auto current = std::find_if(sources.begin(), sources.end(), [&](const auto& source) {
            return _wcsicmp(source.appUserModelId.c_str(), sourceId.c_str()) == 0;
        });
        const int index = current != sources.end() ? static_cast<int>(current - sources.begin())
                                                   : (steps > 0 ? -1 : 0);
        const int next = (index + steps % count + count) % count;
        return sources[next].appUserModelId;
    }
};

SmtcMonitor::SmtcMonitor() : impl_(std::make_unique<Impl>()) {}
SmtcMonitor::~SmtcMonitor() = default;

void SmtcMonitor::start(ChangeCallback onChange, ChangeCallback onKugouTimelineStatus) {
    writeSmtcControlLog(L"phase=monitor-start");
    impl_->onChange = std::move(onChange);
    impl_->onKugouTimelineStatus = std::move(onKugouTimelineStatus);
    SmtcHostProcess::Callbacks callbacks;
    callbacks.onLaunched = [impl = impl_.get()] { impl->onHostLaunched(); };
    callbacks.onMessage = [impl = impl_.get()](smtc_ipc::MessageType type,
                                               const std::vector<uint8_t>& payload) {
        return impl->onHostMessage(type, payload);
    };
    impl_->host.start(std::move(callbacks));
}

void SmtcMonitor::setSelectionConfig(SmtcSelectionConfig config) {
    std::lock_guard<std::mutex> lk(impl_->selectionConfigMtx);
    impl_->selectionConfig = std::move(config);
    auto message = smtc_ipc::encodeSelectionConfig(impl_->selectionConfig);
    impl_->host.send(message);
}

void SmtcMonitor::setGenericSmtcEnabled(bool enabled) {
    std::lock_guard<std::mutex> lk(impl_->selectionConfigMtx);
    if (impl_->selectionConfig.genericFilter.enabled == enabled)
        return;
    impl_->selectionConfig.genericFilter.enabled = enabled;
    auto message = smtc_ipc::encodeSelectionConfig(impl_->selectionConfig);
    impl_->host.send(message);
}

std::vector<std::wstring> SmtcMonitor::observedGenericSources() const {
    std::lock_guard<std::mutex> lk(impl_->selectionConfigMtx);
    return impl_->observedGenericSourceIds;
}

void SmtcMonitor::setKugouTimelinePlugin(std::wstring executablePath) {
    std::lock_guard<std::mutex> lk(impl_->kugouTimelineMtx);
    if (impl_->kugouTimelinePath == executablePath)
        return;
    impl_->kugouTimelinePath = std::move(executablePath);
    auto message = smtc_ipc::encodeKugouTimelineConfig(impl_->kugouTimelinePath);
    impl_->host.send(message);
}

KugouTimelineState SmtcMonitor::kugouTimelineState() const {
    std::lock_guard<std::mutex> lk(impl_->kugouTimelineMtx);
    return impl_->kugouTimelineState;
}

SmtcSourceSelection SmtcMonitor::sourceSelection() const {
    std::lock_guard<std::mutex> lk(impl_->mtx);
    return impl_->sourceSelection;
}

SmtcHostDiagnostics SmtcMonitor::hostDiagnostics() const {
    return impl_->host.diagnostics();
}

void SmtcMonitor::selectSource(std::wstring appUserModelId) {
    {
        std::lock_guard<std::mutex> lk(impl_->mtx);
        impl_->sourceSelection.preferredAppUserModelId = appUserModelId;
    }
    impl_->sendSourceSelection(appUserModelId);
}

void SmtcMonitor::cycleSource(int steps) {
    std::optional<std::wstring> request;
    {
        std::lock_guard<std::mutex> lk(impl_->mtx);
        request = impl_->advanceSourceRequestLocked(steps);
        if (request)
            impl_->sourceSelection.preferredAppUserModelId = *request;
    }
    if (request)
        impl_->sendSourceSelection(*request);
}

SmtcSnapshot SmtcMonitor::snapshot() const {
    std::lock_guard<std::mutex> lk(impl_->mtx);
    SmtcSnapshot source = impl_->snap;
    source.canSwitchSource = impl_->sourceSelection.available.size() > 1;
    source.sampledAtMs = runtime_log::uiTimeMs();
    if (!source.sessionAlive)
        return source;
    if (auto* adapter = impl_->adapterFor(source.player))
        return adapter->snapshot(source, smtc::nowUtcMs());
    return source;
}

void SmtcMonitor::playPause(uint64_t sessionGeneration) {
    impl_->requestControl(Impl::ControlAction::PlayPause, sessionGeneration);
}

void SmtcMonitor::seek(uint64_t sessionGeneration, int64_t positionMs) {
    impl_->requestControl(Impl::ControlAction::Seek, sessionGeneration, positionMs);
}

void SmtcMonitor::skipNext(uint64_t sessionGeneration) {
    impl_->requestControl(Impl::ControlAction::SkipNext, sessionGeneration);
}

void SmtcMonitor::skipPrevious(uint64_t sessionGeneration) {
    impl_->requestControl(Impl::ControlAction::SkipPrevious, sessionGeneration);
}

void SmtcMonitor::cycleRepeatMode(uint64_t sessionGeneration) {
    impl_->requestControl(Impl::ControlAction::CycleRepeat, sessionGeneration);
}
