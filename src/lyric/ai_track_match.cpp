#include "lyric/ai_track_match.h"

#include "logging/runtime_logger.h"
#include "lyric/ai_chat_client.h"
#include "lyric/ai_request_scheduler.h"
#include "lyric/lyric_http.h"
#include "lyric/lyric_matching.h"
#include "util/cache_cleanup.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <utility>
#include <vector>

namespace {

using json = nlohmann::json;

constexpr long kRequestTimeoutMs = 30000;
constexpr int kCacheVersion = 1;

// 按原始元数据和模型区分缓存；更换模型后重新识别。
std::wstring cachePath(const AiTrackMatchRequest& request) {
    uint64_t hash = ai_chat::kCacheHashSeed;
    for (const std::wstring* part : {&request.title, &request.artist, &request.album,
                                     &request.albumArtist, &request.sourceApp,
                                     &request.service.model})
        hash = ai_chat::hashCacheField(hash, *part);
    return ai_chat::cacheFilePath(request.cacheDir, hash);
}

bool loadCache(const std::wstring& path, AiTrackMatchResult& result) {
    try {
        std::ifstream file(std::filesystem::path(path), std::ios::binary);
        if (!file)
            return false;
        const json value = json::parse(file, nullptr, false);
        if (value.is_discarded() || !value.is_object() ||
            value.value("version", 0) != kCacheVersion || !value.contains("found") ||
            !value["found"].is_boolean())
            return false;
        result.found = value["found"].get<bool>();
        result.title = lyric_detail::toWide(value.value("title", std::string()));
        result.artist = lyric_detail::toWide(value.value("artist", std::string()));
        if (result.found && result.title.empty())
            return false;
        cache_cleanup::touchFileMtimeIfStale(path);
        return true;
    } catch (...) {
        return false;
    }
}

void saveCache(const std::wstring& path, const AiTrackMatchRequest& request,
               const AiTrackMatchResult& result) {
    try {
        std::filesystem::create_directories(std::filesystem::path(path).parent_path());
        json value;
        value["version"] = kCacheVersion;
        value["model"] = lyric_detail::toUtf8(request.service.model);
        value["sourceTitle"] = lyric_detail::toUtf8(request.title);
        value["sourceArtist"] = lyric_detail::toUtf8(request.artist);
        value["found"] = result.found;
        value["title"] = lyric_detail::toUtf8(result.title);
        value["artist"] = lyric_detail::toUtf8(result.artist);
        ai_chat::writeFileAtomic(path, value.dump(2, ' ', false, json::error_handler_t::replace));
    } catch (...) {
    }
}

constexpr char kSystemPrompt[] =
    "你帮助歌词软件识别正在播放的真实歌曲。输入来自 Windows 媒体会话，可能是浏览器或视频网站的"
    "标签标题，常混有 MV、Official、频道名、上传者、站点后缀、方括号或书名号中的标注等内容。"
    "请推断实际的歌曲名和演唱者：去掉与歌曲名无关的装饰；保留 Live、Remix、伴奏、Acoustic "
    "等版本标注；歌曲名使用该歌曲发行时的原文写法；演唱者无法确定时返回空字符串。"
    "内容不是歌曲或无法确定歌曲名时，found 返回 false，不要猜测。"
    "只输出 JSON 对象，格式为 {\"found\":true,\"title\":\"歌曲名\",\"artist\":\"演唱者\"}，"
    "不要输出 Markdown 代码块或其他说明。";

int64_t fetchFromService(const AiTrackMatchRequest& request, std::atomic<bool>& shutdown,
                         const std::atomic<bool>& cancel, AiTrackMatchResult& result) {
    json input;
    input["title"] = lyric_detail::toUtf8(request.title);
    input["artist"] = lyric_detail::toUtf8(request.artist);
    input["album"] = lyric_detail::toUtf8(request.album);
    input["albumArtist"] = lyric_detail::toUtf8(request.albumArtist);
    input["source"] = lyric_detail::toUtf8(request.sourceApp);
    input["durationSeconds"] = request.durationMs > 0 ? request.durationMs / 1000 : 0;

    json systemMessage;
    systemMessage["role"] = "system";
    systemMessage["content"] = kSystemPrompt;
    json userMessage;
    userMessage["role"] = "user";
    userMessage["content"] = input.dump(-1, ' ', false, json::error_handler_t::replace);
    json body;
    body["model"] = lyric_detail::toUtf8(request.service.model);
    body["messages"] = json::array();
    body["messages"].push_back(std::move(systemMessage));
    body["messages"].push_back(std::move(userMessage));

    const ai_chat::HttpResponse response =
        ai_chat::postChatCompletion(request.service, body, shutdown, kRequestTimeoutMs, &cancel);
    result.httpStatus = response.statusCode;
    result.networkError = static_cast<int>(response.curlResult);
    std::string content;
    result.error = ai_chat::responseContent(response, content);
    if (!result.error.empty())
        return response.retryAfterMs;
    if (!ai_track_match::parseResponse(content, result.found, result.title, result.artist)) {
        result.error = L"AI 返回的识别结果格式无法识别";
        return response.retryAfterMs;
    }
    result.ok = true;
    return response.retryAfterMs;
}

// 结果与原始元数据相同时再检索也不会改变结果，按未识别处理。
void dropUnchanged(const AiTrackMatchRequest& request, AiTrackMatchResult& result) {
    if (!result.found)
        return;
    const auto same = [](const std::wstring& a, const std::wstring& b) {
        return lyric_detail::lowerW(ai_chat::trimmed(a)) == lyric_detail::lowerW(ai_chat::trimmed(b));
    };
    if (same(result.title, request.title) && same(result.artist, request.artist)) {
        result.found = false;
        result.title.clear();
        result.artist.clear();
    }
}

} // namespace

namespace ai_track_match {

bool parseResponse(const std::string& content, bool& found, std::wstring& title,
                   std::wstring& artist) {
    const size_t begin = content.find('{');
    const size_t end = content.rfind('}');
    if (begin == std::string::npos || end == std::string::npos || end < begin)
        return false;
    const json value = json::parse(content.substr(begin, end - begin + 1), nullptr, false);
    if (value.is_discarded() || !value.is_object() || !value.contains("found") ||
        !value["found"].is_boolean())
        return false;
    auto stringOf = [&](const char* key) {
        if (value.contains(key) && value[key].is_string())
            return ai_chat::trimmed(lyric_detail::toWide(value[key].get<std::string>()));
        return std::wstring();
    };
    found = value["found"].get<bool>();
    title = found ? stringOf("title") : std::wstring();
    artist = found ? stringOf("artist") : std::wstring();
    if (title.empty()) {
        found = false;
        artist.clear();
    }
    return true;
}

} // namespace ai_track_match

struct AiTrackMatchProvider::Impl {
    std::unique_ptr<AiRequestScheduler> ownedScheduler;
    AiRequestScheduler* scheduler = nullptr;

    explicit Impl(AiRequestScheduler* shared) {
        if (shared) {
            scheduler = shared;
        } else {
            ownedScheduler = std::make_unique<AiRequestScheduler>();
            scheduler = ownedScheduler.get();
        }
    }
};

AiTrackMatchProvider::AiTrackMatchProvider(AiRequestScheduler* scheduler)
    : impl_(std::make_unique<Impl>(scheduler)) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
}

AiTrackMatchProvider::~AiTrackMatchProvider() = default;

void AiTrackMatchProvider::cancelRequest(uint64_t id) {
    if (impl_ && impl_->scheduler)
        impl_->scheduler->cancel(id);
}

uint64_t AiTrackMatchProvider::requestAsync(AiTrackMatchRequest request, ResultCallback cb) {
    AiRequestScheduler* scheduler = impl_->scheduler;
    auto sharedReq = std::make_shared<AiTrackMatchRequest>(std::move(request));
    auto sharedCb = std::make_shared<ResultCallback>(std::move(cb));
    const auto started = std::chrono::steady_clock::now();
    return scheduler->submit([scheduler, sharedReq, sharedCb, started](
                                 uint64_t, const std::atomic<bool>& cancel)
                                 -> std::optional<AiScheduledTask> {
        auto emit = [&](AiTrackMatchResult result) {
            result.elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - started)
                                   .count();
            runtime_log::writef(L"[lyric][ai-match] result=%ls source=%ls found=%d "
                                L"input-title=\"%ls\" input-artist=\"%ls\" title=\"%ls\" "
                                L"artist=\"%ls\" elapsed=%lldms http=%ld curl=%d error=\"%ls\"",
                                result.ok ? L"success" : L"failed",
                                result.fromCache ? L"cache" : L"service", result.found ? 1 : 0,
                                sharedReq->title.c_str(), sharedReq->artist.c_str(),
                                result.title.c_str(), result.artist.c_str(),
                                static_cast<long long>(result.elapsedMs), result.httpStatus,
                                result.networkError, result.error.c_str());
            if (!scheduler->shutdownFlag().load() && !cancel.load() && sharedCb && *sharedCb)
                (*sharedCb)(std::move(result));
        };
        const std::wstring path = cachePath(*sharedReq);
        try {
            AiTrackMatchResult cached;
            if (!path.empty() && loadCache(path, cached)) {
                cached.ok = true;
                cached.fromCache = true;
                dropUnchanged(*sharedReq, cached);
                emit(std::move(cached));
                return std::nullopt;
            }
        } catch (...) {
        }
        AiScheduledTask task;
        task.priority = AiRequestPriority::High;
        task.serviceKey = ai_chat::normalizeServiceKey(sharedReq->service.baseUrl);
        task.maxRateLimitRetries = 1;
        task.run = [scheduler, sharedReq, sharedCb, path,
                    started](const std::atomic<bool>& taskCancel,
                             bool isFinalAttempt) -> AiScheduledOutcome {
            AiTrackMatchResult result;
            int64_t retryAfterMs = 0;
            try {
                retryAfterMs = fetchFromService(*sharedReq, scheduler->shutdownFlag(), taskCancel,
                                                result);
                if (result.ok && !path.empty() && !scheduler->shutdownFlag().load() &&
                    !taskCancel.load())
                    saveCache(path, *sharedReq, result);
                if (result.ok)
                    dropUnchanged(*sharedReq, result);
            } catch (...) {
                result = {};
                result.error = L"AI 识别歌曲失败";
            }
            const AiScheduledOutcome outcome{result.httpStatus, retryAfterMs};
            if (result.httpStatus == 429 && !isFinalAttempt)
                return outcome;
            result.elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - started)
                                   .count();
            runtime_log::writef(L"[lyric][ai-match] result=%ls source=%ls found=%d "
                                L"input-title=\"%ls\" input-artist=\"%ls\" title=\"%ls\" "
                                L"artist=\"%ls\" elapsed=%lldms http=%ld curl=%d error=\"%ls\"",
                                result.ok ? L"success" : L"failed",
                                result.fromCache ? L"cache" : L"service", result.found ? 1 : 0,
                                sharedReq->title.c_str(), sharedReq->artist.c_str(),
                                result.title.c_str(), result.artist.c_str(),
                                static_cast<long long>(result.elapsedMs), result.httpStatus,
                                result.networkError, result.error.c_str());
            if (!scheduler->shutdownFlag().load() && !taskCancel.load() && sharedCb && *sharedCb)
                (*sharedCb)(std::move(result));
            return outcome;
        };
        return task;
    });
}
