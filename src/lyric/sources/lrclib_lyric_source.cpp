#include "lyric/sources/lrclib_lyric_source.h"

#include "app_info.h"
#include "lyric/lrc_parser.h"
#include "lyric/lyric_matching.h"
#include "lyric/lyricsfile_parser.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <unordered_set>

namespace lyric_detail {
namespace {

std::string lrclibEscape(CURL* curl, const std::wstring& value) {
    const auto utf8 = toUtf8(value);
    std::unique_ptr<char, decltype(&curl_free)> encoded(
        curl_easy_escape(curl, utf8.c_str(), static_cast<int>(utf8.size())), curl_free);
    return encoded ? std::string(encoded.get()) : std::string();
}

std::string lrclibQuery(CURL* curl, const std::wstring& title, const std::wstring& artist) {
    std::string query = "?track_name=" + lrclibEscape(curl, title);
    if (!artist.empty())
        query += "&artist_name=" + lrclibEscape(curl, artist);
    return query;
}

bool lrclibHasWordSync(const nlohmann::json& record) {
    const auto lyricsfile = record.find("lyricsfile");
    return record.contains("hasWordSync") && record["hasWordSync"] == true &&
           lyricsfile != record.end() && lyricsfile->is_string() &&
           !lyricsfile->get_ref<const std::string&>().empty();
}

std::wstring lrclibText(const nlohmann::json& record, const char* key) {
    const auto it = record.find(key);
    return it != record.end() && it->is_string() ? toWide(it->get_ref<const std::string&>())
                                                 : std::wstring();
}

} // namespace

nlohmann::json getLrclib(CURL* curl, const std::string& resource,
                       const LyricRequest* request, const std::atomic<bool>* cancel,
                       long timeoutMs) {
    using Clock = std::chrono::steady_clock;
    static std::mutex mutex;
    static Clock::time_point retryAt;
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (Clock::now() < retryAt)
            return nullptr;
    }
    if (isLyricShuttingDown() || (request && request->cancelled()) || (cancel && cancel->load()))
        return nullptr;

    static const std::string userAgent = "QQMusicLyric/" + toUtf8(app_info::kVersion) +
        " (https://github.com/H0308/qq-music-lyrics-displayer)";
    std::string body;
    if (httpGet(curl, "https://lrclib.net/api/" + resource, nullptr, body,
                request, nullptr, userAgent.c_str(), cancel, timeoutMs))
        return nlohmann::json::parse(body, nullptr, false);

    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    if (status == 429 || status == 503) {
        curl_off_t retryAfter = 0;
        curl_easy_getinfo(curl, CURLINFO_RETRY_AFTER, &retryAfter);
        std::lock_guard<std::mutex> lock(mutex);
        retryAt = Clock::now() + std::chrono::seconds(std::max<curl_off_t>(1, retryAfter));
    }
    return nullptr;
}

std::vector<LyricLine> parseLrclibLyrics(const nlohmann::json& record) {
    if (!record.is_object() || (record.contains("instrumental") && record["instrumental"] == true))
        return {};
    if (lrclibHasWordSync(record)) {
        auto lines = parseLyricsfile(record["lyricsfile"].get_ref<const std::string&>());
        if (!lines.empty())
            return lines;
    }
    const auto lyrics = record.find("syncedLyrics");
    return lyrics != record.end() && lyrics->is_string()
               ? parseLrcText(lyrics->get_ref<const std::string&>())
               : std::vector<LyricLine>{};
}

bool selectLrclibSearchRecord(const nlohmann::json& records, const PreparedMatchQuery& prepared,
                              std::vector<LyricLine>& out, SongInfo& info,
                              bool* instrumentalOut) {
    out.clear();
    if (instrumentalOut)
        *instrumentalOut = false;
    if (!records.is_array())
        return false;

    struct ScoredRecord {
        int score = 0;
        bool wordSync = false;
        bool instrumental = false;
        const nlohmann::json* record = nullptr;
        std::wstring title;
        std::wstring artist;
        int64_t durationMs = 0;
    };

    std::vector<ScoredRecord> ranked;
    for (const auto& record : records) {
        if (!record.is_object())
            continue;
        const std::wstring candTitle = lrclibText(record, "trackName");
        if (candTitle.empty())
            continue;
        const std::wstring candArtist = lrclibText(record, "artistName");
        int64_t candDurationMs = 0;
        const auto duration = record.find("duration");
        if (duration != record.end() && duration->is_number()) {
            const double sec = duration->get<double>();
            if (sec > 0.0 && sec <= 3600.0)
                candDurationMs = static_cast<int64_t>(std::llround(sec * 1000.0));
        }
        const int score = scoreCandidate(prepared, candTitle, candArtist, candDurationMs);
        if (score < kScoreThreshold)
            continue;
        const bool instrumental =
            record.contains("instrumental") && record["instrumental"].is_boolean() &&
            record["instrumental"].get<bool>();
        ranked.push_back({score, lrclibHasWordSync(record), instrumental, &record, candTitle,
                          candArtist, candDurationMs});
    }
    if (ranked.empty())
        return false;

    std::stable_sort(ranked.begin(), ranked.end(),
                     [](const ScoredRecord& left, const ScoredRecord& right) {
                         if (left.score != right.score)
                             return left.score > right.score;
                         if (left.wordSync != right.wordSync)
                             return left.wordSync;
                         return !left.instrumental && right.instrumental;
                     });

    if (ranked.front().instrumental && ranked.front().score >= kImmediateAcceptScore) {
        if (instrumentalOut)
            *instrumentalOut = true;
        return false;
    }

    for (const auto& candidate : ranked) {
        if (candidate.instrumental)
            continue;
        auto lines = parseLrclibLyrics(*candidate.record);
        if (!lines.empty()) {
            info.matchedTitle = candidate.title;
            info.matchedArtist = candidate.artist;
            info.matchedDurationMs = candidate.durationMs;
            out = std::move(lines);
            return true;
        }
    }
    return false;
}

std::vector<LyricLine> fetchLrclib(const std::wstring& title, const std::wstring& artist,
                                   const std::wstring& album, int64_t durationMs,
                                   const LyricRequest& request, SongInfo& info,
                                   const std::atomic<bool>* cancel, long timeoutMs) {
    if (title.empty())
        return {};
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
    if (!curl)
        return {};

    // 1. 元数据齐全时优先精确查询 /api/get。
    if (!artist.empty() && durationMs >= 1000 && durationMs <= 3600000) {
        const auto simpleTitle = simplifiedChinese(title);
        const auto simpleArtist = simplifiedChinese(artist);
        const auto simpleAlbum = simplifiedChinese(album);
        const bool changed =
            simpleTitle != title || simpleArtist != artist || simpleAlbum != album;
        for (int attempt = 0; attempt < (changed ? 2 : 1); ++attempt) {
            if (request.cancelled() || (cancel && cancel->load()))
                return {};
            const auto& queryAlbum = attempt == 0 ? album : simpleAlbum;
            std::string resource =
                "get" + lrclibQuery(curl.get(), attempt == 0 ? title : simpleTitle,
                                    attempt == 0 ? artist : simpleArtist) +
                "&duration=" + std::to_string((durationMs + 500) / 1000);
            if (!queryAlbum.empty())
                resource += "&album_name=" + lrclibEscape(curl.get(), queryAlbum);
            const auto record = getLrclib(curl.get(), resource, &request, cancel, timeoutMs);
            if (record.is_object() && record.contains("instrumental") &&
                record["instrumental"].is_boolean() && record["instrumental"].get<bool>()) {
                return {};
            }
            auto lines = parseLrclibLyrics(record);
            if (!lines.empty()) {
                info.matchedTitle = lrclibText(record, "trackName");
                info.matchedArtist = lrclibText(record, "artistName");
                const auto duration = record.find("duration");
                info.matchedDurationMs =
                    duration != record.end() && duration->is_number()
                        ? static_cast<int64_t>(duration->get<double>() * 1000.0)
                        : 0;
                return lines;
            }
        }
    }

    // 2. /api/get 未命中（常见于专辑后缀差异或时长微差）时，回退 /api/search 并按统一评分筛选。
    const MatchQuery q{title, artist, durationMs, extractVersionTags(title)};
    const PreparedMatchQuery prepared = prepareMatchQuery(q);
    std::unordered_set<std::wstring> searched;
    size_t attempts = 0;
    for (const auto& variant : buildSearchVariants(q)) {
        if (request.cancelled() || (cancel && cancel->load()) || attempts >= 2)
            break;
        const std::wstring key = lowerW(variant.title + L"|" + variant.artist);
        if (!searched.insert(key).second)
            continue;
        ++attempts;
        const auto records = getLrclib(
            curl.get(), "search" + lrclibQuery(curl.get(), variant.title, variant.artist),
            &request, cancel, timeoutMs);
        std::vector<LyricLine> lines;
        bool instrumental = false;
        if (selectLrclibSearchRecord(records, prepared, lines, info, &instrumental))
            return lines;
        if (instrumental)
            return {};
    }
    return {};
}

void searchLrclib(CURL* curl, const std::wstring& title, const std::wstring& artist,
                  std::vector<SearchCandidate>& out, const LyricRequest* request,
                  const std::atomic<bool>* cancel, long timeoutMs) {
    const auto records = getLrclib(curl, "search" + lrclibQuery(curl, title, artist), request,
                                   cancel, timeoutMs);
    if (!records.is_array())
        return;
    for (const auto& record : records) {
        if (!record.is_object() || !record.contains("id") || !record["id"].is_number_integer() ||
            !record.contains("trackName") || !record["trackName"].is_string() ||
            (record.contains("instrumental") && record["instrumental"] == true))
            continue;
        const bool wordSync = lrclibHasWordSync(record);
        const auto syncedLyrics = record.find("syncedLyrics");
        if (!wordSync && (syncedLyrics == record.end() || !syncedLyrics->is_string() ||
                          syncedLyrics->get_ref<const std::string&>().empty()))
            continue;
        SearchCandidate candidate;
        candidate.source = LyricSource::Lrclib;
        candidate.lrclibId = record["id"].get<int64_t>();
        candidate.lrclibWordSync = wordSync;
        candidate.name = toWide(record["trackName"].get<std::string>());
        if (record.contains("artistName") && record["artistName"].is_string())
            candidate.singer = toWide(record["artistName"].get<std::string>());
        if (record.contains("albumName") && record["albumName"].is_string())
            candidate.album = toWide(record["albumName"].get<std::string>());
        if (record.contains("duration") && record["duration"].is_number()) {
            const double duration = record["duration"].get<double>();
            if (duration > 0 && duration <= 3600)
                candidate.durationMs = static_cast<int64_t>(std::llround(duration * 1000));
        }
        out.push_back(std::move(candidate));
    }
}

} // namespace lyric_detail
