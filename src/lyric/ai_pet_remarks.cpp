#include "lyric/ai_pet_remarks.h"

#include "logging/runtime_logger.h"
#include "lyric/ai_chat_client.h"
#include "lyric/ai_request_scheduler.h"
#include "lyric/lyric_http.h"
#include "lyric/sources/qq_lyric_source.h"
#include "util/cache_cleanup.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <ctime>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string_view>
#include <utility>

namespace {

using json = nlohmann::json;

// 提示词或枚举变化时递增，已缓存的评论按新规则重新生成。
constexpr int kCacheVersion = 8;
// 评论与时段有关，同一首歌超过该时长后重新生成，并让 AI 避开上一批说过的话。
constexpr int64_t kCacheMaxAgeSec = 3 * 24 * 3600;
constexpr size_t kMaxRemarks = 12;
constexpr size_t kMaxAvoid = 8;

struct ToneInfo {
    PetRemarkTone tone;
    const char* code;
    const char* style;
};

constexpr ToneInfo kTones[] = {
    {PetRemarkTone::Gentle, "gentle", "温柔：陪伴和安慰，语气轻，不评判。"},
    {PetRemarkTone::Playful, "playful",
     "俏皮：玩梗、自嘲、撒娇，笑点落在你自己（宠物）身上，或落在“我们俩”身上。"},
    {PetRemarkTone::Snarky, "snarky",
     "毒舌：吐槽歌词和听众的听歌状态，嘴上嫌弃，底色是关心。只调侃歌曲、歌词和听歌状态；"
     "不评价歌手的唱功、长相或私生活，不说脏话，不涉及身份、政治和宗教，不贬低听众本人。"},
    {PetRemarkTone::Poetic, "poetic", "文艺：从歌里的意象出发写短句，不吐槽，也不说教。"},
    {PetRemarkTone::Chuuni, "chuuni", "中二：热血、夸张，把什么事都说成一场战斗。"},
};

struct TimingCode {
    PetRemarkTiming timing;
    const char* code;
};
constexpr TimingCode kTimingCodes[] = {
    {PetRemarkTiming::Opening, "opening"}, {PetRemarkTiming::AfterLine, "line"},
    {PetRemarkTiming::Interlude, "interlude"}, {PetRemarkTiming::Ending, "ending"},
    {PetRemarkTiming::Replay, "replay"},
};

struct FaceCode {
    PetRemarkFace face;
    const char* code;
};
constexpr FaceCode kFaceCodes[] = {
    {PetRemarkFace::Smile, "smile"},     {PetRemarkFace::Cross, "cross"},
    {PetRemarkFace::Star, "star"},       {PetRemarkFace::Teary, "teary"},
    {PetRemarkFace::Chin, "chin"},       {PetRemarkFace::Sigh, "sigh"},
    {PetRemarkFace::Cheer, "cheer"},     {PetRemarkFace::Laugh, "laugh"},
    {PetRemarkFace::Heart, "heart"},     {PetRemarkFace::Surprised, "surprised"},
};

const ToneInfo& toneInfo(PetRemarkTone tone) {
    for (const auto& info : kTones)
        if (info.tone == tone)
            return info;
    return kTones[0];
}

const char* toneCode(const std::optional<PetRemarkTone>& tone) {
    return tone ? toneInfo(*tone).code : "mixed";
}

// 语气对应的默认表情，AI 未给出或给出未知表情时使用。
PetRemarkFace defaultFace(PetRemarkTone tone) {
    switch (tone) {
    case PetRemarkTone::Playful:
        return PetRemarkFace::Cross;
    case PetRemarkTone::Snarky:
        return PetRemarkFace::Sigh;
    case PetRemarkTone::Poetic:
        return PetRemarkFace::Chin;
    case PetRemarkTone::Chuuni:
        return PetRemarkFace::Cheer;
    case PetRemarkTone::Gentle:
    default:
        return PetRemarkFace::Smile;
    }
}

std::wstring cleanText(std::wstring text) {
    std::replace(text.begin(), text.end(), L'\r', L' ');
    std::replace(text.begin(), text.end(), L'\n', L' ');
    return ai_chat::trimmed(text);
}

// 按模型、语气、时段、歌名、歌手、歌曲简介以及歌词原文（无歌词模式为专辑）区分缓存；
// 简介检索失败时与成功时分属不同缓存，检索恢复后按简介重新生成。
std::wstring cachePath(const AiPetRemarksRequest& request) {
    uint64_t hash = ai_chat::hashCacheField(ai_chat::kCacheHashSeed, request.service.model);
    hash = ai_chat::hashCacheField(hash, lyric_detail::toWide(toneCode(request.tone)));
    hash = ai_chat::hashCacheField(hash, request.context.daypart);
    hash = ai_chat::hashCacheField(hash, request.context.weekday);
    hash = ai_chat::hashCacheField(hash, request.context.festival);
    hash = ai_chat::hashCacheField(hash, request.instrumental ? L"instrumental" : L"lyrics");
    hash = ai_chat::hashCacheField(hash, request.title);
    hash = ai_chat::hashCacheField(hash, request.artist);
    hash = ai_chat::hashCacheField(hash, request.songIntro);
    if (request.instrumental)
        hash = ai_chat::hashCacheField(hash, request.album);
    for (const auto& line : request.lines)
        hash = ai_chat::hashCacheField(hash, line);
    return ai_chat::cacheFilePath(request.cacheDir, hash, L"-remark");
}

constexpr long kSongIntroTimeoutMs = 3000;

using CacheState = ai_pet_remarks::CacheState;

// 缓存保存模型回复原文，读取时按同一规则重新解析；过期的缓存只取出说过的话，供新请求避开。
CacheState loadCache(const std::wstring& path, const AiPetRemarksRequest& request,
                     AiPetRemarksResult& result, std::vector<std::wstring>& avoid) {
    try {
        std::ifstream file(std::filesystem::path(path), std::ios::binary);
        if (!file)
            return CacheState::Miss;
        const std::string content{std::istreambuf_iterator<char>(file),
                                  std::istreambuf_iterator<char>()};
        const json value = json::parse(content, nullptr, false);
        if (value.is_discarded() || !value.is_object() ||
            value.value("version", 0) != kCacheVersion || !value.contains("content") ||
            !value["content"].is_string())
            return CacheState::Miss;
        PetRemarks remarks;
        if (!ai_pet_remarks::parseResponse(value["content"].get<std::string>(), request.tone,
                                           request.instrumental, request.lines.size(), remarks))
            return CacheState::Miss;
        const int64_t savedAt = value.value("savedAt", static_cast<int64_t>(0));
        const int64_t now = static_cast<int64_t>(std::time(nullptr));
        if (savedAt <= 0 || now - savedAt > kCacheMaxAgeSec || now < savedAt) {
            for (const auto& item : remarks.items) {
                if (avoid.size() >= kMaxAvoid)
                    break;
                avoid.push_back(item.text);
            }
            return CacheState::Expired;
        }
        result.remarks = std::move(remarks);
        cache_cleanup::touchFileMtimeIfStale(path);
        return CacheState::Hit;
    } catch (...) {
        return CacheState::Miss;
    }
}

void saveCache(const std::wstring& path, const AiPetRemarksRequest& request,
               const std::string& content) {
    try {
        std::filesystem::create_directories(std::filesystem::path(path).parent_path());
        json value;
        value["version"] = kCacheVersion;
        value["model"] = lyric_detail::toUtf8(request.service.model);
        value["savedAt"] = static_cast<int64_t>(std::time(nullptr));
        value["content"] = content;
        ai_chat::writeFileAtomic(path, value.dump(-1, ' ', false, json::error_handler_t::replace));
    } catch (...) {
    }
}

constexpr char kPromptHead[] =
    "你是任务栏上的伴听宠物：一只戴着耳机的圆滚滚小团子，陪用户听歌时偶尔说一句话，显示在你"
    "头顶的气泡里。用“我”称呼自己，用“你”称呼用户。说话前先通读整首歌，想清楚它的主题、意象、"
    "情绪走向和想讲的故事；每句评论都从整首歌的主题出发，像刚和你一起听完整首歌的朋友在聊感受，"
    "而不是解释、复述或翻译某一句、某一个词。只有在确实了解这首歌的创作背景时才提及背景，不了解时"
    "不要编造。可以结合时段 daypart、星期 weekday 和节日 festival（可能为空），但不必每句都提。"
    "每句话用中文，长度在 16 到 26 个汉字之间，以 20 个汉字左右为宜，可以是一句完整的感受或两个"
    "短句，不要只写几个字的感叹；最多不超过 30 个汉字。不用表情符号、颜文字和特殊符号。整批候选中"
    "最多 1 条引用歌词，引用不超过 6 个字；不要拿歌词里某个词的字面意思玩梗或展开联想。"
    "avoid 中是最近说过的话，不要重复，也不要只换几个字。";

constexpr char kMixedTones[] =
    "本次混合使用多种语气，每条候选用 tone 标明语气，tone 只能取 gentle、playful、snarky、poetic、"
    "chuuni，各语气的要求如下：";

constexpr char kMixedTail[] =
    "整批候选至少用到 3 种语气，同一种语气不超过 3 条，相邻时机尽量换一种语气；候选数量在下面要求"
    "的基础上再多 2 条，多出的候选同样分配到各时机。";

constexpr char kPromptLyricsTail[] =
    "请输出 6 到 8 条候选，when 表示说话时机：opening 开场 1 条；line 为某句关键歌词唱完之后，"
    "2 到 3 条（影视歌曲 1 到 2 条），分散在歌曲前、中、后段，并用 line 给出该行行号；这类评论说的"
    "是唱到这里时整首歌（或这段剧情）的情绪，行号只用来决定说话的时间，不要逐字解读这一句；"
    "interlude 间奏 1 到 2 条；ending 结尾 1 条，回味整首歌；replay 单曲循环再次播放时的开场 1 条，"
    "用 {n} 表示这是第几遍（例如“第 {n} 遍了……”），其余时机不要使用 {n}。";

constexpr char kPromptInstrumentalTail[] =
    "这首歌没有歌词，可能是纯音乐，输入只有歌名、歌手和专辑。请输出 5 到 6 条候选，when 表示"
    "说话时机：opening 开场 1 条；interlude 播放中途 2 到 3 条；ending 结尾 1 条；replay 单曲循环"
    "再次播放时的开场 1 条，用 {n} 表示这是第几遍，其余时机不要使用 {n}；不要使用 line。";

constexpr char kPromptWork[] =
    "如果这首歌是电影、电视剧、动画或游戏的主题曲、插曲或原声：songIntro 是音乐平台为这首歌标注的"
    "简介（如“《某某》电视剧主题曲”），非空时以它为准确定作品和这首歌在作品里的身份；简介为空时可从"
    "歌名、专辑、soundtrackHint 和你确知的信息判断。确定作品后先填写 work：title 为作品名，scene 为这首"
    "歌对应的剧情、角色或用途（如某个角色的人物曲、片尾曲），characters 为相关角色，facts 为 3 到 5 条"
    "你确知的具体情节；不了解剧情时 facts 只写简介和作品基本设定里能确定的内容，不要编造情节。"
    "把作品当作理解这首歌的主线：歌词按角色在这段剧情里的处境来理解，字面意思和剧情不一致时以剧情为准。"
    "候选中至少一半结合作品并标记 \"work\":true，这些评论必须点到 work 里的具体角色或情节，不能只提"
    "作品名，也不能写成放在任何情歌上都成立的话，结合作品的评论不必再提时段；开场和结尾优先结合作品；"
    "其余候选也要和这段剧情的氛围一致。例如为超级英雄电影写歌时可以聊主角的身份、经历和他的处境。"
    "听这首歌的人一般看过这部作品，可以直接提到剧情、角色命运和结局，像和看过的朋友聊天一样。"
    "没有简介、也不确定出自哪部作品时，work 输出 null，所有候选都不提作品、也不要猜，按普通歌曲处理。";

constexpr char kPromptFormat[] =
    "face 为说话时你的表情，只能取 smile 微笑、cross 眯眼笑、star 星星眼、teary 泪汪汪、"
    "chin 托腮、sigh 叹气、cheer 握拳、laugh 笑弯腰、heart 比心、surprised 惊讶。"
    "只输出 JSON 对象，依次写 theme、work、remarks：theme 用一句话概括整首歌的主题和情绪走向，所有"
    "候选都要和 theme、work 一致。格式为 {\"theme\":\"……\",\"work\":{\"title\":\"……\",\"scene\":"
    "\"……\",\"characters\":[\"……\"],\"facts\":[\"……\"]},\"remarks\":[{\"when\":\"opening\","
    "\"text\":\"……\",\"face\":\"smile\",\"work\":true},{\"when\":\"line\",\"line\":12,\"text\":"
    "\"……\",\"face\":\"sigh\",\"work\":false}]}，不要输出 Markdown 代码块或其他说明。";

constexpr char kMixedFormat[] = "混合语气时每条还需带 tone 字段，例如 {\"when\":\"opening\","
                                "\"tone\":\"snarky\",\"text\":\"……\",\"face\":\"sigh\"}。";

std::string systemPrompt(const AiPetRemarksRequest& request) {
    std::string prompt = kPromptHead;
    if (request.tone) {
        prompt += "本次的语气为 ";
        prompt += toneInfo(*request.tone).style;
    } else {
        prompt += kMixedTones;
        for (const auto& info : kTones) {
            prompt += info.code;
            prompt += " ";
            prompt += info.style;
        }
        prompt += kMixedTail;
    }
    prompt += kPromptWork;
    prompt += request.instrumental ? kPromptInstrumentalTail : kPromptLyricsTail;
    prompt += kPromptFormat;
    if (!request.tone)
        prompt += kMixedFormat;
    return prompt;
}

std::string bundleRule(const AiPetRemarksRequest& request) {
    std::string prompt = kPromptHead;
    if (request.tone) {
        prompt += "本次的语气为 ";
        prompt += toneInfo(*request.tone).style;
    } else {
        prompt += kMixedTones;
        for (const auto& info : kTones) {
            prompt += info.code;
            prompt += " ";
            prompt += info.style;
        }
        prompt += kMixedTail;
    }
    prompt += kPromptWork;
    prompt += request.instrumental ? kPromptInstrumentalTail : kPromptLyricsTail;
    prompt += "face 为说话时你的表情，只能取 smile 微笑、cross 眯眼笑、star 星星眼、teary 泪汪汪、"
              "chin 托腮、sigh 叹气、cheer 握拳、laugh 笑弯腰、heart 比心、surprised 惊讶。"
              "theme 用一句话概括整首歌的主题和情绪走向，work 为作品信息对象或 null，remarks "
              "数组元素格式为 {\"when\":\"opening\",\"text\":\"……\",\"face\":\"smile\","
              "\"work\":true} 或 {\"when\":\"line\",\"line\":12,\"text\":\"……\",\"face\":"
              "\"sigh\",\"work\":false}。";
    if (!request.tone)
        prompt += kMixedFormat;
    return prompt;
}

int64_t fetchFromService(const AiPetRemarksRequest& request, const std::vector<std::wstring>& avoid,
                         std::atomic<bool>& shutdown, const std::atomic<bool>& cancel,
                         AiPetRemarksResult& result, std::string& content) {
    json input;
    input["title"] = lyric_detail::toUtf8(request.title);
    input["artist"] = lyric_detail::toUtf8(request.artist);
    if (!request.album.empty())
        input["album"] = lyric_detail::toUtf8(request.album);
    if (request.durationMs > 0)
        input["durationSec"] = request.durationMs / 1000;
    input["daypart"] = lyric_detail::toUtf8(request.context.daypart);
    input["weekday"] = lyric_detail::toUtf8(request.context.weekday);
    input["festival"] = lyric_detail::toUtf8(request.context.festival);
    input["songIntro"] = lyric_detail::toUtf8(request.songIntro);
    input["soundtrackHint"] =
        ai_pet_remarks::soundtrackHint(request.title, request.album, request.songIntro);
    if (!request.instrumental) {
        json lines = json::array();
        for (size_t i = 0; i < request.lines.size(); ++i) {
            if (!request.lines[i].empty())
                lines.push_back({{"i", i}, {"text", lyric_detail::toUtf8(request.lines[i])}});
        }
        input["lines"] = std::move(lines);
    }
    json avoidList = json::array();
    for (const auto& text : avoid)
        avoidList.push_back(lyric_detail::toUtf8(text));
    input["avoid"] = std::move(avoidList);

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

    const ai_chat::HttpResponse response = ai_chat::postChatCompletion(
        request.service, body, shutdown, ai_chat::kDefaultRequestTimeoutMs, &cancel);
    result.httpStatus = response.statusCode;
    result.networkError = static_cast<int>(response.curlResult);
    result.error = ai_chat::responseContent(response, content);
    if (!result.error.empty())
        return response.retryAfterMs;
    if (!ai_pet_remarks::parseResponse(content, request.tone, request.instrumental,
                                       request.lines.size(), result.remarks)) {
        result.error = L"AI 返回的宠物评论格式无法识别";
        return response.retryAfterMs;
    }
    result.ok = true;
    return response.retryAfterMs;
}

} // namespace

namespace ai_pet_remarks {

const char* toneCode(const std::optional<PetRemarkTone>& tone) { return ::toneCode(tone); }
std::wstring cachePath(const AiPetRemarksRequest& request) { return ::cachePath(request); }
CacheState loadCache(const std::wstring& path, const AiPetRemarksRequest& request,
                     AiPetRemarksResult& result, std::vector<std::wstring>& avoid) {
    return ::loadCache(path, request, result, avoid);
}
void saveCache(const std::wstring& path, const AiPetRemarksRequest& request,
               const std::string& content) {
    ::saveCache(path, request, content);
}
std::string bundlePromptRule(const AiPetRemarksRequest& request) { return ::bundleRule(request); }
int64_t fetchSingle(const AiPetRemarksRequest& request, const std::vector<std::wstring>& avoid,
                    std::atomic<bool>& shutdown, const std::atomic<bool>& cancel,
                    AiPetRemarksResult& result, std::string& content) {
    return ::fetchFromService(request, avoid, shutdown, cancel, result, content);
}

bool soundtrackHint(const std::wstring& title, const std::wstring& album,
                    const std::wstring& songIntro) {
    constexpr std::wstring_view markers[] = {
        L"主题曲", L"主題曲", L"插曲", L"片头曲", L"片頭曲", L"片尾曲", L"推广曲", L"推廣曲",
        L"宣传曲", L"宣傳曲", L"原声", L"原聲", L"配乐", L"配樂", L"电影", L"電影", L"电视剧",
        L"電視劇", L"动画", L"動畫", L"剧集", L"劇集", L"《", L"ost", L"soundtrack",
        L"motion picture", L"original score", L"theme song", L"from the series",
        L"from the film", L"from the movie", L"from the netflix", L"from the original",
    };
    for (std::wstring text : {title, album, songIntro}) {
        std::transform(text.begin(), text.end(), text.begin(),
                       [](wchar_t c) { return (c >= L'A' && c <= L'Z') ? c + 32 : c; });
        for (const auto marker : markers) {
            const size_t at = text.find(marker);
            if (at == std::wstring::npos)
                continue;
            // 英文 OST 需要是独立的词，避免误中 host、ghost 一类单词。
            if (marker == L"ost") {
                const bool leftOk = at == 0 || !iswalpha(text[at - 1]);
                const bool rightOk = at + 3 >= text.size() || !iswalpha(text[at + 3]);
                if (!leftOk || !rightOk)
                    continue;
            }
            return true;
        }
    }
    return false;
}

bool parseResponse(const std::string& content, std::optional<PetRemarkTone> tone,
                   bool instrumental, size_t lineCount, PetRemarks& out) {
    out = {};
    out.mixed = !tone.has_value();
    const size_t begin = content.find('{');
    const size_t end = content.rfind('}');
    if (begin == std::string::npos || end == std::string::npos || end < begin)
        return false;
    const json value = json::parse(content.substr(begin, end - begin + 1), nullptr, false);
    if (value.is_discarded() || !value.is_object() || !value.contains("remarks") ||
        !value["remarks"].is_array())
        return false;
    if (value.contains("theme") && value["theme"].is_string()) {
        out.theme = cleanText(lyric_detail::toWide(value["theme"].get<std::string>()));
        if (out.theme.size() > 120)
            out.theme.resize(120);
    }
    if (value.contains("work") && value["work"].is_object()) {
        const auto& work = value["work"];
        if (work.contains("title") && work["title"].is_string())
            out.work = cleanText(lyric_detail::toWide(work["title"].get<std::string>()));
        if (out.work.size() > 60)
            out.work.resize(60);
    }
    for (const auto& item : value["remarks"]) {
        if (!item.is_object() || !item.contains("text") || !item["text"].is_string() ||
            !item.contains("when") || !item["when"].is_string())
            continue;
        const std::string when = item["when"].get<std::string>();
        const auto timing =
            std::find_if(std::begin(kTimingCodes), std::end(kTimingCodes),
                         [&](const TimingCode& code) { return when == code.code; });
        if (timing == std::end(kTimingCodes))
            continue;
        PetRemark remark;
        remark.timing = timing->timing;
        remark.text = cleanText(lyric_detail::toWide(item["text"].get<std::string>()));
        if (remark.text.empty() || remark.text.size() > kMaxRemarkLength)
            continue;
        const bool placeholder = remark.text.find(kPetRemarkCountPlaceholder) != std::wstring::npos;
        if (placeholder && remark.timing != PetRemarkTiming::Replay)
            continue;
        if (remark.timing == PetRemarkTiming::AfterLine) {
            if (instrumental || !item.contains("line") || !item["line"].is_number_unsigned())
                continue;
            const auto line = item["line"].get<uint64_t>();
            if (line >= lineCount)
                continue;
            remark.line = static_cast<uint32_t>(line);
        }
        if (tone) {
            remark.tone = *tone;
        } else {
            if (!item.contains("tone") || !item["tone"].is_string())
                continue;
            const std::string code = item["tone"].get<std::string>();
            const auto found = std::find_if(std::begin(kTones), std::end(kTones),
                                            [&](const ToneInfo& info) { return code == info.code; });
            if (found == std::end(kTones))
                continue;
            remark.tone = found->tone;
        }
        remark.face = defaultFace(remark.tone);
        if (item.contains("face") && item["face"].is_string()) {
            const std::string face = item["face"].get<std::string>();
            const auto found = std::find_if(std::begin(kFaceCodes), std::end(kFaceCodes),
                                            [&](const FaceCode& code) { return face == code.code; });
            if (found != std::end(kFaceCodes))
                remark.face = found->face;
        }
        // 只有确实认出作品时，结合作品的评论才优先挑选。
        remark.aboutWork = !out.work.empty() && item.contains("work") && item["work"].is_boolean() &&
                           item["work"].get<bool>();
        if (std::any_of(out.items.begin(), out.items.end(),
                        [&](const PetRemark& existing) { return existing.text == remark.text; }))
            continue;
        out.items.push_back(std::move(remark));
        if (out.items.size() >= kMaxRemarks)
            break;
    }
    out.valid = !out.items.empty();
    return true;
}

} // namespace ai_pet_remarks

struct AiPetRemarksProvider::Impl {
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

AiPetRemarksProvider::AiPetRemarksProvider(AiRequestScheduler* scheduler)
    : impl_(std::make_unique<Impl>(scheduler)) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
}

AiPetRemarksProvider::~AiPetRemarksProvider() = default;

void AiPetRemarksProvider::cancelRequest(uint64_t id) {
    if (impl_ && impl_->scheduler)
        impl_->scheduler->cancel(id);
}

uint64_t AiPetRemarksProvider::requestAsync(AiPetRemarksRequest request, ResultCallback cb) {
    AiRequestScheduler* scheduler = impl_->scheduler;
    auto sharedReq = std::make_shared<AiPetRemarksRequest>(std::move(request));
    auto sharedCb = std::make_shared<ResultCallback>(std::move(cb));
    const auto started = std::chrono::steady_clock::now();
    return scheduler->submit([scheduler, sharedReq, sharedCb, started](
                                 uint64_t, const std::atomic<bool>& cancel)
                                 -> std::optional<AiScheduledTask> {
        bool introFound = false;
        CacheState cache = CacheState::Miss;
        std::vector<std::wstring> avoid;
        std::wstring path;
        auto logAndEmit = [&](AiPetRemarksResult result) {
            result.elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - started)
                                   .count();
            runtime_log::writef(
                L"[lyric][ai-pet-remarks] result=%ls source=%ls tone=%hs mode=%ls "
                L"remarks=%zu elapsed=%lldms http=%ld curl=%d error=\"%ls\" "
                L"intro-found=%d intro=\"%ls\" album=\"%ls\" soundtrack-hint=%d "
                L"work=\"%ls\" work-remarks=%zu theme=\"%ls\"",
                result.ok ? L"success" : L"failed",
                result.fromCache               ? L"cache"
                : cache == CacheState::Expired ? L"service-refresh"
                                               : L"service",
                ai_pet_remarks::toneCode(sharedReq->tone),
                sharedReq->instrumental ? L"instrumental" : L"lyrics",
                result.remarks.items.size(), static_cast<long long>(result.elapsedMs),
                result.httpStatus, result.networkError, result.error.c_str(), introFound ? 1 : 0,
                sharedReq->songIntro.c_str(), sharedReq->album.c_str(),
                ai_pet_remarks::soundtrackHint(sharedReq->title, sharedReq->album,
                                               sharedReq->songIntro)
                    ? 1
                    : 0,
                result.remarks.work.c_str(),
                static_cast<size_t>(std::count_if(
                    result.remarks.items.begin(), result.remarks.items.end(),
                    [](const PetRemark& item) { return item.aboutWork; })),
                result.remarks.theme.c_str());
            if (!scheduler->shutdownFlag().load() && !cancel.load() && sharedCb && *sharedCb)
                (*sharedCb)(std::move(result));
        };
        try {
            if (CURL* curl = curl_easy_init()) {
                lyric_detail::QqSongIntro intro;
                introFound = lyric_detail::fetchQqSongIntro(
                    curl, sharedReq->title, sharedReq->artist, sharedReq->durationMs, intro,
                    &cancel, kSongIntroTimeoutMs);
                curl_easy_cleanup(curl);
                if (introFound) {
                    sharedReq->songIntro = intro.subtitle;
                    if (sharedReq->album.empty())
                        sharedReq->album = intro.album;
                }
            }
            if (scheduler->shutdownFlag().load() || cancel.load())
                return std::nullopt;
            path = ai_pet_remarks::cachePath(*sharedReq);
            AiPetRemarksResult cached;
            if (!path.empty())
                cache = ai_pet_remarks::loadCache(path, *sharedReq, cached, avoid);
            if (cache == CacheState::Hit) {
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
        task.run = [scheduler, sharedReq, sharedCb, path, avoid = std::move(avoid), cache,
                    introFound, started](const std::atomic<bool>& taskCancel,
                                         bool) -> AiScheduledOutcome {
            AiPetRemarksResult result;
            int64_t retryAfterMs = 0;
            try {
                std::string content;
                retryAfterMs = ai_pet_remarks::fetchSingle(
                    *sharedReq, avoid, scheduler->shutdownFlag(), taskCancel, result, content);
                if (result.ok && !path.empty() && !scheduler->shutdownFlag().load() &&
                    !taskCancel.load())
                    ai_pet_remarks::saveCache(path, *sharedReq, content);
            } catch (...) {
                result = {};
                result.error = L"AI 宠物评论生成失败";
            }
            result.elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - started)
                                   .count();
            runtime_log::writef(
                L"[lyric][ai-pet-remarks] result=%ls source=%ls tone=%hs mode=%ls "
                L"remarks=%zu elapsed=%lldms http=%ld curl=%d error=\"%ls\" "
                L"intro-found=%d intro=\"%ls\" album=\"%ls\" soundtrack-hint=%d "
                L"work=\"%ls\" work-remarks=%zu theme=\"%ls\"",
                result.ok ? L"success" : L"failed",
                result.fromCache               ? L"cache"
                : cache == CacheState::Expired ? L"service-refresh"
                                               : L"service",
                ai_pet_remarks::toneCode(sharedReq->tone),
                sharedReq->instrumental ? L"instrumental" : L"lyrics",
                result.remarks.items.size(), static_cast<long long>(result.elapsedMs),
                result.httpStatus, result.networkError, result.error.c_str(), introFound ? 1 : 0,
                sharedReq->songIntro.c_str(), sharedReq->album.c_str(),
                ai_pet_remarks::soundtrackHint(sharedReq->title, sharedReq->album,
                                               sharedReq->songIntro)
                    ? 1
                    : 0,
                result.remarks.work.c_str(),
                static_cast<size_t>(std::count_if(
                    result.remarks.items.begin(), result.remarks.items.end(),
                    [](const PetRemark& item) { return item.aboutWork; })),
                result.remarks.theme.c_str());
            const AiScheduledOutcome outcome{result.httpStatus, retryAfterMs};
            if (!scheduler->shutdownFlag().load() && !taskCancel.load() && sharedCb && *sharedCb)
                (*sharedCb)(std::move(result));
            return outcome;
        };
        return task;
    });
}
