#include "lyric/ai_chat_client.h"

#include "lyric/lyric_http.h"
#include "util/cache_cleanup.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <string_view>

namespace {

using json = nlohmann::json;

constexpr char kUserAgent[] = "QQMusicLyric-AiSecondary";
constexpr long kConnectTimeoutMs = 10000;
constexpr int64_t kMaxRetryAfterMs = 60000;

size_t curlWrite(char* data, size_t size, size_t count, void* userdata) {
    auto* output = static_cast<std::string*>(userdata);
    const size_t total = size * count;
    output->append(data, total);
    return total;
}

size_t curlHeader(char* data, size_t size, size_t count, void* userdata) {
    const size_t total = size * count;
    auto* retryAfterMs = static_cast<int64_t*>(userdata);
    if (!retryAfterMs || total == 0)
        return total;
    const std::string_view line(data, total);
    constexpr std::string_view prefix = "retry-after:";
    if (line.size() < prefix.size())
        return total;
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(line[i])) != prefix[i])
            return total;
    }
    size_t pos = prefix.size();
    while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t'))
        ++pos;
    if (pos >= line.size() || !std::isdigit(static_cast<unsigned char>(line[pos])))
        return total;
    char* end = nullptr;
    const std::string value(line.substr(pos));
    const double seconds = std::strtod(value.c_str(), &end);
    if (end != value.c_str() && seconds > 0.0) {
        const double ms = std::min(seconds * 1000.0, static_cast<double>(kMaxRetryAfterMs));
        *retryAfterMs = static_cast<int64_t>(ms);
    }
    return total;
}

struct AbortFlags {
    const std::atomic<bool>* shutdown = nullptr;
    const std::atomic<bool>* cancel = nullptr;
};

int curlAbort(void* userdata, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    const auto* flags = static_cast<const AbortFlags*>(userdata);
    if (!flags)
        return 0;
    const bool stopped =
        (flags->shutdown && flags->shutdown->load()) || (flags->cancel && flags->cancel->load());
    return stopped ? 1 : 0;
}

std::string apiBaseUrl(const std::wstring& baseUrl) {
    std::string url = lyric_detail::toUtf8(ai_chat::trimmed(baseUrl));
    while (!url.empty() && url.back() == '/')
        url.pop_back();
    constexpr std::string_view suffix = "/chat/completions";
    if (url.ends_with(suffix))
        url.resize(url.size() - suffix.size());
    return url;
}

std::wstring serverMessage(const std::string& body) {
    const json value = json::parse(body, nullptr, false);
    if (value.is_discarded() || !value.is_object() || !value.contains("error"))
        return {};
    const json& error = value["error"];
    std::string message;
    if (error.is_object() && error.contains("message") && error["message"].is_string())
        message = error["message"].get<std::string>();
    else if (error.is_string())
        message = error.get<std::string>();
    std::wstring text = lyric_detail::toWide(message);
    if (text.size() > 120)
        text = text.substr(0, 120) + L"…";
    return text;
}

} // namespace

namespace ai_chat {

std::wstring trimmed(const std::wstring& value) {
    const size_t begin = value.find_first_not_of(L" \t\r\n\u3000");
    if (begin == std::wstring::npos)
        return {};
    const size_t end = value.find_last_not_of(L" \t\r\n\u3000");
    return value.substr(begin, end - begin + 1);
}

std::string normalizeServiceKey(const std::wstring& baseUrl) {
    std::string key = apiBaseUrl(baseUrl);
    std::transform(key.begin(), key.end(), key.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return key;
}

std::string chatCompletionsUrl(const std::wstring& baseUrl) {
    return apiBaseUrl(baseUrl) + "/chat/completions";
}

std::string modelsUrl(const std::wstring& baseUrl) {
    return apiBaseUrl(baseUrl) + "/models";
}

HttpResponse performRequest(const AiServiceConfig& service, const std::string& url,
                            const json* body, std::atomic<bool>& shutdown, long timeoutMs,
                            const std::atomic<bool>* cancel) {
    HttpResponse response;
    if (shutdown.load() || (cancel && cancel->load()))
        return response;
    CURL* curl = curl_easy_init();
    if (!curl)
        return response;
    AbortFlags abortFlags{&shutdown, cancel};
    const std::string payload =
        body ? body->dump(-1, ' ', false, json::error_handler_t::replace) : std::string();
    const std::string authorization = "Authorization: Bearer " + lyric_detail::toUtf8(service.apiKey);
    curl_slist* headers = nullptr;
    if (body)
        headers = curl_slist_append(headers, "Content-Type: application/json");
    headers = curl_slist_append(headers, "Accept: application/json");
    headers = curl_slist_append(headers, authorization.c_str());
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    if (body) {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload.c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE,
                         static_cast<curl_off_t>(payload.size()));
    }
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curlWrite);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response.body);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, curlHeader);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &response.retryAfterMs);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, kUserAgent);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, kConnectTimeoutMs);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, timeoutMs);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, curlAbort);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &abortFlags);
    response.curlResult = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response.statusCode);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    return response;
}

HttpResponse postChatCompletion(const AiServiceConfig& service, const json& body,
                                std::atomic<bool>& shutdown, long timeoutMs,
                                const std::atomic<bool>* cancel) {
    return performRequest(service, chatCompletionsUrl(service.baseUrl), &body, shutdown,
                          timeoutMs, cancel);
}

bool writeFileAtomic(const std::wstring& path, const std::string& data) {
    return cache_cleanup::writeFileAtomic(path, data);
}

uint64_t hashCacheField(uint64_t hash, const std::wstring& text) {
    for (const wchar_t c : text) {
        hash ^= static_cast<uint16_t>(c);
        hash *= 1099511628211ull;
    }
    hash ^= 0x0A;
    hash *= 1099511628211ull;
    return hash;
}

std::wstring cacheFilePath(const std::wstring& cacheDir, uint64_t hash, std::wstring_view suffix) {
    if (cacheDir.empty())
        return {};
    wchar_t hex[17] = {};
    swprintf_s(hex, L"%016llx", static_cast<unsigned long long>(hash));
    std::wstring path = cacheDir + L"\\" + hex;
    path += suffix;
    path += L".json";
    return path;
}

std::wstring transportError(const HttpResponse& response) {
    if (response.curlResult != CURLE_OK)
        return L"无法连接 AI 服务";
    if (response.statusCode < 200 || response.statusCode >= 300) {
        std::wstring reason;
        switch (response.statusCode) {
        case 401:
        case 403:
            reason = L"API Key 无效或没有权限";
            break;
        case 404:
            reason = L"接口地址或模型不存在";
            break;
        case 429:
            reason = L"请求过于频繁或额度不足";
            break;
        default:
            reason = L"AI 服务返回 HTTP " + std::to_wstring(response.statusCode);
            break;
        }
        const std::wstring detail = serverMessage(response.body);
        return detail.empty() ? reason : reason + L"：" + detail;
    }
    return {};
}

std::wstring responseContent(const HttpResponse& response, std::string& content) {
    if (std::wstring error = transportError(response); !error.empty())
        return error;
    const json value = json::parse(response.body, nullptr, false);
    if (value.is_discarded() || !value.is_object() || !value.contains("choices") ||
        !value["choices"].is_array() || value["choices"].empty())
        return L"AI 服务返回内容无法识别";
    const json& choice = value["choices"][0];
    if (!choice.is_object() || !choice.contains("message") || !choice["message"].is_object())
        return L"AI 服务返回内容无法识别";
    const json& message = choice["message"];
    if (!message.contains("content") || !message["content"].is_string())
        return L"AI 服务没有返回内容";
    content = message["content"].get<std::string>();
    return {};
}

} // namespace ai_chat
