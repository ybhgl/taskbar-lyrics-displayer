#pragma once

#include "lyric/ai_secondary_types.h"
#include "lyric/lyric_easter_egg_types.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// 由 AI 结合整首歌词语境判定哪些片段触发歌词彩蛋，本地关键词只作为候选提示。
struct AiEasterEggRequest {
    AiServiceConfig service;
    std::wstring title;
    std::wstring artist;
    std::vector<std::wstring> lines; // 原文，按歌词行号排列
    std::wstring cacheDir;
};

struct AiEasterEggResult {
    bool ok = false;
    bool fromCache = false;
    // 与请求行号一一对应；空表示该行不触发彩蛋。
    std::vector<std::vector<LyricEggCue>> cues;
    std::wstring error;
    long httpStatus = 0;
    int networkError = 0;
    int64_t elapsedMs = 0;
};

namespace ai_easter_eggs {

// 按内置关键词扫描一行原文，返回候选片段；仅用于提示 AI，不直接触发彩蛋。
std::vector<LyricEggCue> keywordCandidates(const std::wstring& text);
// content 为模型回复正文；片段必须逐字出现在对应行中，类别和城市必须可绘制，
// 不合格的条目逐条丢弃。回复结构可识别时返回 true（允许没有任何彩蛋）。
bool parseResponse(const std::string& content, const std::vector<std::wstring>& lines,
                   std::vector<std::vector<LyricEggCue>>& out);

} // namespace ai_easter_eggs

// 每个请求独立线程执行；结果在工作线程回调，调用方负责投递回拥有线程。
class AiEasterEggProvider {
public:
    using ResultCallback = std::function<void(AiEasterEggResult)>;

    AiEasterEggProvider();
    ~AiEasterEggProvider();

    AiEasterEggProvider(const AiEasterEggProvider&) = delete;
    AiEasterEggProvider& operator=(const AiEasterEggProvider&) = delete;

    uint64_t requestAsync(AiEasterEggRequest request, ResultCallback cb);
    void cancelRequest(uint64_t id);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
