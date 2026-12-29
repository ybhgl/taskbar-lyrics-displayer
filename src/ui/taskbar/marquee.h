#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace taskbar_detail {

// 5-stop smoothstep S 曲线不透明度停靠点：{位置, Alpha}。
// 起止一阶导数均为 0，消除线性渐隐边界处的明暗折痕。
struct EdgeFadeStop {
    float position;
    float alpha;
};

inline constexpr std::array<EdgeFadeStop, 5> kEdgeFadeStopsStart = {{
    {0.00f, 0.00f},
    {0.25f, 0.16f},
    {0.50f, 0.50f},
    {0.75f, 0.84f},
    {1.00f, 1.00f},
}};

inline constexpr std::array<EdgeFadeStop, 5> kEdgeFadeStopsEnd = {{
    {0.00f, 1.00f},
    {0.25f, 0.84f},
    {0.50f, 0.50f},
    {0.75f, 0.16f},
    {1.00f, 0.00f},
}};

enum class MarqueeMode {
    // 静态/准静态信息：常规溢出采用往返折返，宽于容器 loopRatioThreshold 倍时
    // 自动切换为带起止停顿的单向循环。
    Auto,
    // 非逐字超宽歌词：单程浏览贴合行时长并在句尾停顿，超长停留后单向回卷，不倒读。
    LyricLine,
    // 一次性状态文案：带起止停顿的单向循环并统计完整圈数。
    OneShotLoop,
};

struct MarqueeConfig {
    float speed = 20.0f;
    float returnSpeedScale = 1.35f;
    float holdStartSec = 1.4f;
    float holdEndSec = 1.1f;
    float rampSec = 0.5f;
    float loopGap = 16.0f;
    float loopRatioThreshold = 2.5f;
    float lineDurationSec = 0.0f;
    MarqueeMode mode = MarqueeMode::Auto;
};

struct MarqueeStepResult {
    bool moved = false;  // 本帧需要重绘（正在运动中，或刚落位/刚归零）
    bool moving = false; // 当前处于加速/巡航/减速阶段（需保持流畅帧率）
    bool active = false; // 文本超宽且启用动画（含停顿期，定时器不可彻底停止）
    int completedRounds = 0;
};

struct MarqueeEdgeFade {
    float startBand = 0.0f; // 起点侧（横排左缘 / 竖排滚出侧）可视区内羽化宽度
    float endBand = 0.0f;   // 终点侧（横排右缘 / 竖排滚入侧）可视区内羽化宽度
    float endExtend = 0.0f; // 终点侧向可视区外借用的留白羽化宽度
};

// 按当前左右（或上下）实际溢出量计算动态边缘羽化带宽。
// 停在起点时起缘归零以保证首字锐利；单份模式到达终点时终缘归零以保证末字清晰；
// 双份循环模式下第一份完全滚出起缘后起缘平滑归零，使第二份首字无闪烁归位。
inline MarqueeEdgeFade computeMarqueeEdgeFade(float contentExtent, float areaExtent,
                                              float offset, bool dualCopy, float maxStartFade,
                                              float maxEndFade, float maxEndExtend = 0.0f) {
    MarqueeEdgeFade fade;
    if (contentExtent <= areaExtent || areaExtent <= 0.0f)
        return fade;
    const float maxBand = areaExtent * 0.24f;
    const float startCap = std::min(std::max(maxStartFade, 0.0f), maxBand);
    const float endCap = std::min(std::max(maxEndFade, 0.0f), maxBand);
    const float clampedOffset = std::max(0.0f, offset);
    const float overflow = contentExtent - areaExtent;

    if (dualCopy) {
        const float startActive =
            std::min(clampedOffset, std::max(0.0f, contentExtent - clampedOffset));
        if (startActive > 0.25f)
            fade.startBand = std::min(startActive, startCap);
        if (maxEndExtend > 0.0f)
            fade.endExtend = maxEndExtend;
        else
            fade.endBand = endCap;
        return fade;
    }

    if (clampedOffset > 0.25f)
        fade.startBand = std::min(clampedOffset, startCap);
    const float endOverflow = std::max(0.0f, overflow - clampedOffset);
    if (endOverflow > 0.25f) {
        if (maxEndExtend > 0.0f)
            fade.endExtend = std::min(endOverflow, maxEndExtend);
        else
            fade.endBand = std::min(endOverflow, endCap);
    }
    return fade;
}

class MarqueeState {
public:
    void reset() {
        phase_ = Phase::HoldStart;
        phaseElapsed_ = 0.0f;
        offset_ = 0.0f;
        segmentStart_ = 0.0f;
        looping_ = false;
        dualCopy_ = false;
        moving_ = false;
    }

    float offset() const { return offset_; }
    bool dualCopy() const { return dualCopy_; }
    bool moving() const { return moving_; }
    bool resting() const { return !moving_; }

    MarqueeStepResult advance(float textWidth, float areaWidth, float elapsedSeconds, bool enabled,
                              const MarqueeConfig& config) {
        MarqueeStepResult result;
        if (!enabled || textWidth <= areaWidth || areaWidth <= 0.0f) {
            const bool changed = offset_ != 0.0f || dualCopy_;
            reset();
            result.moved = changed;
            return result;
        }

        const float prevOffset = offset_;
        const bool prevDualCopy = dualCopy_;
        const float dt = std::clamp(elapsedSeconds, 0.0f, 0.25f);
        const float overflow = textWidth - areaWidth;
        const float loopGap = std::max(0.0f, config.loopGap);
        const float loopWidth = textWidth + loopGap;
        const float rampSec = std::max(0.05f, config.rampSec);
        const float holdStartSec = std::max(0.0f, config.holdStartSec);
        const float holdEndSec = std::max(0.0f, config.holdEndSec);
        float forwardSpeed = std::max(1.0f, config.speed);
        if (config.mode == MarqueeMode::LyricLine && config.lineDurationSec > 0.0f) {
            const float availSec =
                std::max(0.6f, config.lineDurationSec - holdStartSec - 0.35f);
            const float denom = std::max(0.25f, availSec - rampSec);
            const float requiredSpeed = overflow / denom;
            forwardSpeed = std::clamp(std::max(forwardSpeed, requiredSpeed), forwardSpeed, 240.0f);
        }

        phaseElapsed_ += dt;

        // 停顿阶段到期时把溢出时间结转到运动阶段，低频巡检唤醒也不会丢首帧顺滑度。
        if (phase_ == Phase::HoldStart) {
            offset_ = 0.0f;
            dualCopy_ = false;
            if (phaseElapsed_ >= holdStartSec) {
                const float carry = phaseElapsed_ - holdStartSec;
                looping_ = config.mode == MarqueeMode::OneShotLoop ||
                           (config.mode == MarqueeMode::Auto &&
                            textWidth > areaWidth * config.loopRatioThreshold);
                phase_ = Phase::Forward;
                phaseElapsed_ = carry;
            }
        }

        if (phase_ == Phase::Forward) {
            const float distance = looping_ ? loopWidth : overflow;
            dualCopy_ = looping_;
            float duration = 0.0f;
            const float pos =
                evalTrapezoidProfile(distance, forwardSpeed, rampSec, phaseElapsed_, duration);
            if (phaseElapsed_ >= duration) {
                if (looping_) {
                    offset_ = 0.0f;
                    dualCopy_ = false;
                    phase_ = Phase::HoldStart;
                    phaseElapsed_ = 0.0f;
                    if (config.mode == MarqueeMode::OneShotLoop)
                        result.completedRounds = 1;
                } else {
                    offset_ = overflow;
                    dualCopy_ = false;
                    phase_ = Phase::HoldEnd;
                    phaseElapsed_ = 0.0f;
                }
            } else {
                offset_ = pos;
            }
        } else if (phase_ == Phase::HoldEnd) {
            offset_ = overflow;
            dualCopy_ = false;
            if (phaseElapsed_ >= holdEndSec) {
                const float carry = phaseElapsed_ - holdEndSec;
                segmentStart_ = overflow;
                phase_ = config.mode == MarqueeMode::LyricLine ? Phase::WrapToStart
                                                               : Phase::Return;
                phaseElapsed_ = carry;
            }
        }

        if (phase_ == Phase::Return) {
            dualCopy_ = false;
            const float startDist = std::min(segmentStart_, overflow);
            if (startDist <= 0.0f) {
                offset_ = 0.0f;
                phase_ = Phase::HoldStart;
                phaseElapsed_ = 0.0f;
            } else {
                const float returnSpeed =
                    std::max(1.0f, forwardSpeed * std::max(0.5f, config.returnSpeedScale));
                const float returnRamp = std::max(0.05f, rampSec * 0.9f);
                float duration = 0.0f;
                const float pos = evalTrapezoidProfile(startDist, returnSpeed, returnRamp,
                                                       phaseElapsed_, duration);
                if (phaseElapsed_ >= duration) {
                    offset_ = 0.0f;
                    phase_ = Phase::HoldStart;
                    phaseElapsed_ = 0.0f;
                } else {
                    offset_ = std::max(0.0f, startDist - pos);
                }
            }
        } else if (phase_ == Phase::WrapToStart) {
            dualCopy_ = true;
            const float startOffset = std::clamp(segmentStart_, 0.0f, loopWidth);
            const float wrapDist = std::max(0.0f, loopWidth - startOffset);
            if (wrapDist <= 0.0f) {
                offset_ = 0.0f;
                dualCopy_ = false;
                phase_ = Phase::HoldStart;
                phaseElapsed_ = 0.0f;
            } else {
                float duration = 0.0f;
                const float pos =
                    evalTrapezoidProfile(wrapDist, forwardSpeed, rampSec, phaseElapsed_, duration);
                if (phaseElapsed_ >= duration) {
                    offset_ = 0.0f;
                    dualCopy_ = false;
                    phase_ = Phase::HoldStart;
                    phaseElapsed_ = 0.0f;
                } else {
                    offset_ = startOffset + pos;
                }
            }
        }

        moving_ = phase_ == Phase::Forward || phase_ == Phase::Return ||
                  phase_ == Phase::WrapToStart;
        result.active = true;
        result.moving = moving_;
        result.moved = moving_ || std::fabs(offset_ - prevOffset) > 1e-4f ||
                       dualCopy_ != prevDualCopy;
        return result;
    }

private:
    enum class Phase { HoldStart, Forward, HoldEnd, Return, WrapToStart };

    static float quinticIntegral(float u) {
        u = std::clamp(u, 0.0f, 1.0f);
        const float u2 = u * u;
        return u2 * u2 * (2.5f - 3.0f * u + u2);
    }

    // 平滑梯形速度剖面：固定时长的五次多项式 S 曲线加减速 + 恒定巡航段；
    // 微溢出距离不足两倍加减速位移时退化为对称低峰值 S 曲线，保持加速度柔和。
    static float evalTrapezoidProfile(float distance, float cruiseSpeed, float rampSec,
                                      float elapsed, float& outDuration) {
        if (distance <= 0.0f) {
            outDuration = 0.0f;
            return 0.0f;
        }
        const float rampDist = 0.5f * cruiseSpeed * rampSec;
        if (distance >= 2.0f * rampDist) {
            const float cruiseSec = (distance - 2.0f * rampDist) / cruiseSpeed;
            outDuration = 2.0f * rampSec + cruiseSec;
            if (elapsed <= 0.0f)
                return 0.0f;
            if (elapsed >= outDuration)
                return distance;
            if (elapsed < rampSec)
                return cruiseSpeed * rampSec * quinticIntegral(elapsed / rampSec);
            if (elapsed < rampSec + cruiseSec)
                return rampDist + cruiseSpeed * (elapsed - rampSec);
            const float u = (elapsed - rampSec - cruiseSec) / rampSec;
            return rampDist + (distance - 2.0f * rampDist) +
                   cruiseSpeed * rampSec * (u - quinticIntegral(u));
        }

        const float ratio = distance / (2.0f * rampDist);
        const float halfSec = std::max(0.28f, rampSec * std::sqrt(ratio));
        const float peakSpeed = distance / halfSec;
        outDuration = 2.0f * halfSec;
        if (elapsed <= 0.0f)
            return 0.0f;
        if (elapsed >= outDuration)
            return distance;
        if (elapsed < halfSec)
            return peakSpeed * halfSec * quinticIntegral(elapsed / halfSec);
        const float u = (elapsed - halfSec) / halfSec;
        return 0.5f * distance + peakSpeed * halfSec * (u - quinticIntegral(u));
    }

    Phase phase_ = Phase::HoldStart;
    float phaseElapsed_ = 0.0f;
    float offset_ = 0.0f;
    float segmentStart_ = 0.0f;
    bool looping_ = false;
    bool dualCopy_ = false;
    bool moving_ = false;
};

} // namespace taskbar_detail
