#include "media/smtc/kugou_smtc_adapter.h"

namespace smtc {
namespace {

// 切歌时媒体属性先于插件进度更新：进度仍接近旧歌时先按未知时长处理，
// 直到读到新歌开头、时长变化，或等待超时。
constexpr int64_t kTrackStartWindowMs = 3000;
constexpr int64_t kTrackWaitMs = 4000;

} // namespace

SmtcPlayerType KugouSmtcAdapter::playerType() const noexcept {
    return SmtcPlayerType::KuGou;
}

SmtcSessionIdentity KugouSmtcAdapter::identifySession(const Session& session) const {
    return sampled_.identifySession(session);
}

bool KugouSmtcAdapter::trackTimelineFresh(const TimelineSample& timeline, int64_t nowMs) const {
    return timeline.positionMs < kTrackStartWindowMs || timeline.durationMs != staleDurationMs_ ||
           nowMs - trackChangedAtMs_ >= kTrackWaitMs;
}

void KugouSmtcAdapter::prepareInitialSnapshot(SmtcSnapshot& snapshot) const {
    const int64_t now = nowUtcMs();
    // 同一会话中的切歌才可能读到上一首的进度；首次接入时直接采用。
    awaitingTrack_ = acceptedDurationMs_ > 0;
    trackChangedAtMs_ = now;
    staleDurationMs_ = acceptedDurationMs_;
    TimelineSample current;
    current.positionMs = snapshot.positionMs;
    current.durationMs = snapshot.durationMs;
    if (awaitingTrack_ && !trackTimelineFresh(current, now)) {
        snapshot.positionMs = 0;
        snapshot.durationMs = 0;
        snapshot.anchorUtcMs = now;
    } else {
        awaitingTrack_ = false;
        if (snapshot.durationMs > 0)
            acceptedDurationMs_ = snapshot.durationMs;
    }
    sampled_.prepareInitialSnapshot(snapshot);
}

void KugouSmtcAdapter::refreshTimeline(const PlaybackSample& playback,
                                       const TimelineSample& timeline,
                                       SmtcSnapshot& snapshot,
                                       int64_t eventNowMs) {
    // 插件未读到进度时 SMTC 时间线恒为 0，照常交给采样适配器。
    if (!timeline.valid || timeline.durationMs <= 0) {
        sampled_.refreshTimeline(playback, timeline, snapshot, eventNowMs);
        return;
    }
    TimelineSample accepted = timeline;
    bool apply = true;
    if (awaitingTrack_) {
        if (trackTimelineFresh(timeline, eventNowMs))
            awaitingTrack_ = false;
        else
            apply = false;
    } else if (playback.valid && playback.status == PlaybackStatus::Playing &&
               !timeline.settled) {
        // 播放中拖动后，酷狗先把进度字段停在目标位置约 1 秒，期间仍在淡出旧音频。
        // 同一首歌沿用当前锚点继续推算，字段恢复前进后再一次性跳到新位置，
        // 避免按停住的字段反复往回校正；没有可沿用的进度时按停住处理，从当前时刻起算。
        if (acceptedDurationMs_ == timeline.durationMs)
            apply = false;
        else
            accepted.anchorUtcMs = eventNowMs;
    }
    if (!apply) {
        // 只更新播放状态与控件，不采用这次的进度。
        sampled_.refreshTimeline(playback, TimelineSample{}, snapshot, eventNowMs);
        return;
    }
    acceptedDurationMs_ = accepted.durationMs;
    sampled_.refreshTimeline(playback, accepted, snapshot, eventNowMs);
}

void KugouSmtcAdapter::refreshPlayback(const PlaybackSample& playback,
                                       const TimelineSample& timeline,
                                       SmtcSnapshot& snapshot,
                                       int64_t eventNowMs) {
    refreshTimeline(playback, timeline, snapshot, eventNowMs);
}

SmtcSnapshot KugouSmtcAdapter::snapshot(const SmtcSnapshot& source, int64_t nowMs) const {
    return sampled_.snapshot(source, nowMs);
}

void KugouSmtcAdapter::reset() {
    sampled_.reset();
    awaitingTrack_ = false;
    trackChangedAtMs_ = 0;
    staleDurationMs_ = -1;
    acceptedDurationMs_ = -1;
}

} // namespace smtc
