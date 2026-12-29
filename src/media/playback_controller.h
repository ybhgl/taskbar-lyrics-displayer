#pragma once
#include "model/presentation_update.h"
#include "model/display_types.h"
#include "app/messages.h"
#include "media/smtc_monitor.h"
#include "lyric/cover_provider.h"
#include "lyric/ai_secondary_lyric.h"
#include "lyric/ai_syllable_timing.h"
#include "lyric/ai_easter_eggs.h"
#include "lyric/ai_pet_choreography.h"
#include "lyric/ai_pet_remarks.h"
#include "lyric/ai_request_scheduler.h"
#include "lyric/ai_song_analysis.h"
#include "lyric/ai_track_match.h"
#include "lyric/lyric_provider.h"
#include <functional>
#include <optional>

enum class CoverSource { None, Smtc, QqApi, NeteaseApi, MusicBrainz };

struct CoverPayload {
    std::wstring key;
    uint64_t requestGeneration = 0;
    CoverSource source = CoverSource::Smtc;
    std::shared_ptr<const std::vector<uint8_t>> cover;
};

struct QqCoverInfoPayload {
    std::wstring key;
    uint64_t requestGeneration = 0;
    std::wstring albummid;
};

struct LyricPayload {
    std::wstring key;
    uint64_t requestGeneration = 0;
    LyricResult result;
};

struct AiSecondaryPayload {
    std::wstring key;
    uint64_t requestGeneration = 0;
    uint64_t aiGeneration = 0;
    uint64_t contentHash = 0;
    AiSecondaryKind kind = AiSecondaryKind::Translation;
    AiSecondaryResult result;
};

struct AiTrackMatchPayload {
    std::wstring key;
    uint64_t requestGeneration = 0;
    AiTrackMatchResult result;
};

struct AiSyllablePayload {
    std::wstring key;
    uint64_t requestGeneration = 0;
    uint64_t aiGeneration = 0;
    uint64_t contentHash = 0;
    AiSyllableResult result;
};

// 当前歌词的 AI 音节估算状态；每份歌词最多请求一次，歌词内容变化或关闭功能时重置。
struct AiSyllableTaskState {
    bool pending = false;
    bool attempted = false;
    uint64_t generation = 0;
};

struct AiEasterEggPayload {
    std::wstring key;
    uint64_t requestGeneration = 0;
    uint64_t aiGeneration = 0;
    uint64_t contentHash = 0;
    AiEasterEggResult result;
};

// 当前歌词的 AI 歌词彩蛋判定状态；每份歌词最多请求一次，歌词内容变化或关闭功能时重置。
struct AiEasterEggTaskState {
    bool pending = false;
    bool attempted = false;
    uint64_t generation = 0;
};

struct AiPetChoreographyPayload {
    std::wstring key;
    uint64_t requestGeneration = 0;
    uint64_t aiGeneration = 0;
    uint64_t contentHash = 0;
    AiPetChoreographyResult result;
};

// 当前歌曲的 AI 宠物编排状态；歌词加载结束后最多请求一次，歌词内容变化或关闭功能时重置。
struct AiPetChoreographyTaskState {
    bool pending = false;
    bool attempted = false;
    uint64_t generation = 0;
};

struct AiPetRemarksPayload {
    std::wstring key;
    uint64_t requestGeneration = 0;
    uint64_t aiGeneration = 0;
    uint64_t contentHash = 0;
    AiPetRemarksResult result;
};

// 当前歌曲的 AI 宠物评论状态；与编排相同，歌词加载结束后最多请求一次。
struct AiPetRemarksTaskState {
    bool pending = false;
    bool attempted = false;
    uint64_t generation = 0;
};

struct AiSongAnalysisBatchOptions {
    AiServiceConfig service;
    bool wantEasterEggs = false;
    std::wstring easterEggsCacheDir;
    bool wantPetChoreography = false;
    std::wstring petChoreographyCacheDir;
    bool wantPetRemarks = false;
    std::optional<PetRemarkTone> petRemarkTone;
    PetRemarkContext petRemarkContext;
    std::wstring petRemarksCacheDir;
};

struct AiSongAnalysisPayload {
    std::wstring key;
    uint64_t requestGeneration = 0;
    uint64_t contentHash = 0;
    uint64_t easterEggsGen = 0;
    uint64_t petChoreographyGen = 0;
    uint64_t petRemarksGen = 0;
    AiSongAnalysisResult result;
};

// 每个歌词请求代次最多识别一次；代次变化即视为未尝试，无需在各切歌路径单独清理。
struct AiTrackMatchState {
    uint64_t requestGeneration = 0;
    bool pending = false;
    // 前置识别：识别完成后再按以下参数发起歌词请求；失败时回退为原始元数据请求。
    bool identifyFirst = false;
    bool forceOnline = false;
    bool forceLocal = false;
    bool persistOrder = false;
};

struct AiTrackMatchOptions {
    AiServiceConfig service;
    std::wstring cacheDir;
};

// 辅助歌词的一个版本：接口内容，或指定翻译版本的 AI 结果。罗马音的 AI 版本不区分版本，统一使用默认值。
struct SecondaryVersion {
    bool ai = false;
    AiTranslationStyle style = AiTranslationStyle::Standard;
    bool operator==(const SecondaryVersion&) const = default;
};

// 当前歌词的单类 AI 请求状态；歌词内容变化时整体重置。
struct AiSecondaryTaskState {
    bool pending = false;
    bool failed = false;      // version 最近一次请求失败；自动同步不再重复请求，用户选择时重试
    SecondaryVersion version; // 在途或最近一次请求的版本
    uint64_t generation = 0;
    std::wstring error;
};

struct PlaybackState {
    std::wstring currentKey;
    std::wstring currentTitle;
    std::wstring currentArtist;
    int64_t currentDurationMs = 0;
    PlaybackStatus lastStatus = PlaybackStatus::Stopped;
    SmtcPlayerType lastPlayer_ = SmtcPlayerType::Unknown;
    bool lyricLoading_ = false;
    bool lyricDebounceArmed_ = false;     // QQ / 椒盐音乐切歌请求防抖定时器已挂起
    ULONGLONG lyricDebounceDeadline_ = 0; // 防抖续等截止时刻（QQ 等新时间线，椒盐音乐等空标题恢复）
    bool lyricRequestStale_ = false;      // 当前在途/最近一次歌词请求是否发于时间线不可信期间
    std::vector<LyricLine> currentLyrics_;
    std::vector<std::wstring> sourceTranslations_; // 歌词来源自带的翻译，按行对应，撤销 AI 翻译时恢复
    std::vector<std::wstring> sourceRomanizations_; // 歌词来源自带的罗马音，按行对应，撤销 AI 罗马音时恢复
    bool currentLyricsFromLocal_ = false;
    bool currentLyricsFromManual_ = false;
    LyricOrigin currentLyricOrigin_ = LyricOrigin::Unknown;
    SongInfo currentLyricInfo_;
    bool currentLyricsFromCache_ = false;
    int64_t currentLyricLoadMs_ = 0;
    std::vector<LyricRequestDiagnostic> lyricDiagnostics_;
    uint64_t requestGeneration_ = 0;
    std::shared_ptr<const std::vector<uint8_t>> lastSmtcThumbnail;
    bool currentHasTranslation_ = false;
    bool currentHasRomanization_ = false;
    AiSecondaryTaskState aiTranslation_;
    AiSecondaryTaskState aiRomanization_;
    AiSyllableTaskState aiSyllables_;
    AiEasterEggTaskState aiEasterEggs_;
    AiPetChoreographyTaskState aiPetChoreography_;
    // 已接收的宠物编排，随完整展示帧发布；切歌、歌词内容变化或关闭功能时清空。
    PetChoreography petChoreography_;
    AiPetRemarksTaskState aiPetRemarks_;
    // 已接收的宠物评论候选，随完整展示帧发布；清空时机与编排相同。
    PetRemarks petRemarks_;
    SecondaryVersion shownTranslation_;  // 当前显示的翻译版本
    SecondaryVersion shownRomanization_; // 当前显示的罗马音版本
    // 用户为本首歌在菜单或手动搜索中选择的版本，仅运行期有效，歌词内容变化时清除。
    std::optional<SecondaryVersion> translationChoice_;
    std::optional<SecondaryVersion> romanizationChoice_;
    uint64_t aiGeneration_ = 0;
    AiTrackMatchState aiTrackMatch_;
    bool hasAlbumColor_ = false;         // 当前曲目是否已提取到主色调（切歌后失效）
    bool hasRetainedAlbumColor_ = false; // 本次播放会话内是否已提取过专辑色（切歌等待新封面期间沿用）
    COLORREF albumColor_ = RGB(49, 194, 124);
    AlbumPalette albumPalette_{}; // 与 albumColor_ 同一次提取，仅 hasAlbumColor_ 为真时有效
    std::shared_ptr<const std::vector<uint8_t>>
        lastCover_; // 当前曲目有效封面（SMTC 优先，API 兜底）
    CoverSource lastCoverSource_ = CoverSource::None;
};

struct TrackChange {
    bool trackChanged = false;
    bool durationOnly = false;
    bool songIdentityChanged = false;
};

// 独占当前曲目的状态及请求代次；窗口只能读取快照或提交明确的操作。
class PlaybackController {
public:
    // 仅在需要发起识别时调用，返回含 API Key 的配置；未开启或服务不可用时返回空。
    // identifyFirst 为 true 时只对设置为前置识别的播放器返回配置。
    using AiTrackMatchSource =
        std::function<std::optional<AiTrackMatchOptions>(const SmtcSnapshot&, bool identifyFirst)>;

    PlaybackController(std::function<SmtcSnapshot()> snapshot,
                       std::function<void(const SmtcSnapshot&, PresentationUpdate)> publish,
                       std::function<void(const SmtcSnapshot&)> logState,
                       std::function<void()> coverChanged);
    ~PlaybackController();
    const PlaybackState& state() const { return state_; }
    LyricProvider& lyricProvider() { return provider; }
    const LyricProvider& lyricProvider() const { return provider; }
    CoverProvider& cover() { return coverProvider; }
    const CoverProvider& cover() const { return coverProvider; }
    uint64_t requestManualAiSecondary(AiSecondaryRequest request,
                                      AiSecondaryLyricProvider::ResultCallback cb);
    void cancelManualAiSecondary(uint64_t token);
    uint64_t requestManualAiTrackMatch(AiTrackMatchRequest request,
                                       AiTrackMatchProvider::ResultCallback cb);
    void cancelManualAiTrackMatch(uint64_t token);
    void listAiModelsAsync(AiServiceConfig service,
                           AiSecondaryLyricProvider::ModelListCallback cb);
    void testAiConnectionAsync(AiServiceConfig service,
                               AiSecondaryLyricProvider::ConnectionCallback cb);
    void setTimerWindow(HWND window) { timerWindow_ = window; }
    void setMessageWindow(HWND window) { messageWindow_ = window; }
    void setAiTrackMatchSource(AiTrackMatchSource source) {
        aiTrackMatchSource_ = std::move(source);
    }
    TrackChange updateTrack(const SmtcSnapshot& snap);
    bool matchesCurrentTrack(const SmtcSnapshot& snap) const;
    void closeSession();
    void applyManualLyrics(LyricResult result, const SmtcSnapshot& snap);
    bool extractAlbumColor();
    void logLyricsCreated(const wchar_t* source);
    void releaseCurrentLyrics();
    void logCoverCreated(CoverSource source,
                         const std::shared_ptr<const std::vector<uint8_t>>& cover);
    void releaseCurrentCover();
    void releaseCurrentResources();
    void updateLyricCapabilities(const std::vector<LyricLine>& lines);
    void startLyricRequest(const SmtcSnapshot& snap, bool forceOnline = false,
                           bool forceLocal = false, bool persistOrder = false);
    void cancelLyricDebounce();
    void onLyricDebounce();
    void onLyricReady(std::unique_ptr<LyricPayload> payload);
    // 当前歌曲已判定无歌词且本代次未识别过时，可补做 AI 识别（用于开启设置后立即生效）。
    bool canStartAiTrackMatch() const;
    bool startAiTrackMatch();
    void onAiTrackMatchReady(std::unique_ptr<AiTrackMatchPayload> payload);
    // 作废在途识别：前置识别改按原始元数据请求歌词，失败后识别按无歌词结束本次请求。
    void discardAiTrackMatch();
    void onQqCoverInfoReady(std::unique_ptr<QqCoverInfoPayload> payload);
    void onCoverReady(std::unique_ptr<CoverPayload> payload);
    void reloadCurrentLyrics(bool forceOnline = false, bool forceLocal = false,
                             bool persistOrder = false);
    const AiSecondaryTaskState& aiSecondaryTask(AiSecondaryKind kind) const;
    const SecondaryVersion& shownSecondary(AiSecondaryKind kind) const;
    const std::optional<SecondaryVersion>& secondaryChoice(AiSecondaryKind kind) const;
    void setSecondaryChoice(AiSecondaryKind kind, std::optional<SecondaryVersion> version);
    // 歌词已加载且正文以外文为主（罗马音为日语或韩语）时，可为该类辅助歌词请求 AI 结果。
    bool aiSecondaryApplicable(AiSecondaryKind kind) const;
    // 请求 version 的 AI 结果（读缓存或联网），替换在途的其他版本请求；结果整首覆盖接口内容。
    // 已显示该版本、该版本正在请求或已失败（retryFailed 为 false）时不发起。返回是否已发起请求。
    bool requestAiSecondary(AiSecondaryKind kind, const AiServiceConfig& service,
                            const SecondaryVersion& version, const std::wstring& cacheDir,
                            bool retryFailed);
    void onAiSecondaryReady(std::unique_ptr<AiSecondaryPayload> payload);
    // 改为显示接口内容并作废在途请求；返回显示内容是否变化。
    bool showSourceSecondary(AiSecondaryKind kind);
    // 作废在途请求，保留当前显示内容。
    void cancelAiSecondary(AiSecondaryKind kind);
    // 当前歌词已加载且本份歌词未请求过 AI 音节估算。
    bool aiSyllablesRequestable() const;
    // 为未带逐字时间轴且含外文的行请求音节估算；没有需要估算的行时不发起。返回是否已发起请求。
    bool requestAiSyllables(const AiServiceConfig& service, const std::wstring& cacheDir);
    void onAiSyllablesReady(std::unique_ptr<AiSyllablePayload> payload);
    // 作废在途请求并撤下已应用的音节估算，之后可重新请求。
    void clearAiSyllables();
    // 当前歌词已加载且本份歌词未请求过 AI 歌词彩蛋判定。
    bool aiEasterEggsRequestable() const;
    // 以整首歌词请求彩蛋判定；没有可发送的歌词行时不发起。返回是否已发起请求。
    bool requestAiEasterEggs(const AiServiceConfig& service, const std::wstring& cacheDir);
    void onAiEasterEggsReady(std::unique_ptr<AiEasterEggPayload> payload);
    // 作废在途请求并撤下已应用的彩蛋判定，之后可重新请求。
    void clearAiEasterEggs();
    // 歌词已加载结束（含无歌词）且本份歌词未请求过 AI 宠物编排。
    bool aiPetChoreographyRequestable() const;
    // 有歌词时按整首歌词请求，无歌词或纯音乐提示时只按歌名、歌手和专辑请求。返回是否已发起请求。
    bool requestAiPetChoreography(const AiServiceConfig& service, const std::wstring& cacheDir);
    void onAiPetChoreographyReady(std::unique_ptr<AiPetChoreographyPayload> payload);
    // 作废在途请求并撤下已接收的编排，之后可重新请求。
    void clearAiPetChoreography();
    // 与编排相同的请求条件。
    bool aiPetRemarksRequestable() const;
    // 以指定语气与时段请求一批评论；无歌词或纯音乐提示时只按歌名、歌手和专辑请求。
    // tone 为空表示「随机」，一首歌混合多种语气。
    bool requestAiPetRemarks(const AiServiceConfig& service, std::optional<PetRemarkTone> tone,
                             const PetRemarkContext& context, const std::wstring& cacheDir);
    void onAiPetRemarksReady(std::unique_ptr<AiPetRemarksPayload> payload);
    // 作废在途请求并撤下已接收的评论，之后可重新请求。
    void clearAiPetRemarks();
    // 将同一模型的彩蛋、宠物编排、宠物评论打包提交：已命中缓存项立刻生效，其余合并请求。
    bool requestAiSongAnalysis(const AiSongAnalysisBatchOptions& options);
    void onAiSongAnalysisReady(std::unique_ptr<AiSongAnalysisPayload> payload);
    // 清除 AI 缓存前调用：取消对应在途请求防回写并重置尝试标记，
    // 保留当前正在显示的歌词内容不受影响。
    void invalidateAiSecondaryLyricsCacheState();
    void invalidateAiSyllableTimingCacheState();
    void invalidateAiEasterEggsCacheState();
    void invalidateAiPetChoreographyCacheState();
    void invalidateAiPetRemarksCacheState();
    void invalidateAiSecondaryCacheState();
    // 清除 AI 歌曲识别磁盘缓存前调用：作废在途识别并重置当前代次的尝试标记。
    void invalidateAiTrackMatchCacheState();

private:
    LyricProvider::ReadyCallback lyricResultPoster() const;
    void dispatchLyricRequest(const SmtcSnapshot& snap, bool forceOnline, bool forceLocal,
                              bool persistOrder, const LyricQueryHint& hint);
    bool aiTrackMatchAllowed(const SmtcSnapshot& snap) const;
    bool requestAiTrackMatch(const AiTrackMatchOptions& options, const SmtcSnapshot& snap);
    void finishAiTrackMatchMiss();
    CoverProvider::ReadyCallback coverReadyCallback(CoverSource source, bool reportFailure = false);
    void requestQqCoverFallback(const std::wstring& albummid, SmtcPlayerType player);
    void requestQqCoverInfoFallback(const SmtcSnapshot& snap);
    void requestNeteaseCoverFallback(const std::wstring& songId);
    void requestMusicBrainzCover(const SmtcSnapshot& snap);
    AiSecondaryTaskState& aiSecondaryTaskMutable(AiSecondaryKind kind);
    void resetAiSecondary();
    // 新歌词内容生效时记录接口辅助歌词，并清空上一份歌词的 AI 状态与选择。
    void beginSecondaryForNewLyrics();
    // 用 AI 结果整首覆盖该类辅助歌词；texts 按行对应，空字符串表示该行无内容。
    void overlayAiSecondary(AiSecondaryKind kind, std::vector<std::wstring>& texts);

    struct ActiveAnalysisBatch {
        uint64_t token = 0;
        uint64_t easterEggsGen = 0;
        uint64_t petChoreographyGen = 0;
        uint64_t petRemarksGen = 0;
    };
    void cancelAllAnalysisBatches();
    void detachAnalysisSubtask(uint64_t easterEggsGen, uint64_t petChoreographyGen,
                               uint64_t petRemarksGen);

    PlaybackState state_;
    std::wstring currentSourceAppId_;
    uint64_t currentSessionGeneration_ = 0;
    HWND messageWindow_ = nullptr;
    HWND timerWindow_ = nullptr;
    std::function<SmtcSnapshot()> snapshot_;
    std::function<void(const SmtcSnapshot&, PresentationUpdate)> publish_;
    std::function<void(const SmtcSnapshot&)> logState_;
    std::function<void()> coverChanged_;
    AiTrackMatchSource aiTrackMatchSource_;
    LyricProvider provider;
    CoverProvider coverProvider;
    // 必须声明在所有 AI Provider 之前，并在 ~PlaybackController() 中最先停止并 join 线程。
    std::unique_ptr<AiRequestScheduler> aiScheduler_;
    AiSecondaryLyricProvider aiProvider_;
    AiTrackMatchProvider aiTrackMatchProvider_;
    AiSyllableTimingProvider aiSyllableProvider_;
    AiEasterEggProvider aiEasterEggProvider_;
    AiPetChoreographyProvider aiPetChoreographyProvider_;
    AiPetRemarksProvider aiPetRemarksProvider_;
    AiSongAnalysisProvider aiSongAnalysisProvider_;
    uint64_t activeAiSecondaryToken_[2]{};
    uint64_t activeAiTrackMatchToken_ = 0;
    uint64_t activeAiSyllablesToken_ = 0;
    uint64_t activeAiEasterEggsToken_ = 0;
    uint64_t activeAiPetChoreographyToken_ = 0;
    uint64_t activeAiPetRemarksToken_ = 0;
    std::vector<ActiveAnalysisBatch> activeAnalysisBatches_;
};
