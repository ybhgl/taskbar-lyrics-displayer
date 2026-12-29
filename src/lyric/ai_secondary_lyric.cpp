#include "lyric/ai_secondary_lyric.h"

#include "logging/runtime_logger.h"
#include "lyric/ai_chat_client.h"
#include "lyric/lyric_http.h"
#include "util/cache_cleanup.h"
#include "util/credential_store.h"

#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include <atomic>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <utility>

namespace {

using json = nlohmann::json;
using ai_chat::HttpResponse;
using ai_chat::postChatCompletion;
using ai_chat::responseContent;
using ai_chat::transportError;
using ai_chat::trimmed;

constexpr wchar_t kApiKeyTarget[] = L"QQMusicLyric.AiSecondary.ApiKey";
constexpr int kCacheVersion = 1;

bool isKana(wchar_t c) {
    return (c >= 0x3040 && c <= 0x30FF && c != 0x30FB) || (c >= 0x31F0 && c <= 0x31FF);
}

bool isHangul(wchar_t c) {
    return (c >= 0xAC00 && c <= 0xD7AF) || (c >= 0x1100 && c <= 0x11FF) ||
           (c >= 0x3130 && c <= 0x318F);
}

bool isHan(wchar_t c) {
    return (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0x3400 && c <= 0x4DBF) ||
           (c >= 0xF900 && c <= 0xFAFF);
}

bool isLatin(wchar_t c) {
    return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') ||
           (c >= 0x00C0 && c <= 0x024F && c != 0x00D7 && c != 0x00F7);
}

bool isOtherScript(wchar_t c) {
    return (c >= 0x0370 && c <= 0x052F) || (c >= 0x0590 && c <= 0x06FF) ||
           (c >= 0x0E00 && c <= 0x0E7F);
}

// 歌名、歌手和制作署名等信息行不计入正文：开头的「歌名 - 歌手」，以及「署名项：内容」。
bool isMetadataLine(const std::wstring& text, size_t index) {
    if (index < 2 && text.find(L" - ") != std::wstring::npos)
        return true;
    const size_t colon = text.find_first_of(L":：");
    if (colon == std::wstring::npos || colon == 0 || colon > 16)
        return false;
    std::wstring key = text.substr(0, colon);
    for (auto& c : key)
        c = static_cast<wchar_t>(std::towlower(c));
    static constexpr const wchar_t* kKeywords[] = {
        L"词", L"曲", L"编", L"制作", L"监制", L"演唱", L"歌手", L"原唱", L"和声", L"混音",
        L"母带", L"录音", L"吉他", L"贝斯", L"鼓", L"键盘", L"弦", L"出品", L"发行", L"企划",
        L"统筹", L"op", L"sp", L"lyric", L"compos", L"arrang", L"produc", L"mix", L"master",
        L"vocal", L"record", L"guitar", L"bass", L"drum", L"keyboard", L"string", L"publish"};
    for (const wchar_t* keyword : kKeywords) {
        if (key.find(keyword) != std::wstring::npos)
            return true;
    }
    return index < 8 && key.size() <= 8;
}

enum class LyricScript { None, Chinese, Japanese, Korean, Latin, Other };

// 按正文（排除歌名、歌手和署名信息行）的文字占比判断主要语言。
LyricScript detectScript(const std::vector<LyricLine>& lines) {
    size_t han = 0;
    size_t kana = 0;
    size_t hangul = 0;
    size_t latin = 0;
    size_t other = 0;
    for (size_t i = 0; i < lines.size(); ++i) {
        const std::wstring& text = lines[i].text;
        if (text.empty() || isMetadataLine(text, i))
            continue;
        for (const wchar_t c : text) {
            if (isKana(c))
                ++kana;
            else if (isHangul(c))
                ++hangul;
            else if (isHan(c))
                ++han;
            else if (isLatin(c))
                ++latin;
            else if (isOtherScript(c))
                ++other;
        }
    }
    const size_t total = han + kana + hangul + latin + other;
    if (total == 0)
        return LyricScript::None;
    if (hangul >= 3 && hangul * 5 >= total)
        return LyricScript::Korean;
    if (kana >= 3 && kana * 10 >= han + kana)
        return LyricScript::Japanese;
    if (han * 2 >= total)
        return LyricScript::Chinese;
    return latin >= other ? LyricScript::Latin : LyricScript::Other;
}

// AI 翻译固定输出简体中文；缓存文件名沿用原「zh-Hans」目标语言标识，保持已有缓存可用。
constexpr char kTranslationLanguageCode[] = "zh-Hans";

std::string dialectInstruction(AiTranslationStyle style) {
    switch (style) {
    case AiTranslationStyle::Cantonese:
        return "粤语（广东话）口语表达：使用地道的粤语书面用字（如嘅、咗、唔、佢、喺、啲），"
               "符合粤语语序和习惯说法";
    case AiTranslationStyle::Northeastern:
        return "东北话口语表达：以普通话为基础，自然融入东北方言常用词汇和语气（如啥、咋、嘎哈、"
               "唠嗑、贼、老），保持口语化但不要生硬堆砌";
    case AiTranslationStyle::Shanghainese:
        return "上海话口语表达：使用上海话常用词汇和通行写法（如阿拉、侬、伊、个、勿、老），"
               "避免生僻本字和拼音";
    case AiTranslationStyle::Hokkien:
        return "闽南语（台语）口语表达：使用闽南语常用汉字写法（如阮、恁、伊、毋、袂、佮、啥物），"
               "避免生僻本字、白话字罗马拼音和注音";
    case AiTranslationStyle::Teochew:
        return "潮汕话口语表达：使用潮汕话常用汉字写法（如我人、汝、伊、唔、个、物、乜），"
               "避免生僻本字和拼音";
    case AiTranslationStyle::Jinan:
        return "山东济南话口语表达：使用济南方言常用词汇和语气（如俺、恁、啥、咋、杠赛来、草鸡、"
               "夜来），带出济南话的说话味道，避免生僻本字和拼音";
    case AiTranslationStyle::Chengdu:
        return "四川成都话口语表达：使用成都方言常用词汇和语气（如啥子、咋个、巴适、安逸、莫得、"
               "要得、晓得），避免生僻本字和拼音";
    case AiTranslationStyle::Wuhan:
        return "湖北武汉话口语表达：使用武汉方言常用词汇和语气（如么样、么斯、冇得、蛮、伢、"
               "晓得），避免生僻本字和拼音";
    case AiTranslationStyle::Changsha:
        return "湖南长沙话口语表达：使用长沙方言常用词汇和语气（如么子、冇得、咯、啰、霸得蛮、"
               "策），避免生僻本字和拼音";
    case AiTranslationStyle::Hefei:
        return "安徽合肥话口语表达：使用合肥方言常用词汇和语气（如啥、么、可、得劲、"
               "照（行、可以）），避免生僻本字和拼音";
    default:
        return {};
    }
}

std::wstring cachePath(const AiSecondaryRequest& request, uint64_t contentHash) {
    // 模型名按码元直接续接在内容哈希后，不追加字段分隔；改动会使已有缓存失效。
    uint64_t hash = contentHash;
    for (const wchar_t c : request.service.model) {
        hash ^= static_cast<uint16_t>(c);
        hash *= 1099511628211ull;
    }
    std::wstring suffix;
    if (request.kind == AiSecondaryKind::Translation)
        suffix = L"-translation-" + lyric_detail::toWide(kTranslationLanguageCode) + L"-" +
                 lyric_detail::toWide(aiTranslationStyleCode(request.style));
    else
        suffix = L"-romanization";
    return ai_chat::cacheFilePath(request.cacheDir, hash, suffix);
}

bool loadCache(const std::wstring& path, const std::wstring& expectedModel, size_t lineCount,
               std::vector<std::wstring>& out) {
    try {
        std::ifstream file(std::filesystem::path(path), std::ios::binary);
        if (!file)
            return false;
        const json value = json::parse(file, nullptr, false);
        if (value.is_discarded() || !value.is_object() || value.value("version", 0) != kCacheVersion ||
            lyric_detail::toWide(value.value("model", std::string())) != expectedModel ||
            !value.contains("lines") || !value["lines"].is_array() ||
            value["lines"].size() != lineCount)
            return false;
        std::vector<std::wstring> lines;
        lines.reserve(lineCount);
        for (const auto& item : value["lines"]) {
            if (!item.is_string())
                return false;
            lines.push_back(lyric_detail::toWide(item.get<std::string>()));
        }
        out = std::move(lines);
        cache_cleanup::touchFileMtimeIfStale(path);
        return true;
    } catch (...) {
        return false;
    }
}

void saveCache(const std::wstring& path, const AiSecondaryRequest& request,
               const std::vector<std::wstring>& lines) {
    try {
        std::filesystem::create_directories(std::filesystem::path(path).parent_path());
        json value;
        value["version"] = kCacheVersion;
        value["kind"] = request.kind == AiSecondaryKind::Translation ? "translation" : "romanization";
        if (request.kind == AiSecondaryKind::Translation) {
            value["language"] = kTranslationLanguageCode;
            value["style"] = aiTranslationStyleCode(request.style);
        }
        value["model"] = lyric_detail::toUtf8(request.service.model);
        value["title"] = lyric_detail::toUtf8(request.title);
        value["artist"] = lyric_detail::toUtf8(request.artist);
        json array = json::array();
        for (const auto& line : lines)
            array.push_back(lyric_detail::toUtf8(line));
        value["lines"] = std::move(array);
        ai_chat::writeFileAtomic(path, value.dump(2, ' ', false, json::error_handler_t::replace));
    } catch (...) {
    }
}

std::string systemPrompt(const AiSecondaryRequest& request) {
    const std::string format =
        "只输出 JSON 对象，格式为 {\"lines\":[{\"i\":行号,\"text\":\"结果\"}]}，"
        "必须包含输入中的全部行号，不要输出 Markdown 代码块或其他说明。";
    if (request.kind == AiSecondaryKind::Translation) {
        const std::string rules =
            "每行独立对应，不合并、不拆分、不添加解释。作词、作曲、编曲、制作人等署名信息行，";
        if (isDialectTranslationStyle(request.style)) {
            return "你是熟悉中国各地方言的歌词译者。把用户提供的每行歌词翻译成" +
                   dialectInstruction(request.style) +
                   "，使用简体字书写，译文贴合歌词语境和情绪，意思与原文一致。" + rules +
                   "以及原本就是中文的行，text 返回空字符串。" + format;
        }
        const std::string style =
            request.style == AiTranslationStyle::Poetic
                ? "富有诗意的译文：讲究意境、凝练和节奏感，可适度押韵，但不得偏离原意或增删内容"
                : "自然、准确的标准译文，贴合歌词语境";
        return "你是专业的歌词翻译。把用户提供的每行歌词翻译成简体中文，给出" + style + "。" +
               rules + "以及原本就是中文的行，text 返回空字符串。" + format;
    }
    return "你为歌词逐行标注罗马音：日语使用平文式罗马字（Hepburn），韩语使用国语罗马字表记法"
           "（Revised Romanization），音节或单词之间用空格分隔，只转写读音，不翻译含义，"
           "行内的英文单词保持原样。作词、作曲等署名信息行以及没有日语或韩语内容的行，"
           "text 返回空字符串。" + format;
}

int64_t fetchFromService(const AiSecondaryRequest& request, const std::vector<size_t>& requested,
                         std::atomic<bool>& shutdown, const std::atomic<bool>& cancel,
                         AiSecondaryResult& result) {
    json input;
    input["title"] = lyric_detail::toUtf8(request.title);
    input["artist"] = lyric_detail::toUtf8(request.artist);
    json lines = json::array();
    for (const size_t index : requested) {
        json item;
        item["i"] = index;
        item["text"] = lyric_detail::toUtf8(request.lines[index]);
        lines.push_back(std::move(item));
    }
    input["lines"] = std::move(lines);

    json systemMessage;
    systemMessage["role"] = "system";
    systemMessage["content"] = systemPrompt(request);
    json userMessage;
    userMessage["role"] = "user";
    userMessage["content"] = input.dump(-1, ' ', false, json::error_handler_t::replace);
    json body;
    body["model"] = lyric_detail::toUtf8(request.service.model);
    body["messages"] = json::array();
    body["messages"].push_back(std::move(systemMessage));
    body["messages"].push_back(std::move(userMessage));

    const HttpResponse response = postChatCompletion(
        request.service, body, shutdown, ai_chat::kDefaultRequestTimeoutMs, &cancel);
    result.httpStatus = response.statusCode;
    result.networkError = static_cast<int>(response.curlResult);
    std::string content;
    result.error = responseContent(response, content);
    if (!result.error.empty())
        return response.retryAfterMs;
    if (!ai_secondary::parseLineResponse(content, request.lines.size(), requested, result.lines)) {
        result.lines.clear();
        result.error = L"AI 返回的行数或格式与歌词不一致";
        return response.retryAfterMs;
    }
    result.ok = true;
    return response.retryAfterMs;
}

} // namespace

namespace ai_secondary {

bool eligible(const std::vector<LyricLine>& lines, AiSecondaryKind kind) {
    const LyricScript script = detectScript(lines);
    if (kind == AiSecondaryKind::Romanization)
        return script == LyricScript::Japanese || script == LyricScript::Korean;
    return script != LyricScript::None && script != LyricScript::Chinese;
}

uint64_t contentHash(const std::vector<LyricLine>& lines) {
    uint64_t hash = ai_chat::kCacheHashSeed;
    for (const auto& line : lines)
        hash = ai_chat::hashCacheField(hash, line.text);
    return hash;
}

uint64_t contentHash(const std::vector<std::wstring>& lines) {
    uint64_t hash = ai_chat::kCacheHashSeed;
    for (const auto& line : lines)
        hash = ai_chat::hashCacheField(hash, line);
    return hash;
}

bool parseModelList(const std::string& body, std::vector<AiModelInfo>& out) {
    const json value = json::parse(body, nullptr, false);
    if (value.is_discarded())
        return false;
    const json* items = nullptr;
    if (value.is_object() && value.contains("data") && value["data"].is_array())
        items = &value["data"];
    else if (value.is_array())
        items = &value;
    if (!items)
        return false;
    auto stringOf = [](const json& item, const char* key) {
        if (item.is_object() && item.contains(key) && item[key].is_string())
            return trimmed(lyric_detail::toWide(item[key].get<std::string>()));
        return std::wstring();
    };
    std::vector<AiModelInfo> models;
    for (const auto& item : *items) {
        AiModelInfo model;
        if (item.is_string()) {
            model.id = trimmed(lyric_detail::toWide(item.get<std::string>()));
        } else {
            model.id = stringOf(item, "id");
            model.name = stringOf(item, "display_name");
            if (model.name.empty())
                model.name = stringOf(item, "name");
            model.group = stringOf(item, "owned_by");
        }
        if (model.id.empty())
            continue;
        if (const size_t slash = model.id.find(L'/'); slash != std::wstring::npos && slash > 0)
            model.group = model.id.substr(0, slash);
        if (model.name == model.id)
            model.name.clear();
        const bool duplicate = std::any_of(models.begin(), models.end(), [&](const AiModelInfo& m) {
            return m.id == model.id;
        });
        if (!duplicate)
            models.push_back(std::move(model));
    }
    out = std::move(models);
    return true;
}

bool parseLineResponse(const std::string& content, size_t lineCount,
                       const std::vector<size_t>& requested, std::vector<std::wstring>& out) {
    const size_t begin = content.find('{');
    const size_t end = content.rfind('}');
    if (begin == std::string::npos || end == std::string::npos || end < begin)
        return false;
    const json value = json::parse(content.substr(begin, end - begin + 1), nullptr, false);
    if (value.is_discarded() || !value.is_object() || !value.contains("lines") ||
        !value["lines"].is_array())
        return false;
    std::vector<std::wstring> lines(lineCount);
    std::vector<bool> seen(lineCount, false);
    for (const auto& item : value["lines"]) {
        if (!item.is_object() || !item.contains("i") || !item.contains("text") ||
            !item["text"].is_string())
            continue;
        const json& indexValue = item["i"];
        long long index = -1;
        if (indexValue.is_number_integer())
            index = indexValue.get<long long>();
        else if (indexValue.is_string())
            index = std::strtoll(indexValue.get<std::string>().c_str(), nullptr, 10);
        if (index < 0 || static_cast<size_t>(index) >= lineCount)
            continue;
        lines[static_cast<size_t>(index)] =
            trimmed(lyric_detail::toWide(item["text"].get<std::string>()));
        seen[static_cast<size_t>(index)] = true;
    }
    for (const size_t index : requested) {
        if (index >= lineCount || !seen[index])
            return false;
    }
    out = std::move(lines);
    return true;
}

bool loadApiKey(std::wstring& apiKey) {
    std::string blob;
    if (!credential_store::read(kApiKeyTarget, blob)) {
        apiKey.clear();
        return false;
    }
    apiKey = lyric_detail::toWide(blob);
    return !apiKey.empty();
}

bool saveApiKey(const std::wstring& apiKey) {
    const std::wstring value = trimmed(apiKey);
    if (value.empty()) {
        credential_store::remove(kApiKeyTarget);
        return true;
    }
    return credential_store::write(kApiKeyTarget, lyric_detail::toUtf8(value));
}

} // namespace ai_secondary

struct AiSecondaryLyricProvider::Impl {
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

AiSecondaryLyricProvider::AiSecondaryLyricProvider(AiRequestScheduler* scheduler)
    : impl_(std::make_unique<Impl>(scheduler)) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
}

AiSecondaryLyricProvider::~AiSecondaryLyricProvider() = default;

void AiSecondaryLyricProvider::cancelRequest(uint64_t id) {
    if (impl_ && impl_->scheduler)
        impl_->scheduler->cancel(id);
}

uint64_t AiSecondaryLyricProvider::requestAsync(AiSecondaryRequest request, ResultCallback cb,
                                                AiRequestPriority priority) {
    AiRequestScheduler* scheduler = impl_->scheduler;
    auto sharedReq = std::make_shared<AiSecondaryRequest>(std::move(request));
    auto sharedCb = std::make_shared<ResultCallback>(std::move(cb));
    const auto started = std::chrono::steady_clock::now();
    return scheduler->submit([scheduler, sharedReq, sharedCb, started, priority](
                                 uint64_t, const std::atomic<bool>& cancel)
                                 -> std::optional<AiScheduledTask> {
        auto emit = [&](AiSecondaryResult result) {
            result.elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - started)
                                   .count();
            runtime_log::writef(L"[lyric][ai] kind=%ls result=%ls source=%ls lines=%zu "
                                L"elapsed=%lldms http=%ld curl=%d error=\"%ls\"",
                                sharedReq->kind == AiSecondaryKind::Translation ? L"translation"
                                                                                : L"romanization",
                                result.ok ? L"success" : L"failed",
                                result.fromCache ? L"cache" : L"service", sharedReq->lines.size(),
                                static_cast<long long>(result.elapsedMs), result.httpStatus,
                                result.networkError, result.error.c_str());
            if (!scheduler->shutdownFlag().load() && !cancel.load() && sharedCb && *sharedCb)
                (*sharedCb)(std::move(result));
        };
        std::vector<size_t> requested;
        for (size_t i = 0; i < sharedReq->lines.size(); ++i) {
            if (!trimmed(sharedReq->lines[i]).empty())
                requested.push_back(i);
        }
        const std::wstring path =
            cachePath(*sharedReq, ai_secondary::contentHash(sharedReq->lines));
        if (requested.empty()) {
            AiSecondaryResult result;
            result.error = L"没有可处理的歌词";
            emit(std::move(result));
            return std::nullopt;
        }
        try {
            AiSecondaryResult cached;
            if (!path.empty() && loadCache(path, sharedReq->service.model, sharedReq->lines.size(),
                                           cached.lines)) {
                cached.ok = true;
                cached.fromCache = true;
                emit(std::move(cached));
                return std::nullopt;
            }
        } catch (...) {
        }
        AiScheduledTask task;
        task.priority = priority;
        task.serviceKey = ai_chat::normalizeServiceKey(sharedReq->service.baseUrl);
        task.maxRateLimitRetries = 1;
        task.run = [scheduler, sharedReq, sharedCb, path, requested = std::move(requested),
                    started](const std::atomic<bool>& taskCancel,
                             bool isFinalAttempt) -> AiScheduledOutcome {
            AiSecondaryResult result;
            int64_t retryAfterMs = 0;
            try {
                retryAfterMs = fetchFromService(*sharedReq, requested, scheduler->shutdownFlag(),
                                                taskCancel, result);
                if (result.ok && !path.empty() && !scheduler->shutdownFlag().load() &&
                    !taskCancel.load())
                    saveCache(path, *sharedReq, result.lines);
            } catch (...) {
                result = {};
                result.error = L"AI 补全失败";
            }
            const AiScheduledOutcome outcome{result.httpStatus, retryAfterMs};
            if (result.httpStatus == 429 && !isFinalAttempt)
                return outcome;
            result.elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - started)
                                   .count();
            runtime_log::writef(L"[lyric][ai] kind=%ls result=%ls source=%ls lines=%zu "
                                L"elapsed=%lldms http=%ld curl=%d error=\"%ls\"",
                                sharedReq->kind == AiSecondaryKind::Translation ? L"translation"
                                                                                : L"romanization",
                                result.ok ? L"success" : L"failed",
                                result.fromCache ? L"cache" : L"service", sharedReq->lines.size(),
                                static_cast<long long>(result.elapsedMs), result.httpStatus,
                                result.networkError, result.error.c_str());
            if (!scheduler->shutdownFlag().load() && !taskCancel.load() && sharedCb && *sharedCb)
                (*sharedCb)(std::move(result));
            return outcome;
        };
        return task;
    });
}

void AiSecondaryLyricProvider::listModelsAsync(AiServiceConfig service, ModelListCallback cb) {
    AiRequestScheduler* scheduler = impl_->scheduler;
    auto sharedService = std::make_shared<AiServiceConfig>(std::move(service));
    auto sharedCb = std::make_shared<ModelListCallback>(std::move(cb));
    scheduler->submit([scheduler, sharedService, sharedCb](uint64_t, const std::atomic<bool>&)
                          -> std::optional<AiScheduledTask> {
        AiScheduledTask task;
        task.priority = AiRequestPriority::High;
        task.serviceKey = ai_chat::normalizeServiceKey(sharedService->baseUrl);
        task.run = [scheduler, sharedService, sharedCb](const std::atomic<bool>& taskCancel,
                                                        bool) -> AiScheduledOutcome {
            AiModelListResult result;
            AiScheduledOutcome outcome{};
            try {
                const HttpResponse response = ai_chat::performRequest(
                    *sharedService, ai_chat::modelsUrl(sharedService->baseUrl), nullptr,
                    scheduler->shutdownFlag(), ai_chat::kDefaultRequestTimeoutMs, &taskCancel);
                outcome = {response.statusCode, response.retryAfterMs};
                result.error = transportError(response);
                if (result.error.empty()) {
                    if (!ai_secondary::parseModelList(response.body, result.models))
                        result.error = L"模型列表格式无法识别";
                    else if (result.models.empty())
                        result.error = L"接口没有返回可用模型";
                    else
                        result.ok = true;
                }
                runtime_log::writef(L"[lyric][ai] list-models result=%ls count=%zu http=%ld curl=%d",
                                    result.ok ? L"success" : L"failed", result.models.size(),
                                    response.statusCode, static_cast<int>(response.curlResult));
            } catch (...) {
                result = {};
                result.error = L"获取模型列表失败";
            }
            if (!scheduler->shutdownFlag().load() && sharedCb && *sharedCb)
                (*sharedCb)(std::move(result));
            return outcome;
        };
        return task;
    });
}

void AiSecondaryLyricProvider::testConnectionAsync(AiServiceConfig service,
                                                   ConnectionCallback cb) {
    AiRequestScheduler* scheduler = impl_->scheduler;
    auto sharedService = std::make_shared<AiServiceConfig>(std::move(service));
    auto sharedCb = std::make_shared<ConnectionCallback>(std::move(cb));
    scheduler->submit([scheduler, sharedService, sharedCb](uint64_t, const std::atomic<bool>&)
                          -> std::optional<AiScheduledTask> {
        AiScheduledTask task;
        task.priority = AiRequestPriority::High;
        task.serviceKey = ai_chat::normalizeServiceKey(sharedService->baseUrl);
        task.run = [scheduler, sharedService, sharedCb](const std::atomic<bool>& taskCancel,
                                                        bool) -> AiScheduledOutcome {
            AiConnectionResult result;
            AiScheduledOutcome outcome{};
            try {
                json message;
                message["role"] = "user";
                message["content"] = "ping";
                json body;
                body["model"] = lyric_detail::toUtf8(sharedService->model);
                body["messages"] = json::array();
                body["messages"].push_back(std::move(message));
                const HttpResponse response =
                    postChatCompletion(*sharedService, body, scheduler->shutdownFlag(),
                                       ai_chat::kDefaultRequestTimeoutMs, &taskCancel);
                outcome = {response.statusCode, response.retryAfterMs};
                std::string content;
                const std::wstring error = responseContent(response, content);
                result.ok = error.empty();
                result.message = result.ok ? L"连接成功" : error;
                runtime_log::writef(L"[lyric][ai] connection-test result=%ls http=%ld curl=%d",
                                    result.ok ? L"success" : L"failed", response.statusCode,
                                    static_cast<int>(response.curlResult));
            } catch (...) {
                result.message = L"连接测试失败";
            }
            if (!scheduler->shutdownFlag().load() && sharedCb && *sharedCb)
                (*sharedCb)(std::move(result));
            return outcome;
        };
        return task;
    });
}
