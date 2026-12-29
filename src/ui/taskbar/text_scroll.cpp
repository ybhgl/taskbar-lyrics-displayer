#include "ui/taskbar/text_scroll.h"
#include <algorithm>
#include <cmath>

namespace {
constexpr float kTextPadding = 8.0f, kVerticalLyricGap = 6.0f;
constexpr float kInfoScrollSpeed = 20.0f, kLyricScrollSpeed = 22.0f;
constexpr float kKaraokeScrollFollowMs = 100.0f;
constexpr ULONGLONG kOneShotStatusTextHoldMs = 5000;
constexpr int kOneShotStatusTextRounds = 3;

taskbar_detail::MarqueeConfig makeInfoConfig(float loopGap) {
    taskbar_detail::MarqueeConfig cfg;
    cfg.speed = kInfoScrollSpeed;
    cfg.returnSpeedScale = 1.35f;
    cfg.holdStartSec = 1.4f;
    cfg.holdEndSec = 1.1f;
    cfg.rampSec = 0.5f;
    cfg.loopGap = loopGap;
    cfg.loopRatioThreshold = 2.5f;
    cfg.mode = taskbar_detail::MarqueeMode::Auto;
    return cfg;
}

taskbar_detail::MarqueeConfig makeLyricConfig(float loopGap, float lineDurationSec) {
    taskbar_detail::MarqueeConfig cfg;
    cfg.speed = kLyricScrollSpeed;
    cfg.holdStartSec = 0.28f;
    cfg.holdEndSec = 2.4f;
    cfg.rampSec = 0.42f;
    cfg.loopGap = loopGap;
    cfg.lineDurationSec = lineDurationSec;
    cfg.mode = taskbar_detail::MarqueeMode::LyricLine;
    return cfg;
}

taskbar_detail::MarqueeConfig makeOneShotConfig(float loopGap) {
    taskbar_detail::MarqueeConfig cfg;
    cfg.speed = kInfoScrollSpeed;
    cfg.holdStartSec = 0.6f;
    cfg.holdEndSec = 0.0f;
    cfg.rampSec = 0.45f;
    cfg.loopGap = loopGap;
    cfg.mode = taskbar_detail::MarqueeMode::OneShotLoop;
    return cfg;
}
} // namespace

void TextScroll::advance(const TextScrollInput& input) {
    const ULONGLONG now = input.now;
    if (lastTickMs_ == 0)
        lastTickMs_ = now;
    const float dt = static_cast<float>(now - lastTickMs_) / 1000.0f;
    lastTickMs_ = now;
    // 静止跳帧判定：只有本帧实际发生位移或正在转场才置 animating，停顿期不触发无效重绘。
    bool animating = input.wasTransitioning;

    auto advanceState = [&](taskbar_detail::MarqueeState& state, float textW, float areaW,
                            const taskbar_detail::MarqueeConfig& cfg) {
        const auto step = state.advance(textW, areaW, dt, input.animations, cfg);
        animating = step.moved || animating;
        return step;
    };
    auto resetIfDisabled = [&](taskbar_detail::MarqueeState& state) {
        if (!input.animations && (state.offset() != 0.0f || state.dualCopy())) {
            state.reset();
            animating = true;
        }
    };
    auto finishOneShotStatus = [&]() {
        statusTextOneShot_ = false;
        statusTextOneShotStartMs_ = 0;
        statusTextOneShotRounds_ = 0;
        statusTextCycleCallbackPending_ = true;
    };
    auto oneShotMarquee = [&](taskbar_detail::MarqueeState& state, float textW, float areaW,
                              float loopGap) {
        if (!statusTextOneShot_) {
            advanceState(state, textW, areaW, makeInfoConfig(loopGap));
            return false;
        }
        if (statusTextOneShotStartMs_ == 0)
            statusTextOneShotStartMs_ = now;
        if (!input.animations || textW <= areaW || areaW <= 0.0f) {
            if (state.offset() != 0.0f || state.dualCopy()) {
                state.reset();
                animating = true;
            }
            if (now - statusTextOneShotStartMs_ >= kOneShotStatusTextHoldMs) {
                finishOneShotStatus();
                return true;
            }
            return false;
        }

        const auto step = advanceState(state, textW, areaW, makeOneShotConfig(loopGap));
        if (step.completedRounds > 0)
            statusTextOneShotRounds_ += step.completedRounds;
        if (statusTextOneShotRounds_ >= kOneShotStatusTextRounds) {
            finishOneShotStatus();
            return true;
        }
        return false;
    };

    if (input.vertical) {
        if (input.infoWidth > 0.0f) {
            const auto infoCfg = makeInfoConfig(kVerticalLyricGap);
            advanceState(titleMarquee_, input.titleWidth, input.infoWidth, infoCfg);
            advanceState(artistMarquee_, input.artistWidth, input.infoWidth, infoCfg);
        }
        const float lyricAreaH = input.area;
        if (lyricAreaH <= 0.0f) {
            scrollAnimating_ = animating;
            return;
        }
        const bool holdLyricScroll = input.hold;
        const bool lyricMarqueePlaying = input.playing;
        const bool idleMarquee = input.idle;
        const float verticalLyricExtent = input.verticalExtent;
        if (input.showControls) {
            scrollAnimating_ = animating;
            return;
        }
        // 行过渡期间（含 Pending 等待排版捕获旧行偏移，以及 Running 期间新行入场）
        // 冻结歌词与辅助歌词的滚动状态与模式标记，避免旧行偏移在退场前被清零跳回开头。
        if (holdLyricScroll && input.animations) {
            scrollAnimating_ = animating;
            return;
        }
        if (input.playing || !input.animations) {
            advanceState(secondaryMarquee_, input.verticalSecondaryExtent, lyricAreaH,
                         makeLyricConfig(kVerticalLyricGap, lyricLineDurationSec_));
        }
        if (input.karaoke && input.animations) {
            lyricUsingKaraoke_ = true;
            lyricMarquee_.reset();
            const float before = karaokeOffset_;
            if (verticalLyricExtent > lyricAreaH) {
                const float sungX = input.karaokeProgress;
                // 逐字高亮跟随时，只有内容超出底部后才向上回收文本，避免当前字被推出可视区。
                const float target = std::clamp(
                    lyricAreaH * 0.3f -
                        verticalLyricExtent *
                            (input.lyricWidth > 0.0f ? sungX / input.lyricWidth : 0.0f),
                    lyricAreaH - verticalLyricExtent, 0.0f);
                const float diff = target - karaokeOffset_;
                const float followDtMs = std::clamp(std::max(dt, 0.0f) * 1000.0f, 0.0f, 250.0f);
                const float alpha = 1.0f - std::exp(-followDtMs / kKaraokeScrollFollowMs);
                karaokeOffset_ =
                    std::fabs(diff) < 0.5f ? target : karaokeOffset_ + diff * alpha;
            } else {
                karaokeOffset_ = 0.0f;
            }
            if (karaokeOffset_ != before)
                animating = true;
        } else if (input.karaoke) {
            lyricUsingKaraoke_ = true;
            lyricMarquee_.reset();
            if (karaokeOffset_ != 0.0f) {
                karaokeOffset_ = 0.0f;
                animating = true;
            }
        } else {
            lyricUsingKaraoke_ = false;
            karaokeOffset_ = 0.0f;
            if (lyricMarqueePlaying || idleMarquee) {
                if (statusTextOneShot_ && idleMarquee) {
                    if (oneShotMarquee(lyricMarquee_, verticalLyricExtent, lyricAreaH,
                                       kVerticalLyricGap)) {
                        scrollAnimating_ = false;
                        return;
                    }
                } else {
                    const auto cfg =
                        idleMarquee ? makeInfoConfig(kVerticalLyricGap)
                                    : makeLyricConfig(kVerticalLyricGap, lyricLineDurationSec_);
                    advanceState(lyricMarquee_, verticalLyricExtent, lyricAreaH, cfg);
                }
            } else {
                resetIfDisabled(lyricMarquee_);
            }
        }
        scrollAnimating_ = animating;
        return;
    }

    if (!input.areaValid) {
        scrollAnimating_ = animating;
        return;
    }
    const float infoW = input.infoWidth;
    const float lyricAreaW = input.area;
    const bool holdLyricScroll = input.hold;
    // 普通横向歌词只在播放中推进；每日一言无播放状态也允许滚动。
    // 暂停歌词时保留状态与偏移，恢复播放后从原位置继续。
    const bool lyricMarqueePlaying = input.playing;
    const bool idleMarquee = input.idle;
    const float horizontalGap = kTextPadding * 2.0f;

    if (input.songInfoVisible) {
        const auto infoCfg = makeInfoConfig(horizontalGap);
        advanceState(titleMarquee_, input.titleWidth, infoW, infoCfg);
        advanceState(artistMarquee_, input.artistWidth, infoW, infoCfg);
    }
    // 空闲场景没有内嵌播放控件，悬浮时也应继续滚动每日一言。
    if (input.showInlineControls && !idleMarquee) {
        scrollAnimating_ = animating;
        return;
    }
    // 行过渡期间冻结歌词与辅助歌词的滚动状态，避免切行待排版帧因逐字判定暂时失效而把旧行偏移清零。
    if (holdLyricScroll && input.animations) {
        scrollAnimating_ = animating;
        return;
    }
    // 逐字歌词：滚动位置跟随逐字填充进度，把当前唱到的位置保持在区域 30% 处，
    // 行尾为止不再循环；非逐字歌词走平滑加减速单程浏览。
    if (input.karaoke && input.animations) {
        lyricUsingKaraoke_ = true;
        lyricMarquee_.reset();
        const float before = karaokeOffset_;
        if (input.lyricWidth > lyricAreaW) {
            // karaokeProgX_ 由 render 每帧更新；行刚切换时还没对应进度，从头开始
            const float sungX = input.karaokeProgress;
            const float target =
                std::clamp(sungX - lyricAreaW * 0.3f, 0.0f, input.lyricWidth - lyricAreaW);
            const float diff = target - karaokeOffset_;
            // 用时间常数而不是固定帧比例，保证 30/60/120Hz 下观感一致。
            const float followDtMs = std::clamp(std::max(dt, 0.0f) * 1000.0f, 0.0f, 250.0f);
            const float alpha = 1.0f - std::exp(-followDtMs / kKaraokeScrollFollowMs);
            karaokeOffset_ = std::fabs(diff) < 0.5f ? target : karaokeOffset_ + diff * alpha;
        } else {
            karaokeOffset_ = 0.0f;
        }
        if (karaokeOffset_ != before)
            animating = true;
    } else if (input.karaoke) {
        lyricUsingKaraoke_ = true;
        lyricMarquee_.reset();
        if (karaokeOffset_ != 0.0f) {
            karaokeOffset_ = 0.0f;
            animating = true;
        }
    } else {
        lyricUsingKaraoke_ = false;
        karaokeOffset_ = 0.0f;
        if (lyricMarqueePlaying || idleMarquee) {
            if (statusTextOneShot_ && idleMarquee) {
                if (oneShotMarquee(lyricMarquee_, input.lyricWidth, lyricAreaW, horizontalGap)) {
                    scrollAnimating_ = false;
                    return;
                }
            } else {
                const auto cfg =
                    idleMarquee ? makeInfoConfig(horizontalGap)
                                : makeLyricConfig(horizontalGap, lyricLineDurationSec_);
                advanceState(lyricMarquee_, input.lyricWidth, lyricAreaW, cfg);
            }
        } else {
            resetIfDisabled(lyricMarquee_);
        }
    }
    if (lyricMarqueePlaying) {
        advanceState(secondaryMarquee_, input.secondaryWidth, lyricAreaW,
                     makeLyricConfig(horizontalGap, lyricLineDurationSec_));
    } else {
        resetIfDisabled(secondaryMarquee_);
    }
    scrollAnimating_ = animating;
}

void TextScroll::setLineTiming(const std::vector<LyricLine>& lines, int line, float extent,
                               float gap) {
    (void)gap;
    lyricLineDurationSec_ = 0.0f;
    if (line >= 0 && static_cast<size_t>(line) + 1 < lines.size() && extent > 0.0f) {
        const int64_t duration = lines[line + 1].ms - lines[line].ms;
        if (duration > 0)
            lyricLineDurationSec_ = static_cast<float>(duration) / 1000.0f;
    }
}
