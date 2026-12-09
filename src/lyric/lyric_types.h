#pragma once
#include "lyric/lyric_easter_egg_types.h"
#include <cstdint>
#include <string>
#include <vector>

// 逐字时间轴；text 为对应时间段的文本，英文常为整词。
struct LyricChar {
    int64_t startMs = 0;
    int64_t endMs = 0;
    std::wstring text;
};

struct LyricLine {
    int64_t ms = 0;
    std::wstring text;
    std::vector<LyricChar> chars; // 非空表示有逐字时间轴；text 为 chars 拼接
    std::wstring translation;     // 与本行时间轴对齐的翻译（可空）
    std::wstring romanization;    // 与本行时间轴对齐的罗马音（可空）
    bool translationAi = false;   // translation 由 AI 补全生成
    bool romanizationAi = false;  // romanization 由 AI 补全生成
    // AI 估算的发音词元音节数，与 lyric_timing::vocalTokens(text) 一一对应；空表示按本地规则估算。
    std::vector<uint8_t> syllableCounts;
    // AI 判定的歌词彩蛋，按 offset 升序；空表示本行不触发彩蛋。
    std::vector<LyricEggCue> easterEggs;
};
