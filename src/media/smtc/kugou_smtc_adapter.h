#pragma once

#include "media/smtc/sampled_smtc_adapter.h"

namespace smtc {

// 酷狗音乐：会话识别与进度插值沿用采样适配器；时间线来自进度插件的原始采样，
// 在此处理切歌后的旧进度和播放中拖动后进度字段停住的阶段。
class KugouSmtcAdapter final : public SmtcPlayerAdapter {
public:
    SmtcPlayerType playerType() const noexcept override;
    SmtcSessionIdentity identifySession(const Session& session) const override;
    void prepareInitialSnapshot(SmtcSnapshot& snapshot) const override;
    void refreshTimeline(const PlaybackSample& playback,
                         const TimelineSample& timeline,
                         SmtcSnapshot& snapshot,
                         int64_t eventNowMs) override;
    void refreshPlayback(const PlaybackSample& playback,
                         const TimelineSample& timeline,
                         SmtcSnapshot& snapshot,
                         int64_t eventNowMs) override;
    SmtcSnapshot snapshot(const SmtcSnapshot& source, int64_t nowUtcMs) const override;
    void reset() override;

private:
    // 切歌后进度是否已属于新歌：读到开头、时长变化或等待超时。
    bool trackTimelineFresh(const TimelineSample& timeline, int64_t nowMs) const;

    SampledSmtcAdapter sampled_{SmtcPlayerType::KuGou};
    // 以下状态在 prepareInitialSnapshot 中更新，该接口为 const，与采样适配器一致使用 mutable。
    mutable bool awaitingTrack_ = false;
    mutable int64_t trackChangedAtMs_ = 0;
    mutable int64_t staleDurationMs_ = -1;
    // 最近一次采用的插件时长；-1 表示当前会话尚未采用过插件进度。
    mutable int64_t acceptedDurationMs_ = -1;
};

} // namespace smtc
