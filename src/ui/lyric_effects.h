#pragma once

#include <cstdint>

enum class LyricEffect {
    Stardust,
    FollowLight,
    Underline,
    Ripple,
    WordWave,
    RetiredEasterEggs, // 歌词彩蛋已移至 AI 辅助；保留位序以兼容已保存的 lyricEffects
    LongNoteGlow,
    Spotlight,
    PopIn,
    LiquidFill,
};
constexpr int kLyricEffectCount = 10;
constexpr uint32_t lyricEffectBit(LyricEffect effect) {
    return 1u << static_cast<unsigned>(effect);
}
constexpr uint32_t kLyricEffectsMask =
    ((1u << kLyricEffectCount) - 1u) & ~lyricEffectBit(LyricEffect::RetiredEasterEggs);
constexpr bool lyricEffectRetired(int effect) {
    return effect == static_cast<int>(LyricEffect::RetiredEasterEggs);
}

// 只有显式开启互斥效果时才修改另一项；临时显示限制不改变偏好。
constexpr uint32_t withLyricEffect(uint32_t effects, LyricEffect effect, bool enabled) {
    const auto bit = lyricEffectBit(effect);
    if (!enabled)
        return effects & ~bit;
    if (effect == LyricEffect::Stardust || effect == LyricEffect::PopIn)
        effects &= ~lyricEffectBit(LyricEffect::WordWave);
    else if (effect == LyricEffect::WordWave)
        effects &= ~(lyricEffectBit(LyricEffect::Stardust) | lyricEffectBit(LyricEffect::PopIn));
    return (effects | bit) & kLyricEffectsMask;
}
