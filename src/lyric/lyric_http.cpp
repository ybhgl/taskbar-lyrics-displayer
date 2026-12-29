#include "lyric/lyric_http.h"

#include "logging/runtime_logger.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <utility>

namespace lyric_detail {
namespace {

constexpr char kDefaultUserAgent[] =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
    "Chrome/126.0.0.0 Safari/537.36";
constexpr size_t kMaxLyricResponseBytes = 8 * 1024 * 1024;

std::atomic<bool> g_shutdown{false};
thread_local std::shared_ptr<DiagnosticsCollector> g_requestDiagnostics;

struct HttpAbortContext {
    const LyricRequest* request = nullptr;
    const std::atomic<bool>* cancel = nullptr;

    bool aborted() const {
        return g_shutdown.load() || (request && request->cancelled()) ||
               (cancel && cancel->load());
    }
};

int curlContextXferAbort(void* context, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    return static_cast<const HttpAbortContext*>(context)->aborted() ? 1 : 0;
}

size_t curlWrite(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* out = static_cast<std::string*>(userdata);
    if (size == 0 || out->size() > kMaxLyricResponseBytes ||
        nmemb > (kMaxLyricResponseBytes - out->size()) / size)
        return 0;
    const size_t bytes = size * nmemb;
    out->append(ptr, bytes);
    return bytes;
}

} // namespace

void setLyricShutdown(bool shutdown) {
    g_shutdown.store(shutdown);
}

bool isLyricShuttingDown() {
    return g_shutdown.load();
}

std::shared_ptr<DiagnosticsCollector> currentDiagnosticsCollector() {
    return g_requestDiagnostics;
}

ScopedDiagnosticsCollector::ScopedDiagnosticsCollector(
    std::shared_ptr<DiagnosticsCollector> collector)
    : previous_(std::move(g_requestDiagnostics)) {
    g_requestDiagnostics = std::move(collector);
}

ScopedDiagnosticsCollector::~ScopedDiagnosticsCollector() {
    g_requestDiagnostics = std::move(previous_);
}

RequestDiagnosticsScope::RequestDiagnosticsScope(LyricProvider::ReadyCallback& callback)
    : collector_(std::make_shared<DiagnosticsCollector>()),
      previous_(std::move(g_requestDiagnostics)) {
    callback = [callback = std::move(callback), started = std::chrono::steady_clock::now(),
                collector = collector_](LyricResult result) mutable {
        result.elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started).count();
        result.diagnostics = collector->snapshot();
        if (callback)
            callback(std::move(result));
    };
    g_requestDiagnostics = collector_;
}

RequestDiagnosticsScope::~RequestDiagnosticsScope() {
    g_requestDiagnostics = std::move(previous_);
}

std::string jsonString(const nlohmann::json& value) {
    if (value.is_string())
        return value.get<std::string>();
    if (value.is_number_integer())
        return std::to_string(value.get<int64_t>());
    if (value.is_number_unsigned())
        return std::to_string(value.get<uint64_t>());
    return {};
}

std::string trimAscii(std::string text) {
    const size_t first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos)
        return {};
    const size_t last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

void replaceAllAscii(std::string& text, const char* from, const char* to) {
    const size_t fromLen = std::strlen(from);
    const size_t toLen = std::strlen(to);
    size_t pos = 0;
    while ((pos = text.find(from, pos)) != std::string::npos) {
        text.replace(pos, fromLen, to, toLen);
        pos += toLen;
    }
}

const wchar_t* sourceLabelFromUrl(const std::string& url) {
    if (url.starts_with("https://lrclib.net/"))
        return L"LRCLIB";
    if (url.find("music.163.com/") != std::string::npos)
        return L"网易云音乐";
    if (url.find("kugou.com/") != std::string::npos)
        return L"酷狗音乐";
    if (url.find("qishui.com/") != std::string::npos ||
        url.find("douyin.com/") != std::string::npos)
        return L"汽水音乐";
    return L"QQ 音乐";
}

void sleepAbortable(int totalMs, const HttpAbortContext& abortCtx) {
    int remaining = totalMs;
    while (remaining > 0 && !abortCtx.aborted()) {
        const int slice = std::min(remaining, 25);
        std::this_thread::sleep_for(std::chrono::milliseconds(slice));
        remaining -= slice;
    }
}

struct CurlSlistGuard {
    curl_slist* list = nullptr;
    ~CurlSlistGuard() {
        if (list)
            curl_slist_free_all(list);
    }
};

bool httpPerform(CURL* curl, const std::string& url, const char* referer,
                 const std::string* postBody, const char* contentType, const char* origin,
                 std::string& out, const LyricRequest* request, const wchar_t* sodaOperation,
                 const char* userAgent, const std::atomic<bool>* cancel, long timeoutMs) {
    const HttpAbortContext abortCtx{request, cancel};
    if (!curl || abortCtx.aborted())
        return false;
    curl_easy_reset(curl);
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curlWrite);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &out);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, userAgent ? userAgent : kDefaultUserAgent);
    curl_easy_setopt(curl, CURLOPT_REFERER, referer);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    const long effectiveTimeoutMs = timeoutMs > 0 ? timeoutMs : 10000L;
    const long connectTimeoutMs = effectiveTimeoutMs < 5000L ? effectiveTimeoutMs : 5000L;
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, connectTimeoutMs);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, effectiveTimeoutMs);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L); // 进度回调用于退出或取消时立即中断
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, curlContextXferAbort);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &abortCtx);

    CurlSlistGuard headers;
    if (postBody) {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, postBody->data());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE,
                         static_cast<curl_off_t>(postBody->size()));
    }
    if (contentType && contentType[0] != '\0')
        headers.list = curl_slist_append(headers.list, (std::string("Content-Type: ") + contentType).c_str());
    if (origin && origin[0] != '\0')
        headers.list = curl_slist_append(headers.list, (std::string("Origin: ") + origin).c_str());
    if (headers.list)
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers.list);

    const wchar_t* sourceLabel = sourceLabelFromUrl(url);
    // 所有歌词源对瞬时传输错误与服务端 5xx/408 统一重试一次；429 仅汽水重试，
    // 其余来源（如 LRCLIB 带 Retry-After 退避）避免加剧限流。
    for (int attempt = 1; attempt <= 2; ++attempt) {
        if (abortCtx.aborted())
            return false;
        out.clear();
        const auto started = std::chrono::steady_clock::now();
        const CURLcode rc = curl_easy_perform(curl);
        long code = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
        if (g_requestDiagnostics) {
            g_requestDiagnostics->push({sourceLabel,
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - started).count(), code, static_cast<int>(rc)});
        }
        if (abortCtx.aborted())
            return false;
        if (rc == CURLE_OK && code == 200)
            return true;

        const bool transientTransport =
            rc == CURLE_OPERATION_TIMEDOUT || rc == CURLE_COULDNT_CONNECT ||
            rc == CURLE_COULDNT_RESOLVE_HOST || rc == CURLE_RECV_ERROR ||
            rc == CURLE_SEND_ERROR || rc == CURLE_GOT_NOTHING;
        const bool transientHttp =
            rc == CURLE_OK &&
            (code == 408 || code == 500 || code == 502 || code == 503 || code == 504 ||
             (sodaOperation != nullptr && code == 429));
        const bool transient = transientTransport || transientHttp;

        if (sodaOperation) {
            runtime_log::writef(
                L"[lyric][Soda Music] http-failed operation=%ls attempt=%d curl=%d reason=%S http=%ld retry=%d",
                sodaOperation, attempt, static_cast<int>(rc), curl_easy_strerror(rc), code,
                transient && attempt == 1 ? 1 : 0);
        } else if (transient && attempt == 1) {
            runtime_log::writef(
                L"[lyric][http-retry] source=%ls curl=%d reason=%S http=%ld",
                sourceLabel, static_cast<int>(rc), curl_easy_strerror(rc), code);
        }
        if (!transient || attempt == 2)
            return false;

        // 首次超时后收紧重试超时，防止单源最坏耗时翻倍。
        if (!sodaOperation && rc == CURLE_OPERATION_TIMEDOUT) {
            const long retryTimeoutMs = std::min(effectiveTimeoutMs, 2500L);
            curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, retryTimeoutMs);
            curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, retryTimeoutMs);
        }
        sleepAbortable(sodaOperation ? 250 : 200, abortCtx);
    }
    return false;
}

std::string xmlInnerText(const std::string& xml, const std::string& tag) {
    if (tag.empty())
        return {};
    const std::string open = "<" + tag;
    size_t searchPos = 0;
    size_t tagStart = std::string::npos;
    size_t openEnd = std::string::npos;
    while ((tagStart = xml.find(open, searchPos)) != std::string::npos) {
        const size_t afterName = tagStart + open.size();
        if (afterName >= xml.size())
            return {};
        const unsigned char nextCh = static_cast<unsigned char>(xml[afterName]);
        if (nextCh != '>' && nextCh != '/' && !std::isspace(nextCh)) {
            searchPos = afterName;
            continue;
        }
        openEnd = xml.find('>', afterName);
        if (openEnd == std::string::npos)
            return {};
        if (openEnd > tagStart && xml[openEnd - 1] == '/') {
            searchPos = openEnd + 1;
            continue; // 跳过自闭合空标签
        }
        break;
    }
    if (tagStart == std::string::npos || openEnd == std::string::npos)
        return {};

    const size_t contentBegin = openEnd + 1;
    const std::string close = "</" + tag + ">";
    const size_t contentEnd = xml.find(close, contentBegin);
    if (contentEnd == std::string::npos)
        return {};

    std::string text = trimAscii(xml.substr(contentBegin, contentEnd - contentBegin));
    if (text.empty())
        return {};

    const size_t cdataBegin = text.find("<![CDATA[");
    if (cdataBegin != std::string::npos) {
        const size_t dataStart = cdataBegin + 9;
        const size_t cdataEnd = text.find("]]>", dataStart);
        if (cdataEnd != std::string::npos)
            return trimAscii(text.substr(dataStart, cdataEnd - dataStart));
    }

    replaceAllAscii(text, "&quot;", "\"");
    replaceAllAscii(text, "&apos;", "'");
    replaceAllAscii(text, "&lt;", "<");
    replaceAllAscii(text, "&gt;", ">");
    replaceAllAscii(text, "&amp;", "&");
    return text;
}

bool httpGet(CURL* curl, const std::string& url, const char* referer, std::string& out,
             const LyricRequest* request, const wchar_t* sodaOperation, const char* userAgent,
             const std::atomic<bool>* cancel, long timeoutMs) {
    return httpPerform(curl, url, referer, nullptr, nullptr, nullptr, out, request, sodaOperation,
                       userAgent, cancel, timeoutMs);
}

bool httpPost(CURL* curl, const std::string& url, const char* referer,
              const std::string& postBody, const char* contentType, std::string& out,
              const LyricRequest* request, const char* userAgent,
              const std::atomic<bool>* cancel, long timeoutMs, const char* origin) {
    return httpPerform(curl, url, referer, &postBody, contentType, origin, out, request, nullptr,
                       userAgent, cancel, timeoutMs);
}

void attachSecondary(std::vector<LyricLine>& mainLines, const std::vector<LyricLine>& secondary,
                     bool translation) {
    if (mainLines.empty() || secondary.empty())
        return;
    size_t cursor = 0;
    for (const auto& extra : secondary) {
        while (cursor + 1 < mainLines.size() &&
               std::llabs(mainLines[cursor + 1].ms - extra.ms) <=
                   std::llabs(mainLines[cursor].ms - extra.ms))
            ++cursor;
        if (std::llabs(mainLines[cursor].ms - extra.ms) > 1500)
            continue;
        std::wstring& target = translation ? mainLines[cursor].translation
                                           : mainLines[cursor].romanization;
        if (target.empty())
            target = extra.text;
    }
}

} // namespace lyric_detail
