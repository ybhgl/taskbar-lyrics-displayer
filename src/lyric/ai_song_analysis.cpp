#include "lyric/ai_song_analysis.h"

#include "logging/runtime_logger.h"
#include "lyric/ai_chat_client.h"
#include "lyric/ai_request_scheduler.h"
#include "lyric/lyric_http.h"
#include "lyric/sources/qq_lyric_source.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using json = nlohmann::json;

constexpr long kSongIntroTimeoutMs = 3000;

AiEasterEggRequest makeEggRequest(const AiSongAnalysisRequest& req) {
    AiEasterEggRequest sub;
    sub.service = req.service;
    sub.title = req.title;
    sub.artist = req.artist;
    sub.lines = req.lines;
    sub.cacheDir = req.easterEggsCacheDir;
    return sub;
}

AiPetChoreographyRequest makeChoreographyRequest(const AiSongAnalysisRequest& req) {
    AiPetChoreographyRequest sub;
    sub.service = req.service;
    sub.title = req.title;
    sub.artist = req.artist;
    sub.album = req.album;
    sub.durationMs = req.durationMs;
    sub.instrumental = req.instrumental;
    if (!req.instrumental)
        sub.lines = req.lines;
    sub.cacheDir = req.petChoreographyCacheDir;
    return sub;
}

AiPetRemarksRequest makeRemarksRequest(const AiSongAnalysisRequest& req,
                                       const std::wstring& songIntro,
                                       const std::wstring& effectiveAlbum) {
    AiPetRemarksRequest sub;
    sub.service = req.service;
    sub.title = req.title;
    sub.artist = req.artist;
    sub.album = effectiveAlbum;
    sub.durationMs = req.durationMs;
    sub.instrumental = req.instrumental;
    if (!req.instrumental)
        sub.lines = req.lines;
    sub.songIntro = songIntro;
    sub.tone = req.petRemarkTone;
    sub.context = req.petRemarkContext;
    sub.cacheDir = req.petRemarksCacheDir;
    return sub;
}

std::string buildBundleSystemPrompt(const AiSongAnalysisRequest& request,
                                    const AiPetRemarksRequest* remarksReq, bool wantEggs,
                                    bool wantChoreography, bool wantRemarks) {
    std::string prompt =
        "你为歌词与伴听宠物软件一次性完成多项歌曲分析任务。请先通读输入的歌名 title、"
        "歌手 artist、背景信息与全部歌词 lines（若有），整体理解歌曲主题、意象与情绪走向；"
        "只有在确实了解创作背景时才结合背景，不了解时只依据给定内容，不要编造。"
        "只输出一个 JSON 对象，不要输出 Markdown 代码块或其他说明，依次包含以下顶级字段：\n";

    prompt += "1. theme：用一句话概括整首歌的主题和情绪走向，后续各项分析都要与它保持一致。\n";
    if (wantRemarks && remarksReq) {
        prompt += "2. work 与 remarks：";
        prompt += ai_pet_remarks::bundlePromptRule(*remarksReq);
        prompt += "\n";
    }
    if (wantChoreography) {
        prompt += "choreography：";
        prompt += ai_pet_choreography::bundlePromptRule(request.instrumental);
        prompt += "\n";
    }
    if (wantEggs) {
        prompt += "eggs：";
        prompt += ai_easter_eggs::bundlePromptRule();
        prompt += "\n";
    }

    prompt += "输出格式示例：{\"theme\":\"……\"";
    if (wantRemarks)
        prompt += ",\"work\":null,\"remarks\":[{\"when\":\"opening\",\"text\":\"……\",\"face\":\"smile\"}]";
    if (wantChoreography) {
        prompt += request.instrumental
                      ? ",\"choreography\":{\"style\":\"classical\",\"tempo\":\"slow\",\"loops\":[],\"accents\":[]}"
                      : ",\"choreography\":{\"style\":\"pop\",\"tempo\":\"mid\",\"sections\":[],\"moments\":[]}";
    }
    if (wantEggs)
        prompt += ",\"eggs\":[]";
    prompt += "}，必须包含上述要求的全部顶级键。";
    return prompt;
}

json buildBundleInput(const AiSongAnalysisRequest& request, const AiPetRemarksRequest* remarksReq,
                      const std::vector<std::wstring>& avoid, bool wantEggs,
                      bool wantChoreography, bool wantRemarks) {
    json input;
    input["title"] = lyric_detail::toUtf8(request.title);
    input["artist"] = lyric_detail::toUtf8(request.artist);
    const std::wstring& album = remarksReq && !remarksReq->album.empty() ? remarksReq->album : request.album;
    if (!album.empty())
        input["album"] = lyric_detail::toUtf8(album);
    if (request.durationMs > 0)
        input["durationSec"] = request.durationMs / 1000;

    if (!request.instrumental && (wantEggs || wantChoreography || wantRemarks)) {
        json lines = json::array();
        json candidates = json::array();
        for (size_t i = 0; i < request.lines.size(); ++i) {
            const std::wstring& text = request.lines[i];
            if (text.empty())
                continue;
            lines.push_back({{"i", i}, {"text", lyric_detail::toUtf8(text)}});
            if (wantEggs) {
                for (const auto& cue : ai_easter_eggs::keywordCandidates(text)) {
                    json candidate = {
                        {"i", i},
                        {"text", lyric_detail::toUtf8(text.substr(cue.offset, cue.length))},
                        {"kind", ai_easter_eggs::kindCode(cue.kind)}};
                    if (cue.kind == LyricEggKind::City)
                        candidate["city"] = ai_easter_eggs::cityCode(cue.city);
                    candidates.push_back(std::move(candidate));
                }
            }
        }
        input["lines"] = std::move(lines);
        if (wantEggs)
            input["eggCandidates"] = std::move(candidates);
    }

    if (wantRemarks && remarksReq) {
        input["daypart"] = lyric_detail::toUtf8(remarksReq->context.daypart);
        input["weekday"] = lyric_detail::toUtf8(remarksReq->context.weekday);
        input["festival"] = lyric_detail::toUtf8(remarksReq->context.festival);
        input["songIntro"] = lyric_detail::toUtf8(remarksReq->songIntro);
        input["soundtrackHint"] = ai_pet_remarks::soundtrackHint(
            remarksReq->title, remarksReq->album, remarksReq->songIntro);
        json avoidList = json::array();
        for (const auto& text : avoid)
            avoidList.push_back(lyric_detail::toUtf8(text));
        input["avoid"] = std::move(avoidList);
    }

    return input;
}

void logEggResult(const AiEasterEggResult& result, const wchar_t* source) {
    size_t eggs = 0;
    for (const auto& line : result.cues)
        eggs += line.size();
    runtime_log::writef(L"[lyric][ai-easter-eggs] result=%ls source=%ls eggs=%zu "
                        L"elapsed=%lldms http=%ld curl=%d error=\"%ls\"",
                        result.ok ? L"success" : L"failed", source, eggs,
                        static_cast<long long>(result.elapsedMs), result.httpStatus,
                        result.networkError, result.error.c_str());
}

void logChoreographyResult(const AiPetChoreographyResult& result, bool instrumental,
                           const wchar_t* source) {
    const PetChoreography& value = result.choreography;
    runtime_log::writef(L"[lyric][ai-pet] result=%ls source=%ls mode=%ls valid=%d "
                        L"sections=%zu moments=%zu loops=%zu elapsed=%lldms http=%ld "
                        L"curl=%d error=\"%ls\"",
                        result.ok ? L"success" : L"failed", source,
                        instrumental ? L"instrumental" : L"lyrics", value.valid ? 1 : 0,
                        value.sections.size(), value.moments.size(), value.loops.size(),
                        static_cast<long long>(result.elapsedMs), result.httpStatus,
                        result.networkError, result.error.c_str());
}

void logRemarksResult(const AiPetRemarksResult& result, const AiPetRemarksRequest& req,
                      bool introFound, const wchar_t* source) {
    runtime_log::writef(
        L"[lyric][ai-pet-remarks] result=%ls source=%ls tone=%hs mode=%ls "
        L"remarks=%zu elapsed=%lldms http=%ld curl=%d error=\"%ls\" "
        L"intro-found=%d intro=\"%ls\" album=\"%ls\" soundtrack-hint=%d "
        L"work=\"%ls\" work-remarks=%zu theme=\"%ls\"",
        result.ok ? L"success" : L"failed", source, ai_pet_remarks::toneCode(req.tone),
        req.instrumental ? L"instrumental" : L"lyrics", result.remarks.items.size(),
        static_cast<long long>(result.elapsedMs), result.httpStatus, result.networkError,
        result.error.c_str(), introFound ? 1 : 0, req.songIntro.c_str(), req.album.c_str(),
        ai_pet_remarks::soundtrackHint(req.title, req.album, req.songIntro) ? 1 : 0,
        result.remarks.work.c_str(),
        static_cast<size_t>(std::count_if(result.remarks.items.begin(), result.remarks.items.end(),
                                          [](const PetRemark& item) { return item.aboutWork; })),
        result.remarks.theme.c_str());
}

} // namespace

namespace ai_song_analysis {

void parseBundleResponse(const std::string& content, const AiSongAnalysisRequest& request,
                         bool expectEggs, bool expectChoreography, bool expectRemarks,
                         AiSongAnalysisParsed& out) {
    out = {};
    const size_t begin = content.find('{');
    const size_t end = content.rfind('}');
    if (begin == std::string::npos || end == std::string::npos || end < begin)
        return;
    const json value = json::parse(content.substr(begin, end - begin + 1), nullptr, false);
    if (value.is_discarded() || !value.is_object())
        return;

    if (expectEggs && value.contains("eggs") && value["eggs"].is_array()) {
        json eggObj;
        eggObj["eggs"] = value["eggs"];
        const std::string raw = eggObj.dump(-1, ' ', false, json::error_handler_t::replace);
        if (ai_easter_eggs::parseResponse(raw, request.lines, out.easterEggCues)) {
            out.easterEggsParsed = true;
            out.easterEggsCacheJson = raw;
        }
    }

    if (expectChoreography && value.contains("choreography") && value["choreography"].is_object()) {
        const std::string raw =
            value["choreography"].dump(-1, ' ', false, json::error_handler_t::replace);
        const size_t lineCount = request.instrumental ? 0 : request.lines.size();
        if (ai_pet_choreography::parseResponse(raw, request.instrumental, lineCount,
                                               out.choreography)) {
            out.choreographyParsed = true;
            out.choreographyCacheJson = raw;
        }
    }

    if (expectRemarks && value.contains("remarks") && value["remarks"].is_array()) {
        json remarkObj;
        if (value.contains("theme"))
            remarkObj["theme"] = value["theme"];
        if (value.contains("work"))
            remarkObj["work"] = value["work"];
        remarkObj["remarks"] = value["remarks"];
        const std::string raw = remarkObj.dump(-1, ' ', false, json::error_handler_t::replace);
        const size_t lineCount = request.instrumental ? 0 : request.lines.size();
        if (ai_pet_remarks::parseResponse(raw, request.petRemarkTone, request.instrumental,
                                          lineCount, out.remarks)) {
            out.remarksParsed = true;
            out.remarksCacheJson = raw;
        }
    }
}

} // namespace ai_song_analysis

struct AiSongAnalysisProvider::Impl {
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

AiSongAnalysisProvider::AiSongAnalysisProvider(AiRequestScheduler* scheduler)
    : impl_(std::make_unique<Impl>(scheduler)) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
}

AiSongAnalysisProvider::~AiSongAnalysisProvider() = default;

void AiSongAnalysisProvider::cancelRequest(uint64_t id) {
    if (impl_ && impl_->scheduler)
        impl_->scheduler->cancel(id);
}

uint64_t AiSongAnalysisProvider::requestAsync(AiSongAnalysisRequest request, ResultCallback cb) {
    AiRequestScheduler* scheduler = impl_->scheduler;
    auto sharedReq = std::make_shared<AiSongAnalysisRequest>(std::move(request));
    auto sharedCb = std::make_shared<ResultCallback>(std::move(cb));
    const auto started = std::chrono::steady_clock::now();

    auto makeSingleEggTask = [scheduler, sharedCb, started](AiEasterEggRequest subReq,
                                                            std::wstring path, int64_t delayMs,
                                                            const wchar_t* sourceLabel) {
        AiScheduledTask task;
        task.priority = AiRequestPriority::Low;
        task.serviceKey = ai_chat::normalizeServiceKey(subReq.service.baseUrl);
        task.delayMs = delayMs;
        task.run = [scheduler, sharedCb, started, subReq = std::move(subReq),
                    path = std::move(path),
                    sourceLabel](const std::atomic<bool>& cancel, bool) -> AiScheduledOutcome {
            AiEasterEggResult result;
            int64_t retryAfterMs = 0;
            try {
                std::string content;
                retryAfterMs = ai_easter_eggs::fetchSingle(
                    subReq, scheduler->shutdownFlag(), cancel, result, content);
                if (result.ok && !path.empty() && !scheduler->shutdownFlag().load() &&
                    !cancel.load())
                    ai_easter_eggs::saveCache(path, subReq, content);
            } catch (...) {
                result = {};
                result.error = L"AI 歌词彩蛋判定失败";
            }
            result.elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - started)
                                   .count();
            logEggResult(result, sourceLabel);
            const AiScheduledOutcome outcome{result.httpStatus, retryAfterMs};
            if (!scheduler->shutdownFlag().load() && !cancel.load() && sharedCb && *sharedCb) {
                AiSongAnalysisResult batch;
                batch.easterEggs = std::move(result);
                (*sharedCb)(std::move(batch));
            }
            return outcome;
        };
        return task;
    };

    auto makeSingleChoreographyTask = [scheduler, sharedCb, started](
                                          AiPetChoreographyRequest subReq, std::wstring path,
                                          int64_t delayMs, const wchar_t* sourceLabel) {
        AiScheduledTask task;
        task.priority = AiRequestPriority::Low;
        task.serviceKey = ai_chat::normalizeServiceKey(subReq.service.baseUrl);
        task.delayMs = delayMs;
        task.run = [scheduler, sharedCb, started, subReq = std::move(subReq),
                    path = std::move(path),
                    sourceLabel](const std::atomic<bool>& cancel, bool) -> AiScheduledOutcome {
            AiPetChoreographyResult result;
            int64_t retryAfterMs = 0;
            try {
                std::string content;
                retryAfterMs = ai_pet_choreography::fetchSingle(
                    subReq, scheduler->shutdownFlag(), cancel, result, content);
                if (result.ok && !path.empty() && !scheduler->shutdownFlag().load() &&
                    !cancel.load())
                    ai_pet_choreography::saveCache(path, subReq, content);
            } catch (...) {
                result = {};
                result.error = L"AI 宠物编排失败";
            }
            result.elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - started)
                                   .count();
            logChoreographyResult(result, subReq.instrumental, sourceLabel);
            const AiScheduledOutcome outcome{result.httpStatus, retryAfterMs};
            if (!scheduler->shutdownFlag().load() && !cancel.load() && sharedCb && *sharedCb) {
                AiSongAnalysisResult batch;
                batch.petChoreography = std::move(result);
                (*sharedCb)(std::move(batch));
            }
            return outcome;
        };
        return task;
    };

    auto makeSingleRemarksTask = [scheduler, sharedCb, started](
                                     AiPetRemarksRequest subReq, std::wstring path,
                                     std::vector<std::wstring> avoid, bool introFound,
                                     ai_pet_remarks::CacheState cacheState, int64_t delayMs,
                                     const wchar_t* sourceLabel) {
        AiScheduledTask task;
        task.priority = AiRequestPriority::Low;
        task.serviceKey = ai_chat::normalizeServiceKey(subReq.service.baseUrl);
        task.delayMs = delayMs;
        task.run = [scheduler, sharedCb, started, subReq = std::move(subReq),
                    path = std::move(path), avoid = std::move(avoid), introFound, cacheState,
                    sourceLabel](const std::atomic<bool>& cancel, bool) -> AiScheduledOutcome {
            AiPetRemarksResult result;
            int64_t retryAfterMs = 0;
            try {
                std::string content;
                retryAfterMs = ai_pet_remarks::fetchSingle(
                    subReq, avoid, scheduler->shutdownFlag(), cancel, result, content);
                if (result.ok && !path.empty() && !scheduler->shutdownFlag().load() &&
                    !cancel.load())
                    ai_pet_remarks::saveCache(path, subReq, content);
            } catch (...) {
                result = {};
                result.error = L"AI 宠物评论生成失败";
            }
            result.elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - started)
                                   .count();
            const wchar_t* effectiveSource =
                cacheState == ai_pet_remarks::CacheState::Expired ? L"service-refresh"
                                                                  : sourceLabel;
            logRemarksResult(result, subReq, introFound, effectiveSource);
            const AiScheduledOutcome outcome{result.httpStatus, retryAfterMs};
            if (!scheduler->shutdownFlag().load() && !cancel.load() && sharedCb && *sharedCb) {
                AiSongAnalysisResult batch;
                batch.petRemarks = std::move(result);
                (*sharedCb)(std::move(batch));
            }
            return outcome;
        };
        return task;
    };

    return scheduler->submit([scheduler, sharedReq, sharedCb, started, makeSingleEggTask,
                              makeSingleChoreographyTask, makeSingleRemarksTask](
                                 uint64_t token, const std::atomic<bool>& cancel)
                                 -> std::optional<AiScheduledTask> {
        AiSongAnalysisResult cachedOut;
        bool hasCached = false;

        bool needEggs = sharedReq->wantEasterEggs && !sharedReq->instrumental;
        std::optional<AiEasterEggRequest> eggReq;
        std::wstring eggPath;
        if (needEggs) {
            eggReq = makeEggRequest(*sharedReq);
            eggPath = ai_easter_eggs::cachePath(*eggReq);
            AiEasterEggResult cached;
            if (!eggPath.empty() && ai_easter_eggs::loadCache(eggPath, *eggReq, cached)) {
                cached.ok = true;
                cached.fromCache = true;
                cached.elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                       std::chrono::steady_clock::now() - started)
                                       .count();
                logEggResult(cached, L"cache");
                cachedOut.easterEggs = std::move(cached);
                hasCached = true;
                needEggs = false;
            }
        }

        bool needChoreography = sharedReq->wantPetChoreography;
        std::optional<AiPetChoreographyRequest> choreoReq;
        std::wstring choreoPath;
        if (needChoreography) {
            choreoReq = makeChoreographyRequest(*sharedReq);
            choreoPath = ai_pet_choreography::cachePath(*choreoReq);
            AiPetChoreographyResult cached;
            if (!choreoPath.empty() &&
                ai_pet_choreography::loadCache(choreoPath, *choreoReq, cached)) {
                cached.ok = true;
                cached.fromCache = true;
                cached.elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                       std::chrono::steady_clock::now() - started)
                                       .count();
                logChoreographyResult(cached, choreoReq->instrumental, L"cache");
                cachedOut.petChoreography = std::move(cached);
                hasCached = true;
                needChoreography = false;
            }
        }

        bool needRemarks = sharedReq->wantPetRemarks;
        bool introFound = false;
        ai_pet_remarks::CacheState remarksCacheState = ai_pet_remarks::CacheState::Miss;
        std::vector<std::wstring> avoid;
        std::optional<AiPetRemarksRequest> remarksReq;
        std::wstring remarksPath;
        if (needRemarks) {
            std::wstring songIntro;
            std::wstring effectiveAlbum = sharedReq->album;
            if (CURL* curl = curl_easy_init()) {
                lyric_detail::QqSongIntro intro;
                introFound = lyric_detail::fetchQqSongIntro(
                    curl, sharedReq->title, sharedReq->artist, sharedReq->durationMs, intro,
                    &cancel, kSongIntroTimeoutMs);
                curl_easy_cleanup(curl);
                if (introFound) {
                    songIntro = intro.subtitle;
                    if (effectiveAlbum.empty())
                        effectiveAlbum = intro.album;
                }
            }
            if (scheduler->shutdownFlag().load() || cancel.load())
                return std::nullopt;
            remarksReq = makeRemarksRequest(*sharedReq, songIntro, effectiveAlbum);
            remarksPath = ai_pet_remarks::cachePath(*remarksReq);
            AiPetRemarksResult cached;
            if (!remarksPath.empty())
                remarksCacheState =
                    ai_pet_remarks::loadCache(remarksPath, *remarksReq, cached, avoid);
            if (remarksCacheState == ai_pet_remarks::CacheState::Hit) {
                cached.ok = true;
                cached.fromCache = true;
                cached.elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                       std::chrono::steady_clock::now() - started)
                                       .count();
                logRemarksResult(cached, *remarksReq, introFound, L"cache");
                cachedOut.petRemarks = std::move(cached);
                hasCached = true;
                needRemarks = false;
            }
        }

        // 已命中缓存的子项立即回调生效，不等待未命中项联网。
        if (hasCached && !scheduler->shutdownFlag().load() && !cancel.load() && sharedCb &&
            *sharedCb) {
            (*sharedCb)(std::move(cachedOut));
        }

        const int missCount = (needEggs ? 1 : 0) + (needChoreography ? 1 : 0) +
                              (needRemarks ? 1 : 0);
        if (missCount == 0 || scheduler->shutdownFlag().load() || cancel.load())
            return std::nullopt;

        const int64_t delayMs = sharedReq->remoteDelayMs;
        // 仅剩 1 项未命中缓存时直接退回原单任务 Prompt，零冗余开销。
        if (missCount == 1) {
            if (needEggs)
                return makeSingleEggTask(std::move(*eggReq), std::move(eggPath), delayMs,
                                         L"service");
            if (needChoreography)
                return makeSingleChoreographyTask(std::move(*choreoReq), std::move(choreoPath),
                                                  delayMs, L"service");
            return makeSingleRemarksTask(std::move(*remarksReq), std::move(remarksPath),
                                         std::move(avoid), introFound, remarksCacheState, delayMs,
                                         L"service");
        }

        // 2~3 项未命中缓存：打包为单次结构化请求，解析失败的子项触发单次自动拆分回退。
        AiScheduledTask task;
        task.priority = AiRequestPriority::Low;
        task.serviceKey = ai_chat::normalizeServiceKey(sharedReq->service.baseUrl);
        task.delayMs = delayMs;
        task.run = [scheduler, sharedReq, sharedCb, started, token, needEggs, needChoreography,
                    needRemarks, eggReq = std::move(eggReq), eggPath = std::move(eggPath),
                    choreoReq = std::move(choreoReq), choreoPath = std::move(choreoPath),
                    remarksReq = std::move(remarksReq), remarksPath = std::move(remarksPath),
                    avoid = std::move(avoid), introFound, remarksCacheState, makeSingleEggTask,
                    makeSingleChoreographyTask, makeSingleRemarksTask](
                       const std::atomic<bool>& taskCancel, bool) -> AiScheduledOutcome {
            const json input = buildBundleInput(*sharedReq, remarksReq ? &*remarksReq : nullptr,
                                                avoid, needEggs, needChoreography, needRemarks);
            json systemMessage;
            systemMessage["role"] = "system";
            systemMessage["content"] =
                buildBundleSystemPrompt(*sharedReq, remarksReq ? &*remarksReq : nullptr, needEggs,
                                        needChoreography, needRemarks);
            json userMessage;
            userMessage["role"] = "user";
            userMessage["content"] = input.dump(-1, ' ', false, json::error_handler_t::replace);
            json body;
            body["model"] = lyric_detail::toUtf8(sharedReq->service.model);
            body["messages"] = json::array();
            body["messages"].push_back(std::move(systemMessage));
            body["messages"].push_back(std::move(userMessage));

            const ai_chat::HttpResponse response = ai_chat::postChatCompletion(
                sharedReq->service, body, scheduler->shutdownFlag(),
                ai_chat::kDefaultRequestTimeoutMs, &taskCancel);
            const AiScheduledOutcome outcome{response.statusCode, response.retryAfterMs};
            if (scheduler->shutdownFlag().load() || taskCancel.load())
                return outcome;

            const int64_t elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now() - started)
                                          .count();
            std::string content;
            const std::wstring transportErr = ai_chat::responseContent(response, content);
            if (!transportErr.empty()) {
                // 传输、鉴权或 429 限流错误不拆分重试，直接收尾并记录。
                runtime_log::writef(
                    L"[lyric][ai-analysis] bundle-failed model=\"%ls\" tasks=%d elapsed=%lldms "
                    L"http=%ld curl=%d error=\"%ls\"",
                    sharedReq->service.model.c_str(),
                    (needEggs ? 1 : 0) + (needChoreography ? 1 : 0) + (needRemarks ? 1 : 0),
                    static_cast<long long>(elapsedMs), response.statusCode,
                    static_cast<int>(response.curlResult), transportErr.c_str());
                AiSongAnalysisResult failed;
                if (needEggs) {
                    AiEasterEggResult r;
                    r.error = transportErr;
                    r.httpStatus = response.statusCode;
                    r.networkError = static_cast<int>(response.curlResult);
                    r.elapsedMs = elapsedMs;
                    failed.easterEggs = std::move(r);
                }
                if (needChoreography) {
                    AiPetChoreographyResult r;
                    r.error = transportErr;
                    r.httpStatus = response.statusCode;
                    r.networkError = static_cast<int>(response.curlResult);
                    r.elapsedMs = elapsedMs;
                    failed.petChoreography = std::move(r);
                }
                if (needRemarks) {
                    AiPetRemarksResult r;
                    r.error = transportErr;
                    r.httpStatus = response.statusCode;
                    r.networkError = static_cast<int>(response.curlResult);
                    r.elapsedMs = elapsedMs;
                    failed.petRemarks = std::move(r);
                }
                if (sharedCb && *sharedCb)
                    (*sharedCb)(std::move(failed));
                return outcome;
            }

            AiSongAnalysisParsed parsed;
            ai_song_analysis::parseBundleResponse(content, *sharedReq, needEggs, needChoreography,
                                                  needRemarks, parsed);

            AiSongAnalysisResult ready;
            bool anyReady = false;
            bool fallbackEggs = false;
            bool fallbackChoreo = false;
            bool fallbackRemarks = false;

            if (needEggs) {
                if (parsed.easterEggsParsed) {
                    AiEasterEggResult r;
                    r.ok = true;
                    r.cues = std::move(parsed.easterEggCues);
                    r.httpStatus = response.statusCode;
                    r.elapsedMs = elapsedMs;
                    if (!eggPath.empty() && !scheduler->shutdownFlag().load() && !taskCancel.load())
                        ai_easter_eggs::saveCache(eggPath, *eggReq, parsed.easterEggsCacheJson);
                    logEggResult(r, L"service-bundle");
                    ready.easterEggs = std::move(r);
                    anyReady = true;
                } else {
                    fallbackEggs = true;
                }
            }

            if (needChoreography) {
                if (parsed.choreographyParsed) {
                    AiPetChoreographyResult r;
                    r.ok = true;
                    r.choreography = std::move(parsed.choreography);
                    r.httpStatus = response.statusCode;
                    r.elapsedMs = elapsedMs;
                    if (!choreoPath.empty() && !scheduler->shutdownFlag().load() &&
                        !taskCancel.load())
                        ai_pet_choreography::saveCache(choreoPath, *choreoReq,
                                                       parsed.choreographyCacheJson);
                    logChoreographyResult(r, choreoReq->instrumental, L"service-bundle");
                    ready.petChoreography = std::move(r);
                    anyReady = true;
                } else {
                    fallbackChoreo = true;
                }
            }

            if (needRemarks) {
                if (parsed.remarksParsed) {
                    AiPetRemarksResult r;
                    r.ok = true;
                    r.remarks = std::move(parsed.remarks);
                    r.httpStatus = response.statusCode;
                    r.elapsedMs = elapsedMs;
                    if (!remarksPath.empty() && !scheduler->shutdownFlag().load() &&
                        !taskCancel.load())
                        ai_pet_remarks::saveCache(remarksPath, *remarksReq,
                                                  parsed.remarksCacheJson);
                    logRemarksResult(r, *remarksReq, introFound,
                                     remarksCacheState == ai_pet_remarks::CacheState::Expired
                                         ? L"service-bundle-refresh"
                                         : L"service-bundle");
                    ready.petRemarks = std::move(r);
                    anyReady = true;
                } else {
                    fallbackRemarks = true;
                }
            }

            runtime_log::writef(
                L"[lyric][ai-analysis] bundle-done model=\"%ls\" eggs=%d/%d pet=%d/%d "
                L"remarks=%d/%d fallback=%d elapsed=%lldms",
                sharedReq->service.model.c_str(), parsed.easterEggsParsed ? 1 : 0,
                needEggs ? 1 : 0, parsed.choreographyParsed ? 1 : 0, needChoreography ? 1 : 0,
                parsed.remarksParsed ? 1 : 0, needRemarks ? 1 : 0,
                (fallbackEggs || fallbackChoreo || fallbackRemarks) ? 1 : 0,
                static_cast<long long>(elapsedMs));

            if (anyReady && !scheduler->shutdownFlag().load() && !taskCancel.load() && sharedCb &&
                *sharedCb) {
                (*sharedCb)(std::move(ready));
            }

            // 对合包中未能识别的子项执行单次自动拆分回退（不叠加防抖延时、不再递归回退）。
            if (!scheduler->shutdownFlag().load() && !taskCancel.load()) {
                if (fallbackEggs && eggReq) {
                    scheduler->submitFollowupRemote(
                        token, makeSingleEggTask(*eggReq, eggPath, 0, L"service-fallback"));
                }
                if (fallbackChoreo && choreoReq) {
                    scheduler->submitFollowupRemote(
                        token, makeSingleChoreographyTask(*choreoReq, choreoPath, 0,
                                                          L"service-fallback"));
                }
                if (fallbackRemarks && remarksReq) {
                    scheduler->submitFollowupRemote(
                        token, makeSingleRemarksTask(*remarksReq, remarksPath, avoid, introFound,
                                                     remarksCacheState, 0, L"service-fallback"));
                }
            }
            return outcome;
        };
        return task;
    });
}
