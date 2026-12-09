#pragma once

#include "lyric/ai_secondary_types.h"

#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include <atomic>
#include <string>

// OpenAI 兼容接口的共享请求与回复解析；线程、退出标志和缓存由各调用方负责。
namespace ai_chat {

inline constexpr long kDefaultRequestTimeoutMs = 120000;

struct HttpResponse {
    CURLcode curlResult = CURLE_FAILED_INIT;
    long statusCode = 0;
    std::string body;
};

std::wstring trimmed(const std::wstring& value);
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
// 连接或 HTTP 状态失败时返回面向用户的说明，成功时返回空字符串。
std::wstring transportError(const HttpResponse& response);
// 失败时返回面向用户的说明；成功时返回空字符串并输出回复正文。
std::wstring responseContent(const HttpResponse& response, std::string& content);

} // namespace ai_chat
