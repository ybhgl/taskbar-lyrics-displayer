#include "lyric/sources/qq_lyric_source.h"

#include "logging/runtime_logger.h"
#include "lyric/lrc_parser.h"
#include "lyric/lyric_http.h"
#include "lyric/qrc_decoder.h"
#include "util/base64.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <unordered_set>

namespace lyric_detail {
namespace {

void deduplicateQqCandidates(std::vector<QqCandidate>& candidates) {
    std::unordered_set<std::string> seen;
    std::vector<QqCandidate> unique;
    unique.reserve(candidates.size());
    for (auto& candidate : candidates) {
        const std::string id = !candidate.songmid.empty()
                                   ? "mid:" + candidate.songmid
                                   : "id:" + candidate.songid;
        if (candidate.songmid.empty() && candidate.songid.empty())
            continue;
        if (!seen.insert(id).second)
            continue;
        unique.push_back(std::move(candidate));
    }
    candidates = std::move(unique);
}

bool isUsableQqSongId(const std::string& id) {
    if (id.empty())
        return false;
    bool nonZero = false;
    for (char ch : id) {
        if (!std::isdigit(static_cast<unsigned char>(ch)))
            return false;
        if (ch != '0')
            nonZero = true;
    }
    return nonZero;
}

std::string buildQqSearchV2Payload(const std::wstring& query, int pageSize) {
    nlohmann::json payload;
    payload["comm"] = {{"ct", 24},
                       {"cv", 4747474},
                       {"platform", "yqq.json"},
                       {"format", "json"},
                       {"inCharset", "utf-8"},
                       {"outCharset", "utf-8"},
                       {"notice", 0},
                       {"needNewCode", 1},
                       {"g_tk", 5381},
                       {"g_tk_new_20200303", 5381},
                       {"uin", "0"}};
    payload["req_0"] = {{"module", "music.adaptor.SearchAdaptor"},
                        {"method", "do_search_v2"},
                        {"param",
                         {{"query", toUtf8(query)},
                          {"search_type", 100},
                          {"page_num", pageSize},
                          {"page_id", 1},
                          {"highlight", 0},
                          {"grp", 1}}}};
    return payload.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

bool searchQqSongsV2(CURL* curl, const std::wstring& query, std::vector<QqCandidate>& out,
                     const LyricRequest* request, const std::atomic<bool>* cancel, long timeoutMs) {
    out.clear();
    const std::string postBody = buildQqSearchV2Payload(query, 10);
    std::string body;
    if (!httpPost(curl, "https://u.y.qq.com/cgi-bin/musicu.fcg", "https://y.qq.com/", postBody,
                  "application/json", body, request, nullptr, cancel, timeoutMs,
                  "https://y.qq.com"))
        return false;
    int apiCode = 0;
    const bool ok = parseQqSearchV2Response(body, out, &apiCode);
    if (!ok && apiCode == 2001) {
        runtime_log::writef(L"[lyric][source=qq][search-v2] rejected code=2001 query=\"%ls\"",
                            query.c_str());
    }
    return ok;
}

bool parseQqSongListFromLegacyJson(const std::string& body, std::vector<QqCandidate>& out) {
    out.clear();
    try {
        auto j = nlohmann::json::parse(body, nullptr, false);
        if (j.is_discarded())
            return false;
        if (j.contains("code") && j["code"].is_number_integer() && j["code"].get<int>() != 0)
            return false;
        auto& list = j["data"]["song"]["list"];
        if (!list.is_array())
            return false;
        for (auto& s : list) {
            QqCandidate c;
            c.songmid = s.value("mid", s.value("songmid", ""));
            if (s.contains("id"))
                c.songid = jsonString(s["id"]);
            if (c.songid.empty() && s.contains("songid"))
                c.songid = jsonString(s["songid"]);
            if (!isUsableQqSongId(c.songid))
                c.songid.clear();
            c.albummid = s.value("album", nlohmann::json::object())
                             .value("mid", s.value("albummid", ""));
            c.name = toWide(s.value("name", s.value("songname", "")));
            std::wstring singers;
            if (s["singer"].is_array()) {
                for (auto& sg : s["singer"]) {
                    if (!singers.empty())
                        singers += L'/';
                    singers += toWide(sg.value("name", ""));
                }
            }
            c.singer = singers;
            c.intervalMs = static_cast<int64_t>(s.value("interval", 0)) * 1000;
            if (!c.songmid.empty() || !c.songid.empty())
                out.push_back(std::move(c));
        }
        return true;
    } catch (const nlohmann::json::exception&) {
        out.clear();
        return false;
    }
}

bool extractQqIntroFromList(const nlohmann::json& list, const MatchQuery& q, QqSongIntro& out) {
    if (!list.is_array())
        return false;
    int bestScore = kScoreThreshold - 1;
    for (const auto& s : list) {
        if (!s.is_object())
            continue;
        std::wstring singers;
        if (s.contains("singer") && s["singer"].is_array()) {
            for (const auto& sg : s["singer"]) {
                if (!sg.is_object())
                    continue;
                if (!singers.empty())
                    singers += L'/';
                singers += toWide(sg.value("name", ""));
            }
        }
        const std::wstring name = toWide(s.value("title", s.value("name", "")));
        const int64_t intervalMs = static_cast<int64_t>(s.value("interval", 0)) * 1000;
        const int score = scoreCandidate(q, name, singers, intervalMs);
        if (score <= bestScore)
            continue;
        const auto album = s.value("album", nlohmann::json::object());
        QqSongIntro intro;
        intro.subtitle = toWide(s.value("subtitle", ""));
        if (intro.subtitle.empty() && album.is_object())
            intro.subtitle = toWide(album.value("subtitle", ""));
        if (album.is_object())
            intro.album = toWide(album.value("name", ""));
        bestScore = score;
        out = std::move(intro);
    }
    return bestScore >= kScoreThreshold;
}

} // namespace

bool parseQqSearchV2Response(const std::string& body, std::vector<QqCandidate>& out,
                             int* apiCodeOut) {
    out.clear();
    if (apiCodeOut)
        *apiCodeOut = 0;
    try {
        const auto root = nlohmann::json::parse(body, nullptr, false);
        if (root.is_discarded() || !root.is_object())
            return false;
        const int rootCode = root.value("code", 0);
        if (rootCode != 0) {
            if (apiCodeOut)
                *apiCodeOut = rootCode;
            return false;
        }
        const auto reqIt = root.find("req_0");
        if (reqIt == root.end() || !reqIt->is_object())
            return false;
        const int reqCode = reqIt->value("code", -1);
        if (apiCodeOut)
            *apiCodeOut = reqCode;
        if (reqCode != 0)
            return false;
        const auto dataIt = reqIt->find("data");
        if (dataIt == reqIt->end() || !dataIt->is_object())
            return false;
        const auto bodyIt = dataIt->find("body");
        if (bodyIt == dataIt->end() || !bodyIt->is_object())
            return false;
        const auto songIt = bodyIt->find("item_song");
        if (songIt == bodyIt->end() || !songIt->is_object())
            return false;
        const auto itemsIt = songIt->find("items");
        if (itemsIt == songIt->end() || !itemsIt->is_array())
            return false;
        for (const auto& item : *itemsIt) {
            if (!item.is_object())
                continue;
            QqCandidate c;
            if (item.contains("id"))
                c.songid = jsonString(item["id"]);
            if (!isUsableQqSongId(c.songid))
                c.songid.clear();
            c.songmid = item.value("mid", std::string());
            c.name = toWide(item.value("title", item.value("name", std::string())));
            if (item.contains("album") && item["album"].is_object())
                c.albummid = item["album"].value("mid", std::string());
            std::wstring singers;
            if (item.contains("singer") && item["singer"].is_array()) {
                for (const auto& sg : item["singer"]) {
                    if (!sg.is_object())
                        continue;
                    const std::wstring sname = toWide(sg.value("name", std::string()));
                    if (!sname.empty()) {
                        if (!singers.empty())
                            singers += L'/';
                        singers += sname;
                    }
                }
            }
            c.singer = std::move(singers);
            c.intervalMs = static_cast<int64_t>(item.value("interval", 0)) * 1000;
            if (!c.songmid.empty() || !c.songid.empty())
                out.push_back(std::move(c));
        }
        return true;
    } catch (const nlohmann::json::exception&) {
        out.clear();
        return false;
    }
}

bool parseQqDownloadResponse(const std::string& body, std::vector<LyricLine>& out) {
    out.clear();
    if (body.empty())
        return false;
    const std::string resultText = xmlInnerText(body, "result");
    if (!resultText.empty()) {
        char* end = nullptr;
        const long code = std::strtol(resultText.c_str(), &end, 10);
        if (end == resultText.c_str() + resultText.size() && code != 0)
            return false;
    }

    const std::string rawContent = xmlInnerText(body, "content");
    if (rawContent.empty())
        return false;
    std::string decodedMain;
    if (!decodeQqLyricPayload(rawContent, decodedMain))
        return false;

    std::vector<LyricLine> lines;
    if (!parseQrcLyricsText(decodedMain, lines))
        lines = parseLrcText(decodedMain);
    if (lines.empty())
        return false;

    // 原文解析成功后，独立尝试解码同响应携带的翻译（contentts）与罗马音（contentroma），
    // 任一辅助字段损坏只丢弃该辅助字段，不影响主歌词可用性。
    const std::string rawTrans = xmlInnerText(body, "contentts");
    if (!rawTrans.empty()) {
        std::string decodedTrans;
        if (decodeQqLyricPayload(rawTrans, decodedTrans)) {
            std::vector<LyricLine> transLines = parseLrcText(decodedTrans);
            if (transLines.empty())
                parseQrcLyricsText(decodedTrans, transLines);
            if (!transLines.empty())
                attachSecondary(lines, transLines, true);
        }
    }

    const std::string rawRoma = xmlInnerText(body, "contentroma");
    if (!rawRoma.empty()) {
        std::string decodedRoma;
        if (decodeQqLyricPayload(rawRoma, decodedRoma)) {
            std::vector<LyricLine> romaLines;
            if (!parseQrcLyricsText(decodedRoma, romaLines))
                romaLines = parseLrcText(decodedRoma);
            if (!romaLines.empty())
                attachSecondary(lines, romaLines, false);
        }
    }

    out = std::move(lines);
    return true;
}

bool searchQqSongs(CURL* curl, const std::wstring& query, std::vector<QqCandidate>& out,
                   const LyricRequest* request, const std::atomic<bool>* cancel, long timeoutMs) {
    out.clear();
    const std::string keyword = toUtf8(query);
    char* esc = curl_easy_escape(curl, keyword.c_str(), static_cast<int>(keyword.size()));
    const std::string url = "https://c.y.qq.com/soso/fcgi-bin/client_search_cp?w=" +
                            std::string(esc ? esc : "") + "&n=10&p=1&format=json&new_json=1";
    if (esc)
        curl_free(esc);

    std::string body;
    const bool primaryOk =
        httpGet(curl, url, "https://y.qq.com/", body, request, nullptr, nullptr, cancel,
                timeoutMs) &&
        parseQqSongListFromLegacyJson(body, out);
    if (primaryOk && !out.empty())
        return true;

    if ((request && request->cancelled()) || (cancel && cancel->load()))
        return primaryOk;

    // 主搜索通道失败或返回空列表时，回退 u.y.qq.com 的 do_search_v2 备用接口。
    std::vector<QqCandidate> v2Candidates;
    if (searchQqSongsV2(curl, query, v2Candidates, request, cancel, timeoutMs)) {
        if (!v2Candidates.empty() || !primaryOk) {
            out = std::move(v2Candidates);
            return true;
        }
    }
    return primaryOk;
}

std::vector<std::pair<int, const QqCandidate*>> rankQqCandidates(
    const MatchQuery& q, std::vector<QqCandidate>& candidates) {
    deduplicateQqCandidates(candidates);
    const PreparedMatchQuery prepared = prepareMatchQuery(q);
    std::vector<std::pair<int, const QqCandidate*>> ranked;
    for (const auto& candidate : candidates) {
        const int score =
            scoreCandidate(prepared, candidate.name, candidate.singer, candidate.intervalMs);
        if (score >= kScoreThreshold)
            ranked.push_back({score, &candidate});
    }
    std::stable_sort(ranked.begin(), ranked.end(),
                     [](const auto& left, const auto& right) { return left.first > right.first; });
    return ranked;
}

bool downloadQqQrc(CURL* curl, const std::string& songid, std::vector<LyricLine>& out,
                   const LyricRequest* request, const std::atomic<bool>* cancel, long timeoutMs) {
    if (!isUsableQqSongId(songid))
        return false;
    std::string body;
    const std::string form = "version=15&miniversion=100&lrctype=4&musicid=" + songid;
    if (!httpPost(curl, "https://c.y.qq.com/qqmusic/fcgi-bin/lyric_download.fcg",
                  "https://y.qq.com/", form, "application/x-www-form-urlencoded", body, request,
                  nullptr, cancel, timeoutMs))
        return false;
    return parseQqDownloadResponse(body, out);
}

bool downloadQqLrc(CURL* curl, const std::string& songmid, std::vector<LyricLine>& out,
                   const LyricRequest* request, const std::atomic<bool>* cancel, long timeoutMs) {
    const std::string url = "https://c.y.qq.com/lyric/fcgi-bin/fcg_query_lyric_new.fcg?songmid=" +
                            songmid + "&g_tk=5381&format=json&nobase64=0";
    std::string body;
    if (!httpGet(curl, url, "https://y.qq.com/portal/player.html", body, request, nullptr, nullptr,
                 cancel, timeoutMs))
        return false;

    std::string lrc;
    std::string trans;
    std::string roma;
    try {
        auto j = nlohmann::json::parse(body, nullptr, false);
        if (j.is_discarded() || j.value("retcode", -1) != 0)
            return false;
        lrc = base64Decode(j.value("lyric", std::string()));
        trans = base64Decode(j.value("trans", std::string()));
        roma = base64Decode(j.value("roma", std::string()));
    } catch (const nlohmann::json::exception&) {
        return false;
    }
    if (lrc.empty())
        return false;
    out = parseLrcText(lrc);
    if (!trans.empty())
        attachSecondary(out, parseLrcText(trans), true);
    if (!roma.empty())
        attachSecondary(out, parseLrcText(roma), false);
    return !out.empty();
}

void attachQqSecondary(CURL* curl, const std::string& songmid, std::vector<LyricLine>& out,
                       const LyricRequest* request, const std::atomic<bool>* cancel,
                       long timeoutMs) {
    if (songmid.empty() || out.empty())
        return;
    std::vector<LyricLine> qqLines;
    if (!downloadQqLrc(curl, songmid, qqLines, request, cancel, timeoutMs))
        return;
    std::vector<LyricLine> trans;
    std::vector<LyricLine> roma;
    for (const auto& line : qqLines) {
        if (!line.translation.empty())
            trans.push_back({line.ms, line.translation});
        if (!line.romanization.empty())
            roma.push_back({line.ms, line.romanization});
    }
    attachSecondary(out, trans, true);
    attachSecondary(out, roma, false);
}

void fillQqSongInfo(CURL* curl, const std::wstring& title, const std::wstring& artist,
                    int64_t durationMs, SongInfo& info, const LyricRequest* request,
                    const std::atomic<bool>* cancel, long timeoutMs, size_t maxVariants) {
    const MatchQuery q{title, artist, durationMs, extractVersionTags(title)};
    std::unordered_set<std::wstring> searched;
    size_t tried = 0;
    for (const auto& variant : buildSearchVariants(q)) {
        if ((request && request->cancelled()) || (cancel && cancel->load()))
            return;
        if (maxVariants > 0 && tried >= maxVariants)
            return;
        const std::wstring keyword = makeSearchQuery(variant);
        if (!searched.insert(keyword).second)
            continue;
        ++tried;
        std::vector<QqCandidate> cands;
        if (!searchQqSongs(curl, keyword, cands, request, cancel, timeoutMs))
            continue;
        const auto ranked = rankQqCandidates(q, cands);
        if (!ranked.empty()) {
            const QqCandidate* best = ranked.front().second;
            info.songmid = toWide(best->songmid);
            info.albummid = toWide(best->albummid);
            return;
        }
    }
}

bool fetchQqSongIntro(CURL* curl, const std::wstring& title, const std::wstring& artist,
                      int64_t durationMs, QqSongIntro& out, const std::atomic<bool>* cancel,
                      long timeoutMs) {
    out = {};
    if (!curl || title.empty() || (cancel && cancel->load()))
        return false;
    const std::wstring queryText = artist.empty() ? title : title + L" " + artist;
    const MatchQuery q{title, artist, durationMs, extractVersionTags(title)};

    // 优先使用桌面检索接口读取歌曲简介；若遇 2001 限流或请求失败，回退 do_search_v2。
    nlohmann::json request;
    request["comm"] = {{"ct", "19"}, {"cv", "1859"}, {"uin", "0"}};
    request["req"] = {{"module", "music.search.SearchCgiService"},
                      {"method", "DoSearchForQQMusicDesktop"},
                      {"param",
                       {{"query", toUtf8(queryText)},
                        {"num_per_page", 5},
                        {"page_num", 1},
                        {"search_type", 0}}}};
    const std::string data = request.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    char* esc = curl_easy_escape(curl, data.c_str(), static_cast<int>(data.size()));
    const std::string url =
        "https://u.y.qq.com/cgi-bin/musicu.fcg?data=" + std::string(esc ? esc : "");
    if (esc)
        curl_free(esc);
    std::string body;
    bool primaryCompleted = false;
    if (httpGet(curl, url, "https://y.qq.com/", body, nullptr, nullptr, nullptr, cancel,
                timeoutMs)) {
        try {
            const auto j = nlohmann::json::parse(body, nullptr, false);
            const auto reqIt = j.is_object() ? j.find("req") : j.end();
            if (reqIt != j.end() && reqIt->is_object()) {
                const int reqCode = reqIt->value("code", -1);
                if (reqCode == 0) {
                    primaryCompleted = true;
                    const auto dataIt = reqIt->find("data");
                    if (dataIt != reqIt->end() && dataIt->is_object()) {
                        const auto bodyIt = dataIt->find("body");
                        if (bodyIt != dataIt->end() && bodyIt->is_object()) {
                            const auto songIt = bodyIt->find("song");
                            if (songIt != bodyIt->end() && songIt->is_object()) {
                                const auto listIt = songIt->find("list");
                                if (listIt != songIt->end() &&
                                    extractQqIntroFromList(*listIt, q, out))
                                    return true;
                            }
                        }
                    }
                } else if (reqCode == 2001) {
                    runtime_log::writef(
                        L"[lyric][source=qq][intro] desktop-search rate-limited code=2001 "
                        L"title=\"%ls\"",
                        title.c_str());
                }
            }
        } catch (const nlohmann::json::exception&) {
            out = {};
        }
    }
    if (primaryCompleted || (cancel && cancel->load()))
        return false;

    const std::string v2Body = buildQqSearchV2Payload(queryText, 5);
    std::string v2Resp;
    if (!httpPost(curl, "https://u.y.qq.com/cgi-bin/musicu.fcg", "https://y.qq.com/", v2Body,
                  "application/json", v2Resp, nullptr, nullptr, cancel, timeoutMs,
                  "https://y.qq.com"))
        return false;
    try {
        const auto root = nlohmann::json::parse(v2Resp, nullptr, false);
        if (root.is_discarded() || !root.is_object() || root.value("code", -1) != 0)
            return false;
        const auto reqIt = root.find("req_0");
        if (reqIt == root.end() || !reqIt->is_object() || reqIt->value("code", -1) != 0)
            return false;
        const auto dataIt = reqIt->find("data");
        if (dataIt == reqIt->end() || !dataIt->is_object())
            return false;
        const auto bodyIt = dataIt->find("body");
        if (bodyIt == dataIt->end() || !bodyIt->is_object())
            return false;
        const auto songIt = bodyIt->find("item_song");
        if (songIt == bodyIt->end() || !songIt->is_object())
            return false;
        const auto itemsIt = songIt->find("items");
        if (itemsIt == songIt->end())
            return false;
        return extractQqIntroFromList(*itemsIt, q, out);
    } catch (const nlohmann::json::exception&) {
        out = {};
        return false;
    }
}

} // namespace lyric_detail
