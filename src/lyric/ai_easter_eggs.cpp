#include "lyric/ai_easter_eggs.h"

#include "logging/runtime_logger.h"
#include "lyric/ai_chat_client.h"
#include "lyric/ai_request_scheduler.h"
#include "lyric/lyric_http.h"
#include "util/cache_cleanup.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string_view>
#include <utility>

namespace {

using json = nlohmann::json;

// 类别或提示词变化时递增，已缓存的歌曲按新规则重新判定。
constexpr int kCacheVersion = 3;
constexpr size_t kMaxCueLength = 32;

struct KindCode {
    LyricEggKind kind;
    const char* code;
};
constexpr KindCode kKindCodes[] = {
    {LyricEggKind::Cloud, "cloud"},
    {LyricEggKind::Flowers, "flowers"},
    {LyricEggKind::Rain, "rain"},
    {LyricEggKind::Snow, "snow"},
    {LyricEggKind::Wind, "wind"},
    {LyricEggKind::Stars, "stars"},
    {LyricEggKind::Sea, "sea"},
    {LyricEggKind::Butterflies, "butterflies"},
    {LyricEggKind::Moon, "moon"},
    {LyricEggKind::Sunshine, "sunshine"},
    {LyricEggKind::Rainbow, "rainbow"},
    {LyricEggKind::Leaves, "leaves"},
    {LyricEggKind::Fireflies, "fireflies"},
    {LyricEggKind::Meteor, "meteor"},
    {LyricEggKind::Birds, "birds"},
    {LyricEggKind::Balloons, "balloons"},
    {LyricEggKind::Hearts, "hearts"},
    {LyricEggKind::Fireworks, "fireworks"},
    {LyricEggKind::Lanterns, "lanterns"},
    {LyricEggKind::DragonBoat, "dragonboat"},
    {LyricEggKind::ChinaHongKongFlags, "hongkong"},
    {LyricEggKind::ChinaMacauFlags, "macau"},
    {LyricEggKind::City, "city"},
};

struct CityCode {
    LyricEggCity city;
    const char* code;
};
constexpr CityCode kCityCodes[] = {
    {LyricEggCity::Shanghai, "shanghai"},
    {LyricEggCity::NewYork, "newyork"},
    {LyricEggCity::Paris, "paris"},
    {LyricEggCity::Tokyo, "tokyo"},
    {LyricEggCity::London, "london"},
    {LyricEggCity::Beijing, "beijing"},
    {LyricEggCity::Guangzhou, "guangzhou"},
    {LyricEggCity::Wuhan, "wuhan"},
    {LyricEggCity::Sydney, "sydney"},
    {LyricEggCity::Singapore, "singapore"},
    {LyricEggCity::SanFrancisco, "sanfrancisco"},
    {LyricEggCity::LosAngeles, "losangeles"},
    {LyricEggCity::Miami, "miami"},
};

const char* kindCode(LyricEggKind kind) {
    for (const auto& item : kKindCodes)
        if (item.kind == kind)
            return item.code;
    return "";
}

const char* cityCode(LyricEggCity city) {
    for (const auto& item : kCityCodes)
        if (item.city == city)
            return item.code;
    return "";
}

wchar_t fold(wchar_t c) {
    if ((c >= L'A' && c <= L'Z') || (c >= L'А' && c <= L'Я'))
        return c + 32;
    return c == L'Ё' ? L'ё' : c;
}

bool wordCharacter(wchar_t c) {
    c = fold(c);
    return (c >= L'a' && c <= L'z') || (c >= L'а' && c <= L'я') || c == L'ё' ||
           (c >= L'0' && c <= L'9') || c == L'_' || (c >= 0x00c0 && c <= 0x02af) ||
           (c >= 0x0300 && c <= 0x036f) || (c >= 0x0400 && c <= 0x052f);
}

bool hangul(wchar_t c) { return c >= 0xac00 && c <= 0xd7a3; }

enum class Boundary { None, Word, Korean };
bool matches(std::wstring_view text, size_t offset, std::wstring_view keyword, Boundary boundary) {
    if (text.substr(offset, keyword.size()) != keyword)
        return false;
    const size_t end = offset + keyword.size();
    if (boundary == Boundary::Word)
        return (offset == 0 || !wordCharacter(text[offset - 1])) &&
               (end == text.size() || !wordCharacter(text[end]));
    if (boundary != Boundary::Korean)
        return true;
    if (offset != 0 && hangul(text[offset - 1]))
        return false;
    size_t suffixEnd = end;
    while (suffixEnd < text.size() && hangul(text[suffixEnd]))
        ++suffixEnd;
    const auto suffix = text.substr(end, suffixEnd - end);
    constexpr std::wstring_view suffixes[] = {
        L"", L"이", L"가", L"은", L"는", L"을", L"를", L"의", L"에", L"에서",
        L"에게", L"으로", L"로", L"과", L"와", L"도", L"만", L"처럼", L"같이",
        L"보다", L"까지", L"부터", L"들", L"들이", L"들은", L"들을", L"들의",
    };
    return std::find(std::begin(suffixes), std::end(suffixes), suffix) != std::end(suffixes);
}

// 按模型、歌名、歌手和逐行原文区分缓存；任一变化后重新判定。
std::wstring cachePath(const AiEasterEggRequest& request) {
    uint64_t hash = ai_chat::hashCacheField(ai_chat::kCacheHashSeed, request.service.model);
    hash = ai_chat::hashCacheField(hash, request.title);
    hash = ai_chat::hashCacheField(hash, request.artist);
    for (const auto& line : request.lines)
        hash = ai_chat::hashCacheField(hash, line);
    return ai_chat::cacheFilePath(request.cacheDir, hash, L"-easter-eggs");
}

// 缓存保存模型回复原文，读取时按同一规则重新解析，保证与联网结果一致。
bool loadCache(const std::wstring& path, const AiEasterEggRequest& request,
               AiEasterEggResult& result) {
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
        if (!ai_easter_eggs::parseResponse(value["content"].get<std::string>(), request.lines,
                                           result.cues))
            return false;
        cache_cleanup::touchFileMtimeIfStale(path);
        return true;
    } catch (...) {
        return false;
    }
}

void saveCache(const std::wstring& path, const AiEasterEggRequest& request,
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

constexpr char kEasterEggRuleBody[] =
    "判断哪些歌词片段应触发背景彩蛋动画。candidates / eggCandidates 是按关键词初筛出的候选"
    "（行号 i、片段 text、建议类别 kind 和城市 city），只是字面初筛，建议类别可能不准，可以舍弃"
    "或改判类别。逐条判断需同时满足："
    "一、片段在该行中确实描写或指代对应的景物、天气、自然意象或地点；比喻、成语、引申义、人名、"
    "品牌以及与景象无关的用法不触发，例如「人山人海」「脑海」「风格」「雪上加霜」「花了很多钱」。"
    "二、彩蛋画面与该行的情绪和意境一致。花、蝴蝶、爱心、气球、烟花、彩虹、阳光、灯笼是明亮温暖"
    "的画面，该行写的是这些事物枯萎、凋零、破碎、熄灭、消失、被否定，或整句是悲伤失落的语气时"
    "不触发，例如「地上的玫瑰枯萎」「烟花散了」「没有彩虹」；雨、雪、落叶、风、月亮、星空、流星"
    "本身适合安静或伤感的氛围，描写景象时可以在伤感段落触发，但被否定时仍不触发，例如「没有"
    "星星的夜」。三、泛指或模糊的说法要结合歌名和整首歌的背景归到具体可画的类别：例如《虫儿飞》"
    "里夜空中飞的「虫儿」是萤火虫，用 fireflies；在花丛间飞舞的虫则用 butterflies；歌里反复出现"
    "的「鸟儿」用 birds。无法确定具体是什么时不触发。"
    "没有被初筛到、但确实描写了对应意象且符合以上条件的片段也可以补充，例如用「漫天飘落的白」"
    "描写下雪，补充时 text 取最能代表该意象的原文片段，不超过 8 个汉字或 3 个单词。"
    "kind 只能取：cloud 云、flowers 花、rain 雨、snow 雪、wind 风、stars 星星或星空、sea 海、"
    "butterflies 蝴蝶、moon 月亮或月光、sunshine 太阳或阳光、rainbow 彩虹、leaves 落叶或枫叶、"
    "fireflies 萤火虫、meteor 流星、birds 飞鸟或鸽子海鸥等鸟群、balloons 气球、hearts 爱心、"
    "fireworks 烟花、lanterns 灯笼或花灯、dragonboat 龙舟或粽子、hongkong 香港或紫荆花、"
    "macau 澳门或莲花、city 城市。流星划过用 meteor，静态星空用 stars。hearts 用于该行在表达"
    "爱意、心动、温柔守护等甜蜜温暖的情感，且出现爱或心的意象时，不必是「爱心」二字，例如"
    "「我爱你」「心动的感觉」「把我的心交给你」；text 取「爱」「心」或包含它们的最短词。"
    "失恋、心碎、伤心、心痛、恨、不爱，以及与感情无关的「小心」「心情」「爱好」不触发。"
    "爱心同一行最多一处，整首歌中挑选情绪最饱满的句子，不要每次出现都触发。节日场景按画面"
    "归类：新年、春节、跨年、国庆庆典放烟花用 fireworks，春节挂灯笼、元宵花灯用 lanterns，端午"
    "赛龙舟、包粽子用 dragonboat，中秋赏月、月圆团圆用 moon。kind 为 city 时 city "
    "只能取 shanghai、newyork、paris、tokyo、london、beijing、guangzhou、wuhan、sydney、singapore、"
    "sanfrancisco、losangeles、miami，城市的别称、地标和以其为原型的游戏城市也算（例如东方明珠为 "
    "shanghai，洛圣都为 losangeles，罪恶都市为 miami），其他城市不输出。text 必须逐字复制该行原文"
    "中连续的一段，不要改写、翻译或补全；同一行同一片段出现多次且都应触发时，按出现顺序重复列出。"
    "eggs 字段为数组，元素格式为 {\"i\":行号,\"text\":\"原文片段\",\"kind\":\"类别\","
    "\"city\":\"城市\"}，非城市类别省略 city，没有需要触发的片段时输出空数组 []。";

constexpr char kSystemPrompt[] =
    "你为歌词软件判断哪些歌词片段应触发背景彩蛋动画。输入包含歌名 title、歌手 artist、"
    "全部歌词 lines（行号 i 与原文 text），以及按关键词初筛出的候选 candidates。"
    "请先通读整首歌，理解歌名、歌曲背景、主题和每段的情绪，再按以下规则输出 JSON 对象"
    "（格式为 {\"eggs\":[...]}，不要输出 Markdown 代码块或其他说明）：";

int64_t fetchFromService(const AiEasterEggRequest& request, std::atomic<bool>& shutdown,
                         const std::atomic<bool>& cancel, AiEasterEggResult& result,
                         std::string& content) {
    json lines = json::array();
    json candidates = json::array();
    for (size_t i = 0; i < request.lines.size(); ++i) {
        const std::wstring& text = request.lines[i];
        if (text.empty())
            continue;
        lines.push_back({{"i", i}, {"text", lyric_detail::toUtf8(text)}});
        for (const auto& cue : ai_easter_eggs::keywordCandidates(text)) {
            json candidate = {{"i", i},
                              {"text", lyric_detail::toUtf8(text.substr(cue.offset, cue.length))},
                              {"kind", kindCode(cue.kind)}};
            if (cue.kind == LyricEggKind::City)
                candidate["city"] = cityCode(cue.city);
            candidates.push_back(std::move(candidate));
        }
    }
    json input;
    input["title"] = lyric_detail::toUtf8(request.title);
    input["artist"] = lyric_detail::toUtf8(request.artist);
    input["lines"] = std::move(lines);
    input["candidates"] = std::move(candidates);

    json systemMessage;
    systemMessage["role"] = "system";
    systemMessage["content"] = std::string(kSystemPrompt) + kEasterEggRuleBody;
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
    if (!ai_easter_eggs::parseResponse(content, request.lines, result.cues)) {
        result.error = L"AI 返回的歌词彩蛋格式无法识别";
        return response.retryAfterMs;
    }
    result.ok = true;
    return response.retryAfterMs;
}

} // namespace

namespace ai_easter_eggs {

const char* kindCode(LyricEggKind kind) { return ::kindCode(kind); }
const char* cityCode(LyricEggCity city) { return ::cityCode(city); }
std::wstring cachePath(const AiEasterEggRequest& request) { return ::cachePath(request); }
bool loadCache(const std::wstring& path, const AiEasterEggRequest& request,
               AiEasterEggResult& result) {
    return ::loadCache(path, request, result);
}
void saveCache(const std::wstring& path, const AiEasterEggRequest& request,
               const std::string& content) {
    ::saveCache(path, request, content);
}
const char* bundlePromptRule() { return kEasterEggRuleBody; }
int64_t fetchSingle(const AiEasterEggRequest& request, std::atomic<bool>& shutdown,
                    const std::atomic<bool>& cancel, AiEasterEggResult& result,
                    std::string& content) {
    return ::fetchFromService(request, shutdown, cancel, result, content);
}

std::vector<LyricEggCue> keywordCandidates(const std::wstring& raw) {
    struct Keyword {
        std::wstring_view text;
        LyricEggKind kind;
        Boundary boundary = Boundary::None;
        LyricEggCity city = LyricEggCity::Count;
    };
    using Kind = LyricEggKind;
    using City = LyricEggCity;
    // 跨逐字单元优先匹配最长词。
    static constexpr Keyword kKeywords[] = {
        {L"上海", Kind::City, Boundary::None, City::Shanghai},
        {L"shanghai", Kind::City, Boundary::Word, City::Shanghai},
        {L"东方明珠", Kind::City, Boundary::None, City::Shanghai},
        {L"東方明珠", Kind::City, Boundary::None, City::Shanghai},
        {L"陆家嘴", Kind::City, Boundary::None, City::Shanghai},
        {L"陸家嘴", Kind::City, Boundary::None, City::Shanghai},
        {L"纽约", Kind::City, Boundary::None, City::NewYork},
        {L"紐約", Kind::City, Boundary::None, City::NewYork},
        {L"new york", Kind::City, Boundary::Word, City::NewYork},
        {L"自由女神", Kind::City, Boundary::None, City::NewYork},
        {L"巴黎", Kind::City, Boundary::None, City::Paris},
        {L"paris", Kind::City, Boundary::Word, City::Paris},
        {L"埃菲尔铁塔", Kind::City, Boundary::None, City::Paris},
        {L"埃菲爾鐵塔", Kind::City, Boundary::None, City::Paris},
        {L"艾菲尔铁塔", Kind::City, Boundary::None, City::Paris},
        {L"艾菲爾鐵塔", Kind::City, Boundary::None, City::Paris},
        {L"东京", Kind::City, Boundary::None, City::Tokyo},
        {L"東京", Kind::City, Boundary::None, City::Tokyo},
        {L"日本", Kind::City, Boundary::None, City::Tokyo},
        {L"tokyo", Kind::City, Boundary::Word, City::Tokyo},
        {L"樱花", Kind::City, Boundary::None, City::Tokyo},
        {L"櫻花", Kind::City, Boundary::None, City::Tokyo},
        {L"伦敦", Kind::City, Boundary::None, City::London},
        {L"倫敦", Kind::City, Boundary::None, City::London},
        {L"英国", Kind::City, Boundary::None, City::London},
        {L"英國", Kind::City, Boundary::None, City::London},
        {L"london", Kind::City, Boundary::Word, City::London},
        {L"大本钟", Kind::City, Boundary::None, City::London},
        {L"大本鐘", Kind::City, Boundary::None, City::London},
        {L"big ben", Kind::City, Boundary::Word, City::London},
        {L"北京", Kind::City, Boundary::None, City::Beijing},
        {L"beijing", Kind::City, Boundary::Word, City::Beijing},
        {L"天坛", Kind::City, Boundary::None, City::Beijing},
        {L"天壇", Kind::City, Boundary::None, City::Beijing},
        {L"天安门", Kind::City, Boundary::None, City::Beijing},
        {L"天安門", Kind::City, Boundary::None, City::Beijing},
        {L"广州", Kind::City, Boundary::None, City::Guangzhou},
        {L"廣州", Kind::City, Boundary::None, City::Guangzhou},
        {L"guangzhou", Kind::City, Boundary::Word, City::Guangzhou},
        {L"武汉", Kind::City, Boundary::None, City::Wuhan},
        {L"武漢", Kind::City, Boundary::None, City::Wuhan},
        {L"wuhan", Kind::City, Boundary::Word, City::Wuhan},
        {L"黄鹤楼", Kind::City, Boundary::None, City::Wuhan},
        {L"黃鶴樓", Kind::City, Boundary::None, City::Wuhan},
        {L"悉尼", Kind::City, Boundary::None, City::Sydney},
        {L"雪梨", Kind::City, Boundary::None, City::Sydney},
        {L"sydney", Kind::City, Boundary::Word, City::Sydney},
        {L"新加坡", Kind::City, Boundary::None, City::Singapore},
        {L"singapore", Kind::City, Boundary::Word, City::Singapore},
        {L"鱼尾狮", Kind::City, Boundary::None, City::Singapore},
        {L"魚尾獅", Kind::City, Boundary::None, City::Singapore},
        {L"旧金山", Kind::City, Boundary::None, City::SanFrancisco},
        {L"舊金山", Kind::City, Boundary::None, City::SanFrancisco},
        {L"三藩市", Kind::City, Boundary::None, City::SanFrancisco},
        {L"金门大桥", Kind::City, Boundary::None, City::SanFrancisco},
        {L"金門大橋", Kind::City, Boundary::None, City::SanFrancisco},
        {L"san francisco", Kind::City, Boundary::Word, City::SanFrancisco},
        {L"golden gate", Kind::City, Boundary::Word, City::SanFrancisco},
        {L"洛杉矶", Kind::City, Boundary::None, City::LosAngeles},
        {L"洛杉磯", Kind::City, Boundary::None, City::LosAngeles},
        {L"洛圣都", Kind::City, Boundary::None, City::LosAngeles},
        {L"洛聖都", Kind::City, Boundary::None, City::LosAngeles},
        {L"好莱坞", Kind::City, Boundary::None, City::LosAngeles},
        {L"好萊塢", Kind::City, Boundary::None, City::LosAngeles},
        {L"los angeles", Kind::City, Boundary::Word, City::LosAngeles},
        {L"los santos", Kind::City, Boundary::Word, City::LosAngeles},
        {L"gta5", Kind::City, Boundary::Word, City::LosAngeles},
        {L"gta 5", Kind::City, Boundary::Word, City::LosAngeles},
        {L"gta v", Kind::City, Boundary::Word, City::LosAngeles},
        {L"迈阿密", Kind::City, Boundary::None, City::Miami},
        {L"邁阿密", Kind::City, Boundary::None, City::Miami},
        {L"miami", Kind::City, Boundary::Word, City::Miami},
        {L"罪恶都市", Kind::City, Boundary::None, City::Miami},
        {L"罪惡都市", Kind::City, Boundary::None, City::Miami},
        {L"vice city", Kind::City, Boundary::Word, City::Miami},
        {L"紫荆花", Kind::ChinaHongKongFlags}, {L"紫荊花", Kind::ChinaHongKongFlags},
        {L"澳门", Kind::ChinaMacauFlags}, {L"澳門", Kind::ChinaMacauFlags},
        {L"莲花", Kind::ChinaMacauFlags}, {L"蓮花", Kind::ChinaMacauFlags},
        {L"云朵", Kind::Cloud}, {L"雲朵", Kind::Cloud}, {L"白云", Kind::Cloud},
        {L"白雲", Kind::Cloud}, {L"云", Kind::Cloud}, {L"雲", Kind::Cloud},
        {L"花朵", Kind::Flowers}, {L"鲜花", Kind::Flowers}, {L"鮮花", Kind::Flowers},
        {L"花束", Kind::Flowers}, {L"花", Kind::Flowers},
        {L"雨滴", Kind::Rain}, {L"雨", Kind::Rain},
        {L"雪花", Kind::Snow}, {L"雪", Kind::Snow},
        {L"微风", Kind::Wind}, {L"微風", Kind::Wind}, {L"风", Kind::Wind}, {L"風", Kind::Wind},
        {L"星星", Kind::Stars}, {L"星", Kind::Stars},
        {L"海浪", Kind::Sea}, {L"海", Kind::Sea},
        {L"蝴蝶", Kind::Butterflies}, {L"蝶", Kind::Butterflies},
        {L"月亮", Kind::Moon}, {L"月光", Kind::Moon}, {L"明月", Kind::Moon},
        {L"满月", Kind::Moon}, {L"滿月", Kind::Moon}, {L"月", Kind::Moon},
        {L"太阳", Kind::Sunshine}, {L"太陽", Kind::Sunshine}, {L"阳光", Kind::Sunshine},
        {L"陽光", Kind::Sunshine}, {L"晴天", Kind::Sunshine}, {L"日出", Kind::Sunshine},
        {L"彩虹", Kind::Rainbow},
        {L"落叶", Kind::Leaves}, {L"落葉", Kind::Leaves}, {L"枫叶", Kind::Leaves},
        {L"楓葉", Kind::Leaves}, {L"红叶", Kind::Leaves}, {L"紅葉", Kind::Leaves},
        {L"萤火虫", Kind::Fireflies}, {L"螢火蟲", Kind::Fireflies}, {L"萤火", Kind::Fireflies},
        {L"螢火", Kind::Fireflies}, {L"虫儿", Kind::Fireflies}, {L"蟲兒", Kind::Fireflies},
        {L"流星", Kind::Meteor},
        {L"飞鸟", Kind::Birds}, {L"飛鳥", Kind::Birds}, {L"鸽子", Kind::Birds},
        {L"鴿子", Kind::Birds}, {L"白鸽", Kind::Birds}, {L"白鴿", Kind::Birds},
        {L"海鸥", Kind::Birds}, {L"海鷗", Kind::Birds}, {L"候鸟", Kind::Birds},
        {L"候鳥", Kind::Birds}, {L"鸟", Kind::Birds}, {L"鳥", Kind::Birds},
        {L"气球", Kind::Balloons}, {L"氣球", Kind::Balloons},
        {L"爱心", Kind::Hearts}, {L"愛心", Kind::Hearts}, {L"比心", Kind::Hearts},
        {L"心形", Kind::Hearts}, {L"爱", Kind::Hearts}, {L"愛", Kind::Hearts},
        {L"心", Kind::Hearts},
        {L"烟花", Kind::Fireworks}, {L"煙花", Kind::Fireworks}, {L"烟火", Kind::Fireworks},
        {L"煙火", Kind::Fireworks}, {L"焰火", Kind::Fireworks}, {L"礼花", Kind::Fireworks},
        {L"禮花", Kind::Fireworks},
        {L"灯笼", Kind::Lanterns}, {L"燈籠", Kind::Lanterns}, {L"花灯", Kind::Lanterns},
        {L"花燈", Kind::Lanterns},
        {L"龙舟", Kind::DragonBoat}, {L"龍舟", Kind::DragonBoat}, {L"粽子", Kind::DragonBoat},
        {L"端午", Kind::DragonBoat},
        {L"clouds", Kind::Cloud, Boundary::Word}, {L"cloud", Kind::Cloud, Boundary::Word},
        {L"flowers", Kind::Flowers, Boundary::Word}, {L"flower", Kind::Flowers, Boundary::Word},
        {L"rain", Kind::Rain, Boundary::Word}, {L"raindrop", Kind::Rain, Boundary::Word},
        {L"raindrops", Kind::Rain, Boundary::Word},
        {L"snow", Kind::Snow, Boundary::Word}, {L"snowflake", Kind::Snow, Boundary::Word},
        {L"snowflakes", Kind::Snow, Boundary::Word},
        {L"wind", Kind::Wind, Boundary::Word}, {L"breeze", Kind::Wind, Boundary::Word},
        {L"star", Kind::Stars, Boundary::Word}, {L"stars", Kind::Stars, Boundary::Word},
        {L"sea", Kind::Sea, Boundary::Word}, {L"ocean", Kind::Sea, Boundary::Word},
        {L"wave", Kind::Sea, Boundary::Word}, {L"waves", Kind::Sea, Boundary::Word},
        {L"butterfly", Kind::Butterflies, Boundary::Word},
        {L"butterflies", Kind::Butterflies, Boundary::Word},
        {L"moon", Kind::Moon, Boundary::Word}, {L"moonlight", Kind::Moon, Boundary::Word},
        {L"sunshine", Kind::Sunshine, Boundary::Word}, {L"sunlight", Kind::Sunshine, Boundary::Word},
        {L"sun", Kind::Sunshine, Boundary::Word},
        {L"rainbow", Kind::Rainbow, Boundary::Word}, {L"rainbows", Kind::Rainbow, Boundary::Word},
        {L"leaves", Kind::Leaves, Boundary::Word}, {L"autumn leaves", Kind::Leaves, Boundary::Word},
        {L"firefly", Kind::Fireflies, Boundary::Word}, {L"fireflies", Kind::Fireflies, Boundary::Word},
        {L"shooting star", Kind::Meteor, Boundary::Word}, {L"meteor", Kind::Meteor, Boundary::Word},
        {L"bird", Kind::Birds, Boundary::Word}, {L"birds", Kind::Birds, Boundary::Word},
        {L"balloon", Kind::Balloons, Boundary::Word}, {L"balloons", Kind::Balloons, Boundary::Word},
        {L"fireworks", Kind::Fireworks, Boundary::Word}, {L"firework", Kind::Fireworks, Boundary::Word},
        {L"lantern", Kind::Lanterns, Boundary::Word}, {L"lanterns", Kind::Lanterns, Boundary::Word},
        {L"달", Kind::Moon, Boundary::Korean}, {L"달빛", Kind::Moon, Boundary::Korean},
        {L"햇살", Kind::Sunshine, Boundary::Korean}, {L"햇빛", Kind::Sunshine, Boundary::Korean},
        {L"무지개", Kind::Rainbow, Boundary::Korean}, {L"낙엽", Kind::Leaves, Boundary::Korean},
        {L"반딧불", Kind::Fireflies, Boundary::Korean}, {L"별똥별", Kind::Meteor, Boundary::Korean},
        {L"풍선", Kind::Balloons, Boundary::Korean}, {L"불꽃놀이", Kind::Fireworks, Boundary::Korean},
        {L"구름", Kind::Cloud, Boundary::Korean}, {L"꽃다발", Kind::Flowers, Boundary::Korean},
        {L"꽃", Kind::Flowers, Boundary::Korean}, {L"빗방울", Kind::Rain, Boundary::Korean},
        {L"비", Kind::Rain, Boundary::Korean},
        {L"눈송이", Kind::Snow, Boundary::Korean}, {L"눈꽃", Kind::Snow, Boundary::Korean},
        {L"바람", Kind::Wind, Boundary::Korean}, {L"별", Kind::Stars, Boundary::Korean},
        {L"바다", Kind::Sea, Boundary::Korean}, {L"파도", Kind::Sea, Boundary::Korean},
        {L"나비", Kind::Butterflies, Boundary::Korean},
        {L"облако", Kind::Cloud, Boundary::Word}, {L"облака", Kind::Cloud, Boundary::Word},
        {L"облаку", Kind::Cloud, Boundary::Word}, {L"облаком", Kind::Cloud, Boundary::Word},
        {L"облаке", Kind::Cloud, Boundary::Word}, {L"облаков", Kind::Cloud, Boundary::Word},
        {L"облакам", Kind::Cloud, Boundary::Word}, {L"облаками", Kind::Cloud, Boundary::Word},
        {L"облаках", Kind::Cloud, Boundary::Word},
        {L"цветок", Kind::Flowers, Boundary::Word}, {L"цветка", Kind::Flowers, Boundary::Word},
        {L"цветку", Kind::Flowers, Boundary::Word}, {L"цветком", Kind::Flowers, Boundary::Word},
        {L"цветке", Kind::Flowers, Boundary::Word}, {L"цветы", Kind::Flowers, Boundary::Word},
        {L"цветов", Kind::Flowers, Boundary::Word}, {L"цветам", Kind::Flowers, Boundary::Word},
        {L"цветами", Kind::Flowers, Boundary::Word}, {L"цветах", Kind::Flowers, Boundary::Word},
        {L"дождь", Kind::Rain, Boundary::Word}, {L"дождя", Kind::Rain, Boundary::Word},
        {L"снег", Kind::Snow, Boundary::Word}, {L"снега", Kind::Snow, Boundary::Word},
        {L"снежинка", Kind::Snow, Boundary::Word}, {L"снежинки", Kind::Snow, Boundary::Word},
        {L"ветер", Kind::Wind, Boundary::Word}, {L"ветра", Kind::Wind, Boundary::Word},
        {L"звезда", Kind::Stars, Boundary::Word}, {L"звёзды", Kind::Stars, Boundary::Word},
        {L"звезды", Kind::Stars, Boundary::Word},
        {L"море", Kind::Sea, Boundary::Word}, {L"моря", Kind::Sea, Boundary::Word},
        {L"волна", Kind::Sea, Boundary::Word}, {L"волны", Kind::Sea, Boundary::Word},
        {L"бабочка", Kind::Butterflies, Boundary::Word}, {L"бабочки", Kind::Butterflies, Boundary::Word},
    };
    constexpr std::wstring_view exclusions[] = {
        L"花费", L"花費", L"花钱", L"花錢", L"花样", L"花樣", L"花招", L"花心",
        L"花哨", L"花火", L"花粉", L"花白", L"花纹", L"花紋", L"云计算", L"雲計算",
        L"风险", L"風險", L"风格", L"風格", L"风俗", L"風俗", L"星期", L"明星",
        L"海关", L"海關", L"海报", L"海報", L"蝶泳", L"岁月", L"歲月", L"个月", L"個月",
        L"月份", L"月底", L"月初", L"月薪", L"日月潭", L"菜鸟", L"菜鳥",
    };
    std::wstring text = raw;
    std::transform(text.begin(), text.end(), text.begin(), fold);
    std::vector<LyricEggCue> result;
    for (size_t offset = 0; offset < text.size();) {
        size_t excluded = 0;
        for (const auto word : exclusions)
            if (std::wstring_view(text).substr(offset, word.size()) == word)
                excluded = std::max(excluded, word.size());
        if (excluded != 0) {
            offset += excluded;
            continue;
        }
        const Keyword* best = nullptr;
        for (const auto& keyword : kKeywords)
            if ((!best || keyword.text.size() > best->text.size()) &&
                matches(text, offset, keyword.text, keyword.boundary))
                best = &keyword;
        if (!best) {
            ++offset;
            continue;
        }
        result.push_back({static_cast<uint32_t>(offset), static_cast<uint32_t>(best->text.size()),
                          best->kind, best->city});
        offset += best->text.size();
    }
    return result;
}

bool parseResponse(const std::string& content, const std::vector<std::wstring>& lines,
                   std::vector<std::vector<LyricEggCue>>& out) {
    out.assign(lines.size(), {});
    const size_t begin = content.find('{');
    const size_t end = content.rfind('}');
    if (begin == std::string::npos || end == std::string::npos || end < begin)
        return false;
    const json value = json::parse(content.substr(begin, end - begin + 1), nullptr, false);
    if (value.is_discarded() || !value.is_object() || !value.contains("eggs") ||
        !value["eggs"].is_array())
        return false;
    // 同一行重复列出的相同片段依次对应原文中的后续出现位置。
    std::vector<std::vector<std::pair<std::wstring, size_t>>> searchFrom(lines.size());
    auto add = [&](size_t index, LyricEggCue cue) {
        auto& cues = out[index];
        const bool duplicate = std::any_of(cues.begin(), cues.end(), [&](const LyricEggCue& item) {
            return item.offset == cue.offset && item.kind == cue.kind && item.city == cue.city;
        });
        if (!duplicate)
            cues.push_back(cue);
    };
    for (const auto& item : value["eggs"]) {
        if (!item.is_object() || !item.contains("i") || !item["i"].is_number_unsigned() ||
            !item.contains("text") || !item["text"].is_string() || !item.contains("kind") ||
            !item["kind"].is_string())
            continue;
        const auto index = item["i"].get<uint64_t>();
        if (index >= lines.size())
            continue;
        const std::wstring text = lyric_detail::toWide(item["text"].get<std::string>());
        if (text.empty() || text.size() > kMaxCueLength)
            continue;
        const std::string kindName = item["kind"].get<std::string>();
        const auto kind = std::find_if(std::begin(kKindCodes), std::end(kKindCodes),
                                       [&](const KindCode& code) { return kindName == code.code; });
        if (kind == std::end(kKindCodes))
            continue;
        LyricEggCity city = LyricEggCity::Count;
        if (kind->kind == LyricEggKind::City) {
            const std::string cityName =
                item.contains("city") && item["city"].is_string() ? item["city"].get<std::string>()
                                                                  : std::string();
            const auto found =
                std::find_if(std::begin(kCityCodes), std::end(kCityCodes),
                             [&](const CityCode& code) { return cityName == code.code; });
            if (found == std::end(kCityCodes))
                continue;
            city = found->city;
        }
        auto& positions = searchFrom[index];
        auto position = std::find_if(positions.begin(), positions.end(),
                                     [&](const auto& entry) { return entry.first == text; });
        const size_t from = position == positions.end() ? 0 : position->second;
        const size_t offset = lines[index].find(text, from);
        if (offset == std::wstring::npos)
            continue;
        if (position == positions.end())
            positions.emplace_back(text, offset + text.size());
        else
            position->second = offset + text.size();
        add(index, {static_cast<uint32_t>(offset), static_cast<uint32_t>(text.size()), kind->kind,
                    city});
        // 紫荆花、莲花、樱花等以“花”结尾的地标片段，在“花”字处同时触发花朵。
        if ((kind->kind == LyricEggKind::ChinaHongKongFlags ||
             kind->kind == LyricEggKind::ChinaMacauFlags || kind->kind == LyricEggKind::City) &&
            text.size() > 1 && text.back() == L'花')
            add(index, {static_cast<uint32_t>(offset + text.size() - 1), 1, LyricEggKind::Flowers});
    }
    for (auto& cues : out)
        std::sort(cues.begin(), cues.end(), [](const LyricEggCue& a, const LyricEggCue& b) {
            return a.offset < b.offset;
        });
    return true;
}

} // namespace ai_easter_eggs

struct AiEasterEggProvider::Impl {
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

AiEasterEggProvider::AiEasterEggProvider(AiRequestScheduler* scheduler)
    : impl_(std::make_unique<Impl>(scheduler)) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
}

AiEasterEggProvider::~AiEasterEggProvider() = default;

void AiEasterEggProvider::cancelRequest(uint64_t id) {
    if (impl_ && impl_->scheduler)
        impl_->scheduler->cancel(id);
}

uint64_t AiEasterEggProvider::requestAsync(AiEasterEggRequest request, ResultCallback cb) {
    AiRequestScheduler* scheduler = impl_->scheduler;
    auto sharedReq = std::make_shared<AiEasterEggRequest>(std::move(request));
    auto sharedCb = std::make_shared<ResultCallback>(std::move(cb));
    const auto started = std::chrono::steady_clock::now();
    return scheduler->submit([scheduler, sharedReq, sharedCb, started](
                                 uint64_t, const std::atomic<bool>& cancel)
                                 -> std::optional<AiScheduledTask> {
        auto logAndEmit = [&](AiEasterEggResult result) {
            result.elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - started)
                                   .count();
            size_t eggs = 0;
            for (const auto& line : result.cues)
                eggs += line.size();
            runtime_log::writef(L"[lyric][ai-easter-eggs] result=%ls source=%ls eggs=%zu "
                                L"elapsed=%lldms http=%ld curl=%d error=\"%ls\"",
                                result.ok ? L"success" : L"failed",
                                result.fromCache ? L"cache" : L"service", eggs,
                                static_cast<long long>(result.elapsedMs), result.httpStatus,
                                result.networkError, result.error.c_str());
            if (!scheduler->shutdownFlag().load() && !cancel.load() && sharedCb && *sharedCb)
                (*sharedCb)(std::move(result));
        };
        const std::wstring path = ai_easter_eggs::cachePath(*sharedReq);
        try {
            AiEasterEggResult cached;
            if (!path.empty() && ai_easter_eggs::loadCache(path, *sharedReq, cached)) {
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
            AiEasterEggResult result;
            int64_t retryAfterMs = 0;
            try {
                std::string content;
                retryAfterMs = ai_easter_eggs::fetchSingle(
                    *sharedReq, scheduler->shutdownFlag(), taskCancel, result, content);
                if (result.ok && !path.empty() && !scheduler->shutdownFlag().load() &&
                    !taskCancel.load())
                    ai_easter_eggs::saveCache(path, *sharedReq, content);
            } catch (...) {
                result = {};
                result.error = L"AI 歌词彩蛋判定失败";
            }
            result.elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - started)
                                   .count();
            size_t eggs = 0;
            for (const auto& line : result.cues)
                eggs += line.size();
            runtime_log::writef(L"[lyric][ai-easter-eggs] result=%ls source=%ls eggs=%zu "
                                L"elapsed=%lldms http=%ld curl=%d error=\"%ls\"",
                                result.ok ? L"success" : L"failed",
                                result.fromCache ? L"cache" : L"service", eggs,
                                static_cast<long long>(result.elapsedMs), result.httpStatus,
                                result.networkError, result.error.c_str());
            const AiScheduledOutcome outcome{result.httpStatus, retryAfterMs};
            if (!scheduler->shutdownFlag().load() && !taskCancel.load() && sharedCb && *sharedCb)
                (*sharedCb)(std::move(result));
            return outcome;
        };
        return task;
    });
}
