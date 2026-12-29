#pragma once

#include <cstdint>
#include "lyric/lyric_types.h"
#include "media/smtc_monitor.h"
#include "util/cache_cleanup.h"
#include <functional>
#include <memory>
#include <string>
#include <vector>


enum class LyricOrigin { Unknown, QqMusic, Kugou, Netease, Soda, Lrclib, LocalLrc, LocalAudio };

struct LyricRequestDiagnostic {
    std::wstring source;
    int64_t elapsedMs = 0;
    long httpStatus = 0;
    int networkError = 0;
};

// 搜索匹配到的歌曲信息（用于歌词下载，也用于封面兜底）
struct SongInfo {
    std::wstring songmid;
    std::wstring albummid;
    std::wstring neteaseSongId;
    LyricOrigin lyricOrigin = LyricOrigin::Unknown;
    std::wstring matchedTitle;
    std::wstring matchedArtist;
    int64_t matchedDurationMs = 0;
    int64_t timingOffsetMs = 0;
    bool timingOffsetKnown = false;
    int64_t sourceOffsetMs = 0;
};

// 每次请求独立交付的结果，不依赖 Provider 内部的可变“当前歌词”。
struct LyricResult {
    bool ok = false;
    std::vector<LyricLine> lines;
    SongInfo info;
    bool fromLocal = false;
    bool fromManual = false;
    bool fromCache = false;
    int64_t elapsedMs = 0;
    std::vector<LyricRequestDiagnostic> diagnostics;
};

enum class LyricSource {
    Qrc, // QQ 音乐原生逐字歌词
    Krc, // 酷狗逐字歌词
    Lrc, // QQ 音乐整行歌词
    Yrc, // 网易云音乐逐字歌词
    Soda, // 汽水原生歌词（逐字或 LRC，由歌词接口确定）
    Lrclib, // LRCLIB 词级／逐行歌词
    LocalLrc, // 自定义本地目录 LRC 歌词
    LocalAudio // 自定义本地目录音频内嵌歌词
};

// 手动搜索返回的候选歌曲
struct SearchCandidate {
    std::wstring songmid;   // QQ 歌曲 mid（LRC 候选使用）
    std::wstring songid;    // QQ 数字歌曲 ID（QRC 候选使用）
    std::wstring albummid;
    std::wstring kugouHash; // 酷狗歌曲 hash（KRC 候选使用）
    std::wstring name;
    std::wstring singer;
    int64_t durationMs = 0;
    LyricSource source = LyricSource::Lrc;
    std::wstring neteaseSongId; // 网易云歌曲 ID（YRC 候选使用）
    std::wstring sodaSongId;
    int64_t previewStartMs = 0;
    int64_t previewDurationMs = 0;
    std::wstring album;
    int64_t lrclibId = 0;
    bool lrclibWordSync = false;
    std::wstring localPath; // 自定义本地目录候选文件路径（LocalLrc / LocalAudio 使用）
};

// AI 识别出的检索词：只影响在线检索，缓存键、手动覆盖和本地歌词仍按原始元数据。
// 非空时先按检索词查找，未命中再按原始元数据查找。
struct LyricQueryHint {
    std::wstring title;
    std::wstring artist;
};

// 自动匹配优先取原生歌词，随后按酷狗、QQ 音乐、LRCLIB 和剩余来源查找。
class LyricProvider {
public:
    // 所有异步接口均在工作线程回调，调用前已释放内部锁；UI 更新由调用方投递。
    using ReadyCallback = std::function<void(LyricResult)>;
    using SearchCallback = std::function<void(const std::vector<SearchCandidate>&)>;
    using SearchBatchCallback =
        std::function<void(const std::vector<SearchCandidate>& batch, bool done)>;
    using FetchCallback = std::function<void(bool ok, const std::vector<LyricLine>& lines,
                                             const SongInfo& info)>;
    using SongInfoCallback = std::function<void(const SongInfo& info)>;
    using SourceTargetResolver = std::function<AudioSessionTarget(const std::wstring&)>;

    LyricProvider();
    ~LyricProvider();

    LyricProvider(const LyricProvider&) = delete;
    LyricProvider& operator=(const LyricProvider&) = delete;

    // 默认／优先在线／优先本地用于 QQ 音乐；Spotify、椒盐音乐、酷狗音乐与 Generic 使用各自的
    // 带专辑曲目键走通用在线多源路径，不读取 QQ 本地歌词索引（酷狗音乐沿用 Generic 曲目键）。
    enum class RequestSource {
        Default,
        PreferOnline,
        PreferLocal,
        Spotify,
        SaltPlayer,
        KuGou,
        Generic
    };

    // 跨播放器通用的本地/在线顺序偏好，用于单曲手动切换。
    enum class OrderPreference { Default, PreferOnline, PreferLocal };

    // 异步请求歌词；优先按版本标注匹配，无合适结果时按匹配分排序。
    // persistOrder 在后台保存单曲的本地/在线顺序标记，不阻塞调用线程。
    void requestAsync(const std::wstring& title, const std::wstring& artist, int64_t durationMs,
                      ReadyCallback cb, RequestSource source = RequestSource::Default,
                      bool persistOrder = false, const std::wstring& album = {},
                      OrderPreference order = OrderPreference::Default,
                      const std::wstring& sourceAppUserModelId = {},
                      const LyricQueryHint& hint = {});

    // 按网易云歌曲 ID 异步取歌词：优先 YRC，失败后回退网易云 LRC。
    // 曲目元数据用于手动覆盖、自定义本地歌词和原生未命中后的通用匹配。
    void requestNeteaseAsync(const std::wstring& songId, const std::wstring& title,
                             const std::wstring& artist, const std::wstring& album,
                             int64_t durationMs, ReadyCallback cb,
                             OrderPreference order = OrderPreference::Default,
                             bool persistOrder = false,
                             const std::wstring& sourceAppUserModelId = {},
                             const LyricQueryHint& hint = {});

    // 汽水优先搜索原生逐字/LRC，试听片段按原生的试听起点对齐。
    // 联网前合并切歌元数据事件，新请求使旧请求取消；手动覆盖、自定义本地和缓存立即返回。
    void requestSodaAsync(const std::wstring& title, const std::wstring& artist,
                            const std::wstring& album, int64_t durationMs, ReadyCallback cb,
                            OrderPreference order = OrderPreference::Default,
                            bool persistOrder = false,
                            const std::wstring& sourceAppUserModelId = {},
                            const LyricQueryHint& hint = {});

    // AI 识别歌名后的在线重试：缓存键沿用播放器原始元数据，只用 queryTitle/queryArtist
    // 检索在线来源，不读取手动覆盖和本地歌词。新请求使旧请求取消。
    void requestOnlineQueryAsync(SmtcPlayerType player, const std::wstring& title,
                                 const std::wstring& artist, const std::wstring& album,
                                 int64_t durationMs, const std::wstring& neteaseSongId,
                                 const std::wstring& queryTitle, const std::wstring& queryArtist,
                                 ReadyCallback cb);

    // 仅按当前元数据查询 QQ songmid/albummid，不读取或替换当前歌词。
    void requestQqSongInfoAsync(const std::wstring& title, const std::wstring& artist,
                                int64_t durationMs, SongInfoCallback cb);

    // 手动搜索查询全部来源，原生候选优先显示。
    void searchCandidatesAsync(const std::wstring& title, const std::wstring& artist,
                               SearchCallback cb, SmtcPlayerType player,
                               const std::wstring& sourceAppUserModelId = {});

    // 流式并发手动搜索：本地和各在线源返回一批即回调一次，全部完成时以 done=true 收尾。
    void searchCandidatesStreamAsync(const std::wstring& title, const std::wstring& artist,
                                     SearchBatchCallback cb, SmtcPlayerType player,
                                     const std::wstring& sourceAppUserModelId = {});

    // 取消进行中的手动搜索候选请求。
    void cancelSearchCandidates();

    // 按候选歌曲异步取歌词，不修改当前播放内容。
    void fetchLyricAsync(const SearchCandidate& cand, FetchCallback cb,
                         int64_t playbackDurationMs = 0);

    // 手动选择按播放源和曲目标识保存。
    void setManualOverride(const std::wstring& title, const std::wstring& artist,
                           int64_t durationMs, std::vector<LyricLine> lines, SongInfo info,
                           SmtcPlayerType player, const std::wstring& album);

    // 设置手动歌词的持久化目录；每首歌保存为独立文件，请求歌词时按 key 查找对应文件
    void setManualOverrideDir(const std::wstring& dir);

    // 设置在线歌词磁盘缓存目录；空路径表示仅使用内存热缓存。
    void setOnlineCacheDir(const std::wstring& dir);
    cache_cleanup::FileRule onlineCacheFileRule() const;

    // 在线歌词内存缓存的歌曲数；清除内存缓存并递增防回写代次，不影响手动歌词和正在显示的歌词。
    size_t onlineCacheCount() const;
    size_t clearOnlineCache();

    // 手动歌词文件的匹配规则，供统计占用。
    cache_cleanup::FileRule manualOverrideFileRule() const;
    // 清空已载入的手动歌词记录并返回待清理的文件规则；实际删盘由后台清理线程执行，不在持锁期间阻塞。
    cache_cleanup::FileRule clearManualOverridesMemory();

    // 设置 QQ 音乐本地 QRC 来源；仅影响 QQ 请求，未启用或目录为空时保持原有在线链路。
    void setQqLocalLyricsConfig(bool enabled, const std::wstring& dir);

    // 设置 QQ 版本顺序标记目录；只保存 *_qm.order.json，不保存歌词内容。
    void setQqLyricOrderDir(const std::wstring& dir);

    // 设置自定义本地歌词目录（单目录不递归，支持 .lrc 与音频内嵌歌词）。
    void setCustomLocalLyricsConfig(bool enabled, const std::wstring& dir);

    // 设置自定义本地歌词的生效范围（全部应用或仅指定播放器列表）。
    void setCustomLocalLyricsScope(CustomLocalLyricsScope scope,
                                   std::vector<GenericSmtcAppRule> players);

    // 注入来源标识到进程/包族解析器，供指定播放器规则跨 AUMID 匹配。
    void setSourceTargetResolver(SourceTargetResolver resolver);

    // 判断当前播放会话是否处于自定义本地歌词生效范围内。
    bool isCustomLocalEnabledFor(SmtcPlayerType player,
                                 const std::wstring& sourceAppUserModelId) const;

    // 设置自定义本地歌词单曲版本顺序标记目录；只保存 *.order.json，不保存歌词内容。
    void setCustomLocalLyricOrderDir(const std::wstring& dir);

    // 缓存/覆盖键：标题 + 歌手 + 时长（5 秒分桶），区分同名不同版本
    static std::wstring makeKey(const std::wstring& title, const std::wstring& artist,
                                int64_t durationMs);
    static std::wstring makeSpotifyKey(const std::wstring& title, const std::wstring& artist,
                                       const std::wstring& album, int64_t durationMs);
    // 椒盐音乐的曲目身份：同样带上专辑，避免同专辑不同版本的封面互相覆盖
    static std::wstring makeSaltPlayerKey(const std::wstring& title, const std::wstring& artist,
                                          const std::wstring& album, int64_t durationMs);
    // 通用 SMTC 曲目身份：与 QQ 键隔离，携带专辑区分不同版本
    static std::wstring makeGenericKey(const std::wstring& title, const std::wstring& artist,
                                       const std::wstring& album, int64_t durationMs);
    // 二分定位：最后一个 ms <= positionMs 的行号；无则 -1
    static int findLine(const std::vector<LyricLine>& lines, int64_t positionMs);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
