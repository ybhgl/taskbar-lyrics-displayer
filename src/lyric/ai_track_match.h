#pragma once

#include "lyric/ai_secondary_types.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

// 常规匹配失败后，让 AI 从 SMTC 原始元数据中识别实际歌名与歌手。
struct AiTrackMatchRequest {
    AiServiceConfig service;
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    std::wstring albumArtist;
    std::wstring sourceApp; // SMTC SourceAppUserModelId，帮助判断浏览器标签等来源
    int64_t durationMs = 0;
    std::wstring cacheDir;
};

struct AiTrackMatchResult {
    bool ok = false;    // 请求或缓存读取成功（包括 AI 明确无法识别）
    bool found = false; // 得到与原始元数据不同、可用于检索的歌名
    bool fromCache = false;
    std::wstring title;
    std::wstring artist; // 可为空，表示歌手无法确定
    std::wstring error;
    long httpStatus = 0;
    int networkError = 0;
    int64_t elapsedMs = 0;
};

namespace ai_track_match {

// content 为模型回复正文；格式无法识别时返回 false。found 为 false 时 title/artist 为空。
bool parseResponse(const std::string& content, bool& found, std::wstring& title,
                   std::wstring& artist);

} // namespace ai_track_match

class AiRequestScheduler;

// 通过共享或内置调度器异步执行；结果在工作线程回调，调用方负责投递回拥有线程。
class AiTrackMatchProvider {
public:
    using ResultCallback = std::function<void(AiTrackMatchResult)>;

    explicit AiTrackMatchProvider(AiRequestScheduler* scheduler = nullptr);
    ~AiTrackMatchProvider();

    AiTrackMatchProvider(const AiTrackMatchProvider&) = delete;
    AiTrackMatchProvider& operator=(const AiTrackMatchProvider&) = delete;

    uint64_t requestAsync(AiTrackMatchRequest request, ResultCallback cb);
    void cancelRequest(uint64_t id);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
