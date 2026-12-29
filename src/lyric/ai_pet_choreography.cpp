#include "lyric/ai_pet_choreography.h"

#include "logging/runtime_logger.h"
#include "lyric/ai_chat_client.h"
#include "lyric/ai_request_scheduler.h"
#include "lyric/lyric_http.h"
#include "util/cache_cleanup.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string_view>
#include <utility>

namespace {

using json = nlohmann::json;

// 枚举或提示词变化时递增，已缓存的歌曲按新规则重新判定。
constexpr int kCacheVersion = 1;
constexpr size_t kMaxMoments = 24;
constexpr size_t kMaxLoops = 4;
constexpr size_t kMaxAccents = 2;

template <typename Enum> struct Code {
    Enum value;
    const char* code;
};

constexpr Code<PetSongStyle> kStyleCodes[] = {
    {PetSongStyle::Pop, "pop"},           {PetSongStyle::Rock, "rock"},
    {PetSongStyle::Ballad, "ballad"},     {PetSongStyle::Electronic, "electronic"},
    {PetSongStyle::Folk, "folk"},         {PetSongStyle::Rap, "rap"},
    {PetSongStyle::Classical, "classical"}, {PetSongStyle::Other, "other"},
};

constexpr Code<PetSongTempo> kTempoCodes[] = {
    {PetSongTempo::Slow, "slow"},
    {PetSongTempo::Mid, "mid"},
    {PetSongTempo::Fast, "fast"},
};

constexpr Code<PetMood> kMoodCodes[] = {
    {PetMood::Neutral, "neutral"},     {PetMood::Tender, "tender"},
    {PetMood::Groove, "groove"},       {PetMood::Nostalgic, "nostalgic"},
    {PetMood::Lonely, "lonely"},       {PetMood::Sad, "sad"},
    {PetMood::Sweet, "sweet"},         {PetMood::Hopeful, "hopeful"},
    {PetMood::Excited, "excited"},     {PetMood::Anthem, "anthem"},
    {PetMood::Rock, "rock"},           {PetMood::Playful, "playful"},
};

constexpr Code<PetMoment> kMomentCodes[] = {
    {PetMoment::Confession, "confession"}, {PetMoment::Shy, "shy"},
    {PetMoment::Tears, "tears"},           {PetMoment::Sigh, "sigh"},
    {PetMoment::Cheer, "cheer"},           {PetMoment::Twist, "twist"},
    {PetMoment::Climax, "climax"},         {PetMoment::Joy, "joy"},
    {PetMoment::Anger, "anger"},           {PetMoment::Funny, "funny"},
};

constexpr Code<PetLoop> kLoopCodes[] = {
    {PetLoop::Dreamy, "dreamy"},     {PetLoop::Nod, "nod"},
    {PetLoop::Chin, "chin"},         {PetLoop::Curl, "curl"},
    {PetLoop::Cheer, "cheer"},       {PetLoop::Headbang, "headbang"},
    {PetLoop::Guitar, "guitar"},     {PetLoop::Hum, "hum"},
    {PetLoop::Conduct, "conduct"},   {PetLoop::Sway, "sway"},
    {PetLoop::Sing, "sing"},         {PetLoop::Dance, "dance"},
};

// 无歌词时只允许不依赖具体歌词语境的点缀动作。
constexpr PetMoment kInstrumentalAccents[] = {
    PetMoment::Joy, PetMoment::Climax, PetMoment::Sigh,
    PetMoment::Confession, PetMoment::Funny, PetMoment::Twist,
};

template <typename Enum, size_t N>
bool lookup(const Code<Enum> (&codes)[N], const json& value, Enum& out) {
    if (!value.is_string())
        return false;
    const std::string name = value.get<std::string>();
    for (const auto& item : codes) {
        if (name == item.code) {
            out = item.value;
            return true;
        }
    }
    return false;
}

bool readUnsigned(const json& item, const char* key, uint64_t& out) {
    if (!item.contains(key) || !item[key].is_number_unsigned())
        return false;
    out = item[key].get<uint64_t>();
    return true;
}

uint8_t readLevel(const json& item, const char* key, uint8_t fallback, uint8_t low,
                  uint8_t high) {
    uint64_t value = 0;
    if (!readUnsigned(item, key, value))
        return fallback;
    return static_cast<uint8_t>(std::clamp<uint64_t>(value, low, high));
}

bool containsAsciiInsensitive(std::wstring_view text, std::wstring_view needle) {
    auto lower = [](wchar_t c) { return (c >= L'A' && c <= L'Z') ? c + 32 : c; };
    if (needle.size() > text.size())
        return false;
    for (size_t i = 0; i + needle.size() <= text.size(); ++i) {
        size_t j = 0;
        while (j < needle.size() && lower(text[i + j]) == needle[j])
            ++j;
        if (j == needle.size())
            return true;
    }
    return false;
}

bool instrumentalHint(const std::wstring& text) {
    constexpr std::wstring_view hints[] = {
        L"纯音乐", L"純音樂", L"请欣赏", L"請欣賞", L"无歌词", L"無歌詞", L"instrumental",
    };
    return std::any_of(std::begin(hints), std::end(hints), [&](std::wstring_view hint) {
        return containsAsciiInsensitive(text, hint);
    });
}

bool creditLine(const std::wstring& text) {
    return text.find(L':') != std::wstring::npos || text.find(L'：') != std::wstring::npos;
}

// 按模型、请求模式、歌名、歌手以及歌词原文（无歌词模式为专辑）区分缓存。
std::wstring cachePath(const AiPetChoreographyRequest& request) {
    uint64_t hash = ai_chat::hashCacheField(ai_chat::kCacheHashSeed, request.service.model);
    hash = ai_chat::hashCacheField(hash, request.instrumental ? L"instrumental" : L"lyrics");
    hash = ai_chat::hashCacheField(hash, request.title);
    hash = ai_chat::hashCacheField(hash, request.artist);
    if (request.instrumental)
        hash = ai_chat::hashCacheField(hash, request.album);
    for (const auto& line : request.lines)
        hash = ai_chat::hashCacheField(hash, line);
    return ai_chat::cacheFilePath(request.cacheDir, hash, L"-pet");
}

// 缓存保存模型回复原文，读取时按同一规则重新解析，保证与联网结果一致。
bool loadCache(const std::wstring& path, const AiPetChoreographyRequest& request,
               AiPetChoreographyResult& result) {
    try {
        std::ifstream file(std::filesystem::path(path), std::ios::binary);
        if (!file)
            return false;
        const std::string content{std::istreambuf_iterator<char>(file),
                                  std::istreambuf_iterator<char>()};
        const json value = json::parse(content, nullptr, false);
        if (value.is_discarded() || !value.is_object() ||
            value.value("version", 0) != kCacheVersion || !value.contains("content") ||
            !value["content"].is_string())
            return false;
        if (!ai_pet_choreography::parseResponse(value["content"].get<std::string>(),
                                                request.instrumental, request.lines.size(),
                                                result.choreography))
            return false;
        cache_cleanup::touchFileMtimeIfStale(path);
        return true;
    } catch (...) {
        return false;
    }
}

void saveCache(const std::wstring& path, const AiPetChoreographyRequest& request,
               const std::string& content) {
    try {
        std::filesystem::create_directories(std::filesystem::path(path).parent_path());
        json value;
        value["version"] = kCacheVersion;
        value["model"] = lyric_detail::toUtf8(request.service.model);
        value["content"] = content;
        ai_chat::writeFileAtomic(path, value.dump(-1, ' ', false, json::error_handler_t::replace));
    } catch (...) {
    }
}

constexpr char kLyricsRuleBody[] =
    "choreography 对象用于伴听宠物随歌曲情绪编排动作，包含以下字段："
    "style 曲风，只能取 pop、rock、ballad、electronic、folk、rap、classical、other；"
    "tempo 速度感，只能取 slow、mid、fast；"
    "sections 按顺序排列且互不重叠的段落，from 与 to 为闭区间行号，不必覆盖每一行，相邻且情绪"
    "相同的行合并为一段；mood 只能取 tender 温柔治愈、groove 轻快律动、nostalgic 思念怀旧、"
    "lonely 孤独、sad 伤感、sweet 甜蜜、hopeful 励志希望、excited 兴奋欢快、anthem 热血燃、"
    "rock 宣泄摇滚、playful 俏皮搞怪、neutral 平静或无法判断；energy 为该段情绪强度，取 0 到 3 的"
    "整数。"
    "moments 为整首歌中少量最有表现力的关键行，不超过 12 个，宁缺毋滥；line 为行号；kind 只能取 "
    "confession 告白或表达爱意、shy 害羞暧昧、tears 落泪或最伤感的一句、sigh 叹息或释怀、"
    "cheer 励志打气、twist 歌词转折或变奏、climax 情绪爆发（常在副歌第一句）、joy 欢快的高潮、"
    "anger 愤怒控诉、funny 搞笑；strength 为表现力，取 1 到 3 的整数。"
    "choreography 结构示例：{\"style\":\"pop\",\"tempo\":\"mid\",\"sections\":[{\"from\":0,"
    "\"to\":7,\"mood\":\"tender\",\"energy\":1}],\"moments\":[{\"line\":12,\"kind\":\"confession\","
    "\"strength\":2}]}。";

constexpr char kInstrumentalRuleBody[] =
    "choreography 对象用于无歌词/纯音乐场景下挑选伴听宠物动作，不认识这首歌时 loops 输出空数组，"
    "不要编造，包含以下字段："
    "style 曲风，只能取 pop、rock、ballad、electronic、folk、rap、classical、other；"
    "tempo 速度感，只能取 slow、mid、fast；"
    "loops 从以下循环动作中选 2 到 4 个并给出 1 到 5 的整数权重 weight：dreamy 闭眼沉醉、"
    "nod 跟拍点头、chin 托腮发呆、curl 抱膝缩团、cheer 举手摇摆、headbang 甩头摇滚、"
    "guitar 空气吉他、hum 哼歌吹口哨、conduct 指挥、sway 左右摇摆、sing 唱歌、dance 跳舞；"
    "accents 最多 2 个偶尔出现的点缀动作，只能取 joy 转圈、climax 蓄力起跳、sigh 叹气、"
    "confession 比心、funny 笑弯腰、twist 惊讶。"
    "choreography 结构示例：{\"style\":\"classical\",\"tempo\":\"slow\",\"loops\":[{\"loop\":"
    "\"conduct\",\"weight\":3}],\"accents\":[\"sigh\"]}。";

constexpr char kLyricsPrompt[] =
    "你为任务栏上的伴听宠物编排随歌曲情绪变化的动作。输入包含歌名 title、歌手 artist、时长 "
    "durationSec（可能缺失）和全部歌词 lines（行号 i 与原文 text）。请先通读整首歌，理解主题和"
    "每段的情绪；只有在确实了解这首歌的创作背景时，才用背景校正整体情绪，不了解时只依据歌词，"
    "不要编造背景。输出以下字段："
    "style 曲风，只能取 pop、rock、ballad、electronic、folk、rap、classical、other；"
    "tempo 速度感，只能取 slow、mid、fast；"
    "sections 按顺序排列且互不重叠的段落，from 与 to 为闭区间行号，不必覆盖每一行，相邻且情绪"
    "相同的行合并为一段；mood 只能取 tender 温柔治愈、groove 轻快律动、nostalgic 思念怀旧、"
    "lonely 孤独、sad 伤感、sweet 甜蜜、hopeful 励志希望、excited 兴奋欢快、anthem 热血燃、"
    "rock 宣泄摇滚、playful 俏皮搞怪、neutral 平静或无法判断；energy 为该段情绪强度，取 0 到 3 的"
    "整数。"
    "moments 为整首歌中少量最有表现力的关键行，不超过 12 个，宁缺毋滥；line 为行号；kind 只能取 "
    "confession 告白或表达爱意、shy 害羞暧昧、tears 落泪或最伤感的一句、sigh 叹息或释怀、"
    "cheer 励志打气、twist 歌词转折或变奏、climax 情绪爆发（常在副歌第一句）、joy 欢快的高潮、"
    "anger 愤怒控诉、funny 搞笑；strength 为表现力，取 1 到 3 的整数。"
    "只输出 JSON 对象，格式为 {\"style\":\"pop\",\"tempo\":\"mid\",\"sections\":[{\"from\":0,"
    "\"to\":7,\"mood\":\"tender\",\"energy\":1}],\"moments\":[{\"line\":12,\"kind\":\"confession\","
    "\"strength\":2}]}，不要输出 Markdown 代码块或其他说明。";

constexpr char kInstrumentalPrompt[] =
    "你为任务栏上的伴听宠物挑选随歌曲播放的动作。输入只有歌名 title、歌手 artist、专辑 album "
    "和时长 durationSec（可能缺失），这首歌可能是纯音乐，也可能只是没有找到歌词。请结合你确知"
    "的创作背景、曲风和配器判断整体情绪；不认识这首歌时 loops 输出空数组，不要编造。输出以下字段："
    "style 曲风，只能取 pop、rock、ballad、electronic、folk、rap、classical、other；"
    "tempo 速度感，只能取 slow、mid、fast；"
    "loops 从以下循环动作中选 2 到 4 个并给出 1 到 5 的整数权重 weight：dreamy 闭眼沉醉、"
    "nod 跟拍点头、chin 托腮发呆、curl 抱膝缩团、cheer 举手摇摆、headbang 甩头摇滚、"
    "guitar 空气吉他、hum 哼歌吹口哨、conduct 指挥、sway 左右摇摆、sing 唱歌、dance 跳舞；"
    "accents 最多 2 个偶尔出现的点缀动作，只能取 joy 转圈、climax 蓄力起跳、sigh 叹气、"
    "confession 比心、funny 笑弯腰、twist 惊讶。"
    "只输出 JSON 对象，格式为 {\"style\":\"classical\",\"tempo\":\"slow\",\"loops\":[{\"loop\":"
    "\"conduct\",\"weight\":3}],\"accents\":[\"sigh\"]}，不要输出 Markdown 代码块或其他说明。";

int64_t fetchFromService(const AiPetChoreographyRequest& request, std::atomic<bool>& shutdown,
                         const std::atomic<bool>& cancel, AiPetChoreographyResult& result,
                         std::string& content) {
    json input;
    input["title"] = lyric_detail::toUtf8(request.title);
    input["artist"] = lyric_detail::toUtf8(request.artist);
    if (request.durationMs > 0)
        input["durationSec"] = request.durationMs / 1000;
    if (request.instrumental) {
        input["album"] = lyric_detail::toUtf8(request.album);
    } else {
        json lines = json::array();
        for (size_t i = 0; i < request.lines.size(); ++i) {
            if (!request.lines[i].empty())
                lines.push_back({{"i", i}, {"text", lyric_detail::toUtf8(request.lines[i])}});
        }
        input["lines"] = std::move(lines);
    }

    json systemMessage;
    systemMessage["role"] = "system";
    systemMessage["content"] = request.instrumental ? kInstrumentalPrompt : kLyricsPrompt;
    json userMessage;
    userMessage["role"] = "user";
    userMessage["content"] = input.dump(-1, ' ', false, json::error_handler_t::replace);
    json body;
    body["model"] = lyric_detail::toUtf8(request.service.model);
    body["messages"] = json::array();
    body["messages"].push_back(std::move(systemMessage));
    body["messages"].push_back(std::move(userMessage));

    const ai_chat::HttpResponse response = ai_chat::postChatCompletion(
        request.service, body, shutdown, ai_chat::kDefaultRequestTimeoutMs, &cancel);
    result.httpStatus = response.statusCode;
    result.networkError = static_cast<int>(response.curlResult);
    result.error = ai_chat::responseContent(response, content);
    if (!result.error.empty())
        return response.retryAfterMs;
    if (!ai_pet_choreography::parseResponse(content, request.instrumental, request.lines.size(),
                                            result.choreography)) {
        result.error = L"AI 返回的宠物编排格式无法识别";
        return response.retryAfterMs;
    }
    result.ok = true;
    return response.retryAfterMs;
}

} // namespace

namespace ai_pet_choreography {

std::wstring cachePath(const AiPetChoreographyRequest& request) { return ::cachePath(request); }
bool loadCache(const std::wstring& path, const AiPetChoreographyRequest& request,
               AiPetChoreographyResult& result) {
    return ::loadCache(path, request, result);
}
void saveCache(const std::wstring& path, const AiPetChoreographyRequest& request,
               const std::string& content) {
    ::saveCache(path, request, content);
}
const char* bundlePromptRule(bool instrumental) {
    return instrumental ? kInstrumentalRuleBody : kLyricsRuleBody;
}
int64_t fetchSingle(const AiPetChoreographyRequest& request, std::atomic<bool>& shutdown,
                    const std::atomic<bool>& cancel, AiPetChoreographyResult& result,
                    std::string& content) {
    return ::fetchFromService(request, shutdown, cancel, result, content);
}

bool instrumentalLyrics(const std::vector<LyricLine>& lines) {
    size_t content = 0;
    size_t hints = 0;
    for (const auto& line : lines) {
        const std::wstring text = ai_chat::trimmed(line.text);
        if (text.empty())
            continue;
        ++content;
        if (instrumentalHint(text))
            ++hints;
        else if (!creditLine(text))
            return false;
        if (content > 3)
            return false;
    }
    return content == 0 || hints > 0;
}

bool parseResponse(const std::string& content, bool instrumental, size_t lineCount,
                   PetChoreography& out) {
    out = {};
    out.instrumental = instrumental;
    const size_t begin = content.find('{');
    const size_t end = content.rfind('}');
    if (begin == std::string::npos || end == std::string::npos || end < begin)
        return false;
    const json value = json::parse(content.substr(begin, end - begin + 1), nullptr, false);
    if (value.is_discarded() || !value.is_object())
        return false;
    const char* requiredList = instrumental ? "loops" : "sections";
    if (!value.contains(requiredList) || !value[requiredList].is_array())
        return false;

    if (value.contains("style"))
        lookup(kStyleCodes, value["style"], out.style);
    if (value.contains("tempo"))
        lookup(kTempoCodes, value["tempo"], out.tempo);

    if (instrumental) {
        for (const auto& item : value["loops"]) {
            PetLoop loop{};
            if (!item.is_object() || !item.contains("loop") || !lookup(kLoopCodes, item["loop"], loop))
                continue;
            if (std::any_of(out.loops.begin(), out.loops.end(),
                            [&](const PetLoopWeight& entry) { return entry.loop == loop; }))
                continue;
            out.loops.push_back({loop, readLevel(item, "weight", 1, 1, 5)});
            if (out.loops.size() >= kMaxLoops)
                break;
        }
        if (value.contains("accents") && value["accents"].is_array()) {
            for (const auto& item : value["accents"]) {
                PetMoment kind{};
                if (!lookup(kMomentCodes, item, kind) ||
                    std::find(std::begin(kInstrumentalAccents), std::end(kInstrumentalAccents),
                              kind) == std::end(kInstrumentalAccents) ||
                    std::find(out.accents.begin(), out.accents.end(), kind) != out.accents.end())
                    continue;
                out.accents.push_back(kind);
                if (out.accents.size() >= kMaxAccents)
                    break;
            }
        }
        out.valid = !out.loops.empty();
        return true;
    }

    for (const auto& item : value["sections"]) {
        uint64_t from = 0;
        uint64_t to = 0;
        PetMood mood{};
        if (!item.is_object() || !readUnsigned(item, "from", from) ||
            !readUnsigned(item, "to", to) || from > to || to >= lineCount ||
            !item.contains("mood") || !lookup(kMoodCodes, item["mood"], mood))
            continue;
        out.sections.push_back({static_cast<uint32_t>(from), static_cast<uint32_t>(to), mood,
                                readLevel(item, "energy", 1, 0, 3)});
    }
    std::stable_sort(out.sections.begin(), out.sections.end(),
                     [](const PetSection& a, const PetSection& b) { return a.fromLine < b.fromLine; });
    // 重叠的段落保留先开始的一段。
    std::vector<PetSection> sections;
    for (const auto& section : out.sections) {
        if (!sections.empty() && section.fromLine <= sections.back().toLine)
            continue;
        sections.push_back(section);
    }
    out.sections = std::move(sections);

    if (value.contains("moments") && value["moments"].is_array()) {
        for (const auto& item : value["moments"]) {
            uint64_t line = 0;
            PetMoment kind{};
            if (!item.is_object() || !readUnsigned(item, "line", line) || line >= lineCount ||
                !item.contains("kind") || !lookup(kMomentCodes, item["kind"], kind))
                continue;
            if (std::any_of(out.moments.begin(), out.moments.end(),
                            [&](const PetMomentCue& cue) { return cue.line == line; }))
                continue;
            out.moments.push_back(
                {static_cast<uint32_t>(line), kind, readLevel(item, "strength", 1, 1, 3)});
            if (out.moments.size() >= kMaxMoments)
                break;
        }
        std::stable_sort(out.moments.begin(), out.moments.end(),
                         [](const PetMomentCue& a, const PetMomentCue& b) { return a.line < b.line; });
    }
    out.valid = !out.sections.empty() || !out.moments.empty();
    return true;
}

} // namespace ai_pet_choreography

struct AiPetChoreographyProvider::Impl {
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

AiPetChoreographyProvider::AiPetChoreographyProvider(AiRequestScheduler* scheduler)
    : impl_(std::make_unique<Impl>(scheduler)) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
}

AiPetChoreographyProvider::~AiPetChoreographyProvider() = default;

void AiPetChoreographyProvider::cancelRequest(uint64_t id) {
    if (impl_ && impl_->scheduler)
        impl_->scheduler->cancel(id);
}

uint64_t AiPetChoreographyProvider::requestAsync(AiPetChoreographyRequest request,
                                                 ResultCallback cb) {
    AiRequestScheduler* scheduler = impl_->scheduler;
    auto sharedReq = std::make_shared<AiPetChoreographyRequest>(std::move(request));
    auto sharedCb = std::make_shared<ResultCallback>(std::move(cb));
    const auto started = std::chrono::steady_clock::now();
    return scheduler->submit([scheduler, sharedReq, sharedCb, started](
                                 uint64_t, const std::atomic<bool>& cancel)
                                 -> std::optional<AiScheduledTask> {
        auto logAndEmit = [&](AiPetChoreographyResult result) {
            result.elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - started)
                                   .count();
            const PetChoreography& value = result.choreography;
            runtime_log::writef(L"[lyric][ai-pet] result=%ls source=%ls mode=%ls valid=%d "
                                L"sections=%zu moments=%zu loops=%zu elapsed=%lldms http=%ld "
                                L"curl=%d error=\"%ls\"",
                                result.ok ? L"success" : L"failed",
                                result.fromCache ? L"cache" : L"service",
                                sharedReq->instrumental ? L"instrumental" : L"lyrics",
                                value.valid ? 1 : 0, value.sections.size(), value.moments.size(),
                                value.loops.size(), static_cast<long long>(result.elapsedMs),
                                result.httpStatus, result.networkError, result.error.c_str());
            if (!scheduler->shutdownFlag().load() && !cancel.load() && sharedCb && *sharedCb)
                (*sharedCb)(std::move(result));
        };
        const std::wstring path = ai_pet_choreography::cachePath(*sharedReq);
        try {
            AiPetChoreographyResult cached;
            if (!path.empty() && ai_pet_choreography::loadCache(path, *sharedReq, cached)) {
                cached.ok = true;
                cached.fromCache = true;
                logAndEmit(std::move(cached));
                return std::nullopt;
            }
        } catch (...) {
        }
        AiScheduledTask task;
        task.priority = AiRequestPriority::Low;
        task.serviceKey = ai_chat::normalizeServiceKey(sharedReq->service.baseUrl);
        task.run = [scheduler, sharedReq, sharedCb, path,
                    started](const std::atomic<bool>& taskCancel, bool) -> AiScheduledOutcome {
            AiPetChoreographyResult result;
            int64_t retryAfterMs = 0;
            try {
                std::string content;
                retryAfterMs = ai_pet_choreography::fetchSingle(
                    *sharedReq, scheduler->shutdownFlag(), taskCancel, result, content);
                if (result.ok && !path.empty() && !scheduler->shutdownFlag().load() &&
                    !taskCancel.load())
                    ai_pet_choreography::saveCache(path, *sharedReq, content);
            } catch (...) {
                result = {};
                result.error = L"AI 宠物编排失败";
            }
            result.elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - started)
                                   .count();
            const PetChoreography& value = result.choreography;
            runtime_log::writef(L"[lyric][ai-pet] result=%ls source=%ls mode=%ls valid=%d "
                                L"sections=%zu moments=%zu loops=%zu elapsed=%lldms http=%ld "
                                L"curl=%d error=\"%ls\"",
                                result.ok ? L"success" : L"failed",
                                result.fromCache ? L"cache" : L"service",
                                sharedReq->instrumental ? L"instrumental" : L"lyrics",
                                value.valid ? 1 : 0, value.sections.size(), value.moments.size(),
                                value.loops.size(), static_cast<long long>(result.elapsedMs),
                                result.httpStatus, result.networkError, result.error.c_str());
            const AiScheduledOutcome outcome{result.httpStatus, retryAfterMs};
            if (!scheduler->shutdownFlag().load() && !taskCancel.load() && sharedCb && *sharedCb)
                (*sharedCb)(std::move(result));
            return outcome;
        };
        return task;
    });
}
