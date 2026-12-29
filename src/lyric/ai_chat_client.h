#pragma once

#include "lyric/ai_secondary_types.h"

#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>

// OpenAI 兼容接口的共享请求、回复解析与缓存文件命名；线程、退出标志和缓存内容由各调用方负责。
namespace ai_chat {

inline constexpr long kDefaultRequestTimeoutMs = 120000;

struct HttpResponse {
    CURLcode curlResult = CURLE_FAILED_INIT;
    long statusCode = 0;
    // HTTP 响应头 Retry-After 解析出的退避毫秒数（仅处理数字秒数，未提供时为 0）。
    int64_t retryAfterMs = 0;
    std::string body;
};

std::wstring trimmed(const std::wstring& value);
std::string normalizeServiceKey(const std::wstring& baseUrl);
std::string chatCompletionsUrl(const std::wstring& baseUrl);
std::string modelsUrl(const std::wstring& baseUrl);

// body 为空时发送 GET，否则以 JSON 发送 POST；shutdown 或 cancel 置位时中断传输。
HttpResponse performRequest(const AiServiceConfig& service, const std::string& url,
                            const nlohmann::json* body, std::atomic<bool>& shutdown,
                            long timeoutMs = kDefaultRequestTimeoutMs,
                            const std::atomic<bool>* cancel = nullptr);
HttpResponse postChatCompletion(const AiServiceConfig& service, const nlohmann::json& body,
                                std::atomic<bool>& shutdown,
                                long timeoutMs = kDefaultRequestTimeoutMs,
                                const std::atomic<bool>* cancel = nullptr);
// 将内容原子写入目标文件（先写同目录临时文件再替换，避免并发写坏缓存）。
bool writeFileAtomic(const std::wstring& path, const std::string& data);

// 缓存文件名使用 FNV-1a 64 位哈希；改动计算方式会使已有缓存全部失效。
inline constexpr uint64_t kCacheHashSeed = 14695981039346656037ull;
// 按 UTF-16 码元累加一个字段，并追加换行作为字段分隔。
uint64_t hashCacheField(uint64_t hash, const std::wstring& text);
// 返回 cacheDir\<16 位十六进制哈希><suffix>.json；cacheDir 为空时返回空字符串。
std::wstring cacheFilePath(const std::wstring& cacheDir, uint64_t hash,
                           std::wstring_view suffix = {});

// 连接或 HTTP 状态失败时返回面向用户的说明，成功时返回空字符串。
std::wstring transportError(const HttpResponse& response);
// 失败时返回面向用户的说明；成功时返回空字符串并输出回复正文。
std::wstring responseContent(const HttpResponse& response, std::string& content);

} // namespace ai_chat
