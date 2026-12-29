#include "lyric_provider.h"

#include "logging/runtime_logger.h"
#include "lyric/custom_local_lyric_index.h"
#include "lyric/local_lyric_index.h"
#include "lyric/lyric_http.h"
#include "lyric/lyric_matching.h"
#include "lyric/soda_lyric_timing.h"
#include "lyric/sources/kugou_lyric_source.h"
#include "lyric/sources/lrclib_lyric_source.h"
#include "lyric/sources/netease_lyric_source.h"
#include "lyric/sources/qq_lyric_source.h"
#include "lyric/sources/soda_lyric_source.h"
#include "media/player_source.h"
#include "util/background_threads.h"

#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <list>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace {

constexpr size_t kCacheCapacity = 32;
constexpr long kAutoOnlineTimeoutMs = 4500;
constexpr long kLrclibAutoTimeoutMs = 4000;
constexpr long kSecondaryAttachTimeoutMs = 2500;
constexpr long kManualSearchTimeoutMs = 5000;
constexpr long kManualLrclibTimeoutMs = 4500;

struct ThreadJoinGuard {
    std::vector<std::thread>& threads;
    ~ThreadJoinGuard() {
        for (auto& t : threads) {
            if (t.joinable())
                t.join();
        }
    }
};

std::wstring candidateDedupKey(const SearchCandidate& candidate) {
    std::wstring id;
    switch (candidate.source) {
    case LyricSource::Krc:
        id = candidate.kugouHash;
        break;
    case LyricSource::Qrc:
        id = candidate.songid;
        break;
    case LyricSource::Lrc:
        id = candidate.songmid;
        break;
    case LyricSource::Yrc:
        id = candidate.neteaseSongId;
        break;
    case LyricSource::Soda:
        id = candidate.sodaSongId;
        break;
    case LyricSource::Lrclib:
        id = std::to_wstring(candidate.lrclibId);
        break;
    case LyricSource::LocalLrc:
    case LyricSource::LocalAudio:
        id = candidate.localPath;
        break;
    }
    return std::to_wstring(static_cast<int>(candidate.source)) + L"|" + id;
}

bool linesHaveSecondary(const std::vector<LyricLine>& lines) {
    return std::any_of(lines.begin(), lines.end(), [](const LyricLine& line) {
        return !line.translation.empty() || !line.romanization.empty();
    });
}

struct CacheEntry {
    std::vector<LyricLine> lines;
    SongInfo info;
};

// ---------- 手动歌词按歌分文件持久化 ----------

// 文件名可读部分：替换 Windows 非法字符，截断防超长
std::wstring sanitizeFileName(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t ch : s) {
        if (ch == L'\\' || ch == L'/' || ch == L':' || ch == L'*' || ch == L'?' ||
            ch == L'"' || ch == L'<' || ch == L'>' || ch == L'|' || ch < 0x20)
            out.push_back(L'_');
        else
            out.push_back(ch);
    }
    while (!out.empty() && (out.back() == L' ' || out.back() == L'.'))
        out.pop_back();
    if (out.size() > 50)
        out.resize(50);
    return out.empty() ? L"lyric" : out;
}

// FNV-1a 64 位哈希（对 key 的 UTF-8 字节），避免可读部分截断后重名
uint64_t fnv1a64(const std::string& s) {
    uint64_t h = 14695981039346656037ull;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ull;
    }
    return h;
}

// 手动歌词文件名：平台前缀 + 可读部分 + 来源键哈希，
// 如 "qq-歌名 - 歌手-a1b2c3d4e5f60708.json"。
std::wstring manualFileName(const std::wstring& title, const std::wstring& artist,
                            const std::wstring& key, SmtcPlayerType player) {
    const std::wstring readable = sanitizeFileName(title + L" - " + artist);
    wchar_t hex[17];
    std::swprintf(hex, 17, L"%016llx",
                  static_cast<unsigned long long>(fnv1a64(lyric_detail::toUtf8(key))));
    const wchar_t* prefix = player == SmtcPlayerType::Spotify    ? L"spotify-"
                            : player == SmtcPlayerType::SaltPlayer ? L"saltplayer-"
                            : player_source::usesGenericLyricIdentity(player) ? L"generic-"
                            : player == SmtcPlayerType::Soda       ? L"soda-"
                            : player == SmtcPlayerType::NetEase    ? L"netease-"
                                                                   : L"qq-";
    return std::wstring(prefix) + readable + L"-" + hex + L".json";
}

// 旧版本文件名没有平台前缀；保留此函数用于读取已有手动歌词。
std::wstring legacyManualFileName(const std::wstring& title, const std::wstring& artist,
                                  const std::wstring& key) {
    const std::wstring readable = sanitizeFileName(title + L" - " + artist);
    wchar_t hex[17];
    std::swprintf(hex, 17, L"%016llx",
                  static_cast<unsigned long long>(fnv1a64(lyric_detail::toUtf8(key))));
    return readable + L"-" + hex + L".json";
}

} // namespace

struct LyricProvider::Impl {
    mutable std::mutex mtx;
    std::unordered_map<std::wstring, CacheEntry> cache;
    std::unordered_map<std::wstring, CacheEntry> manualOverrides; // 已加载的手动歌词（懒加载缓存）
    std::wstring overrideDir; // 手动歌词持久化目录（每首歌一个 JSON 文件），空表示不持久化
    std::wstring onlineCacheDir; // 在线歌词磁盘缓存目录（每首歌一个 JSON 文件），空表示不落盘
    std::atomic<uint64_t> onlineCacheClearGeneration{0};
    bool qqLocalLyricsEnabled = false;
    std::wstring qqLocalLyricsDir;
    std::wstring qqLocalLyricOrderDir;
    std::shared_ptr<const lyric_detail::LocalLyricIndex> qqLocalIndex;
    bool qqLocalIndexBuilding = false;
    uint64_t qqLocalConfigGeneration = 0;
    std::chrono::steady_clock::time_point qqLocalIndexRefreshedAt{};
    std::condition_variable qqLocalIndexCv;
    bool customLocalLyricsEnabled = false;
    std::wstring customLocalLyricsDir;
    std::wstring customLocalLyricOrderDir;
    CustomLocalLyricsScope customLocalScope = CustomLocalLyricsScope::All;
    std::vector<GenericSmtcAppRule> customLocalPlayers;
    SourceTargetResolver sourceTargetResolver;
    std::shared_ptr<const lyric_detail::CustomLocalLyricIndex> customLocalIndex;
    bool customLocalIndexBuilding = false;
    uint64_t customLocalConfigGeneration = 0;
    std::chrono::steady_clock::time_point customLocalIndexRefreshedAt{};
    std::condition_variable customLocalIndexCv;
    std::list<std::wstring> lru; // 前 = 最近使用
    std::unordered_map<std::wstring, std::list<std::wstring>::iterator> lruIt;
    std::atomic<uint64_t> generation{0};
    std::atomic<uint64_t> searchGeneration{0};
    BackgroundThreads threads;

    ~Impl() {
        // 先置退出标志：在途 curl 请求经进度回调立即中断，候选循环提前退出
        lyric_detail::setLyricShutdown(true);
        {
            std::lock_guard<std::mutex> lk(mtx);
            qqLocalIndexBuilding = false;
            qqLocalIndexCv.notify_all();
            customLocalIndexBuilding = false;
            customLocalIndexCv.notify_all();
        }
        threads.stopAndJoin();
    }

    // 调用方需已持有 mtx；目录变化或开关变化时丢弃旧索引并异步重建。
    void rebuildLocalIndexLocked() {
        ++qqLocalConfigGeneration;
        qqLocalIndex.reset();
        if (!qqLocalLyricsEnabled || qqLocalLyricsDir.empty()) {
            qqLocalIndexBuilding = false;
            qqLocalIndexRefreshedAt = {};
            qqLocalIndexCv.notify_all();
            return;
        }

        const uint64_t configGeneration = qqLocalConfigGeneration;
        const std::wstring root = qqLocalLyricsDir;
        const std::wstring orderDir = qqLocalLyricOrderDir;
        qqLocalIndexBuilding = true;
        Impl* impl = this;
        threads.start([impl, root, orderDir, configGeneration](const std::atomic<bool>&) {
            auto index = lyric_detail::buildLocalLyricIndex(root, orderDir);
            std::lock_guard<std::mutex> lk(impl->mtx);
            if (impl->qqLocalConfigGeneration != configGeneration)
                return;
            impl->qqLocalIndex = std::move(index);
            impl->qqLocalIndexBuilding = false;
            impl->qqLocalIndexRefreshedAt = std::chrono::steady_clock::now();
            runtime_log::writef(L"[lyric][local-index][QQ] root=\"%ls\" bundles=%zu",
                                root.c_str(), impl->qqLocalIndex->bundles.size());
            impl->qqLocalIndexCv.notify_all();
        });
    }

    bool acquireLocalIndex(std::shared_ptr<const lyric_detail::LocalLyricIndex>& index) {
        {
            std::unique_lock<std::mutex> lk(mtx);
            while (true) {
                if (lyric_detail::isLyricShuttingDown() || !qqLocalLyricsEnabled ||
                    qqLocalLyricsDir.empty())
                    return false;
                if (!qqLocalIndexBuilding) {
                    index = qqLocalIndex;
                    break;
                }
                qqLocalIndexCv.wait(lk, [this] {
                    return lyric_detail::isLyricShuttingDown() || !qqLocalIndexBuilding;
                });
            }
        }
        return static_cast<bool>(index);
    }

    // QQ 会在程序运行期间继续写入新的 QRC 文件。歌词未命中时允许后台刷新索引，
    // 但限制刷新频率并校验根目录修改时间，避免没有本地歌词的歌曲连续触发全目录扫描。
    bool refreshLocalIndex(std::shared_ptr<const lyric_detail::LocalLyricIndex>& index) {
        std::wstring root;
        std::shared_ptr<const lyric_detail::LocalLyricIndex> current;
        {
            std::lock_guard<std::mutex> lk(mtx);
            if (lyric_detail::isLyricShuttingDown() || !qqLocalLyricsEnabled ||
                qqLocalLyricsDir.empty())
                return false;

            const auto now = std::chrono::steady_clock::now();
            if (!qqLocalIndexBuilding && qqLocalIndex &&
                qqLocalIndexRefreshedAt.time_since_epoch().count() != 0) {
                const auto elapsed = now - qqLocalIndexRefreshedAt;
                if (elapsed < std::chrono::seconds(2)) {
                    index = qqLocalIndex;
                    return true;
                }
                if (elapsed < std::chrono::seconds(15) && qqLocalIndex->hasRootWriteTime) {
                    root = qqLocalLyricsDir;
                    current = qqLocalIndex;
                }
            }
        }
        if (current) {
            std::error_code ec;
            const auto writeTime = std::filesystem::last_write_time(std::filesystem::path(root), ec);
            if (!ec && writeTime == current->rootWriteTime) {
                std::lock_guard<std::mutex> lk(mtx);
                if (qqLocalIndex == current)
                    qqLocalIndexRefreshedAt = std::chrono::steady_clock::now();
                index = std::move(current);
                return true;
            }
        }
        {
            std::lock_guard<std::mutex> lk(mtx);
            if (lyric_detail::isLyricShuttingDown() || !qqLocalLyricsEnabled ||
                qqLocalLyricsDir.empty())
                return false;
            if (!qqLocalIndexBuilding)
                rebuildLocalIndexLocked();
        }
        return acquireLocalIndex(index);
    }

    bool lookupLocalLyrics(const std::wstring& title, const std::wstring& artist,
                           std::vector<LyricLine>& out, SongInfo& info) {
        std::shared_ptr<const lyric_detail::LocalLyricIndex> index;
        if (!acquireLocalIndex(index))
            return false;
        if (lyric_detail::lookupLocalLyric(*index, title, artist, out, info))
            return true;
        if (!refreshLocalIndex(index))
            return false;
        const bool hit = lyric_detail::lookupLocalLyric(*index, title, artist, out, info);
        if (!hit) {
            runtime_log::writef(L"[lyric][local-no-match][QQ] title=\"%ls\" artist=\"%ls\" "
                                L"indexed-bundles=%zu",
                                title.c_str(), artist.c_str(), index->bundles.size());
        }
        return hit;
    }

    bool localOrderOnlineFirst(const std::wstring& title, const std::wstring& artist) {
        std::shared_ptr<const lyric_detail::LocalLyricIndex> index;
        if (!acquireLocalIndex(index))
            return false;
        // 顺序判断仅查询当前已有索引，不在未命中时触发全目录同步重扫。
        const auto candidates = lyric_detail::findLocalLyricCandidates(*index, title, artist);
        return !candidates.empty() &&
               lyric_detail::readLocalOrderOverride(index->bundles[candidates.front()]);
    }

    bool setLocalOrderOverride(const std::wstring& title, const std::wstring& artist,
                               bool onlineFirst) {
        std::shared_ptr<const lyric_detail::LocalLyricIndex> index;
        if (!acquireLocalIndex(index))
            return false;
        auto candidates = lyric_detail::findLocalLyricCandidates(*index, title, artist);
        if (candidates.empty()) {
            if (!refreshLocalIndex(index))
                return false;
            candidates = lyric_detail::findLocalLyricCandidates(*index, title, artist);
        }
        if (candidates.empty())
            return false;
        return lyric_detail::writeLocalOrderOverride(index->bundles[candidates.front()],
                                                   onlineFirst);
    }

    // 调用方需已持有 mtx；目录或开关变化时异步重建单层目录索引。
    void rebuildCustomLocalIndexLocked() {
        ++customLocalConfigGeneration;
        customLocalIndex.reset();
        if (!customLocalLyricsEnabled || customLocalLyricsDir.empty()) {
            customLocalIndexBuilding = false;
            customLocalIndexRefreshedAt = {};
            customLocalIndexCv.notify_all();
            return;
        }

        const uint64_t configGeneration = customLocalConfigGeneration;
        const std::wstring root = customLocalLyricsDir;
        customLocalIndexBuilding = true;
        Impl* impl = this;
        threads.start([impl, root, configGeneration](const std::atomic<bool>&) {
            auto index = lyric_detail::buildCustomLocalLyricIndex(root);
            std::lock_guard<std::mutex> lk(impl->mtx);
            if (impl->customLocalConfigGeneration != configGeneration)
                return;
            impl->customLocalIndex = std::move(index);
            impl->customLocalIndexBuilding = false;
            impl->customLocalIndexRefreshedAt = std::chrono::steady_clock::now();
            runtime_log::writef(L"[lyric][custom-local-index] root=\"%ls\" entries=%zu",
                                root.c_str(), impl->customLocalIndex->entries.size());
            impl->customLocalIndexCv.notify_all();
        });
    }

    bool acquireCustomLocalIndex(
        std::shared_ptr<const lyric_detail::CustomLocalLyricIndex>& index) {
        {
            std::unique_lock<std::mutex> lk(mtx);
            while (true) {
                if (lyric_detail::isLyricShuttingDown() || !customLocalLyricsEnabled ||
                    customLocalLyricsDir.empty())
                    return false;
                if (!customLocalIndexBuilding) {
                    index = customLocalIndex;
                    break;
                }
                customLocalIndexCv.wait(lk, [this] {
                    return lyric_detail::isLyricShuttingDown() || !customLocalIndexBuilding;
                });
            }
        }
        return static_cast<bool>(index);
    }

    bool refreshCustomLocalIndex(
        std::shared_ptr<const lyric_detail::CustomLocalLyricIndex>& index) {
        std::wstring root;
        std::shared_ptr<const lyric_detail::CustomLocalLyricIndex> current;
        {
            std::lock_guard<std::mutex> lk(mtx);
            if (lyric_detail::isLyricShuttingDown() || !customLocalLyricsEnabled ||
                customLocalLyricsDir.empty())
                return false;

            const auto now = std::chrono::steady_clock::now();
            if (!customLocalIndexBuilding && customLocalIndex &&
                customLocalIndexRefreshedAt.time_since_epoch().count() != 0) {
                const auto elapsed = now - customLocalIndexRefreshedAt;
                if (elapsed < std::chrono::seconds(2)) {
                    index = customLocalIndex;
                    return true;
                }
                if (elapsed < std::chrono::seconds(30) && customLocalIndex->hasRootWriteTime) {
                    root = customLocalLyricsDir;
                    current = customLocalIndex;
                }
            }
        }
        if (current) {
            std::error_code ec;
            const auto writeTime = std::filesystem::last_write_time(std::filesystem::path(root), ec);
            if (!ec && writeTime == current->rootWriteTime) {
                std::lock_guard<std::mutex> lk(mtx);
                if (customLocalIndex == current)
                    customLocalIndexRefreshedAt = std::chrono::steady_clock::now();
                index = std::move(current);
                return true;
            }
        }
        {
            std::lock_guard<std::mutex> lk(mtx);
            if (lyric_detail::isLyricShuttingDown() || !customLocalLyricsEnabled ||
                customLocalLyricsDir.empty())
                return false;
            if (!customLocalIndexBuilding)
                rebuildCustomLocalIndexLocked();
        }
        return acquireCustomLocalIndex(index);
    }

    bool isCustomLocalAllowed(SmtcPlayerType player, const std::wstring& sourceId) const {
        CustomLocalLyricsScope scope = CustomLocalLyricsScope::All;
        std::vector<GenericSmtcAppRule> players;
        SourceTargetResolver resolver;
        {
            std::lock_guard<std::mutex> lk(mtx);
            if (!customLocalLyricsEnabled || customLocalLyricsDir.empty())
                return false;
            scope = customLocalScope;
            if (scope == CustomLocalLyricsScope::All)
                return true;
            players = customLocalPlayers;
            resolver = sourceTargetResolver;
        }
        if (players.empty())
            return false;
        const AudioSessionTarget target =
            (resolver && !sourceId.empty()) ? resolver(sourceId) : AudioSessionTarget{};
        return lyric_detail::matchesCustomLocalPlayerRules(player, sourceId, target, players);
    }

    bool lookupCustomLocalLyrics(const std::wstring& title, const std::wstring& artist,
                                 int64_t durationMs, std::vector<LyricLine>& out, SongInfo& info) {
        std::shared_ptr<const lyric_detail::CustomLocalLyricIndex> index;
        if (!acquireCustomLocalIndex(index))
            return false;
        if (lyric_detail::lookupCustomLocalLyric(*index, title, artist, durationMs, out, info))
            return true;
        if (!refreshCustomLocalIndex(index))
            return false;
        const bool hit =
            lyric_detail::lookupCustomLocalLyric(*index, title, artist, durationMs, out, info);
        if (!hit) {
            runtime_log::writef(L"[lyric][custom-local-no-match] title=\"%ls\" artist=\"%ls\" "
                                L"indexed-entries=%zu",
                                title.c_str(), artist.c_str(), index->entries.size());
        }
        return hit;
    }

    std::vector<SearchCandidate> searchCustomLocalLyrics(const std::wstring& title,
                                                         const std::wstring& artist) {
        std::shared_ptr<const lyric_detail::CustomLocalLyricIndex> index;
        if (!acquireCustomLocalIndex(index)) {
            if (!refreshCustomLocalIndex(index))
                return {};
        } else {
            refreshCustomLocalIndex(index);
        }
        return index ? lyric_detail::searchCustomLocalCandidates(*index, title, artist)
                     : std::vector<SearchCandidate>{};
    }

    bool customLocalOrderOnlineFirst(const std::wstring& key, const std::wstring& title,
                                     const std::wstring& artist, SmtcPlayerType player) {
        std::wstring orderDir;
        {
            std::lock_guard<std::mutex> lk(mtx);
            orderDir = customLocalLyricOrderDir;
        }
        if (orderDir.empty())
            return false;
        return lyric_detail::readCustomLocalOrderOverride(
            lyric_detail::customLocalOrderPath(orderDir, key, title, artist, player));
    }

    bool setCustomLocalOrderOverride(const std::wstring& key, const std::wstring& title,
                                     const std::wstring& artist, SmtcPlayerType player,
                                     bool onlineFirst) {
        std::wstring orderDir;
        {
            std::lock_guard<std::mutex> lk(mtx);
            orderDir = customLocalLyricOrderDir;
        }
        if (orderDir.empty())
            return false;
        return lyric_detail::writeCustomLocalOrderOverride(
            lyric_detail::customLocalOrderPath(orderDir, key, title, artist, player), onlineFirst);
    }

    bool cacheGet(const std::wstring& key, CacheEntry& out) {
        const auto it = cache.find(key);
        if (it == cache.end())
            return false;
        lru.erase(lruIt[key]);
        lru.push_front(key);
        lruIt[key] = lru.begin();
        out = it->second;
        return true;
    }

    void cachePut(const std::wstring& key, CacheEntry entry) {
        cache[key] = std::move(entry);
        const auto it = lruIt.find(key);
        if (it != lruIt.end())
            lru.erase(it->second);
        lru.push_front(key);
        lruIt[key] = lru.begin();
        while (lru.size() > kCacheCapacity) {
            const std::wstring victim = lru.back();
            cache.erase(victim);
            lruIt.erase(victim);
            lru.pop_back();
        }
    }

    static std::wstring onlineCacheFilePath(const std::wstring& dir, const std::wstring& key) {
        if (dir.empty() || key.empty())
            return {};
        wchar_t hex[17]{};
        std::swprintf(hex, std::size(hex), L"%016llx",
                      static_cast<unsigned long long>(fnv1a64(lyric_detail::toUtf8(key))));
        return dir + L"\\" + hex + L".json";
    }

    static bool loadOnlineCacheFile(const std::wstring& path, const std::wstring& expectedKey,
                                    CacheEntry& entry) {
        try {
            std::ifstream f(std::filesystem::path(path), std::ios::binary);
            if (!f)
                return false;
            auto e = nlohmann::json::parse(f, nullptr, false);
            if (e.is_discarded() || !e.is_object() || e.value("version", 0) != 1)
                return false;
            if (lyric_detail::toWide(e.value("key", std::string())) != expectedKey)
                return false;
            entry = {};
            entry.info.songmid = lyric_detail::toWide(e.value("songmid", std::string()));
            entry.info.albummid = lyric_detail::toWide(e.value("albummid", std::string()));
            entry.info.neteaseSongId =
                lyric_detail::toWide(e.value("neteaseSongId", std::string()));
            const int origin = e.value("lyricOrigin", 0);
            if (origin >= static_cast<int>(LyricOrigin::Unknown) &&
                origin <= static_cast<int>(LyricOrigin::LocalAudio))
                entry.info.lyricOrigin = static_cast<LyricOrigin>(origin);
            entry.info.matchedTitle = lyric_detail::toWide(e.value("matchedTitle", std::string()));
            entry.info.matchedArtist =
                lyric_detail::toWide(e.value("matchedArtist", std::string()));
            entry.info.matchedDurationMs = e.value("matchedDurationMs", static_cast<int64_t>(0));
            entry.info.timingOffsetMs = e.value("timingOffsetMs", static_cast<int64_t>(0));
            entry.info.timingOffsetKnown = e.value("timingOffsetKnown", false);
            entry.info.sourceOffsetMs = e.value("sourceOffsetMs", static_cast<int64_t>(0));
            if (!e.contains("lines") || !e["lines"].is_array())
                return false;
            for (const auto& l : e["lines"]) {
                if (!l.is_array() || l.size() < 2)
                    continue;
                LyricLine line{l[0].get<int64_t>(),
                               lyric_detail::toWide(l[1].get<std::string>()), {}};
                if (l.size() >= 3 && l[2].is_array()) {
                    for (const auto& c : l[2]) {
                        if (!c.is_array() || c.size() < 3)
                            continue;
                        line.chars.push_back(
                            {c[0].get<int64_t>(), c[1].get<int64_t>(),
                             lyric_detail::toWide(c[2].get<std::string>())});
                    }
                }
                if (l.size() >= 4 && l[3].is_string())
                    line.translation = lyric_detail::toWide(l[3].get<std::string>());
                if (l.size() >= 5 && l[4].is_string())
                    line.romanization = lyric_detail::toWide(l[4].get<std::string>());
                entry.lines.push_back(std::move(line));
            }
            return !entry.lines.empty();
        } catch (...) {
            return false;
        }
    }

    static void saveOnlineCacheFile(const std::wstring& path, const std::wstring& key,
                                    const CacheEntry& entry) {
        if (path.empty() || entry.lines.empty())
            return;
        try {
            nlohmann::json e;
            e["version"] = 1;
            e["key"] = lyric_detail::toUtf8(key);
            e["songmid"] = lyric_detail::toUtf8(entry.info.songmid);
            e["albummid"] = lyric_detail::toUtf8(entry.info.albummid);
            e["neteaseSongId"] = lyric_detail::toUtf8(entry.info.neteaseSongId);
            e["lyricOrigin"] = static_cast<int>(entry.info.lyricOrigin);
            e["matchedTitle"] = lyric_detail::toUtf8(entry.info.matchedTitle);
            e["matchedArtist"] = lyric_detail::toUtf8(entry.info.matchedArtist);
            e["matchedDurationMs"] = entry.info.matchedDurationMs;
            e["timingOffsetMs"] = entry.info.timingOffsetMs;
            e["timingOffsetKnown"] = entry.info.timingOffsetKnown;
            e["sourceOffsetMs"] = entry.info.sourceOffsetMs;
            nlohmann::json arr = nlohmann::json::array();
            for (const auto& l : entry.lines) {
                nlohmann::json chars = nlohmann::json::array();
                for (const auto& c : l.chars)
                    chars.push_back({c.startMs, c.endMs, lyric_detail::toUtf8(c.text)});
                arr.push_back({l.ms, lyric_detail::toUtf8(l.text), std::move(chars),
                               lyric_detail::toUtf8(l.translation),
                               lyric_detail::toUtf8(l.romanization)});
            }
            e["lines"] = std::move(arr);
            cache_cleanup::writeFileAtomic(
                path, e.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
        } catch (...) {
        }
    }

    // 内存热缓存未命中时无锁读取磁盘缓存并回填内存；命中时节流刷新 mtime 供 LRU 淘汰使用。
    bool lookupOnlineCache(const std::wstring& key, uint64_t clearGen, CacheEntry& out) {
        std::wstring diskPath;
        bool memHit = false;
        {
            std::lock_guard<std::mutex> lk(mtx);
            diskPath = onlineCacheFilePath(onlineCacheDir, key);
            memHit = cacheGet(key, out);
        }
        if (memHit) {
            if (!diskPath.empty())
                cache_cleanup::touchFileMtimeIfStale(diskPath);
            return true;
        }
        if (diskPath.empty() ||
            onlineCacheClearGeneration.load(std::memory_order_acquire) != clearGen)
            return false;
        CacheEntry diskEntry;
        if (!loadOnlineCacheFile(diskPath, key, diskEntry))
            return false;
        cache_cleanup::touchFileMtimeIfStale(diskPath);
        if (onlineCacheClearGeneration.load(std::memory_order_acquire) == clearGen) {
            std::lock_guard<std::mutex> lk(mtx);
            if (onlineCacheClearGeneration.load(std::memory_order_acquire) == clearGen)
                cachePut(key, diskEntry);
        }
        out = std::move(diskEntry);
        return true;
    }

    // 仅在线联网成功的结果调用：写入内存热缓存并在释放锁后原子落盘。
    void storeOnlineCache(const std::wstring& key, uint64_t clearGen, CacheEntry entry) {
        if (entry.lines.empty() ||
            onlineCacheClearGeneration.load(std::memory_order_acquire) != clearGen)
            return;
        std::wstring diskPath;
        {
            std::lock_guard<std::mutex> lk(mtx);
            if (onlineCacheClearGeneration.load(std::memory_order_acquire) != clearGen)
                return;
            diskPath = onlineCacheFilePath(onlineCacheDir, key);
            cachePut(key, entry);
        }
        if (!diskPath.empty() && !lyric_detail::isLyricShuttingDown() &&
            onlineCacheClearGeneration.load(std::memory_order_acquire) == clearGen) {
            saveOnlineCacheFile(diskPath, key, entry);
        }
    }

    // ---------- 手动歌词持久化（每首歌一个 JSON 文件，UTF-8） ----------

    std::wstring overrideFilePath(const std::wstring& key, const std::wstring& title,
                                  const std::wstring& artist, SmtcPlayerType player,
                                  bool legacy) const {
        if (overrideDir.empty())
            return {};
        const std::wstring fileName = legacy
                                          ? legacyManualFileName(title, artist, key)
                                          : manualFileName(title, artist, key, player);
        return overrideDir + L"\\" + fileName;
    }

    bool loadOverrideFile(const std::wstring& path, CacheEntry& entry) {
        try {
            std::ifstream f(std::filesystem::path(path), std::ios::binary);
            if (!f)
                return false;
            auto e = nlohmann::json::parse(f, nullptr, false);
            if (e.is_discarded() || !e.is_object())
                return false;
            entry.info.songmid = lyric_detail::toWide(e.value("songmid", std::string()));
            entry.info.albummid = lyric_detail::toWide(e.value("albummid", std::string()));
            entry.info.neteaseSongId =
                lyric_detail::toWide(e.value("neteaseSongId", std::string()));
            if (e["lines"].is_array()) {
                for (const auto& l : e["lines"]) {
                    if (!l.is_array() || l.size() < 2)
                        continue;
                    LyricLine line{l[0].get<int64_t>(),
                                   lyric_detail::toWide(l[1].get<std::string>()), {}};
                    // 第三项为逐字时间轴（旧格式没有则留空，兼容旧文件）
                    if (l.size() >= 3 && l[2].is_array()) {
                        for (const auto& c : l[2]) {
                            if (!c.is_array() || c.size() < 3)
                                continue;
                            line.chars.push_back(
                                {c[0].get<int64_t>(), c[1].get<int64_t>(),
                                 lyric_detail::toWide(c[2].get<std::string>())});
                        }
                    }
                    // 第四、五项分别为翻译和罗马音；旧文件缺失时保持为空。
                    if (l.size() >= 4 && l[3].is_string())
                        line.translation = lyric_detail::toWide(l[3].get<std::string>());
                    if (l.size() >= 5 && l[4].is_string())
                        line.romanization = lyric_detail::toWide(l[4].get<std::string>());
                    entry.lines.push_back(std::move(line));
                }
            }
            return !entry.lines.empty();
        } catch (...) {
            return false;
        }
    }

    void saveOverrideFile(const std::wstring& path, const std::wstring& title,
                          const std::wstring& artist, int64_t durationMs,
                          const CacheEntry& entry) {
        try {
            std::filesystem::create_directories(std::filesystem::path(path).parent_path());
            nlohmann::json e;
            e["title"] = lyric_detail::toUtf8(title);
            e["artist"] = lyric_detail::toUtf8(artist);
            e["durationMs"] = durationMs;
            e["songmid"] = lyric_detail::toUtf8(entry.info.songmid);
            e["albummid"] = lyric_detail::toUtf8(entry.info.albummid);
            e["neteaseSongId"] = lyric_detail::toUtf8(entry.info.neteaseSongId);
            nlohmann::json arr = nlohmann::json::array();
            for (const auto& l : entry.lines) {
                nlohmann::json chars = nlohmann::json::array();
                for (const auto& c : l.chars)
                    chars.push_back({c.startMs, c.endMs, lyric_detail::toUtf8(c.text)});
                arr.push_back({l.ms, lyric_detail::toUtf8(l.text), std::move(chars),
                               lyric_detail::toUtf8(l.translation),
                               lyric_detail::toUtf8(l.romanization)});
            }
            e["lines"] = std::move(arr);
            std::ofstream f(std::filesystem::path(path), std::ios::binary | std::ios::trunc);
            f << e.dump(2);
        } catch (...) {
        }
    }

    // 查找一首歌的手动歌词：先查内存，未命中再查对应文件（找到则载入内存）
    // 调用方需已持有 mtx
    bool manualOverrideGet(const std::wstring& key, const std::wstring& title,
                           const std::wstring& artist, SmtcPlayerType player, CacheEntry& out) {
        const auto it = manualOverrides.find(key);
        if (it != manualOverrides.end()) {
            out = it->second;
            return true;
        }
        const std::wstring path = overrideFilePath(key, title, artist, player, false);
        if (path.empty())
            return false;
        CacheEntry entry;
        if (!loadOverrideFile(path, entry)) {
            // 只有早期 QQ／网易云保存过无平台前缀的文件；汽水、Spotify、椒盐音乐、酷狗音乐与
            // Generic 从一开始就带前缀，不需要回退到旧命名。
            if (player == SmtcPlayerType::Soda || player == SmtcPlayerType::Spotify ||
                player == SmtcPlayerType::SaltPlayer ||
                player_source::usesGenericLyricIdentity(player))
                return false;
            // 兼容改名前已经存在的无前缀文件；新保存的文件只使用带前缀路径。
            const std::wstring legacyPath = overrideFilePath(key, title, artist, player, true);
            if (!loadOverrideFile(legacyPath, entry))
                return false;
        }
        manualOverrides[key] = entry;
        out = std::move(entry);
        return true;
    }

    bool fetchOnline(const std::wstring& title, const std::wstring& artist,
                     const std::wstring& album, int64_t durationMs, std::vector<LyricLine>& out,
                     SongInfo& info, SmtcPlayerType player,
                     const lyric_detail::LyricRequest& request) {
        if (title.empty() || request.cancelled())
            return false;
        out.clear();
        info = {};

        auto diagCollector = lyric_detail::currentDiagnosticsCollector();
        const lyric_detail::MatchQuery q{title, artist, durationMs,
                                         lyric_detail::extractVersionTags(title)};
        const std::vector<lyric_detail::SearchVariant> variants =
            lyric_detail::buildSearchVariants(q);

        struct WorkerOutcome {
            bool done = false;
            bool ok = false;
            bool isWordSync = false;
            int matchScore = 0;
            std::vector<LyricLine> lines;
            SongInfo info;
        };

        // 第一波受控并发：酷狗、QQ（QRC/LRC）、网易云同时检索，保持 酷狗 > QQ > 网易云 优先级。
        {
            std::atomic<bool> wave1Cancel{false};
            std::mutex waveMtx;
            std::condition_variable waveCv;
            WorkerOutcome kugouOutcome;
            WorkerOutcome qqOutcome;
            WorkerOutcome neteaseOutcome;
            std::string bestQqSongmid;
            std::string bestQqAlbummid;
            int bestQqScore = 0;
            const bool runNetease = player != SmtcPlayerType::NetEase;
            if (!runNetease)
                neteaseOutcome.done = true;

            std::vector<std::thread> wave1Threads;
            ThreadJoinGuard wave1Join{wave1Threads};
            wave1Threads.reserve(runNetease ? 3 : 2);

            wave1Threads.emplace_back([&]() {
                lyric_detail::ScopedDiagnosticsCollector diagGuard(diagCollector);
                bool ok = false;
                int localMatchScore = 0;
                std::vector<LyricLine> lines;
                SongInfo localInfo;
                const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> handle(
                    curl_easy_init(), curl_easy_cleanup);
                CURL* curl = handle.get();
                if (curl && !request.cancelled() && !wave1Cancel.load()) {
                    std::unordered_set<std::wstring> searchedQueries;
                    std::unordered_set<std::string> attemptedHashes;
                    for (const auto& variant : variants) {
                        if (request.cancelled() || wave1Cancel.load())
                            break;
                        const std::wstring queryKey =
                            lyric_detail::lowerW(lyric_detail::makeSearchQuery(variant));
                        if (!searchedQueries.insert(queryKey).second)
                            continue;
                        std::vector<lyric_detail::KugouSong> songs;
                        if (!lyric_detail::kugouSearchSongs(curl, variant.title, variant.artist, 10,
                                                            songs, &request, &wave1Cancel,
                                                            kAutoOnlineTimeoutMs))
                            continue;
                        const auto ranked = lyric_detail::rankKugouCandidates(q, songs);
                        for (const auto& [score, song] : ranked) {
                            if (request.cancelled() || wave1Cancel.load())
                                break;
                            if (!attemptedHashes.insert(song->hash).second)
                                continue;
                            lines.clear();
                            const int64_t lyricDuration = q.durationMs > 0 ? q.durationMs
                                                                           : song->durationMs;
                            if (lyric_detail::fetchKrcByHash(curl, song->hash, lyricDuration, lines,
                                                             &request, &wave1Cancel,
                                                             kAutoOnlineTimeoutMs) &&
                                !lines.empty()) {
                                localInfo.lyricOrigin = LyricOrigin::Kugou;
                                localInfo.matchedTitle = song->name;
                                localInfo.matchedArtist = song->singer;
                                localInfo.matchedDurationMs = song->durationMs;
                                localMatchScore = score;
                                ok = true;
                                break;
                            }
                        }
                        if (ok)
                            break;
                    }
                }
                {
                    std::lock_guard<std::mutex> lk(waveMtx);
                    kugouOutcome.done = true;
                    kugouOutcome.ok = ok;
                    kugouOutcome.isWordSync = ok;
                    kugouOutcome.matchScore = localMatchScore;
                    if (ok) {
                        kugouOutcome.lines = std::move(lines);
                        kugouOutcome.info = std::move(localInfo);
                    }
                }
                waveCv.notify_all();
            });

            wave1Threads.emplace_back([&]() {
                lyric_detail::ScopedDiagnosticsCollector diagGuard(diagCollector);
                bool ok = false;
                bool isQrc = false;
                int localMatchScore = 0;
                std::vector<LyricLine> lines;
                SongInfo localInfo;
                std::string seenSongmid;
                std::string seenAlbummid;
                int seenBestScore = 0;
                const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> handle(
                    curl_easy_init(), curl_easy_cleanup);
                CURL* curl = handle.get();
                if (curl && !request.cancelled() && !wave1Cancel.load()) {
                    std::vector<std::vector<lyric_detail::QqCandidate>> cachedCandidates;
                    cachedCandidates.reserve(variants.size());
                    std::unordered_set<std::wstring> searchedQueries;
                    std::unordered_set<std::string> attemptedQrcIds;
                    std::unordered_set<std::string> attemptedLrcMids;
                    for (const auto& variant : variants) {
                        if (request.cancelled() || wave1Cancel.load())
                            break;
                        const std::wstring keyword = lyric_detail::makeSearchQuery(variant);
                        if (!searchedQueries.insert(lyric_detail::lowerW(keyword)).second)
                            continue;
                        std::vector<lyric_detail::QqCandidate> cands;
                        if (!lyric_detail::searchQqSongs(curl, keyword, cands, &request,
                                                         &wave1Cancel, kAutoOnlineTimeoutMs)) {
                            continue;
                        }
                        const auto ranked = lyric_detail::rankQqCandidates(q, cands);
                        if (!ranked.empty() && ranked.front().first > seenBestScore) {
                            seenBestScore = ranked.front().first;
                            seenSongmid = ranked.front().second->songmid;
                            seenAlbummid = ranked.front().second->albummid;
                        }
                        for (const auto& [score, candidate] : ranked) {
                            if (request.cancelled() || wave1Cancel.load())
                                break;
                            if (candidate->songid.empty() ||
                                !attemptedQrcIds.insert(candidate->songid).second)
                                continue;
                            lines.clear();
                            if (lyric_detail::downloadQqQrc(curl, candidate->songid, lines,
                                                            &request, &wave1Cancel,
                                                            kAutoOnlineTimeoutMs) &&
                                !lines.empty()) {
                                // downloadQqQrc 已尝试从同响应提取 contentts/contentroma；
                                // 仅当两项辅助歌词均缺失时才补发 fcg_query_lyric_new.fcg 请求。
                                if (!linesHaveSecondary(lines) && !request.cancelled() &&
                                    !wave1Cancel.load()) {
                                    lyric_detail::attachQqSecondary(
                                        curl, candidate->songmid, lines, &request, &wave1Cancel,
                                        kSecondaryAttachTimeoutMs);
                                }
                                localInfo.songmid = lyric_detail::toWide(candidate->songmid);
                                localInfo.albummid = lyric_detail::toWide(candidate->albummid);
                                localInfo.lyricOrigin = LyricOrigin::QqMusic;
                                localInfo.matchedTitle = candidate->name;
                                localInfo.matchedArtist = candidate->singer;
                                localInfo.matchedDurationMs = candidate->intervalMs;
                                localMatchScore = score;
                                ok = true;
                                isQrc = true;
                                break;
                            }
                        }
                        if (ok)
                            break;
                        cachedCandidates.push_back(std::move(cands));
                    }
                    if (!ok && !request.cancelled() && !wave1Cancel.load()) {
                        for (auto& cands : cachedCandidates) {
                            if (request.cancelled() || wave1Cancel.load())
                                break;
                            const auto ranked = lyric_detail::rankQqCandidates(q, cands);
                            for (const auto& [score, candidate] : ranked) {
                                if (request.cancelled() || wave1Cancel.load())
                                    break;
                                if (candidate->songmid.empty() ||
                                    !attemptedLrcMids.insert(candidate->songmid).second)
                                    continue;
                                lines.clear();
                                if (lyric_detail::downloadQqLrc(curl, candidate->songmid, lines,
                                                                &request, &wave1Cancel,
                                                                kAutoOnlineTimeoutMs) &&
                                    !lines.empty()) {
                                    localInfo.songmid = lyric_detail::toWide(candidate->songmid);
                                    localInfo.albummid = lyric_detail::toWide(candidate->albummid);
                                    localInfo.lyricOrigin = LyricOrigin::QqMusic;
                                    localInfo.matchedTitle = candidate->name;
                                    localInfo.matchedArtist = candidate->singer;
                                    localInfo.matchedDurationMs = candidate->intervalMs;
                                    localMatchScore = score;
                                    ok = true;
                                    isQrc = false;
                                    break;
                                }
                            }
                            if (ok)
                                break;
                        }
                    }
                }
                {
                    std::lock_guard<std::mutex> lk(waveMtx);
                    if (seenBestScore > bestQqScore) {
                        bestQqScore = seenBestScore;
                        bestQqSongmid = std::move(seenSongmid);
                        bestQqAlbummid = std::move(seenAlbummid);
                    }
                    qqOutcome.done = true;
                    qqOutcome.ok = ok;
                    qqOutcome.isWordSync = isQrc;
                    qqOutcome.matchScore = localMatchScore;
                    if (ok) {
                        qqOutcome.lines = std::move(lines);
                        qqOutcome.info = std::move(localInfo);
                    }
                }
                waveCv.notify_all();
            });

            if (runNetease) {
                wave1Threads.emplace_back([&]() {
                    lyric_detail::ScopedDiagnosticsCollector diagGuard(diagCollector);
                    bool ok = false;
                    int localMatchScore = 0;
                    std::vector<LyricLine> lines;
                    SongInfo localInfo;
                    const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> handle(
                        curl_easy_init(), curl_easy_cleanup);
                    CURL* curl = handle.get();
                    if (curl && !request.cancelled() && !wave1Cancel.load()) {
                        ok = lyric_detail::fetchNeteaseByMetadata(
                            curl, q, lines, request, localInfo, &wave1Cancel, kAutoOnlineTimeoutMs,
                            &localMatchScore);
                        if (ok)
                            localInfo.lyricOrigin = LyricOrigin::Netease;
                    }
                    {
                        std::lock_guard<std::mutex> lk(waveMtx);
                        neteaseOutcome.done = true;
                        neteaseOutcome.ok = ok;
                        neteaseOutcome.matchScore = localMatchScore;
                        if (ok) {
                            neteaseOutcome.lines = std::move(lines);
                            neteaseOutcome.info = std::move(localInfo);
                        }
                    }
                    waveCv.notify_all();
                });
            }

            enum class Chosen { None, Kugou, Qq, Netease };
            Chosen chosen = Chosen::None;
            std::chrono::steady_clock::time_point qrcGraceDeadline{};
            bool qrcGraceArmed = false;
            const auto isHighConfidence = [](const WorkerOutcome& outcome) {
                return outcome.ok && outcome.matchScore >= lyric_detail::kImmediateAcceptScore;
            };

            {
                std::unique_lock<std::mutex> lk(waveMtx);
                while (true) {
                    if (request.cancelled()) {
                        wave1Cancel.store(true);
                        break;
                    }
                    // 首选源达到高可信门槛才立即早停；低分命中则等待其余源，
                    // 防止快速返回的弱匹配抢占后续高可信原版歌词。
                    if (isHighConfidence(kugouOutcome)) {
                        chosen = Chosen::Kugou;
                        wave1Cancel.store(true);
                        break;
                    }
                    if (kugouOutcome.done && !isHighConfidence(kugouOutcome) &&
                        isHighConfidence(qqOutcome)) {
                        chosen = Chosen::Qq;
                        wave1Cancel.store(true);
                        break;
                    }
                    if (kugouOutcome.done && qqOutcome.done && !kugouOutcome.ok && !qqOutcome.ok &&
                        neteaseOutcome.ok) {
                        chosen = Chosen::Netease;
                        wave1Cancel.store(true);
                        break;
                    }
                    if (isHighConfidence(qqOutcome) && qqOutcome.isWordSync && !kugouOutcome.done) {
                        const auto now = std::chrono::steady_clock::now();
                        if (!qrcGraceArmed) {
                            qrcGraceArmed = true;
                            qrcGraceDeadline = now + std::chrono::milliseconds(600);
                        }
                        if (now >= qrcGraceDeadline) {
                            chosen = Chosen::Qq;
                            wave1Cancel.store(true);
                            break;
                        }
                        waveCv.wait_until(lk, qrcGraceDeadline);
                        continue;
                    }
                    if (kugouOutcome.done && qqOutcome.done && neteaseOutcome.done)
                        break;
                    waveCv.wait_for(lk, std::chrono::milliseconds(100));
                }
            }
            wave1Cancel.store(true);
            for (auto& t : wave1Threads) {
                if (t.joinable())
                    t.join();
            }

            if (request.cancelled())
                return false;

            // 未触发早停且全部结束时：优先在高可信集合内按 酷狗 > QQ > 网易云 选择，
            // 无高可信结果时再在全部及格结果中按同一顺序选择。
            if (chosen == Chosen::None) {
                const bool hasHighConfidence = isHighConfidence(kugouOutcome) ||
                                               isHighConfidence(qqOutcome) ||
                                               isHighConfidence(neteaseOutcome);
                if (hasHighConfidence) {
                    if (isHighConfidence(kugouOutcome))
                        chosen = Chosen::Kugou;
                    else if (isHighConfidence(qqOutcome))
                        chosen = Chosen::Qq;
                    else if (isHighConfidence(neteaseOutcome))
                        chosen = Chosen::Netease;
                } else {
                    if (kugouOutcome.ok)
                        chosen = Chosen::Kugou;
                    else if (qqOutcome.ok)
                        chosen = Chosen::Qq;
                    else if (neteaseOutcome.ok)
                        chosen = Chosen::Netease;
                }
            }

            if (chosen == Chosen::Kugou) {
                out = std::move(kugouOutcome.lines);
                info = std::move(kugouOutcome.info);
                if (!bestQqSongmid.empty())
                    info.songmid = lyric_detail::toWide(bestQqSongmid);
                if (!bestQqAlbummid.empty())
                    info.albummid = lyric_detail::toWide(bestQqAlbummid);
                // 酷狗已自带翻译或音译时直接跳过 QQ 补查；否则仅用 1 个核心变体轻量化补充辅助歌词。
                if (!linesHaveSecondary(out)) {
                    const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> handle(
                        curl_easy_init(), curl_easy_cleanup);
                    CURL* curl = handle.get();
                    if (curl && !request.cancelled()) {
                        if (info.songmid.empty()) {
                            lyric_detail::fillQqSongInfo(curl, title, artist, durationMs, info,
                                                         &request, nullptr,
                                                         kSecondaryAttachTimeoutMs, 1);
                        }
                        if (!info.songmid.empty() && !request.cancelled()) {
                            lyric_detail::attachQqSecondary(
                                curl, lyric_detail::toUtf8(info.songmid), out, &request, nullptr,
                                kSecondaryAttachTimeoutMs);
                        }
                    }
                }
                runtime_log::writef(L"[lyric][source=kugou] lines=%zu", out.size());
                return !request.cancelled();
            }
            if (chosen == Chosen::Qq) {
                out = std::move(qqOutcome.lines);
                info = std::move(qqOutcome.info);
                runtime_log::writef(L"[lyric][source=qq] format=%ls lines=%zu",
                                    qqOutcome.isWordSync ? L"QRC" : L"LRC", out.size());
                return true;
            }
            if (chosen == Chosen::Netease) {
                out = std::move(neteaseOutcome.lines);
                info = std::move(neteaseOutcome.info);
                return true;
            }
        }

        if (request.cancelled())
            return false;

        // 第二波受控并发：LRCLIB 与汽水同时检索，保持 LRCLIB > 汽水 优先级。
        {
            std::atomic<bool> wave2Cancel{false};
            std::mutex waveMtx;
            std::condition_variable waveCv;
            WorkerOutcome lrclibOutcome;
            WorkerOutcome sodaOutcome;
            const bool runSoda = player != SmtcPlayerType::Soda;
            if (!runSoda)
                sodaOutcome.done = true;

            std::vector<std::thread> wave2Threads;
            ThreadJoinGuard wave2Join{wave2Threads};
            wave2Threads.reserve(runSoda ? 2 : 1);

            wave2Threads.emplace_back([&]() {
                lyric_detail::ScopedDiagnosticsCollector diagGuard(diagCollector);
                SongInfo localInfo;
                std::vector<LyricLine> lines =
                    lyric_detail::fetchLrclib(title, artist, album, durationMs, request, localInfo,
                                              &wave2Cancel, kLrclibAutoTimeoutMs);
                const bool ok = !lines.empty();
                if (ok)
                    localInfo.lyricOrigin = LyricOrigin::Lrclib;
                {
                    std::lock_guard<std::mutex> lk(waveMtx);
                    lrclibOutcome.done = true;
                    lrclibOutcome.ok = ok;
                    if (ok) {
                        lrclibOutcome.lines = std::move(lines);
                        lrclibOutcome.info = std::move(localInfo);
                    }
                }
                waveCv.notify_all();
            });

            if (runSoda) {
                wave2Threads.emplace_back([&]() {
                    lyric_detail::ScopedDiagnosticsCollector diagGuard(diagCollector);
                    std::vector<LyricLine> lines;
                    SongInfo localInfo;
                    const bool ok = lyric_detail::fetchSodaLyrics(
                        title, artist, durationMs, lines, request, localInfo, &wave2Cancel,
                        kAutoOnlineTimeoutMs);
                    if (ok)
                        localInfo.lyricOrigin = LyricOrigin::Soda;
                    {
                        std::lock_guard<std::mutex> lk(waveMtx);
                        sodaOutcome.done = true;
                        sodaOutcome.ok = ok;
                        if (ok) {
                            sodaOutcome.lines = std::move(lines);
                            sodaOutcome.info = std::move(localInfo);
                        }
                    }
                    waveCv.notify_all();
                });
            }

            enum class Wave2Chosen { None, Lrclib, Soda };
            Wave2Chosen chosen = Wave2Chosen::None;
            std::chrono::steady_clock::time_point sodaGraceDeadline{};
            bool sodaGraceArmed = false;

            {
                std::unique_lock<std::mutex> lk(waveMtx);
                while (true) {
                    if (request.cancelled()) {
                        wave2Cancel.store(true);
                        break;
                    }
                    if (lrclibOutcome.ok) {
                        chosen = Wave2Chosen::Lrclib;
                        wave2Cancel.store(true);
                        break;
                    }
                    if (lrclibOutcome.done && sodaOutcome.ok) {
                        chosen = Wave2Chosen::Soda;
                        wave2Cancel.store(true);
                        break;
                    }
                    if (sodaOutcome.ok && !lrclibOutcome.done) {
                        const auto now = std::chrono::steady_clock::now();
                        if (!sodaGraceArmed) {
                            sodaGraceArmed = true;
                            sodaGraceDeadline = now + std::chrono::milliseconds(800);
                        }
                        if (now >= sodaGraceDeadline) {
                            chosen = Wave2Chosen::Soda;
                            wave2Cancel.store(true);
                            break;
                        }
                        waveCv.wait_until(lk, sodaGraceDeadline);
                        continue;
                    }
                    if (lrclibOutcome.done && sodaOutcome.done)
                        break;
                    waveCv.wait_for(lk, std::chrono::milliseconds(100));
                }
            }
            wave2Cancel.store(true);
            for (auto& t : wave2Threads) {
                if (t.joinable())
                    t.join();
            }

            if (request.cancelled())
                return false;

            if (chosen == Wave2Chosen::Lrclib) {
                out = std::move(lrclibOutcome.lines);
                info = std::move(lrclibOutcome.info);
                const bool wordSync = std::any_of(out.begin(), out.end(), [](const LyricLine& line) {
                    return !line.chars.empty();
                });
                runtime_log::writef(L"[lyric][source=lrclib] lines=%zu word-sync=%d",
                                    out.size(), wordSync ? 1 : 0);
                return true;
            }
            if (chosen == Wave2Chosen::Soda) {
                out = std::move(sodaOutcome.lines);
                info = std::move(sodaOutcome.info);
                return true;
            }
        }
        return false;
    }

    bool fetchNetease(const std::wstring& songId, std::vector<LyricLine>& out, SongInfo& info) {
        CURL* curl = curl_easy_init();
        if (!curl)
            return false;
        const bool ok = lyric_detail::downloadNeteaseLyric(curl, songId, out);
        curl_easy_cleanup(curl);
        if (ok) {
            info = SongInfo{}; // 网易云歌词不使用 QQ songmid/albummid 封面兜底
            info.neteaseSongId = songId;
            info.lyricOrigin = LyricOrigin::Netease;
        }
        return ok;
    }

    // 汽水播放时先查原生歌词，再走通用多源在线检索。
    bool fetchOnlineQuery(const std::wstring& title, const std::wstring& artist,
                          const std::wstring& album, int64_t durationMs,
                          std::vector<LyricLine>& out, SongInfo& info, SmtcPlayerType player,
                          const lyric_detail::LyricRequest& request, bool sodaNativeFirst) {
        if (sodaNativeFirst &&
            lyric_detail::fetchSodaLyrics(title, artist, durationMs, out, request, info)) {
            info.lyricOrigin = LyricOrigin::Soda;
            return true;
        }
        if (request.cancelled())
            return false;
        return fetchOnline(title, artist, album, durationMs, out, info, player, request);
    }

    bool fetchOnlineWithHint(const LyricQueryHint& hint, const std::wstring& title,
                             const std::wstring& artist, const std::wstring& album,
                             int64_t durationMs, std::vector<LyricLine>& out, SongInfo& info,
                             SmtcPlayerType player, const lyric_detail::LyricRequest& request,
                             bool sodaNativeFirst = false) {
        if (!hint.title.empty()) {
            const bool ok = fetchOnlineQuery(hint.title, hint.artist, album, durationMs, out,
                                             info, player, request, sodaNativeFirst);
            runtime_log::writef(L"[lyric][source=online][ai-hint] result=%ls query-title=\"%ls\" "
                                L"query-artist=\"%ls\" lines=%zu",
                                ok ? L"success" : L"failed", hint.title.c_str(),
                                hint.artist.c_str(), out.size());
            if (ok || request.cancelled())
                return ok;
            out.clear();
            info = SongInfo{};
        }
        return fetchOnlineQuery(title, artist, album, durationMs, out, info, player, request,
                                sodaNativeFirst);
    }
};

LyricProvider::LyricProvider() : impl_(std::make_unique<Impl>()) {
    lyric_detail::setLyricShutdown(false); // 防御性复位：退出流程只会置位一次
    curl_global_init(CURL_GLOBAL_DEFAULT);
}

LyricProvider::~LyricProvider() = default;

void LyricProvider::requestAsync(const std::wstring& title, const std::wstring& artist,
                                 int64_t durationMs, ReadyCallback cb, RequestSource source,
                                 bool persistOrder, const std::wstring& album,
                                 OrderPreference order,
                                 const std::wstring& sourceAppUserModelId,
                                 const LyricQueryHint& hint) {
    // Spotify、椒盐音乐、酷狗音乐与 Generic 使用带专辑的曲目键走通用多源路径；其它来源沿用
    // QQ 键。酷狗音乐沿用 Generic 曲目键，只在播放器规则匹配时按酷狗音乐识别。
    const bool sampled = source == RequestSource::Spotify ||
                         source == RequestSource::SaltPlayer ||
                         source == RequestSource::KuGou || source == RequestSource::Generic;
    const OrderPreference effectiveOrder =
        order != OrderPreference::Default       ? order
        : source == RequestSource::PreferOnline ? OrderPreference::PreferOnline
        : source == RequestSource::PreferLocal  ? OrderPreference::PreferLocal
                                                : OrderPreference::Default;
    const SmtcPlayerType requestPlayer =
        source == RequestSource::SaltPlayer ? SmtcPlayerType::SaltPlayer
        : source == RequestSource::Spotify  ? SmtcPlayerType::Spotify
        : source == RequestSource::KuGou    ? SmtcPlayerType::KuGou
        : source == RequestSource::Generic  ? SmtcPlayerType::Generic
                                            : SmtcPlayerType::QQMusic;
    const std::wstring key =
        source == RequestSource::SaltPlayer
            ? makeSaltPlayerKey(title, artist, album, durationMs)
            : source == RequestSource::Spotify
                  ? makeSpotifyKey(title, artist, album, durationMs)
                  : source == RequestSource::KuGou || source == RequestSource::Generic
                        ? makeGenericKey(title, artist, album, durationMs)
                        : makeKey(title, artist, durationMs);
    const uint64_t gen = ++impl_->generation;
    Impl* impl = impl_.get();
    impl->threads.start([impl, gen, key, title, artist, album, durationMs, cb = std::move(cb),
                         sampled, effectiveOrder, persistOrder, requestPlayer,
                         sourceAppUserModelId, hint](const std::atomic<bool>&) mutable {
        const lyric_detail::LyricRequest request{impl->generation, gen};
        lyric_detail::RequestDiagnosticsScope diagnostics(cb);
        const wchar_t* requestSource = requestPlayer == SmtcPlayerType::SaltPlayer ? L"SaltPlayer"
                                      : requestPlayer == SmtcPlayerType::Spotify   ? L"Spotify"
                                      : requestPlayer == SmtcPlayerType::KuGou     ? L"KuGou"
                                      : requestPlayer == SmtcPlayerType::Generic   ? L"Generic"
                                                                                   : L"QQ";
        const auto player = requestPlayer;
        runtime_log::writef(L"[lyric][request][%ls] title=\"%ls\" artist=\"%ls\" duration=%lldms",
                            requestSource, title.c_str(), artist.c_str(),
                            static_cast<long long>(durationMs));
        const bool customLocalConfigured =
            impl->isCustomLocalAllowed(player, sourceAppUserModelId);
        const uint64_t clearGen =
            impl->onlineCacheClearGeneration.load(std::memory_order_acquire);
        bool qqLocalConfigured = false;
        LyricResult ready;
        {
            std::lock_guard<std::mutex> lk(impl->mtx);
            if (impl->generation != gen)
                return;
            CacheEntry entry;
            if (impl->manualOverrideGet(key, title, artist, player, entry)) {
                ready = {true, std::move(entry.lines), std::move(entry.info), false, true};
                runtime_log::writef(L"[lyric][source=manual][%ls] title=\"%ls\" artist=\"%ls\"",
                                    requestSource, title.c_str(), artist.c_str());
            } else {
                qqLocalConfigured =
                    !sampled && impl->qqLocalLyricsEnabled && !impl->qqLocalLyricsDir.empty();
            }
        }
        if (!ready.ok && !customLocalConfigured && !qqLocalConfigured) {
            CacheEntry entry;
            if (impl->lookupOnlineCache(key, clearGen, entry)) {
                ready = {true, std::move(entry.lines), std::move(entry.info)};
                ready.fromCache = true;
                runtime_log::writef(L"[lyric][source=online-cache][%ls] title=\"%ls\" artist=\"%ls\"",
                                    requestSource, title.c_str(), artist.c_str());
            }
        }
        if (ready.ok) {
            if (impl->generation == gen && cb)
                cb(std::move(ready));
            return;
        }
        const bool anyLocalConfigured = customLocalConfigured || qqLocalConfigured;
        std::vector<LyricLine> result;
        SongInfo info;
        bool fromCache = false;

        // 本地索引可能仍在构建，顺序标记的读写必须留在工作线程，不能阻塞 UI 线程。
        if (persistOrder && (effectiveOrder == OrderPreference::PreferOnline ||
                             effectiveOrder == OrderPreference::PreferLocal)) {
            const bool wantOnlineFirst = effectiveOrder == OrderPreference::PreferOnline;
            if (customLocalConfigured)
                impl->setCustomLocalOrderOverride(key, title, artist, player, wantOnlineFirst);
            if (qqLocalConfigured)
                impl->setLocalOrderOverride(title, artist, wantOnlineFirst);
        }

        bool onlineFirst = effectiveOrder == OrderPreference::PreferOnline;
        if (effectiveOrder == OrderPreference::Default && anyLocalConfigured) {
            onlineFirst = (customLocalConfigured &&
                           impl->customLocalOrderOnlineFirst(key, title, artist, player)) ||
                          (qqLocalConfigured && impl->localOrderOnlineFirst(title, artist));
        }
        const bool useLocalLyrics = anyLocalConfigured && !onlineFirst;

        auto loadLocal = [&]() -> bool {
            if (customLocalConfigured &&
                impl->lookupCustomLocalLyrics(title, artist, durationMs, result, info)) {
                runtime_log::writef(
                    L"[lyric][source=custom-local][%ls] format=%ls title=\"%ls\" artist=\"%ls\" "
                    L"lines=%zu",
                    requestSource,
                    info.lyricOrigin == LyricOrigin::LocalAudio ? L"audio-tag" : L"lrc",
                    title.c_str(), artist.c_str(), result.size());
                return true;
            }
            if (qqLocalConfigured && impl->lookupLocalLyrics(title, artist, result, info)) {
                runtime_log::writef(L"[lyric][source=local][QQ] title=\"%ls\" artist=\"%ls\" "
                                    L"lines=%zu",
                                    title.c_str(), artist.c_str(), result.size());
                return true;
            }
            return false;
        };

        auto loadOnline = [&]() -> bool {
            if (impl->generation != gen)
                return false;
            CacheEntry cached;
            if (impl->lookupOnlineCache(key, clearGen, cached)) {
                result = std::move(cached.lines);
                info = std::move(cached.info);
                fromCache = true;
                runtime_log::writef(
                    L"[lyric][source=online-cache][%ls] title=\"%ls\" artist=\"%ls\"",
                    requestSource, title.c_str(), artist.c_str());
                return true;
            }
            runtime_log::writef(L"[lyric][source=online][%ls] fetching title=\"%ls\" artist=\"%ls\"",
                                requestSource, title.c_str(), artist.c_str());
            const bool ok = impl->fetchOnlineWithHint(hint, title, artist, album, durationMs,
                                                      result, info, player, request);
            runtime_log::writef(L"[lyric][source=online][%ls] result=%ls title=\"%ls\" "
                                L"artist=\"%ls\" lines=%zu",
                                requestSource, ok ? L"success" : L"failed", title.c_str(),
                                artist.c_str(), result.size());
            return ok;
        };

        bool localHit = false;
        bool ok = false;
        if (useLocalLyrics) {
            localHit = loadLocal();
            ok = localHit;
            if (!localHit) {
                runtime_log::writef(L"[lyric][local-miss][%ls] title=\"%ls\" artist=\"%ls\" "
                                    L"fallback=online",
                                    requestSource, title.c_str(), artist.c_str());
                ok = loadOnline();
            }
        } else {
            ok = loadOnline();
            if (!ok && onlineFirst && anyLocalConfigured) {
                {
                    std::lock_guard<std::mutex> lk(impl->mtx);
                    if (impl->generation != gen)
                        return;
                }
                // 在线优先失败时，按“手动 -> 在线 -> 本地”继续尝试本地歌词。
                result.clear();
                info = SongInfo{};
                localHit = loadLocal();
                ok = localHit;
            }
        }

        if (impl->generation != gen)
            return;
        if (ok && !localHit && !fromCache)
            impl->storeOnlineCache(key, clearGen, CacheEntry{result, info});
        if (impl->generation == gen && cb)
            cb(LyricResult{ok, std::move(result), std::move(info), localHit, false, fromCache});
    });
}

void LyricProvider::requestNeteaseAsync(const std::wstring& songId,
                                        const std::wstring& title,
                                        const std::wstring& artist,
                                        const std::wstring& album,
                                        int64_t durationMs, ReadyCallback cb,
                                        OrderPreference order, bool persistOrder,
                                        const std::wstring& sourceAppUserModelId,
                                        const LyricQueryHint& hint) {
    runtime_log::writef(L"[lyric][request][Netease] songid=\"%ls\" title=\"%ls\" "
                        L"artist=\"%ls\" duration=%lldms",
                        songId.c_str(), title.c_str(), artist.c_str(),
                        static_cast<long long>(durationMs));
    const std::wstring key = songId.empty() ? L"netease|" + makeKey(title, artist, durationMs) +
                                              L'|' + album
                                            : L"netease|" + songId;
    const uint64_t gen = ++impl_->generation;
    Impl* impl = impl_.get();
    impl->threads.start([impl, gen, key, songId, title, artist, album, durationMs,
                         cb = std::move(cb), order, persistOrder, sourceAppUserModelId,
                         hint](const std::atomic<bool>&) mutable {
        const lyric_detail::LyricRequest request{impl->generation, gen};
        lyric_detail::RequestDiagnosticsScope diagnostics(cb);
        const bool customLocalConfigured =
            impl->isCustomLocalAllowed(SmtcPlayerType::NetEase, sourceAppUserModelId);
        const uint64_t clearGen =
            impl->onlineCacheClearGeneration.load(std::memory_order_acquire);
        LyricResult ready;
        {
            std::lock_guard<std::mutex> lk(impl->mtx);
            if (impl->generation != gen)
                return;
            CacheEntry entry;
            if (!songId.empty() &&
                impl->manualOverrideGet(key, title, artist, SmtcPlayerType::NetEase, entry)) {
                ready = {true, std::move(entry.lines), std::move(entry.info), false, true};
                runtime_log::writef(L"[lyric][source=manual][Netease] songid=\"%ls\"",
                                    songId.c_str());
            }
        }
        if (!ready.ok && !customLocalConfigured) {
            CacheEntry entry;
            if (impl->lookupOnlineCache(key, clearGen, entry)) {
                ready = {true, std::move(entry.lines), std::move(entry.info)};
                ready.fromCache = true;
                runtime_log::writef(L"[lyric][source=online-cache][Netease] songid=\"%ls\"",
                                    songId.c_str());
            }
        }
        if (ready.ok) {
            if (impl->generation == gen && cb)
                cb(std::move(ready));
            return;
        }

        if (persistOrder && customLocalConfigured &&
            (order == OrderPreference::PreferOnline || order == OrderPreference::PreferLocal)) {
            impl->setCustomLocalOrderOverride(key, title, artist, SmtcPlayerType::NetEase,
                                              order == OrderPreference::PreferOnline);
        }

        bool onlineFirst = order == OrderPreference::PreferOnline;
        if (order == OrderPreference::Default && customLocalConfigured) {
            onlineFirst = impl->customLocalOrderOnlineFirst(key, title, artist,
                                                            SmtcPlayerType::NetEase);
        }
        const bool useLocalLyrics = customLocalConfigured && !onlineFirst;

        std::vector<LyricLine> result;
        SongInfo info;
        bool fromCache = false;

        auto loadLocal = [&]() -> bool {
            if (customLocalConfigured &&
                impl->lookupCustomLocalLyrics(title, artist, durationMs, result, info)) {
                runtime_log::writef(
                    L"[lyric][source=custom-local][Netease] format=%ls title=\"%ls\" "
                    L"artist=\"%ls\" lines=%zu",
                    info.lyricOrigin == LyricOrigin::LocalAudio ? L"audio-tag" : L"lrc",
                    title.c_str(), artist.c_str(), result.size());
                return true;
            }
            return false;
        };

        auto loadOnline = [&]() -> bool {
            if (impl->generation != gen)
                return false;
            CacheEntry cached;
            if (impl->lookupOnlineCache(key, clearGen, cached)) {
                result = std::move(cached.lines);
                info = std::move(cached.info);
                fromCache = true;
                runtime_log::writef(L"[lyric][source=online-cache][Netease] songid=\"%ls\"",
                                    songId.c_str());
                return true;
            }
            bool ok = !songId.empty() && impl->fetchNetease(songId, result, info);
            if (ok) {
                info.matchedTitle = title;
                info.matchedArtist = artist;
                info.matchedDurationMs = durationMs;
            }
            runtime_log::writef(L"[lyric][source=netease] result=%s songid=\"%ls\" lines=%zu",
                                ok ? L"success" : L"failed", songId.c_str(), result.size());
            if (!ok) {
                ok = impl->fetchOnlineWithHint(hint, title, artist, album, durationMs, result,
                                               info, SmtcPlayerType::NetEase, request);
            }
            return ok;
        };

        bool localHit = false;
        bool ok = false;
        if (useLocalLyrics) {
            localHit = loadLocal();
            ok = localHit;
            if (!localHit)
                ok = loadOnline();
        } else {
            ok = loadOnline();
            if (!ok && onlineFirst && customLocalConfigured) {
                {
                    std::lock_guard<std::mutex> lk(impl->mtx);
                    if (impl->generation != gen)
                        return;
                }
                result.clear();
                info = SongInfo{};
                localHit = loadLocal();
                ok = localHit;
            }
        }
        if (impl->generation != gen)
            return;
        if (ok && !localHit && !fromCache)
            impl->storeOnlineCache(key, clearGen, CacheEntry{result, info});
        if (impl->generation == gen && cb)
            cb(LyricResult{ok, std::move(result), std::move(info), localHit, false, fromCache});
    });
}

void LyricProvider::requestOnlineQueryAsync(SmtcPlayerType player, const std::wstring& title,
                                            const std::wstring& artist,
                                            const std::wstring& album, int64_t durationMs,
                                            const std::wstring& neteaseSongId,
                                            const std::wstring& queryTitle,
                                            const std::wstring& queryArtist, ReadyCallback cb) {
    // 与各播放器首次请求使用的缓存键保持一致，重载歌词时可直接命中重试结果。
    const std::wstring key =
        player == SmtcPlayerType::SaltPlayer ? makeSaltPlayerKey(title, artist, album, durationMs)
        : player == SmtcPlayerType::Spotify  ? makeSpotifyKey(title, artist, album, durationMs)
        : player_source::usesGenericLyricIdentity(player)
            ? makeGenericKey(title, artist, album, durationMs)
        : player == SmtcPlayerType::NetEase
            ? (neteaseSongId.empty()
                   ? L"netease|" + makeKey(title, artist, durationMs) + L'|' + album
                   : L"netease|" + neteaseSongId)
        : player == SmtcPlayerType::Soda ? L"soda|" + makeKey(title, artist, durationMs)
                                         : makeKey(title, artist, durationMs);
    runtime_log::writef(L"[lyric][request][ai-match] title=\"%ls\" artist=\"%ls\" "
                        L"query-title=\"%ls\" query-artist=\"%ls\" duration=%lldms",
                        title.c_str(), artist.c_str(), queryTitle.c_str(), queryArtist.c_str(),
                        static_cast<long long>(durationMs));
    const uint64_t gen = ++impl_->generation;
    Impl* impl = impl_.get();
    impl->threads.start([impl, gen, key, player, album, durationMs, queryTitle, queryArtist,
                         cb = std::move(cb)](const std::atomic<bool>&) mutable {
        const lyric_detail::LyricRequest request{impl->generation, gen};
        const uint64_t clearGen =
            impl->onlineCacheClearGeneration.load(std::memory_order_acquire);
        lyric_detail::RequestDiagnosticsScope diagnostics(cb);
        std::vector<LyricLine> result;
        SongInfo info;
        // 汽水首次请求优先原生歌词，重试保持同一顺序以沿用试听片段对齐。
        const bool ok = impl->fetchOnlineQuery(queryTitle, queryArtist, album, durationMs, result,
                                               info, player, request,
                                               player == SmtcPlayerType::Soda);
        runtime_log::writef(L"[lyric][source=online][ai-match] result=%ls query-title=\"%ls\" "
                            L"query-artist=\"%ls\" lines=%zu",
                            ok ? L"success" : L"failed", queryTitle.c_str(),
                            queryArtist.c_str(), result.size());
        if (request.cancelled())
            return;
        if (ok)
            impl->storeOnlineCache(key, clearGen, CacheEntry{result, info});
        if (!request.cancelled() && cb)
            cb(LyricResult{ok, std::move(result), std::move(info)});
    });
}

std::wstring LyricProvider::makeKey(const std::wstring& title, const std::wstring& artist,
                                    int64_t durationMs) {
    // 时长按 5 秒分桶：区分同名不同版本（专辑版/Live 版等），同时容忍轻微的上报差异；
    // 时长未知固定为 -1
    return title + L'|' + artist + L'|' + std::to_wstring(durationMs > 0 ? durationMs / 5000 : -1);
}

std::wstring LyricProvider::makeSpotifyKey(const std::wstring& title, const std::wstring& artist,
                                           const std::wstring& album, int64_t durationMs) {
    return L"spotify|" + makeKey(title, artist, durationMs) + L'|' + album;
}

std::wstring LyricProvider::makeSaltPlayerKey(const std::wstring& title,
                                              const std::wstring& artist,
                                              const std::wstring& album, int64_t durationMs) {
    return L"saltplayer|" + makeKey(title, artist, durationMs) + L'|' + album;
}

std::wstring LyricProvider::makeGenericKey(const std::wstring& title,
                                           const std::wstring& artist,
                                           const std::wstring& album, int64_t durationMs) {
    return L"generic|" + makeKey(title, artist, durationMs) + L'|' + album;
}

int LyricProvider::findLine(const std::vector<LyricLine>& lines, int64_t positionMs) {
    int lo = 0;
    int hi = static_cast<int>(lines.size()) - 1;
    int ans = -1;
    while (lo <= hi) {
        const int mid = lo + (hi - lo) / 2;
        if (lines[mid].ms <= positionMs) {
            ans = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return ans;
}

void LyricProvider::cancelSearchCandidates() {
    impl_->searchGeneration.fetch_add(1, std::memory_order_acq_rel);
}

void LyricProvider::searchCandidatesStreamAsync(const std::wstring& title,
                                                const std::wstring& artist,
                                                SearchBatchCallback cb, SmtcPlayerType player,
                                                const std::wstring& sourceAppUserModelId) {
    runtime_log::writef(L"[action][manual-search] request title=\"%ls\" artist=\"%ls\"",
                        title.c_str(), artist.c_str());
    const uint64_t searchGen = impl_->searchGeneration.fetch_add(1, std::memory_order_acq_rel) + 1;
    Impl* impl = impl_.get();
    impl->threads.start([impl, searchGen, title, artist, cb = std::move(cb), player,
                         sourceAppUserModelId](const std::atomic<bool>&) mutable {
        const lyric_detail::LyricRequest searchReq{impl->searchGeneration, searchGen};
        std::mutex emitMutex;
        std::unordered_set<std::wstring> seen;
        size_t totalCount = 0;

        auto emitBatch = [&](std::vector<SearchCandidate> batch) {
            if (batch.empty() || searchReq.cancelled())
                return;
            std::vector<SearchCandidate> unique;
            unique.reserve(batch.size());
            {
                std::lock_guard<std::mutex> lock(emitMutex);
                for (auto& candidate : batch) {
                    if (seen.insert(candidateDedupKey(candidate)).second)
                        unique.push_back(std::move(candidate));
                }
                totalCount += unique.size();
            }
            if (!unique.empty() && !searchReq.cancelled() && cb)
                cb(unique, false);
        };

        // 1. 先查本地目录候选，毫秒级返回给界面。
        if (!searchReq.cancelled() && impl->isCustomLocalAllowed(player, sourceAppUserModelId))
            emitBatch(impl->searchCustomLocalLyrics(title, artist));
        if (searchReq.cancelled())
            return;

        // 2. 精简一次搜索关键词，避免繁简重复整轮串行查询。
        const std::wstring rawTitle = lyric_detail::trimW(title);
        const std::wstring rawArtist = lyric_detail::trimW(artist);
        std::wstring baseTitle = lyric_detail::stripVersionSuffix(rawTitle);
        if (baseTitle.empty())
            baseTitle = rawTitle;
        std::wstring queryTitle = lyric_detail::simplifiedChinese(baseTitle);
        if (queryTitle.empty())
            queryTitle = baseTitle;
        const std::wstring simpleRawTitle = lyric_detail::simplifiedChinese(rawTitle);
        const std::wstring simpleArtist = lyric_detail::simplifiedChinese(rawArtist);
        const std::wstring mainArtist = lyric_detail::primaryArtist(simpleArtist);
        const std::wstring queryArtist =
            (simpleArtist.size() > 24 ||
             lyric_detail::trimW(mainArtist) != lyric_detail::trimW(simpleArtist))
                ? mainArtist
                : simpleArtist;
        const std::wstring query = lyric_detail::makeSearchQuery({queryTitle, queryArtist});

        if (!queryTitle.empty() || !queryArtist.empty()) {
            std::vector<std::thread> workers;
            ThreadJoinGuard joinGuard{workers};
            workers.reserve(5);

            // 酷狗
            workers.emplace_back([&]() {
                const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> handle(
                    curl_easy_init(), curl_easy_cleanup);
                CURL* curl = handle.get();
                if (!curl || searchReq.cancelled())
                    return;
                std::vector<lyric_detail::KugouSong> songs;
                lyric_detail::kugouSearchSongs(curl, queryTitle, queryArtist, 5, songs, &searchReq,
                                               nullptr, kManualSearchTimeoutMs);
                if (songs.empty() && !queryArtist.empty() && !searchReq.cancelled()) {
                    lyric_detail::kugouSearchSongs(curl, queryTitle, L"", 5, songs, &searchReq,
                                                   nullptr, kManualSearchTimeoutMs);
                }
                std::vector<SearchCandidate> batch;
                batch.reserve(songs.size());
                for (const auto& song : songs) {
                    batch.push_back({{}, {}, {}, lyric_detail::toWide(song.hash), song.name,
                                     song.singer, song.durationMs, LyricSource::Krc});
                }
                emitBatch(std::move(batch));
            });

            // QQ 音乐
            workers.emplace_back([&]() {
                const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> handle(
                    curl_easy_init(), curl_easy_cleanup);
                CURL* curl = handle.get();
                if (!curl || searchReq.cancelled())
                    return;
                std::vector<lyric_detail::QqCandidate> cands;
                lyric_detail::searchQqSongs(curl, query, cands, &searchReq, nullptr,
                                            kManualSearchTimeoutMs);
                if (cands.empty() && query != queryTitle && !searchReq.cancelled()) {
                    lyric_detail::searchQqSongs(curl, queryTitle, cands, &searchReq, nullptr,
                                                kManualSearchTimeoutMs);
                }
                std::vector<SearchCandidate> batch;
                for (size_t index = 0; index < cands.size() && index < 5; ++index) {
                    const auto& candidate = cands[index];
                    if (!candidate.songid.empty()) {
                        batch.push_back({lyric_detail::toWide(candidate.songmid),
                                         lyric_detail::toWide(candidate.songid),
                                         lyric_detail::toWide(candidate.albummid), {},
                                         candidate.name, candidate.singer, candidate.intervalMs,
                                         LyricSource::Qrc});
                    }
                    if (!candidate.songmid.empty()) {
                        batch.push_back({lyric_detail::toWide(candidate.songmid),
                                         lyric_detail::toWide(candidate.songid),
                                         lyric_detail::toWide(candidate.albummid), {},
                                         candidate.name, candidate.singer, candidate.intervalMs,
                                         LyricSource::Lrc});
                    }
                }
                emitBatch(std::move(batch));
            });

            // 网易云
            workers.emplace_back([&]() {
                const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> handle(
                    curl_easy_init(), curl_easy_cleanup);
                CURL* curl = handle.get();
                if (!curl || searchReq.cancelled())
                    return;
                std::vector<lyric_detail::NeteaseSong> songs;
                lyric_detail::searchNeteaseSongs(curl, query, 5, songs, &searchReq, nullptr,
                                                 kManualSearchTimeoutMs);
                if (songs.empty() && query != queryTitle && !searchReq.cancelled()) {
                    lyric_detail::searchNeteaseSongs(curl, queryTitle, 5, songs, &searchReq,
                                                     nullptr, kManualSearchTimeoutMs);
                }
                std::vector<SearchCandidate> batch;
                batch.reserve(songs.size());
                for (const auto& song : songs) {
                    batch.push_back({{}, {}, {}, {}, song.name, song.singer, song.durationMs,
                                     LyricSource::Yrc, lyric_detail::toWide(song.id)});
                }
                emitBatch(std::move(batch));
            });

            // 汽水
            workers.emplace_back([&]() {
                const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> handle(
                    curl_easy_init(), curl_easy_cleanup);
                CURL* curl = handle.get();
                if (!curl || searchReq.cancelled())
                    return;
                std::vector<lyric_detail::SodaSong> songs;
                lyric_detail::searchSodaSongs(curl, queryTitle, queryArtist, songs, &searchReq,
                                              nullptr, kManualSearchTimeoutMs);
                if (songs.empty() && !queryArtist.empty() && !searchReq.cancelled()) {
                    lyric_detail::searchSodaSongs(curl, queryTitle, L"", songs, &searchReq,
                                                  nullptr, kManualSearchTimeoutMs);
                }
                std::vector<SearchCandidate> batch;
                batch.reserve(songs.size());
                for (const auto& song : songs) {
                    SearchCandidate candidate;
                    candidate.name = song.title;
                    candidate.singer = song.artist;
                    candidate.durationMs = song.durationMs;
                    candidate.source = LyricSource::Soda;
                    candidate.sodaSongId = lyric_detail::toWide(song.id);
                    candidate.previewStartMs = song.previewStartMs;
                    candidate.previewDurationMs = song.previewDurationMs;
                    batch.push_back(std::move(candidate));
                }
                emitBatch(std::move(batch));
            });

            // LRCLIB
            workers.emplace_back([&]() {
                const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> handle(
                    curl_easy_init(), curl_easy_cleanup);
                CURL* curl = handle.get();
                if (!curl || searchReq.cancelled())
                    return;
                std::vector<SearchCandidate> batch;
                lyric_detail::searchLrclib(curl,
                                           simpleRawTitle.empty() ? queryTitle : simpleRawTitle,
                                           queryArtist, batch, &searchReq, nullptr,
                                           kManualLrclibTimeoutMs);
                emitBatch(std::move(batch));
            });
        }

        if (searchReq.cancelled())
            return;
        runtime_log::writef(L"[action][manual-search] candidates title=\"%ls\" artist=\"%ls\" "
                            L"count=%zu",
                            title.c_str(), artist.c_str(), totalCount);
        if (cb)
            cb({}, true);
    });
}

void LyricProvider::searchCandidatesAsync(const std::wstring& title, const std::wstring& artist,
                                          SearchCallback cb, SmtcPlayerType player,
                                          const std::wstring& sourceAppUserModelId) {
    auto collected = std::make_shared<std::vector<SearchCandidate>>();
    auto mutex = std::make_shared<std::mutex>();
    searchCandidatesStreamAsync(
        title, artist,
        [collected, mutex, cb = std::move(cb)](const std::vector<SearchCandidate>& batch,
                                               bool done) {
            if (!batch.empty()) {
                std::lock_guard<std::mutex> lock(*mutex);
                collected->insert(collected->end(), batch.begin(), batch.end());
            }
            if (done && cb) {
                std::vector<SearchCandidate> finalResult;
                {
                    std::lock_guard<std::mutex> lock(*mutex);
                    finalResult = std::move(*collected);
                }
                cb(finalResult);
            }
        },
        player, sourceAppUserModelId);
}

void LyricProvider::requestQqSongInfoAsync(const std::wstring& title,
                                           const std::wstring& artist,
                                           int64_t durationMs,
                                           SongInfoCallback cb) {
    runtime_log::writef(L"[cover][QQ] song-info request title=\"%ls\" artist=\"%ls\" "
                        L"duration=%lldms",
                        title.c_str(), artist.c_str(), static_cast<long long>(durationMs));
    impl_->threads.start([title, artist, durationMs, cb = std::move(cb)](
                             const std::atomic<bool>&) mutable {
        SongInfo info;
        CURL* curl = curl_easy_init();
        if (curl) {
            lyric_detail::fillQqSongInfo(curl, title, artist, durationMs, info);
            curl_easy_cleanup(curl);
        }
        runtime_log::writef(L"[cover][QQ] song-info result title=\"%ls\" artist=\"%ls\" "
                            L"albummid=%ls",
                            title.c_str(), artist.c_str(),
                            info.albummid.empty() ? L"(empty)" : info.albummid.c_str());
        if (cb)
            cb(info);
    });
}

void LyricProvider::fetchLyricAsync(const SearchCandidate& cand, FetchCallback cb,
                                    int64_t playbackDurationMs) {
    runtime_log::writef(L"[action][manual-search] preview name=\"%ls\" artist=\"%ls\" "
                        L"source=%d",
                        cand.name.c_str(), cand.singer.c_str(), static_cast<int>(cand.source));
    impl_->threads.start([cand, cb = std::move(cb), playbackDurationMs](
                             const std::atomic<bool>&) mutable {
        if (cand.source == LyricSource::LocalLrc || cand.source == LyricSource::LocalAudio) {
            std::vector<LyricLine> lines;
            SongInfo info;
            const bool ok = lyric_detail::loadCustomLocalLyricFile(
                std::filesystem::path(cand.localPath),
                cand.source == LyricSource::LocalLrc ? lyric_detail::CustomLocalKind::LrcFile
                                                     : lyric_detail::CustomLocalKind::AudioEmbedded,
                lines, info);
            if (info.matchedTitle.empty())
                info.matchedTitle = cand.name;
            if (info.matchedArtist.empty())
                info.matchedArtist = cand.singer;
            runtime_log::writef(L"[action][manual-search] preview-local name=\"%ls\" "
                                L"source=%d result=%s lines=%zu",
                                cand.name.c_str(), static_cast<int>(cand.source),
                                ok ? L"success" : L"failed", lines.size());
            if (cb)
                cb(ok, std::move(lines), info);
            return;
        }
        CURL* curl = curl_easy_init();
        std::vector<LyricLine> lines;
        bool ok = false;
        if (curl) {
            if (cand.source == LyricSource::Lrclib) {
                if (cand.lrclibId > 0) {
                    lines = lyric_detail::parseLrclibLyrics(
                        lyric_detail::getLrclib(curl, "get/" + std::to_string(cand.lrclibId)));
                }
                ok = !lines.empty();
            } else if (cand.source == LyricSource::Soda) {
                const lyric_detail::SodaSong song{lyric_detail::toUtf8(cand.sodaSongId), cand.name,
                                                  cand.singer, cand.durationMs, cand.previewStartMs,
                                                  cand.previewDurationMs};
                ok = lyric_detail::downloadSodaLyrics(curl, song, playbackDurationMs, lines);
            } else if (cand.source == LyricSource::Qrc) {
                ok = lyric_detail::downloadQqQrc(curl, lyric_detail::toUtf8(cand.songid), lines);
            } else if (cand.source == LyricSource::Krc) {
                ok = lyric_detail::fetchKrcByHash(curl, lyric_detail::toUtf8(cand.kugouHash),
                                                  cand.durationMs, lines);
            } else if (cand.source == LyricSource::Yrc) {
                ok = lyric_detail::downloadNeteaseLyric(curl, cand.neteaseSongId, lines);
            } else {
                ok = lyric_detail::downloadQqLrc(curl, lyric_detail::toUtf8(cand.songmid), lines);
            }
            if (ok && cand.source != LyricSource::Lrc && !cand.songmid.empty() &&
                !linesHaveSecondary(lines))
                lyric_detail::attachQqSecondary(curl, lyric_detail::toUtf8(cand.songmid), lines);
            curl_easy_cleanup(curl);
        }
        runtime_log::writef(L"[action][manual-search] preview-result name=\"%ls\" "
                            L"source=%d result=%s lines=%zu",
                            cand.name.c_str(), static_cast<int>(cand.source),
                            ok ? L"success" : L"failed", lines.size());
        SongInfo info{cand.songmid, cand.albummid, cand.neteaseSongId};
        info.matchedTitle = cand.name;
        info.matchedArtist = cand.singer;
        info.matchedDurationMs = cand.durationMs;
        if (cand.source == LyricSource::Soda) {
            info.sourceOffsetMs = -soda_lyrics::previewOffset(
                cand.durationMs, cand.previewStartMs, cand.previewDurationMs, playbackDurationMs);
        }
        switch (cand.source) {
        case LyricSource::Qrc:
        case LyricSource::Lrc:
            info.lyricOrigin = LyricOrigin::QqMusic;
            break;
        case LyricSource::Krc:
            info.lyricOrigin = LyricOrigin::Kugou;
            break;
        case LyricSource::Yrc:
            info.lyricOrigin = LyricOrigin::Netease;
            break;
        case LyricSource::Soda:
            info.lyricOrigin = LyricOrigin::Soda;
            break;
        case LyricSource::Lrclib:
            info.lyricOrigin = LyricOrigin::Lrclib;
            break;
        case LyricSource::LocalLrc:
            info.lyricOrigin = LyricOrigin::LocalLrc;
            break;
        case LyricSource::LocalAudio:
            info.lyricOrigin = LyricOrigin::LocalAudio;
            break;
        }
        if (cb)
            cb(ok, std::move(lines), info);
    });
}

void LyricProvider::requestSodaAsync(const std::wstring& title, const std::wstring& artist,
                                     const std::wstring& album, int64_t durationMs,
                                     ReadyCallback cb, OrderPreference order, bool persistOrder,
                                     const std::wstring& sourceAppUserModelId,
                                     const LyricQueryHint& hint) {
    const std::wstring key = L"soda|" + makeKey(title, artist, durationMs);
    const uint64_t gen = ++impl_->generation;
    Impl* impl = impl_.get();
    impl->threads.start([impl, gen, key, title, artist, album, durationMs, cb = std::move(cb),
                         order, persistOrder, sourceAppUserModelId,
                         hint](const std::atomic<bool>&) mutable {
        const lyric_detail::LyricRequest request{impl->generation, gen};
        lyric_detail::RequestDiagnosticsScope diagnostics(cb);
        const bool customLocalConfigured =
            impl->isCustomLocalAllowed(SmtcPlayerType::Soda, sourceAppUserModelId);
        const uint64_t clearGen =
            impl->onlineCacheClearGeneration.load(std::memory_order_acquire);
        LyricResult ready;
        {
            std::lock_guard<std::mutex> lock(impl->mtx);
            if (impl->generation != gen)
                return;
            CacheEntry entry;
            if (impl->manualOverrideGet(key, title, artist, SmtcPlayerType::Soda, entry)) {
                ready = {true, std::move(entry.lines), std::move(entry.info), false, true};
            }
        }
        if (!ready.ok && !customLocalConfigured) {
            CacheEntry entry;
            if (impl->lookupOnlineCache(key, clearGen, entry)) {
                ready = {true, std::move(entry.lines), std::move(entry.info)};
                ready.fromCache = true;
            }
        }
        if (!ready.ok) {
            if (persistOrder && customLocalConfigured &&
                (order == OrderPreference::PreferOnline || order == OrderPreference::PreferLocal)) {
                impl->setCustomLocalOrderOverride(key, title, artist, SmtcPlayerType::Soda,
                                                  order == OrderPreference::PreferOnline);
            }
            bool onlineFirst = order == OrderPreference::PreferOnline;
            if (order == OrderPreference::Default && customLocalConfigured) {
                onlineFirst = impl->customLocalOrderOnlineFirst(key, title, artist,
                                                                SmtcPlayerType::Soda);
            }
            const bool useLocalLyrics = customLocalConfigured && !onlineFirst;

            auto loadLocal = [&]() -> bool {
                if (customLocalConfigured &&
                    impl->lookupCustomLocalLyrics(title, artist, durationMs, ready.lines,
                                                  ready.info)) {
                    ready.fromLocal = true;
                    runtime_log::writef(
                        L"[lyric][source=custom-local][Soda Music] format=%ls title=\"%ls\" "
                        L"artist=\"%ls\" lines=%zu",
                        ready.info.lyricOrigin == LyricOrigin::LocalAudio ? L"audio-tag" : L"lrc",
                        title.c_str(), artist.c_str(), ready.lines.size());
                    return true;
                }
                return false;
            };

            auto loadOnline = [&]() -> bool {
                if (request.cancelled())
                    return false;
                CacheEntry cached;
                if (impl->lookupOnlineCache(key, clearGen, cached)) {
                    ready.lines = std::move(cached.lines);
                    ready.info = std::move(cached.info);
                    ready.fromCache = true;
                    return true;
                }
                // Soda 的歌名和真实时长通常分两批到达，合并这段事件再联网。
                // 缓存、本地和手动覆盖不等待；新代次同时让旧请求在 curl 中止或循环边界退出。
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                if (request.cancelled())
                    return false;
                runtime_log::writef(L"[lyric][request][Soda Music] title=\"%ls\" artist=\"%ls\" duration=%lldms",
                                    title.c_str(), artist.c_str(), static_cast<long long>(durationMs));
                return impl->fetchOnlineWithHint(hint, title, artist, album, durationMs,
                                                 ready.lines, ready.info, SmtcPlayerType::Soda,
                                                 request, true);
            };

            if (useLocalLyrics) {
                ready.ok = loadLocal();
                if (!ready.ok)
                    ready.ok = loadOnline();
            } else {
                ready.ok = loadOnline();
                if (!ready.ok && onlineFirst && customLocalConfigured && !request.cancelled()) {
                    ready.lines.clear();
                    ready.info = SongInfo{};
                    ready.ok = loadLocal();
                }
            }
            if (request.cancelled())
                return;
            if (ready.ok && !ready.fromLocal && !ready.fromCache)
                impl->storeOnlineCache(key, clearGen, CacheEntry{ready.lines, ready.info});
        }
        runtime_log::writef(L"[lyric][Soda Music] result=%ls source=%ls lines=%zu",
                            ready.ok ? L"success" : L"failed",
                            ready.fromManual  ? L"manual"
                            : ready.fromLocal ? L"local"
                                              : L"online",
                            ready.lines.size());
        if (!request.cancelled() && cb)
            cb(std::move(ready));
    });
}

void LyricProvider::setManualOverride(const std::wstring& title, const std::wstring& artist,
                                      int64_t durationMs, std::vector<LyricLine> lines,
                                      SongInfo info, SmtcPlayerType player,
                                      const std::wstring& album) {
    std::lock_guard<std::mutex> lk(impl_->mtx);
    const std::wstring key =
        player == SmtcPlayerType::SaltPlayer
            ? makeSaltPlayerKey(title, artist, album, durationMs)
            : player == SmtcPlayerType::Spotify ? makeSpotifyKey(title, artist, album, durationMs)
            : player_source::usesGenericLyricIdentity(player)
                ? makeGenericKey(title, artist, album, durationMs)
            : player == SmtcPlayerType::NetEase ? L"netease|" + info.neteaseSongId
            : (player == SmtcPlayerType::Soda ? L"soda|" : L"") + makeKey(title, artist, durationMs);
    auto& stored = impl_->manualOverrides[key]; // 同一首歌重复手动选择时覆盖旧记录
    stored = CacheEntry{std::move(lines), std::move(info)};
    // 写入这首歌自己的文件
    const std::wstring path = impl_->overrideFilePath(key, title, artist, player, false);
    if (!path.empty())
        impl_->saveOverrideFile(path, title, artist, durationMs, stored);
    runtime_log::writef(L"[action][manual-search] applied title=\"%ls\" artist=\"%ls\" "
                        L"duration=%lldms lines=%zu path=\"%ls\"",
                        title.c_str(), artist.c_str(), static_cast<long long>(durationMs),
                        stored.lines.size(),
                        path.c_str());
}

void LyricProvider::setManualOverrideDir(const std::wstring& dir) {
    std::lock_guard<std::mutex> lk(impl_->mtx);
    impl_->overrideDir = dir;
}

void LyricProvider::setOnlineCacheDir(const std::wstring& dir) {
    std::lock_guard<std::mutex> lk(impl_->mtx);
    impl_->onlineCacheDir = dir;
}

cache_cleanup::FileRule LyricProvider::onlineCacheFileRule() const {
    std::lock_guard<std::mutex> lk(impl_->mtx);
    return {impl_->onlineCacheDir, L"", L".json", L""};
}

size_t LyricProvider::onlineCacheCount() const {
    std::lock_guard<std::mutex> lk(impl_->mtx);
    return impl_->cache.size();
}

size_t LyricProvider::clearOnlineCache() {
    impl_->onlineCacheClearGeneration.fetch_add(1, std::memory_order_acq_rel);
    std::lock_guard<std::mutex> lk(impl_->mtx);
    const size_t count = impl_->cache.size();
    impl_->cache.clear();
    impl_->lru.clear();
    impl_->lruIt.clear();
    return count;
}

cache_cleanup::FileRule LyricProvider::manualOverrideFileRule() const {
    std::lock_guard<std::mutex> lk(impl_->mtx);
    return {impl_->overrideDir, L"", L".json", L""};
}

cache_cleanup::FileRule LyricProvider::clearManualOverridesMemory() {
    std::lock_guard<std::mutex> lk(impl_->mtx);
    impl_->manualOverrides.clear();
    return {impl_->overrideDir, L"", L".json", L""};
}

void LyricProvider::setQqLocalLyricsConfig(bool enabled, const std::wstring& dir) {
    std::lock_guard<std::mutex> lk(impl_->mtx);
    if (impl_->qqLocalLyricsEnabled == enabled && impl_->qqLocalLyricsDir == dir)
        return;
    impl_->qqLocalLyricsEnabled = enabled;
    impl_->qqLocalLyricsDir = dir;
    ++impl_->generation;
    impl_->rebuildLocalIndexLocked();
}

void LyricProvider::setQqLyricOrderDir(const std::wstring& dir) {
    std::lock_guard<std::mutex> lk(impl_->mtx);
    if (impl_->qqLocalLyricOrderDir == dir)
        return;
    impl_->qqLocalLyricOrderDir = dir;
    impl_->rebuildLocalIndexLocked();
}

void LyricProvider::setCustomLocalLyricsConfig(bool enabled, const std::wstring& dir) {
    std::lock_guard<std::mutex> lk(impl_->mtx);
    if (impl_->customLocalLyricsEnabled == enabled && impl_->customLocalLyricsDir == dir)
        return;
    impl_->customLocalLyricsEnabled = enabled;
    impl_->customLocalLyricsDir = dir;
    ++impl_->generation;
    impl_->rebuildCustomLocalIndexLocked();
}

void LyricProvider::setCustomLocalLyricsScope(CustomLocalLyricsScope scope,
                                              std::vector<GenericSmtcAppRule> players) {
    std::lock_guard<std::mutex> lk(impl_->mtx);
    impl_->customLocalScope = scope;
    impl_->customLocalPlayers = std::move(players);
}

void LyricProvider::setSourceTargetResolver(SourceTargetResolver resolver) {
    std::lock_guard<std::mutex> lk(impl_->mtx);
    impl_->sourceTargetResolver = std::move(resolver);
}

bool LyricProvider::isCustomLocalEnabledFor(SmtcPlayerType player,
                                            const std::wstring& sourceAppUserModelId) const {
    return impl_->isCustomLocalAllowed(player, sourceAppUserModelId);
}

void LyricProvider::setCustomLocalLyricOrderDir(const std::wstring& dir) {
    std::lock_guard<std::mutex> lk(impl_->mtx);
    impl_->customLocalLyricOrderDir = dir;
}
