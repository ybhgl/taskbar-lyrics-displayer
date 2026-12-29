#pragma once

#include <array>
#include <cstdlib>
#include <string>

// 设置页「存储」分节列出的缓存与数据类别（顺序即列表展示顺序）。
enum class CacheCategory {
    OnlineLyrics,
    AlbumCovers,
    AiSecondary,
    AiEasterEggs,
    AiPetChoreography,
    AiPetRemarks,
    AiSyllableTiming,
    AiTrackMatch,
    RuntimeLogs,
    IdleData,
    ManualLyrics,
};

inline constexpr int kCacheCategoryCount = 11;

// 媒体缓存（在线歌词 + 专辑封面）与 AI 缓存的大类上限预设档位（单位 MB，0 表示不限制）。
inline constexpr std::array<int, 5> kMediaCacheLimitPresetsMb{50, 100, 200, 500, 0};
inline constexpr std::array<int, 5> kAiCacheLimitPresetsMb{20, 50, 100, 200, 0};

inline int cacheLimitPresetIndex(const std::array<int, 5>& presets, int limitMb) {
    if (limitMb <= 0)
        return static_cast<int>(presets.size()) - 1;
    int bestIndex = 0;
    int bestDiff = std::abs(presets[0] - limitMb);
    for (size_t i = 1; i + 1 < presets.size(); ++i) {
        const int diff = std::abs(presets[i] - limitMb);
        if (diff < bestDiff) {
            bestDiff = diff;
            bestIndex = static_cast<int>(i);
        }
    }
    return bestIndex;
}

inline int mediaCacheLimitOptionIndex(int limitMb) {
    return cacheLimitPresetIndex(kMediaCacheLimitPresetsMb, limitMb);
}

inline int aiCacheLimitOptionIndex(int limitMb) {
    return cacheLimitPresetIndex(kAiCacheLimitPresetsMb, limitMb);
}

// 设置页分类缓存列表中一项的只读快照，由 App 按磁盘统计与清理状态填充。
struct SettingsCacheItem {
    CacheCategory category = CacheCategory::OnlineLyrics;
    std::wstring name;
    std::wstring detail;       // 占用统计、配额说明或状态文案
    bool hasData = false;      // 当前有可清理内容
    bool loading = false;      // 正在统计占用
    bool busy = false;         // 正在清理
    bool protectedAsset = false; // 手动歌词等受保护资产：不参与自动淘汰与一键清理
};

namespace settings_ui {

inline bool cacheItemActionEnabled(const SettingsCacheItem& item) {
    return !item.loading && !item.busy && item.hasData;
}

} // namespace settings_ui
