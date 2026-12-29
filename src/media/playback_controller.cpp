#include "media/playback_controller.h"
#include "media/player_source.h"
#include "media/track_identity.h"
#include "logging/runtime_logger.h"
#include "lyric/simulated_karaoke.h"
#include "lyric/word_timing.h"
#include "util/dominant_color.h"
#include <algorithm>
#include <utility>

namespace {
constexpr UINT_PTR kTimerLyricDebounce = 3;
constexpr UINT kLyricDebounceMs = 300;
constexpr UINT kSaltLyricDebounceMs = 200;

const wchar_t* coverSourceName(CoverSource source) {
    switch (source) {
    case CoverSource::None:
        return L"none";
    case CoverSource::Smtc:
        return L"smtc";
    case CoverSource::QqApi:
        return L"qq-api";
    case CoverSource::NeteaseApi:
        return L"netease-api";
    case CoverSource::MusicBrainz:
        return L"musicbrainz";
    default:
        return L"unknown";
    }
}

const wchar_t* playerName(SmtcPlayerType player) {
    switch (player) {
    case SmtcPlayerType::QQMusic:
        return L"QQ Music";
    case SmtcPlayerType::NetEase:
        return L"NetEase Music";
    case SmtcPlayerType::Soda:
        return L"Soda Music";
    case SmtcPlayerType::Spotify:
        return L"Spotify";
    case SmtcPlayerType::SaltPlayer:
        return L"Salt Player";
    case SmtcPlayerType::KuGou:
        return L"KuGou";
    case SmtcPlayerType::Generic:
        return L"Generic SMTC";
    default:
        return L"Unknown";
    }
}

const wchar_t* statusName(PlaybackStatus s) {
    switch (s) {
    case PlaybackStatus::Playing:
        return L"Playing";
    case PlaybackStatus::Paused:
        return L"Paused";
    case PlaybackStatus::Stopped:
        return L"Stopped";
    default:
        return L"Other";
    }
}
} // namespace

PlaybackController::PlaybackController(
    std::function<SmtcSnapshot()> snapshot,
    std::function<void(const SmtcSnapshot&, PresentationUpdate)> publish,
    std::function<void(const SmtcSnapshot&)> logState, std::function<void()> coverChanged)
    : snapshot_(std::move(snapshot)), publish_(std::move(publish)), logState_(std::move(logState)),
      coverChanged_(std::move(coverChanged)),
      aiScheduler_(std::make_unique<AiRequestScheduler>()),
      aiProvider_(aiScheduler_.get()),
      aiTrackMatchProvider_(aiScheduler_.get()),
      aiSyllableProvider_(aiScheduler_.get()),
      aiEasterEggProvider_(aiScheduler_.get()),
      aiPetChoreographyProvider_(aiScheduler_.get()),
      aiPetRemarksProvider_(aiScheduler_.get()),
      aiSongAnalysisProvider_(aiScheduler_.get()) {}

PlaybackController::~PlaybackController() {
    if (aiScheduler_)
        aiScheduler_->shutdown();
}

void PlaybackController::closeSession() {
    if (!state_.currentKey.empty() || state_.lastStatus != PlaybackStatus::Stopped)
        runtime_log::writef(L"[smtc] %s session closed", playerName(state_.lastPlayer_));
    state_.currentKey.clear();
    currentSourceAppId_.clear();
    currentSessionGeneration_ = 0;
    state_.currentTitle.clear();
    state_.currentArtist.clear();
    state_.currentDurationMs = 0;
    state_.lastStatus = PlaybackStatus::Stopped;
    state_.lyricLoading_ = false;
    cancelLyricDebounce();
    ++state_.requestGeneration_;
    aiTrackMatchProvider_.cancelRequest(std::exchange(activeAiTrackMatchToken_, 0));
    releaseCurrentResources();
    state_.hasAlbumColor_ = false;
    state_.hasRetainedAlbumColor_ = false;
}

bool PlaybackController::matchesCurrentTrack(const SmtcSnapshot& snap) const {
    return snap.sessionGeneration == currentSessionGeneration_ &&
           snap.sourceAppUserModelId == currentSourceAppId_ &&
           snapshotMatchesTrackKey(snap, state_.currentKey);
}

TrackChange PlaybackController::updateTrack(const SmtcSnapshot& snap) {
    const SmtcPlayerType previousPlayer = state_.lastPlayer_;
    state_.lastPlayer_ = snap.player;
    const bool sourceChanged = snap.sessionGeneration != currentSessionGeneration_ ||
                               snap.sourceAppUserModelId != currentSourceAppId_;
    if (sourceChanged) {
        currentSourceAppId_ = snap.sourceAppUserModelId;
        currentSessionGeneration_ = snap.sessionGeneration;
        cancelLyricDebounce();
        ++state_.requestGeneration_;
    }
    const std::wstring key = makeTrackKey(snap);
    // 切入 Spotify 或椒盐音乐时即使曲目文案还没到，也要释放前一个播放器的歌词和封面。
    const bool enteringSampled = player_source::usesMetadataLyricPath(snap.player) &&
                                 snap.player != previousPlayer;
    const bool trackChanged =
        sourceChanged || (key != state_.currentKey && (!snap.title.empty() || enteringSampled));
    // 同一播放器、来源和歌曲文案下的时长补齐保留封面及专辑色。
    // 汽水和元数据路径播放器（Spotify／椒盐音乐）的曲目与时间线分别更新，已知时长也可能需要修正。
    const auto matchesPreviousDurationKey = [&]() {
        if (!player_source::usesMetadataLyricPath(snap.player))
            return true;
        SmtcSnapshot previousDurationSnap = snap;
        previousDurationSnap.durationMs = state_.currentDurationMs;
        previousDurationSnap.timelineStale = false;
        return state_.currentKey == makeTrackKey(previousDurationSnap);
    };
    const bool durationOnlyTrackUpdate =
        trackChanged && !sourceChanged && snap.player == previousPlayer && !snap.timelineStale &&
        (state_.currentDurationMs <= 0 || snap.player == SmtcPlayerType::Soda ||
         player_source::usesMetadataLyricPath(snap.player)) &&
        snap.durationMs > 0 && snap.title == state_.currentTitle &&
        snap.artist == state_.currentArtist &&
        matchesPreviousDurationKey();
    // QQ 的曲目键包含时长，切歌后时间线更新会让 trackChanged 再触发一次；
    // 切歌弹窗只认标题/艺术家身份变化，避免同一首歌弹两次。
    const bool songIdentityChanged = !snap.title.empty() && (snap.title != state_.currentTitle ||
                                                             snap.artist != state_.currentArtist);
    const bool newSmtcThumbnail =
        snap.thumbnail && !snap.thumbnail->empty() &&
        (!state_.lastSmtcThumbnail || state_.lastSmtcThumbnail != snap.thumbnail);
    // 同曲属性事件补齐的新封面也需要重新取色，相同图片无需重复取色。
    const bool nativeCoverChanged =
        (snap.player == SmtcPlayerType::Soda ||
         player_source::usesMetadataLyricPath(snap.player)) &&
        newSmtcThumbnail &&
        (!state_.lastCover_ || (snap.thumbnail != state_.lastCover_ &&
                                *snap.thumbnail != *state_.lastCover_));
    if (snap.status != state_.lastStatus) {
        runtime_log::writef(L"[smtc] %s status: %s", playerName(snap.player),
                            statusName(snap.status));
        state_.lastStatus = snap.status;
    }
    if (trackChanged) {
        // 时长补齐或修正仍需重建歌词请求，但媒体卡片保留当前封面和专辑色。
        releaseCurrentLyrics();
        if (!durationOnlyTrackUpdate)
            releaseCurrentCover();
        state_.currentKey = key;
        state_.currentTitle = snap.title;
        state_.currentArtist = snap.artist;
        state_.currentDurationMs = snap.timelineStale ? 0 : snap.durationMs;
        if (snap.player == SmtcPlayerType::NetEase) {
            runtime_log::writef(L"[smtc] %s track: %s - %s [%s] (%lld ms)", playerName(snap.player),
                                snap.title.c_str(), snap.artist.c_str(), snap.neteaseSongId.c_str(),
                                snap.durationMs);
        } else {
            runtime_log::writef(L"[smtc] %s track: %s - %s (%lld ms)", playerName(snap.player),
                                snap.title.c_str(), snap.artist.c_str(), snap.durationMs);
        }
        if (snap.thumbnail && !snap.thumbnail->empty()) {
            state_.lastCover_ = snap.thumbnail;
            state_.lastCoverSource_ = CoverSource::Smtc;
            logCoverCreated(CoverSource::Smtc, state_.lastCover_);
        }
        if (!durationOnlyTrackUpdate)
            state_.hasAlbumColor_ = false;
        // 跟随专辑开启时不回退配置色：沿用上一首的专辑色直到新封面取色完成，
        // 避免歌词加载窗口期配置色闪一下再切回专辑色
        state_.lyricLoading_ = !player_source::usesMetadataLyricPath(snap.player);
        if (snap.title.empty() && snap.neteaseSongId.empty() && sourceChanged) {
            state_.lyricLoading_ = false;
            state_.lyricRequestStale_ = false;
        } else if (snap.player == SmtcPlayerType::SaltPlayer) {
            cancelLyricDebounce();
            if (!snap.title.empty()) {
                // 椒盐音乐切歌时常先更新时长、几十毫秒后再更新歌名，短防抖合并同一批事件。
                state_.lyricLoading_ = true;
                state_.lyricRequestStale_ = false;
                ++state_.requestGeneration_;
                if (timerWindow_) {
                    state_.lyricDebounceDeadline_ = GetTickCount64() + 2000;
                    state_.lyricDebounceArmed_ =
                        SetTimer(timerWindow_, kTimerLyricDebounce, kSaltLyricDebounceMs, nullptr) !=
                        0;
                }
                if (!state_.lyricDebounceArmed_)
                    startLyricRequest(snap);
            } else {
                state_.lyricRequestStale_ = false;
                ++state_.requestGeneration_;
            }
        } else if (snap.player == SmtcPlayerType::Spotify ||
                   snap.player == SmtcPlayerType::KuGou ||
                   snap.player == SmtcPlayerType::Generic) {
            // Spotify、酷狗音乐与 Generic 会话均来自 SMTC 快照，无切歌事件批合并问题，直接请求；
            // 不能落入下方 QQ 防抖分支（onLyricDebounce 只放行 QQ/椒盐）。
            cancelLyricDebounce();
            if (!snap.title.empty()) {
                startLyricRequest(snap);
            } else {
                state_.lyricRequestStale_ = false;
                ++state_.requestGeneration_;
            }
        } else if (snap.player == SmtcPlayerType::NetEase) {
            cancelLyricDebounce();
            startLyricRequest(snap);
            if (!snap.thumbnail || snap.thumbnail->empty())
                requestNeteaseCoverFallback(snap.neteaseSongId);
        } else if (snap.player == SmtcPlayerType::Soda) {
            cancelLyricDebounce();
            startLyricRequest(snap);
        } else if (timerWindow_) {
            // QQ：等 SMTC 切歌事件批合并后再请求；立即递增请求代次以作废旧曲在途结果，
            // 同时保持 state_.lyricLoading_ 为 true 避免闪烁「暂无歌词」。
            ++state_.requestGeneration_;
            if (state_.lyricDebounceArmed_)
                KillTimer(timerWindow_, kTimerLyricDebounce);
            state_.lyricDebounceDeadline_ = GetTickCount64() + 8000;
            state_.lyricDebounceArmed_ =
                SetTimer(timerWindow_, kTimerLyricDebounce, kLyricDebounceMs, nullptr) != 0;
            if (!state_.lyricDebounceArmed_)
                startLyricRequest(snap); // 定时器创建失败时按原逻辑立即请求
        } else {
            startLyricRequest(snap);
        }
    } else {
        if (!snap.timelineStale && snap.durationMs > 0)
            state_.currentDurationMs = snap.durationMs;
        if (newSmtcThumbnail) {
            if (state_.lastSmtcThumbnail && !state_.lastSmtcThumbnail->empty()) {
                runtime_log::writef(L"[resource][event] cover-released source=smtc bytes=%zu",
                                    state_.lastSmtcThumbnail->size());
            } else if (state_.lastCover_ && !state_.lastCover_->empty() &&
                       state_.lastCover_ != snap.thumbnail) {
                runtime_log::writef(L"[resource][event] cover-released source=%s bytes=%zu",
                                    coverSourceName(state_.lastCoverSource_),
                                    state_.lastCover_->size());
            }
            logCoverCreated(CoverSource::Smtc, snap.thumbnail);
        }
        if (snap.thumbnail && !snap.thumbnail->empty()) {
            state_.lastCover_ = snap.thumbnail;
            state_.lastCoverSource_ = CoverSource::Smtc;
        }
    }
    state_.lastSmtcThumbnail = snap.thumbnail;
    if (nativeCoverChanged)
        state_.hasAlbumColor_ = false;
    // 时间线从残留恢复可信（stale 1→0）：若当前歌词请求是在不可信期间发出的
    // （等待超时被迫发出），用可信时长立即重发，覆盖可能已被时长过滤淘汰的结果。
    if (!trackChanged && snap.player == SmtcPlayerType::QQMusic && state_.lyricRequestStale_ &&
        !snap.timelineStale && !state_.lyricDebounceArmed_ && state_.lyricLoading_ &&
        state_.currentLyrics_.empty()) {
        startLyricRequest(snap);
    }

    return {trackChanged, durationOnlyTrackUpdate, songIdentityChanged};
}

void PlaybackController::applyManualLyrics(LyricResult result, const SmtcSnapshot& snap) {
    // 手动覆盖是新的内容事务，使仍在队列中的自动歌词/封面结果失效。
    ++state_.requestGeneration_;
    cancelLyricDebounce(); // 防止挂起的切歌防抖请求到点后覆盖手动选择
    releaseCurrentLyrics();
    state_.currentLyrics_ = std::move(result.lines);
    lyric_timing::repairWordTimings(state_.currentLyrics_);
    beginSecondaryForNewLyrics();
    state_.currentLyricsFromLocal_ = false;
    state_.currentLyricsFromManual_ = true;
    state_.currentLyricOrigin_ = result.info.lyricOrigin;
    state_.currentLyricInfo_ = result.info;
    state_.lyricLoading_ = false;
    updateLyricCapabilities(state_.currentLyrics_);
    logLyricsCreated(L"manual");
    publish_(snap, {.animateTransition = true, .lyricsChanged = true, .refreshSettings = true});
    runtime_log::writef(L"[lyric] manual override applied: %s", state_.currentKey.c_str());
    logState_(snap);
    // 手动选择后同样兜底封面；网易云不依赖手动候选，仍使用当前播放歌曲 ID。
    if (!state_.lastSmtcThumbnail || state_.lastSmtcThumbnail->empty()) {
        if (snap.player == SmtcPlayerType::NetEase)
            requestNeteaseCoverFallback(snap.neteaseSongId);
        else if (snap.player == SmtcPlayerType::QQMusic ||
                 player_source::usesMetadataLyricPath(snap.player)) {
            if (!result.info.albummid.empty())
                requestQqCoverFallback(result.info.albummid, snap.player);
            else
                requestQqCoverInfoFallback(snap);
        }
    }
}

bool PlaybackController::extractAlbumColor() {
    if (state_.hasAlbumColor_ || !state_.lastCover_ || state_.lastCover_->empty())
        return false;
    const auto colors = extractAlbumColors(*state_.lastCover_);
    if (!colors)
        return false;
    const COLORREF color = colors->dominant;
    state_.albumColor_ = color;
    state_.albumPalette_ = colors->palette;
    state_.hasAlbumColor_ = true;
    state_.hasRetainedAlbumColor_ = true;
    runtime_log::writef(L"[color] album dominant: #%02X%02X%02X : %s", GetRValue(color),
                        GetGValue(color), GetBValue(color), state_.currentKey.c_str());
    return true;
}

void PlaybackController::logLyricsCreated(const wchar_t* source) {
    if (!state_.currentLyrics_.empty())
        runtime_log::writef(L"[resource][event] lyrics-created source=%s lines=%zu", source,
                            state_.currentLyrics_.size());
}

void PlaybackController::releaseCurrentLyrics() {
    if (!state_.currentLyrics_.empty()) {
        const wchar_t* source = state_.currentLyricsFromManual_  ? L"manual"
                                : state_.currentLyricsFromLocal_ ? L"local"
                                                                 : L"online";
        runtime_log::writef(L"[resource][event] lyrics-released source=%s lines=%zu", source,
                            state_.currentLyrics_.size());
    }
    state_.currentLyrics_.clear();
    state_.sourceTranslations_.clear();
    state_.sourceRomanizations_.clear();
    state_.currentLyricsFromLocal_ = false;
    state_.currentLyricsFromManual_ = false;
    state_.currentLyricOrigin_ = LyricOrigin::Unknown;
    state_.currentLyricInfo_ = {};
    state_.currentLyricsFromCache_ = false;
    state_.currentLyricLoadMs_ = 0;
    state_.lyricDiagnostics_.clear();
    updateLyricCapabilities({});
    aiTrackMatchProvider_.cancelRequest(std::exchange(activeAiTrackMatchToken_, 0));
    resetAiSecondary();
}

void PlaybackController::logCoverCreated(CoverSource source,
                                         const std::shared_ptr<const std::vector<uint8_t>>& cover) {
    if (!cover || cover->empty())
        return;
    const wchar_t* sourceName = coverSourceName(source);
    runtime_log::writef(L"[resource][event] cover-created source=%s bytes=%zu", sourceName,
                        cover->size());
    runtime_log::writef(L"[cover] selected source=%s track=%s bytes=%zu", sourceName,
                        state_.currentKey.c_str(), cover->size());
}

CoverProvider::ReadyCallback PlaybackController::coverReadyCallback(CoverSource source,
                                                                   bool reportFailure) {
    const std::wstring key = state_.currentKey;
    const uint64_t generation = state_.requestGeneration_;
    const HWND window = messageWindow_;
    return [window, key, generation, source, reportFailure](
               std::shared_ptr<const std::vector<uint8_t>> cover) {
        if ((!cover || cover->empty()) && !reportFailure)
            return;
        auto* payload = new CoverPayload{key, generation, source, std::move(cover)};
        if (!PostMessageW(window, kMsgCoverReady, 1, reinterpret_cast<LPARAM>(payload)))
            delete payload;
    };
}

void PlaybackController::requestQqCoverFallback(const std::wstring& albummid,
                                                SmtcPlayerType player) {
    if (!albummid.empty())
        coverProvider.requestAsync(
            albummid, coverReadyCallback(CoverSource::QqApi,
                                         player_source::usesMetadataLyricPath(player)));
}

void PlaybackController::requestMusicBrainzCover(const SmtcSnapshot& snap) {
    // 椒盐音乐与 Spotify 同样缺少可靠的第三方专辑标识，按专辑名查询 MusicBrainz。
    if (!player_source::usesMetadataLyricPath(snap.player))
        return;
    const auto& artist = snap.albumArtist.empty() ? snap.artist : snap.albumArtist;
    coverProvider.requestMusicBrainzAsync(snap.album, artist,
                                         coverReadyCallback(CoverSource::MusicBrainz));
}

void PlaybackController::requestQqCoverInfoFallback(const SmtcSnapshot& snap) {
    const std::wstring key = state_.currentKey;
    const uint64_t generation = state_.requestGeneration_;
    const HWND window = messageWindow_;
    const int64_t durationMs = snap.timelineStale ? 0 : snap.durationMs;
    provider.requestQqSongInfoAsync(
        snap.title, snap.artist, durationMs, [window, key, generation](const SongInfo& info) {
            auto* payload = new QqCoverInfoPayload{key, generation, info.albummid};
            if (!PostMessageW(window, kMsgQqCoverInfoReady, 0, reinterpret_cast<LPARAM>(payload)))
                delete payload;
        });
}

void PlaybackController::requestNeteaseCoverFallback(const std::wstring& songId) {
    if (!songId.empty())
        coverProvider.requestNeteaseAsync(songId, coverReadyCallback(CoverSource::NeteaseApi));
}

void PlaybackController::releaseCurrentCover() {
    if (state_.lastCover_ && !state_.lastCover_->empty())
        runtime_log::writef(L"[resource][event] cover-released source=%s bytes=%zu",
                            coverSourceName(state_.lastCoverSource_), state_.lastCover_->size());
    else if (state_.lastSmtcThumbnail && !state_.lastSmtcThumbnail->empty())
        runtime_log::writef(L"[resource][event] cover-released source=smtc bytes=%zu",
                            state_.lastSmtcThumbnail->size());
    state_.lastCover_.reset();
    state_.lastCoverSource_ = CoverSource::None;
    state_.lastSmtcThumbnail.reset();
}

void PlaybackController::releaseCurrentResources() {
    releaseCurrentLyrics();
    releaseCurrentCover();
}

void PlaybackController::updateLyricCapabilities(const std::vector<LyricLine>& lines) {
    state_.currentHasTranslation_ = false;
    state_.currentHasRomanization_ = false;
    for (const auto& line : lines) {
        state_.currentHasTranslation_ = state_.currentHasTranslation_ || !line.translation.empty();
        state_.currentHasRomanization_ =
            state_.currentHasRomanization_ || !line.romanization.empty();
    }
}

void PlaybackController::startLyricRequest(const SmtcSnapshot& snap, bool forceOnline,
                                           bool forceLocal, bool persistOrder) {
    state_.lyricLoading_ = true;
    state_.currentLyricsFromLocal_ = false;
    state_.currentLyricsFromManual_ = false;
    state_.lyricRequestStale_ = snap.timelineStale;
    state_.lyricDiagnostics_.clear();
    state_.currentLyricLoadMs_ = 0;
    resetAiSecondary();
    ++state_.requestGeneration_;
    logState_(snap);
    // 前置识别的播放器先由 AI 识别歌名，结果返回后再带检索词发起请求。
    if (aiTrackMatchSource_ && aiTrackMatchAllowed(snap)) {
        const std::optional<AiTrackMatchOptions> options = aiTrackMatchSource_(snap, true);
        if (options && requestAiTrackMatch(*options, snap)) {
            state_.aiTrackMatch_.identifyFirst = true;
            state_.aiTrackMatch_.forceOnline = forceOnline;
            state_.aiTrackMatch_.forceLocal = forceLocal;
            state_.aiTrackMatch_.persistOrder = persistOrder;
            return;
        }
    }
    dispatchLyricRequest(snap, forceOnline, forceLocal, persistOrder, {});
}

void PlaybackController::dispatchLyricRequest(const SmtcSnapshot& snap, bool forceOnline,
                                              bool forceLocal, bool persistOrder,
                                              const LyricQueryHint& hint) {
    state_.lyricRequestStale_ = snap.timelineStale;
    const int64_t durationMs = snap.timelineStale ? 0 : snap.durationMs;
    auto postLyricResult = lyricResultPoster();
    using Order = LyricProvider::OrderPreference;
    const Order order = forceLocal    ? Order::PreferLocal
                        : forceOnline ? Order::PreferOnline
                                      : Order::Default;
    if (snap.player == SmtcPlayerType::NetEase) {
        provider.requestNeteaseAsync(snap.neteaseSongId, snap.title, snap.artist, snap.album,
                                     durationMs, postLyricResult, order, persistOrder,
                                     snap.sourceAppUserModelId, hint);
    } else if (snap.player == SmtcPlayerType::Soda) {
        provider.requestSodaAsync(snap.title, snap.artist, snap.album, durationMs, postLyricResult,
                                  order, persistOrder, snap.sourceAppUserModelId, hint);
    } else {
        using Source = LyricProvider::RequestSource;
        const Source source = snap.player == SmtcPlayerType::SaltPlayer ? Source::SaltPlayer
                              : snap.player == SmtcPlayerType::Spotify  ? Source::Spotify
                              : snap.player == SmtcPlayerType::KuGou    ? Source::KuGou
                              : snap.player == SmtcPlayerType::Generic  ? Source::Generic
                                                                        : Source::Default;
        provider.requestAsync(snap.title, snap.artist, durationMs, postLyricResult, source,
                              persistOrder, snap.album, order, snap.sourceAppUserModelId, hint);
    }
}

LyricProvider::ReadyCallback PlaybackController::lyricResultPoster() const {
    return [window = messageWindow_, requestKey = state_.currentKey,
            generation = state_.requestGeneration_](LyricResult result) {
        auto* payload = new LyricPayload{requestKey, generation, std::move(result)};
        if (!PostMessageW(window, kMsgLyricReady, 0, reinterpret_cast<LPARAM>(payload)))
            delete payload;
    };
}

void PlaybackController::cancelLyricDebounce() {
    if (state_.lyricDebounceArmed_ && timerWindow_)
        KillTimer(timerWindow_, kTimerLyricDebounce);
    state_.lyricDebounceArmed_ = false;
}

void PlaybackController::onLyricDebounce() {
    if (!state_.lyricDebounceArmed_)
        return;
    state_.lyricDebounceArmed_ = false;
    SmtcSnapshot snap = snapshot_();
    if (!snap.sessionAlive || snap.sessionGeneration != currentSessionGeneration_ ||
        snap.sourceAppUserModelId != currentSourceAppId_ ||
        (snap.player != SmtcPlayerType::QQMusic && snap.player != SmtcPlayerType::SaltPlayer))
        return;
    if (snap.title.empty()) {
        if (snap.player == SmtcPlayerType::SaltPlayer) {
            if (timerWindow_ && GetTickCount64() < state_.lyricDebounceDeadline_) {
                state_.lyricDebounceArmed_ =
                    SetTimer(timerWindow_, kTimerLyricDebounce, kSaltLyricDebounceMs, nullptr) != 0;
                if (state_.lyricDebounceArmed_)
                    return;
            }
            state_.lyricLoading_ = false;
            publish_(snap, {});
            logState_(snap);
        }
        return;
    }
    if (makeTrackKey(snap) != state_.currentKey)
        return;
    if (snap.player == SmtcPlayerType::QQMusic && snap.timelineStale &&
        GetTickCount64() < state_.lyricDebounceDeadline_) {
        // 时间线仍是旧歌残留：durationMs 不可信， lyric 请求的时长过滤会
        // 把正确候选全部淘汰（失败会先闪「暂无歌词」）。继续等新时间线。
        if (timerWindow_)
            state_.lyricDebounceArmed_ =
                SetTimer(timerWindow_, kTimerLyricDebounce, kLyricDebounceMs, nullptr) != 0;
        return;
    }
    startLyricRequest(snap);
}

void PlaybackController::onLyricReady(std::unique_ptr<LyricPayload> payload) {
    if (!payload || payload->key != state_.currentKey ||
        payload->requestGeneration != state_.requestGeneration_)
        return;
    SmtcSnapshot snap = snapshot_();
    if (!matchesCurrentTrack(snap))
        return;

    state_.lyricLoading_ = false;
    std::wstring coverAlbummid;
    state_.currentLyricLoadMs_ = payload->result.elapsedMs;
    state_.lyricDiagnostics_ = payload->result.diagnostics;
    if (payload->result.ok) {
        state_.currentLyrics_ = std::move(payload->result.lines);
        // 各来源的逐字时间轴在进入展示前统一修复缺失或过短的词，缓存与手动歌词文件保持原始数据。
        lyric_timing::repairWordTimings(state_.currentLyrics_);
        beginSecondaryForNewLyrics();
        state_.currentLyricsFromLocal_ = payload->result.fromLocal;
        state_.currentLyricsFromManual_ = payload->result.fromManual;
        state_.currentLyricOrigin_ = payload->result.info.lyricOrigin;
        state_.currentLyricInfo_ = payload->result.info;
        state_.currentLyricsFromCache_ = payload->result.fromCache;
        updateLyricCapabilities(state_.currentLyrics_);
        logLyricsCreated(state_.currentLyricsFromManual_  ? L"manual"
                         : state_.currentLyricsFromLocal_ ? L"local"
                                                          : L"online");
        runtime_log::writef(L"[lyric] loaded %zu lines: %s", state_.currentLyrics_.size(),
                            state_.currentKey.c_str());
        coverAlbummid = std::move(payload->result.info.albummid);
    } else {
        if (state_.lyricRequestStale_) {
            // 时间线不可信期间发出的请求：失败大概率是旧时长触发候选的 15 秒
            // 时长过滤，不能据此判定「暂无歌词」。保持「加载中」，等新时间线
            // 可信后由 onSmtcChanged 的重试分支用正确时长重发。
            state_.lyricLoading_ = true;
            publish_(snap, {.refreshSettings = true});
            logState_(snap);
            return;
        }
        // 常规匹配失败后由 AI 识别实际歌名再检索一次；等待期间保持「加载中」。
        if (aiTrackMatchSource_ && aiTrackMatchAllowed(snap)) {
            const std::optional<AiTrackMatchOptions> options = aiTrackMatchSource_(snap, false);
            if (options && requestAiTrackMatch(*options, snap)) {
                publish_(snap, {.refreshSettings = true});
                logState_(snap);
                return;
            }
        }
        releaseCurrentLyrics();
        state_.currentLyricLoadMs_ = payload->result.elapsedMs;
        state_.lyricDiagnostics_ = payload->result.diagnostics;
        runtime_log::writef(L"[lyric] not found: %s", state_.currentKey.c_str());
    }
    // SMTC 没有封面时，使用已匹配的专辑标识或单独查询曲目信息。
    if ((snap.player == SmtcPlayerType::QQMusic ||
         player_source::usesMetadataLyricPath(snap.player)) &&
        (!snap.thumbnail || snap.thumbnail->empty()) &&
        (!state_.lastSmtcThumbnail || state_.lastSmtcThumbnail->empty()) &&
        (!state_.lastCover_ || state_.lastCover_->empty())) {
        if (!coverAlbummid.empty())
            requestQqCoverFallback(coverAlbummid, snap.player);
        else
            requestQqCoverInfoFallback(snap);
    }
    publish_(snap, {.animateTransition = true, .lyricsChanged = true, .refreshSettings = true});
    logState_(snap);
}

bool PlaybackController::aiTrackMatchAllowed(const SmtcSnapshot& snap) const {
    return !state_.currentKey.empty() && !state_.lyricRequestStale_ && !snap.timelineStale &&
           !snap.title.empty() &&
           state_.aiTrackMatch_.requestGeneration != state_.requestGeneration_;
}

bool PlaybackController::canStartAiTrackMatch() const {
    if (state_.lyricLoading_ || !state_.currentLyrics_.empty() || state_.currentKey.empty())
        return false;
    const SmtcSnapshot snap = snapshot_();
    return matchesCurrentTrack(snap) && aiTrackMatchAllowed(snap);
}

bool PlaybackController::startAiTrackMatch() {
    if (!aiTrackMatchSource_ || !canStartAiTrackMatch())
        return false;
    const SmtcSnapshot snap = snapshot_();
    const std::optional<AiTrackMatchOptions> options = aiTrackMatchSource_(snap, false);
    if (!options || !requestAiTrackMatch(*options, snap))
        return false;
    publish_(snap, {.lyricsChanged = true, .refreshSettings = true});
    logState_(snap);
    return true;
}

bool PlaybackController::requestAiTrackMatch(const AiTrackMatchOptions& options,
                                             const SmtcSnapshot& snap) {
    if (options.service.apiKey.empty())
        return false;
    state_.aiTrackMatch_ = AiTrackMatchState{state_.requestGeneration_, true};
    state_.lyricLoading_ = true;

    AiTrackMatchRequest request;
    request.service = options.service;
    request.title = snap.title;
    request.artist = snap.artist;
    request.album = snap.album;
    request.albumArtist = snap.albumArtist;
    request.sourceApp = snap.sourceAppUserModelId;
    request.durationMs = snap.durationMs;
    request.cacheDir = options.cacheDir;
    auto postResult = [window = messageWindow_, key = state_.currentKey,
                       generation = state_.requestGeneration_](AiTrackMatchResult result) {
        auto* payload = new AiTrackMatchPayload{key, generation, std::move(result)};
        if (!PostMessageW(window, kMsgAiTrackMatchReady, 0, reinterpret_cast<LPARAM>(payload)))
            delete payload;
    };
    runtime_log::writef(L"[lyric][ai-match] request title=\"%ls\" artist=\"%ls\": %s",
                        snap.title.c_str(), snap.artist.c_str(), state_.currentKey.c_str());
    aiTrackMatchProvider_.cancelRequest(std::exchange(activeAiTrackMatchToken_, 0));
    activeAiTrackMatchToken_ =
        aiTrackMatchProvider_.requestAsync(std::move(request), std::move(postResult));
    return true;
}

void PlaybackController::onAiTrackMatchReady(std::unique_ptr<AiTrackMatchPayload> payload) {
    if (!payload || payload->key != state_.currentKey ||
        payload->requestGeneration != state_.requestGeneration_ ||
        state_.aiTrackMatch_.requestGeneration != payload->requestGeneration ||
        !state_.aiTrackMatch_.pending)
        return;
    state_.aiTrackMatch_.pending = false;
    const SmtcSnapshot snap = snapshot_();
    if (!matchesCurrentTrack(snap))
        return;
    if (state_.aiTrackMatch_.identifyFirst) {
        // 前置识别：识别成功时带检索词请求（检索词未命中会再按原始元数据查找），失败直接回退。
        LyricQueryHint hint;
        if (payload->result.found)
            hint = {payload->result.title, payload->result.artist};
        else
            runtime_log::writef(L"[lyric][ai-match] identify-first fallback: %s",
                                state_.currentKey.c_str());
        dispatchLyricRequest(snap, state_.aiTrackMatch_.forceOnline,
                             state_.aiTrackMatch_.forceLocal, state_.aiTrackMatch_.persistOrder,
                             hint);
        return;
    }
    if (!payload->result.found) {
        finishAiTrackMatchMiss();
        return;
    }
    // 重试沿用本次请求代次和曲目键，结果经 onLyricReady 统一接收；再次失败即显示无歌词。
    const int64_t durationMs = snap.timelineStale ? 0 : snap.durationMs;
    provider.requestOnlineQueryAsync(snap.player, snap.title, snap.artist, snap.album, durationMs,
                                     snap.neteaseSongId, payload->result.title,
                                     payload->result.artist, lyricResultPoster());
}

void PlaybackController::discardAiTrackMatch() {
    if (!state_.aiTrackMatch_.pending ||
        state_.aiTrackMatch_.requestGeneration != state_.requestGeneration_)
        return;
    state_.aiTrackMatch_.pending = false;
    aiTrackMatchProvider_.cancelRequest(std::exchange(activeAiTrackMatchToken_, 0));
    runtime_log::writef(L"[lyric][ai-match] discarded: %s", state_.currentKey.c_str());
    if (state_.aiTrackMatch_.identifyFirst) {
        const SmtcSnapshot snap = snapshot_();
        if (matchesCurrentTrack(snap))
            dispatchLyricRequest(snap, state_.aiTrackMatch_.forceOnline,
                                 state_.aiTrackMatch_.forceLocal,
                                 state_.aiTrackMatch_.persistOrder, {});
        return;
    }
    finishAiTrackMatchMiss();
}

void PlaybackController::finishAiTrackMatchMiss() {
    LyricResult result;
    result.elapsedMs = state_.currentLyricLoadMs_;
    result.diagnostics = state_.lyricDiagnostics_;
    onLyricReady(std::make_unique<LyricPayload>(
        LyricPayload{state_.currentKey, state_.requestGeneration_, std::move(result)}));
}

void PlaybackController::onQqCoverInfoReady(std::unique_ptr<QqCoverInfoPayload> payload) {
    if (!payload || payload->key != state_.currentKey ||
        payload->requestGeneration != state_.requestGeneration_)
        return;
    SmtcSnapshot snap = snapshot_();
    if (!matchesCurrentTrack(snap) ||
        (snap.thumbnail && !snap.thumbnail->empty()) ||
        (state_.lastSmtcThumbnail && !state_.lastSmtcThumbnail->empty()) ||
        (state_.lastCover_ && !state_.lastCover_->empty()))
        return;
    if (payload->albummid.empty()) {
        runtime_log::writef(L"[cover][QQ] no albummid from song-info: %s",
                            state_.currentKey.c_str());
        requestMusicBrainzCover(snap);
        return;
    }
    requestQqCoverFallback(payload->albummid, snap.player);
}

void PlaybackController::onCoverReady(std::unique_ptr<CoverPayload> payload) {
    if (!payload || payload->key != state_.currentKey ||
        payload->requestGeneration != state_.requestGeneration_)
        return; // 已切歌或重新加载，丢弃过期封面
    SmtcSnapshot snap = snapshot_();
    if (!matchesCurrentTrack(snap))
        return;
    if ((snap.thumbnail && !snap.thumbnail->empty()) ||
        (state_.lastSmtcThumbnail && !state_.lastSmtcThumbnail->empty()))
        return; // SMTC 已提供有效封面，优先使用
    if (!payload->cover || payload->cover->empty()) {
        if (payload->source == CoverSource::QqApi && !state_.lastCover_)
            requestMusicBrainzCover(snap);
        return;
    }
    if (payload->source == CoverSource::MusicBrainz && state_.lastCover_)
        return;
    state_.lastCover_ = payload->cover;
    state_.lastCoverSource_ = payload->source;
    logCoverCreated(payload->source, state_.lastCover_);
    publish_(snap, {.animateTransition = true});
    coverChanged_();
    logState_(snap);
}

void PlaybackController::reloadCurrentLyrics(bool forceOnline, bool forceLocal,
                                             bool persistOrder) {
    const SmtcSnapshot snap = snapshot_();
    if (!snap.sessionAlive || snap.sessionGeneration != currentSessionGeneration_ ||
        snap.sourceAppUserModelId != currentSourceAppId_ || state_.currentKey.empty() ||
        (snap.title.empty() && snap.neteaseSongId.empty()) || snap.timelineStale ||
        makeTrackKey(snap) != state_.currentKey ||
        (forceOnline && !state_.currentLyricsFromLocal_) ||
        (forceLocal && (state_.currentLyricsFromLocal_ || state_.currentLyricsFromManual_)))
        return;

    runtime_log::writef(L"[action][lyrics] reload force-online=%d force-local=%d persist-order=%d",
                        forceOnline ? 1 : 0, forceLocal ? 1 : 0, persistOrder ? 1 : 0);
    cancelLyricDebounce();
    releaseCurrentLyrics();
    state_.lyricLoading_ = true;
    startLyricRequest(snap, forceOnline, forceLocal, persistOrder);
    publish_(snap, {.lyricsChanged = true, .refreshSettings = true});
}

AiSecondaryTaskState& PlaybackController::aiSecondaryTaskMutable(AiSecondaryKind kind) {
    return kind == AiSecondaryKind::Translation ? state_.aiTranslation_ : state_.aiRomanization_;
}

const AiSecondaryTaskState& PlaybackController::aiSecondaryTask(AiSecondaryKind kind) const {
    return kind == AiSecondaryKind::Translation ? state_.aiTranslation_ : state_.aiRomanization_;
}

void PlaybackController::cancelAllAnalysisBatches() {
    for (const auto& batch : activeAnalysisBatches_)
        aiSongAnalysisProvider_.cancelRequest(batch.token);
    activeAnalysisBatches_.clear();
}

void PlaybackController::detachAnalysisSubtask(uint64_t easterEggsGen, uint64_t petChoreographyGen,
                                               uint64_t petRemarksGen) {
    for (size_t i = 0; i < activeAnalysisBatches_.size();) {
        auto& batch = activeAnalysisBatches_[i];
        if (easterEggsGen != 0 && batch.easterEggsGen == easterEggsGen)
            batch.easterEggsGen = 0;
        if (petChoreographyGen != 0 && batch.petChoreographyGen == petChoreographyGen)
            batch.petChoreographyGen = 0;
        if (petRemarksGen != 0 && batch.petRemarksGen == petRemarksGen)
            batch.petRemarksGen = 0;
        if (batch.easterEggsGen == 0 && batch.petChoreographyGen == 0 &&
            batch.petRemarksGen == 0) {
            aiSongAnalysisProvider_.cancelRequest(batch.token);
            activeAnalysisBatches_.erase(activeAnalysisBatches_.begin() + static_cast<ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
}

void PlaybackController::resetAiSecondary() {
    for (uint64_t& token : activeAiSecondaryToken_)
        aiProvider_.cancelRequest(std::exchange(token, 0));
    aiSyllableProvider_.cancelRequest(std::exchange(activeAiSyllablesToken_, 0));
    aiEasterEggProvider_.cancelRequest(std::exchange(activeAiEasterEggsToken_, 0));
    aiPetChoreographyProvider_.cancelRequest(std::exchange(activeAiPetChoreographyToken_, 0));
    aiPetRemarksProvider_.cancelRequest(std::exchange(activeAiPetRemarksToken_, 0));
    cancelAllAnalysisBatches();
    state_.aiTranslation_ = {};
    state_.aiRomanization_ = {};
    state_.aiSyllables_ = {};
    state_.aiEasterEggs_ = {};
    state_.aiPetChoreography_ = {};
    state_.petChoreography_ = {};
    state_.aiPetRemarks_ = {};
    state_.petRemarks_ = {};
    state_.shownTranslation_ = {};
    state_.shownRomanization_ = {};
    state_.translationChoice_.reset();
    state_.romanizationChoice_.reset();
}

void PlaybackController::beginSecondaryForNewLyrics() {
    resetAiSecondary();
    state_.sourceTranslations_.clear();
    state_.sourceRomanizations_.clear();
    state_.sourceTranslations_.reserve(state_.currentLyrics_.size());
    state_.sourceRomanizations_.reserve(state_.currentLyrics_.size());
    for (const auto& line : state_.currentLyrics_) {
        state_.sourceTranslations_.push_back(line.translation);
        state_.sourceRomanizations_.push_back(line.romanization);
    }
}

void PlaybackController::overlayAiSecondary(AiSecondaryKind kind,
                                            std::vector<std::wstring>& texts) {
    const bool translation = kind == AiSecondaryKind::Translation;
    for (size_t i = 0; i < state_.currentLyrics_.size(); ++i) {
        LyricLine& line = state_.currentLyrics_[i];
        std::wstring text = i < texts.size() ? std::move(texts[i]) : std::wstring();
        const bool fromAi = !text.empty();
        (translation ? line.translation : line.romanization) = std::move(text);
        (translation ? line.translationAi : line.romanizationAi) = fromAi;
    }
}

const SecondaryVersion& PlaybackController::shownSecondary(AiSecondaryKind kind) const {
    return kind == AiSecondaryKind::Translation ? state_.shownTranslation_
                                                : state_.shownRomanization_;
}

const std::optional<SecondaryVersion>&
PlaybackController::secondaryChoice(AiSecondaryKind kind) const {
    return kind == AiSecondaryKind::Translation ? state_.translationChoice_
                                                : state_.romanizationChoice_;
}

void PlaybackController::setSecondaryChoice(AiSecondaryKind kind,
                                            std::optional<SecondaryVersion> version) {
    (kind == AiSecondaryKind::Translation ? state_.translationChoice_
                                          : state_.romanizationChoice_) = version;
}

bool PlaybackController::aiSecondaryApplicable(AiSecondaryKind kind) const {
    return !state_.lyricLoading_ && !state_.currentKey.empty() &&
           !state_.currentLyrics_.empty() && ai_secondary::eligible(state_.currentLyrics_, kind);
}

bool PlaybackController::requestAiSecondary(AiSecondaryKind kind, const AiServiceConfig& service,
                                            const SecondaryVersion& version,
                                            const std::wstring& cacheDir, bool retryFailed) {
    if (!version.ai || !aiSecondaryApplicable(kind) || shownSecondary(kind) == version)
        return false;
    AiSecondaryTaskState& task = aiSecondaryTaskMutable(kind);
    if (task.version == version && (task.pending || (task.failed && !retryFailed)))
        return false;
    task.pending = true;
    task.failed = false;
    task.version = version;
    task.error.clear();
    task.generation = ++state_.aiGeneration_;

    AiSecondaryRequest request;
    request.service = service;
    request.kind = kind;
    request.style = version.style;
    request.title = state_.currentTitle;
    request.artist = state_.currentArtist;
    request.cacheDir = cacheDir;
    request.lines.reserve(state_.currentLyrics_.size());
    for (const auto& line : state_.currentLyrics_)
        request.lines.push_back(line.text);
    auto postResult = [window = messageWindow_, key = state_.currentKey,
                       requestGeneration = state_.requestGeneration_,
                       aiGeneration = task.generation,
                       hash = ai_secondary::contentHash(state_.currentLyrics_),
                       kind](AiSecondaryResult result) {
        auto* payload = new AiSecondaryPayload{key,  requestGeneration, aiGeneration,
                                               hash, kind,              std::move(result)};
        if (!PostMessageW(window, kMsgAiSecondaryReady, 0, reinterpret_cast<LPARAM>(payload)))
            delete payload;
    };
    runtime_log::writef(L"[lyric][ai] request kind=%ls style=%S retry=%d lines=%zu: %s",
                        kind == AiSecondaryKind::Translation ? L"translation" : L"romanization",
                        aiTranslationStyleCode(version.style), retryFailed ? 1 : 0,
                        request.lines.size(), state_.currentKey.c_str());
    const size_t slot = kind == AiSecondaryKind::Translation ? 0 : 1;
    aiProvider_.cancelRequest(std::exchange(activeAiSecondaryToken_[slot], 0));
    activeAiSecondaryToken_[slot] =
        aiProvider_.requestAsync(std::move(request), std::move(postResult));
    return true;
}

void PlaybackController::onAiSecondaryReady(std::unique_ptr<AiSecondaryPayload> payload) {
    if (!payload || payload->key != state_.currentKey ||
        payload->requestGeneration != state_.requestGeneration_)
        return;
    AiSecondaryTaskState& task = aiSecondaryTaskMutable(payload->kind);
    if (!task.pending || task.generation != payload->aiGeneration)
        return;
    task.pending = false;
    SmtcSnapshot snap = snapshot_();
    if (!matchesCurrentTrack(snap) ||
        payload->contentHash != ai_secondary::contentHash(state_.currentLyrics_))
        return;

    const bool translation = payload->kind == AiSecondaryKind::Translation;
    size_t filled = 0;
    if (payload->result.ok) {
        for (const auto& text : payload->result.lines)
            filled += text.empty() ? 0 : 1;
    }
    if (filled == 0) {
        task.failed = true;
        task.error = payload->result.ok ? L"AI 没有返回可用内容" : payload->result.error;
        publish_(snap, {.refreshSettings = true});
        return;
    }
    // 结果整首替换当前显示内容；接口内容保留在 sourceTranslations_ / sourceRomanizations_，
    // 改回接口版本时恢复。
    overlayAiSecondary(payload->kind, payload->result.lines);
    (translation ? state_.shownTranslation_ : state_.shownRomanization_) = task.version;
    updateLyricCapabilities(state_.currentLyrics_);
    runtime_log::writef(L"[lyric][ai] applied kind=%ls lines=%zu source=%ls: %s",
                        translation ? L"translation" : L"romanization", filled,
                        payload->result.fromCache ? L"cache" : L"service",
                        state_.currentKey.c_str());
    publish_(snap, {.lyricsChanged = true, .refreshSettings = true});
    logState_(snap);
}

void PlaybackController::cancelAiSecondary(AiSecondaryKind kind) {
    aiSecondaryTaskMutable(kind).pending = false;
    const size_t slot = kind == AiSecondaryKind::Translation ? 0 : 1;
    aiProvider_.cancelRequest(std::exchange(activeAiSecondaryToken_[slot], 0));
}

bool PlaybackController::showSourceSecondary(AiSecondaryKind kind) {
    const bool translation = kind == AiSecondaryKind::Translation;
    cancelAiSecondary(kind);
    SecondaryVersion& shown = translation ? state_.shownTranslation_ : state_.shownRomanization_;
    if (!shown.ai)
        return false;
    shown = {};
    const auto& sources = translation ? state_.sourceTranslations_ : state_.sourceRomanizations_;
    for (size_t i = 0; i < state_.currentLyrics_.size(); ++i) {
        LyricLine& line = state_.currentLyrics_[i];
        (translation ? line.translation : line.romanization) =
            i < sources.size() ? sources[i] : std::wstring();
        (translation ? line.translationAi : line.romanizationAi) = false;
    }
    updateLyricCapabilities(state_.currentLyrics_);
    runtime_log::writef(L"[lyric][ai] show-source kind=%ls: %s",
                        translation ? L"translation" : L"romanization",
                        state_.currentKey.c_str());
    const SmtcSnapshot snap = snapshot_();
    publish_(snap, {.lyricsChanged = true, .refreshSettings = true});
    logState_(snap);
    return true;
}

bool PlaybackController::aiSyllablesRequestable() const {
    return !state_.aiSyllables_.pending && !state_.aiSyllables_.attempted &&
           !state_.lyricLoading_ && !state_.currentKey.empty() && !state_.currentLyrics_.empty();
}

bool PlaybackController::requestAiSyllables(const AiServiceConfig& service,
                                            const std::wstring& cacheDir) {
    if (!aiSyllablesRequestable())
        return false;
    AiSyllableTaskState& task = state_.aiSyllables_;
    task.attempted = true;
    AiSyllableRequest request;
    request.service = service;
    request.cacheDir = cacheDir;
    request.lines.reserve(state_.currentLyrics_.size());
    size_t requested = 0;
    for (const auto& line : state_.currentLyrics_) {
        auto& tokens = request.lines.emplace_back();
        if (line.chars.empty() && lyric_timing::needsSyllableEstimate(line.text))
            tokens = lyric_timing::vocalTokens(line.text);
        requested += tokens.empty() ? 0 : 1;
    }
    if (requested == 0)
        return false;
    task.pending = true;
    task.generation = ++state_.aiGeneration_;
    auto postResult = [window = messageWindow_, key = state_.currentKey,
                       requestGeneration = state_.requestGeneration_,
                       aiGeneration = task.generation,
                       hash = ai_secondary::contentHash(state_.currentLyrics_)](
                          AiSyllableResult result) {
        auto* payload =
            new AiSyllablePayload{key, requestGeneration, aiGeneration, hash, std::move(result)};
        if (!PostMessageW(window, kMsgAiSyllablesReady, 0, reinterpret_cast<LPARAM>(payload)))
            delete payload;
    };
    runtime_log::writef(L"[lyric][ai-syllable] request lines=%zu: %s", requested,
                        state_.currentKey.c_str());
    aiSyllableProvider_.cancelRequest(std::exchange(activeAiSyllablesToken_, 0));
    activeAiSyllablesToken_ =
        aiSyllableProvider_.requestAsync(std::move(request), std::move(postResult));
    return true;
}

void PlaybackController::onAiSyllablesReady(std::unique_ptr<AiSyllablePayload> payload) {
    if (!payload || payload->key != state_.currentKey ||
        payload->requestGeneration != state_.requestGeneration_)
        return;
    AiSyllableTaskState& task = state_.aiSyllables_;
    if (!task.pending || task.generation != payload->aiGeneration)
        return;
    task.pending = false;
    SmtcSnapshot snap = snapshot_();
    if (!payload->result.ok || !matchesCurrentTrack(snap) ||
        payload->contentHash != ai_secondary::contentHash(state_.currentLyrics_))
        return;
    auto& counts = payload->result.counts;
    size_t applied = 0;
    for (size_t i = 0; i < state_.currentLyrics_.size() && i < counts.size(); ++i) {
        if (counts[i].empty())
            continue;
        state_.currentLyrics_[i].syllableCounts = std::move(counts[i]);
        ++applied;
    }
    if (applied == 0)
        return;
    runtime_log::writef(L"[lyric][ai-syllable] applied lines=%zu source=%ls: %s", applied,
                        payload->result.fromCache ? L"cache" : L"service",
                        state_.currentKey.c_str());
    publish_(snap, {.lyricsChanged = true});
}

void PlaybackController::clearAiSyllables() {
    aiSyllableProvider_.cancelRequest(std::exchange(activeAiSyllablesToken_, 0));
    state_.aiSyllables_ = {};
    bool changed = false;
    for (auto& line : state_.currentLyrics_) {
        changed = changed || !line.syllableCounts.empty();
        line.syllableCounts.clear();
    }
    if (changed)
        publish_(snapshot_(), {.lyricsChanged = true});
}

bool PlaybackController::aiEasterEggsRequestable() const {
    return !state_.aiEasterEggs_.pending && !state_.aiEasterEggs_.attempted &&
           !state_.lyricLoading_ && !state_.currentKey.empty() && !state_.currentLyrics_.empty();
}

bool PlaybackController::requestAiEasterEggs(const AiServiceConfig& service,
                                             const std::wstring& cacheDir) {
    if (!aiEasterEggsRequestable())
        return false;
    AiEasterEggTaskState& task = state_.aiEasterEggs_;
    task.attempted = true;
    AiEasterEggRequest request;
    request.service = service;
    request.title = state_.currentTitle;
    request.artist = state_.currentArtist;
    request.cacheDir = cacheDir;
    request.lines.reserve(state_.currentLyrics_.size());
    size_t requested = 0;
    for (const auto& line : state_.currentLyrics_) {
        request.lines.push_back(line.text);
        requested += line.text.empty() ? 0 : 1;
    }
    if (requested == 0)
        return false;
    task.pending = true;
    task.generation = ++state_.aiGeneration_;
    auto postResult = [window = messageWindow_, key = state_.currentKey,
                       requestGeneration = state_.requestGeneration_,
                       aiGeneration = task.generation,
                       hash = ai_secondary::contentHash(state_.currentLyrics_)](
                          AiEasterEggResult result) {
        auto* payload =
            new AiEasterEggPayload{key, requestGeneration, aiGeneration, hash, std::move(result)};
        if (!PostMessageW(window, kMsgAiEasterEggsReady, 0, reinterpret_cast<LPARAM>(payload)))
            delete payload;
    };
    runtime_log::writef(L"[lyric][ai-easter-eggs] request lines=%zu: %s", requested,
                        state_.currentKey.c_str());
    aiEasterEggProvider_.cancelRequest(std::exchange(activeAiEasterEggsToken_, 0));
    activeAiEasterEggsToken_ =
        aiEasterEggProvider_.requestAsync(std::move(request), std::move(postResult));
    return true;
}

void PlaybackController::onAiEasterEggsReady(std::unique_ptr<AiEasterEggPayload> payload) {
    if (!payload || payload->key != state_.currentKey ||
        payload->requestGeneration != state_.requestGeneration_)
        return;
    AiEasterEggTaskState& task = state_.aiEasterEggs_;
    if (!task.pending || task.generation != payload->aiGeneration)
        return;
    task.pending = false;
    SmtcSnapshot snap = snapshot_();
    if (!payload->result.ok || !matchesCurrentTrack(snap) ||
        payload->contentHash != ai_secondary::contentHash(state_.currentLyrics_))
        return;
    auto& cues = payload->result.cues;
    size_t applied = 0;
    for (size_t i = 0; i < state_.currentLyrics_.size() && i < cues.size(); ++i) {
        if (cues[i].empty())
            continue;
        applied += cues[i].size();
        state_.currentLyrics_[i].easterEggs = std::move(cues[i]);
    }
    if (applied == 0)
        return;
    runtime_log::writef(L"[lyric][ai-easter-eggs] applied eggs=%zu source=%ls: %s", applied,
                        payload->result.fromCache ? L"cache" : L"service",
                        state_.currentKey.c_str());
    publish_(snap, {.lyricsChanged = true});
}

void PlaybackController::clearAiEasterEggs() {
    aiEasterEggProvider_.cancelRequest(std::exchange(activeAiEasterEggsToken_, 0));
    detachAnalysisSubtask(state_.aiEasterEggs_.generation, 0, 0);
    state_.aiEasterEggs_ = {};
    bool changed = false;
    for (auto& line : state_.currentLyrics_) {
        changed = changed || !line.easterEggs.empty();
        line.easterEggs.clear();
    }
    if (changed)
        publish_(snapshot_(), {.lyricsChanged = true});
}

bool PlaybackController::aiPetChoreographyRequestable() const {
    return !state_.aiPetChoreography_.pending && !state_.aiPetChoreography_.attempted &&
           !state_.lyricLoading_ && !state_.currentKey.empty() &&
           (!state_.currentTitle.empty() || !state_.currentLyrics_.empty());
}

bool PlaybackController::requestAiPetChoreography(const AiServiceConfig& service,
                                                  const std::wstring& cacheDir) {
    if (!aiPetChoreographyRequestable())
        return false;
    AiPetChoreographyTaskState& task = state_.aiPetChoreography_;
    task.attempted = true;
    AiPetChoreographyRequest request;
    request.service = service;
    request.title = state_.currentTitle;
    request.artist = state_.currentArtist;
    request.durationMs = state_.currentDurationMs;
    request.cacheDir = cacheDir;
    request.instrumental = ai_pet_choreography::instrumentalLyrics(state_.currentLyrics_);
    if (request.instrumental) {
        // 无歌词时只能依据歌曲本身，没有歌名就无从判断。
        if (request.title.empty())
            return false;
        request.album = snapshot_().album;
    } else {
        request.lines.reserve(state_.currentLyrics_.size());
        for (const auto& line : state_.currentLyrics_)
            request.lines.push_back(line.text);
    }
    task.pending = true;
    task.generation = ++state_.aiGeneration_;
    auto postResult = [window = messageWindow_, key = state_.currentKey,
                       requestGeneration = state_.requestGeneration_,
                       aiGeneration = task.generation,
                       hash = ai_secondary::contentHash(state_.currentLyrics_)](
                          AiPetChoreographyResult result) {
        auto* payload = new AiPetChoreographyPayload{key, requestGeneration, aiGeneration, hash,
                                                     std::move(result)};
        if (!PostMessageW(window, kMsgAiPetChoreographyReady, 0,
                          reinterpret_cast<LPARAM>(payload)))
            delete payload;
    };
    runtime_log::writef(L"[lyric][ai-pet] request mode=%ls lines=%zu: %s",
                        request.instrumental ? L"instrumental" : L"lyrics", request.lines.size(),
                        state_.currentKey.c_str());
    aiPetChoreographyProvider_.cancelRequest(std::exchange(activeAiPetChoreographyToken_, 0));
    activeAiPetChoreographyToken_ =
        aiPetChoreographyProvider_.requestAsync(std::move(request), std::move(postResult));
    return true;
}

void PlaybackController::onAiPetChoreographyReady(
    std::unique_ptr<AiPetChoreographyPayload> payload) {
    if (!payload || payload->key != state_.currentKey ||
        payload->requestGeneration != state_.requestGeneration_)
        return;
    AiPetChoreographyTaskState& task = state_.aiPetChoreography_;
    if (!task.pending || task.generation != payload->aiGeneration)
        return;
    task.pending = false;
    activeAiPetChoreographyToken_ = 0;
    SmtcSnapshot snap = snapshot_();
    if (!payload->result.ok || !payload->result.choreography.valid || !matchesCurrentTrack(snap) ||
        payload->contentHash != ai_secondary::contentHash(state_.currentLyrics_))
        return;
    state_.petChoreography_ = std::move(payload->result.choreography);
    runtime_log::writef(L"[lyric][ai-pet] applied source=%ls: %s",
                        payload->result.fromCache ? L"cache" : L"service",
                        state_.currentKey.c_str());
    publish_(snap, {.lyricsChanged = true});
}

void PlaybackController::clearAiPetChoreography() {
    aiPetChoreographyProvider_.cancelRequest(std::exchange(activeAiPetChoreographyToken_, 0));
    detachAnalysisSubtask(0, state_.aiPetChoreography_.generation, 0);
    state_.aiPetChoreography_ = {};
    if (!state_.petChoreography_.valid)
        return;
    state_.petChoreography_ = {};
    publish_(snapshot_(), {.lyricsChanged = true});
}

bool PlaybackController::aiPetRemarksRequestable() const {
    return !state_.aiPetRemarks_.pending && !state_.aiPetRemarks_.attempted &&
           !state_.lyricLoading_ && !state_.currentKey.empty() &&
           (!state_.currentTitle.empty() || !state_.currentLyrics_.empty());
}

bool PlaybackController::requestAiPetRemarks(const AiServiceConfig& service,
                                             std::optional<PetRemarkTone> tone,
                                             const PetRemarkContext& context,
                                             const std::wstring& cacheDir) {
    if (!aiPetRemarksRequestable())
        return false;
    AiPetRemarksTaskState& task = state_.aiPetRemarks_;
    task.attempted = true;
    AiPetRemarksRequest request;
    request.service = service;
    request.title = state_.currentTitle;
    request.artist = state_.currentArtist;
    request.album = snapshot_().album;
    request.durationMs = state_.currentDurationMs;
    request.tone = tone;
    request.context = context;
    request.cacheDir = cacheDir;
    request.instrumental = ai_pet_choreography::instrumentalLyrics(state_.currentLyrics_);
    if (request.instrumental) {
        if (request.title.empty())
            return false;
    } else {
        request.lines.reserve(state_.currentLyrics_.size());
        for (const auto& line : state_.currentLyrics_)
            request.lines.push_back(line.text);
    }
    task.pending = true;
    task.generation = ++state_.aiGeneration_;
    auto postResult = [window = messageWindow_, key = state_.currentKey,
                       requestGeneration = state_.requestGeneration_,
                       aiGeneration = task.generation,
                       hash = ai_secondary::contentHash(state_.currentLyrics_)](
                          AiPetRemarksResult result) {
        auto* payload = new AiPetRemarksPayload{key, requestGeneration, aiGeneration, hash,
                                                std::move(result)};
        if (!PostMessageW(window, kMsgAiPetRemarksReady, 0, reinterpret_cast<LPARAM>(payload)))
            delete payload;
    };
    runtime_log::writef(L"[lyric][ai-pet-remarks] request mode=%ls tone=%d lines=%zu: %s",
                        request.instrumental ? L"instrumental" : L"lyrics",
                        tone ? static_cast<int>(*tone) : -1, request.lines.size(),
                        state_.currentKey.c_str());
    aiPetRemarksProvider_.cancelRequest(std::exchange(activeAiPetRemarksToken_, 0));
    activeAiPetRemarksToken_ =
        aiPetRemarksProvider_.requestAsync(std::move(request), std::move(postResult));
    return true;
}

void PlaybackController::onAiPetRemarksReady(std::unique_ptr<AiPetRemarksPayload> payload) {
    if (!payload || payload->key != state_.currentKey ||
        payload->requestGeneration != state_.requestGeneration_)
        return;
    AiPetRemarksTaskState& task = state_.aiPetRemarks_;
    if (!task.pending || task.generation != payload->aiGeneration)
        return;
    task.pending = false;
    activeAiPetRemarksToken_ = 0;
    SmtcSnapshot snap = snapshot_();
    if (!payload->result.ok || !payload->result.remarks.valid || !matchesCurrentTrack(snap) ||
        payload->contentHash != ai_secondary::contentHash(state_.currentLyrics_))
        return;
    state_.petRemarks_ = std::move(payload->result.remarks);
    runtime_log::writef(L"[lyric][ai-pet-remarks] applied remarks=%zu source=%ls: %s",
                        state_.petRemarks_.items.size(),
                        payload->result.fromCache ? L"cache" : L"service",
                        state_.currentKey.c_str());
    publish_(snap, {.lyricsChanged = true});
}

void PlaybackController::clearAiPetRemarks() {
    aiPetRemarksProvider_.cancelRequest(std::exchange(activeAiPetRemarksToken_, 0));
    detachAnalysisSubtask(0, 0, state_.aiPetRemarks_.generation);
    state_.aiPetRemarks_ = {};
    if (!state_.petRemarks_.valid)
        return;
    state_.petRemarks_ = {};
    publish_(snapshot_(), {.lyricsChanged = true});
}

bool PlaybackController::requestAiSongAnalysis(const AiSongAnalysisBatchOptions& options) {
    const bool instrumental = ai_pet_choreography::instrumentalLyrics(state_.currentLyrics_);
    bool wantEggs = options.wantEasterEggs && !instrumental && aiEasterEggsRequestable();
    bool wantChoreo = options.wantPetChoreography && aiPetChoreographyRequestable();
    bool wantRemarks = options.wantPetRemarks && aiPetRemarksRequestable();
    if (!wantEggs && !wantChoreo && !wantRemarks)
        return false;

    AiSongAnalysisRequest request;
    request.service = options.service;
    request.title = state_.currentTitle;
    request.artist = state_.currentArtist;
    request.album = snapshot_().album;
    request.durationMs = state_.currentDurationMs;
    request.instrumental = instrumental;

    size_t nonEmptyLines = 0;
    if (!instrumental) {
        request.lines.reserve(state_.currentLyrics_.size());
        for (const auto& line : state_.currentLyrics_) {
            request.lines.push_back(line.text);
            nonEmptyLines += line.text.empty() ? 0 : 1;
        }
    }

    if (wantEggs) {
        state_.aiEasterEggs_.attempted = true;
        if (nonEmptyLines == 0)
            wantEggs = false;
    }
    if (wantChoreo) {
        state_.aiPetChoreography_.attempted = true;
        if (instrumental && request.title.empty())
            wantChoreo = false;
    }
    if (wantRemarks) {
        state_.aiPetRemarks_.attempted = true;
        if (instrumental && request.title.empty())
            wantRemarks = false;
    }
    if (!wantEggs && !wantChoreo && !wantRemarks)
        return false;

    uint64_t eggsGen = 0;
    uint64_t choreoGen = 0;
    uint64_t remarksGen = 0;
    if (wantEggs) {
        request.wantEasterEggs = true;
        request.easterEggsCacheDir = options.easterEggsCacheDir;
        state_.aiEasterEggs_.pending = true;
        eggsGen = state_.aiEasterEggs_.generation = ++state_.aiGeneration_;
    }
    if (wantChoreo) {
        request.wantPetChoreography = true;
        request.petChoreographyCacheDir = options.petChoreographyCacheDir;
        state_.aiPetChoreography_.pending = true;
        choreoGen = state_.aiPetChoreography_.generation = ++state_.aiGeneration_;
    }
    if (wantRemarks) {
        request.wantPetRemarks = true;
        request.petRemarkTone = options.petRemarkTone;
        request.petRemarkContext = options.petRemarkContext;
        request.petRemarksCacheDir = options.petRemarksCacheDir;
        state_.aiPetRemarks_.pending = true;
        remarksGen = state_.aiPetRemarks_.generation = ++state_.aiGeneration_;
    }

    auto postResult = [window = messageWindow_, key = state_.currentKey,
                       requestGeneration = state_.requestGeneration_,
                       hash = ai_secondary::contentHash(state_.currentLyrics_), eggsGen, choreoGen,
                       remarksGen](AiSongAnalysisResult result) {
        auto* payload = new AiSongAnalysisPayload{key,       requestGeneration, hash,
                                                  eggsGen,   choreoGen,         remarksGen,
                                                  std::move(result)};
        if (!PostMessageW(window, kMsgAiSongAnalysisReady, 0, reinterpret_cast<LPARAM>(payload)))
            delete payload;
    };

    runtime_log::writef(L"[lyric][ai-analysis] submit model=\"%ls\" mode=%ls eggs=%d pet=%d "
                        L"remarks=%d lines=%zu: %s",
                        request.service.model.c_str(),
                        request.instrumental ? L"instrumental" : L"lyrics", wantEggs ? 1 : 0,
                        wantChoreo ? 1 : 0, wantRemarks ? 1 : 0, request.lines.size(),
                        state_.currentKey.c_str());
    const uint64_t token =
        aiSongAnalysisProvider_.requestAsync(std::move(request), std::move(postResult));
    if (token != 0)
        activeAnalysisBatches_.push_back({token, eggsGen, choreoGen, remarksGen});
    return token != 0;
}

void PlaybackController::onAiSongAnalysisReady(std::unique_ptr<AiSongAnalysisPayload> payload) {
    if (!payload || payload->key != state_.currentKey ||
        payload->requestGeneration != state_.requestGeneration_)
        return;
    SmtcSnapshot snap = snapshot_();
    const bool validTrack =
        matchesCurrentTrack(snap) &&
        payload->contentHash == ai_secondary::contentHash(state_.currentLyrics_);

    bool changed = false;
    uint64_t completedEggsGen = 0;
    uint64_t completedChoreoGen = 0;
    uint64_t completedRemarksGen = 0;

    if (payload->result.easterEggs && payload->easterEggsGen != 0) {
        AiEasterEggTaskState& task = state_.aiEasterEggs_;
        if (task.pending && task.generation == payload->easterEggsGen) {
            task.pending = false;
            completedEggsGen = payload->easterEggsGen;
            auto& res = *payload->result.easterEggs;
            if (validTrack && res.ok) {
                size_t applied = 0;
                for (size_t i = 0; i < state_.currentLyrics_.size() && i < res.cues.size(); ++i) {
                    if (res.cues[i].empty())
                        continue;
                    applied += res.cues[i].size();
                    state_.currentLyrics_[i].easterEggs = std::move(res.cues[i]);
                }
                if (applied > 0) {
                    runtime_log::writef(L"[lyric][ai-easter-eggs] applied eggs=%zu source=%ls: %s",
                                        applied, res.fromCache ? L"cache" : L"service",
                                        state_.currentKey.c_str());
                    changed = true;
                }
            }
        }
    }

    if (payload->result.petChoreography && payload->petChoreographyGen != 0) {
        AiPetChoreographyTaskState& task = state_.aiPetChoreography_;
        if (task.pending && task.generation == payload->petChoreographyGen) {
            task.pending = false;
            completedChoreoGen = payload->petChoreographyGen;
            auto& res = *payload->result.petChoreography;
            if (validTrack && res.ok && res.choreography.valid) {
                state_.petChoreography_ = std::move(res.choreography);
                runtime_log::writef(L"[lyric][ai-pet] applied source=%ls: %s",
                                    res.fromCache ? L"cache" : L"service",
                                    state_.currentKey.c_str());
                changed = true;
            }
        }
    }

    if (payload->result.petRemarks && payload->petRemarksGen != 0) {
        AiPetRemarksTaskState& task = state_.aiPetRemarks_;
        if (task.pending && task.generation == payload->petRemarksGen) {
            task.pending = false;
            completedRemarksGen = payload->petRemarksGen;
            auto& res = *payload->result.petRemarks;
            if (validTrack && res.ok && res.remarks.valid) {
                state_.petRemarks_ = std::move(res.remarks);
                runtime_log::writef(L"[lyric][ai-pet-remarks] applied remarks=%zu source=%ls: %s",
                                    state_.petRemarks_.items.size(),
                                    res.fromCache ? L"cache" : L"service",
                                    state_.currentKey.c_str());
                changed = true;
            }
        }
    }

    for (size_t i = 0; i < activeAnalysisBatches_.size();) {
        auto& batch = activeAnalysisBatches_[i];
        if (completedEggsGen != 0 && batch.easterEggsGen == completedEggsGen)
            batch.easterEggsGen = 0;
        if (completedChoreoGen != 0 && batch.petChoreographyGen == completedChoreoGen)
            batch.petChoreographyGen = 0;
        if (completedRemarksGen != 0 && batch.petRemarksGen == completedRemarksGen)
            batch.petRemarksGen = 0;
        if (batch.easterEggsGen == 0 && batch.petChoreographyGen == 0 &&
            batch.petRemarksGen == 0) {
            activeAnalysisBatches_.erase(activeAnalysisBatches_.begin() + static_cast<ptrdiff_t>(i));
        } else {
            ++i;
        }
    }

    if (changed)
        publish_(snap, {.lyricsChanged = true});
}

void PlaybackController::invalidateAiSecondaryLyricsCacheState() {
    for (uint64_t& token : activeAiSecondaryToken_)
        aiProvider_.cancelRequest(std::exchange(token, 0));
    ++state_.aiGeneration_;
    state_.aiTranslation_ = {};
    state_.aiRomanization_ = {};
}

void PlaybackController::invalidateAiSyllableTimingCacheState() {
    aiSyllableProvider_.cancelRequest(std::exchange(activeAiSyllablesToken_, 0));
    ++state_.aiGeneration_;
    state_.aiSyllables_ = {};
}

void PlaybackController::invalidateAiEasterEggsCacheState() {
    aiEasterEggProvider_.cancelRequest(std::exchange(activeAiEasterEggsToken_, 0));
    detachAnalysisSubtask(state_.aiEasterEggs_.generation, 0, 0);
    ++state_.aiGeneration_;
    state_.aiEasterEggs_ = {};
}

void PlaybackController::invalidateAiPetChoreographyCacheState() {
    aiPetChoreographyProvider_.cancelRequest(std::exchange(activeAiPetChoreographyToken_, 0));
    detachAnalysisSubtask(0, state_.aiPetChoreography_.generation, 0);
    ++state_.aiGeneration_;
    state_.aiPetChoreography_ = {};
}

void PlaybackController::invalidateAiPetRemarksCacheState() {
    aiPetRemarksProvider_.cancelRequest(std::exchange(activeAiPetRemarksToken_, 0));
    detachAnalysisSubtask(0, 0, state_.aiPetRemarks_.generation);
    ++state_.aiGeneration_;
    state_.aiPetRemarks_ = {};
}

void PlaybackController::invalidateAiSecondaryCacheState() {
    invalidateAiSecondaryLyricsCacheState();
    invalidateAiSyllableTimingCacheState();
    invalidateAiEasterEggsCacheState();
    invalidateAiPetChoreographyCacheState();
    invalidateAiPetRemarksCacheState();
}

void PlaybackController::invalidateAiTrackMatchCacheState() {
    discardAiTrackMatch();
    state_.aiTrackMatch_.requestGeneration = 0;
}

uint64_t PlaybackController::requestManualAiSecondary(
    AiSecondaryRequest request, AiSecondaryLyricProvider::ResultCallback cb) {
    return aiProvider_.requestAsync(std::move(request), std::move(cb), AiRequestPriority::High);
}

void PlaybackController::cancelManualAiSecondary(uint64_t token) {
    aiProvider_.cancelRequest(token);
}

uint64_t PlaybackController::requestManualAiTrackMatch(
    AiTrackMatchRequest request, AiTrackMatchProvider::ResultCallback cb) {
    return aiTrackMatchProvider_.requestAsync(std::move(request), std::move(cb));
}

void PlaybackController::cancelManualAiTrackMatch(uint64_t token) {
    aiTrackMatchProvider_.cancelRequest(token);
}

void PlaybackController::listAiModelsAsync(AiServiceConfig service,
                                           AiSecondaryLyricProvider::ModelListCallback cb) {
    aiProvider_.listModelsAsync(std::move(service), std::move(cb));
}

void PlaybackController::testAiConnectionAsync(AiServiceConfig service,
                                               AiSecondaryLyricProvider::ConnectionCallback cb) {
    aiProvider_.testConnectionAsync(std::move(service), std::move(cb));
}
