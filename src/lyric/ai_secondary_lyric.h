#pragma once

#include "lyric/ai_request_scheduler.h"
#include "lyric/ai_secondary_types.h"
#include "lyric/lyric_types.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct AiSecondaryRequest {
    AiServiceConfig service;
    AiSecondaryKind kind = AiSecondaryKind::Translation;
    AiTranslationStyle style = AiTranslationStyle::Standard;
    std::wstring title;
    std::wstring artist;
    std::vector<std::wstring> lines; // 原文，按歌词行号排列
    std::wstring cacheDir;
};

// lines 与请求行号一一对应；空字符串表示该行无需补全。
struct AiSecondaryResult {
    bool ok = false;
    bool fromCache = false;
    std::vector<std::wstring> lines;
    std::wstring error;
    long httpStatus = 0;
    int networkError = 0;
    int64_t elapsedMs = 0;
};

struct AiConnectionResult {
    bool ok = false;
    std::wstring message;
};

struct AiModelInfo {
    std::wstring id;    // 请求时使用的模型标识
    std::wstring name;  // 接口提供的显示名（display_name / name），缺失时为空
    std::wstring group; // 服务商分组：id 中 “/” 前缀，否则取 owned_by
};

struct AiModelListResult {
    bool ok = false;
    std::vector<AiModelInfo> models; // 保留接口返回顺序，按 id 去重
    std::wstring error;
};

namespace ai_secondary {

// 按歌词正文（不含歌名、歌手、署名等信息行）的主要语言判断是否值得请求：
// 翻译（固定输出简体中文）只针对以外文为主的歌词，罗马音只针对以日语或韩语为主的歌词。
bool eligible(const std::vector<LyricLine>& lines, AiSecondaryKind kind);
uint64_t contentHash(const std::vector<LyricLine>& lines);
uint64_t contentHash(const std::vector<std::wstring>& lines);
// 解析 GET /models 的返回体（OpenAI 格式 data[].id）。
bool parseModelList(const std::string& body, std::vector<AiModelInfo>& out);
// content 为模型回复正文；requested 中的每个行号都必须出现，否则整首作废。
bool parseLineResponse(const std::string& content, size_t lineCount,
                       const std::vector<size_t>& requested, std::vector<std::wstring>& out);
bool loadApiKey(std::wstring& apiKey);
// 空值表示删除已保存的 API Key。
bool saveApiKey(const std::wstring& apiKey);

} // namespace ai_secondary

// 通过共享或内置调度器异步执行；结果在工作线程回调，调用方负责投递回拥有线程。
class AiSecondaryLyricProvider {
public:
    using ResultCallback = std::function<void(AiSecondaryResult)>;
    using ConnectionCallback = std::function<void(AiConnectionResult)>;
    using ModelListCallback = std::function<void(AiModelListResult)>;

    explicit AiSecondaryLyricProvider(AiRequestScheduler* scheduler = nullptr);
    ~AiSecondaryLyricProvider();

    AiSecondaryLyricProvider(const AiSecondaryLyricProvider&) = delete;
    AiSecondaryLyricProvider& operator=(const AiSecondaryLyricProvider&) = delete;

    uint64_t requestAsync(AiSecondaryRequest request, ResultCallback cb,
                          AiRequestPriority priority = AiRequestPriority::Normal);
    void cancelRequest(uint64_t id);
    void testConnectionAsync(AiServiceConfig service, ConnectionCallback cb);
    void listModelsAsync(AiServiceConfig service, ModelListCallback cb);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
