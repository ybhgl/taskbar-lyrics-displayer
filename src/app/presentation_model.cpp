#include "app/presentation_model.h"
#include "settings/app_settings.h"
#include "lyric/chinese_simplify.h"
#include "media/playback_controller.h"
#include "media/player_source.h"

namespace {
constexpr int64_t kLyricTransitionLeadMs = 100;

int64_t lyricSelectionPosition(const SmtcSnapshot& snap, const std::vector<LyricLine>& lines) {
    // 前奏文案显示到首句的真实起点；后续行继续使用既有提前量。
    if (player_source::showsTrackInfoBeforeLyrics(snap.player) &&
        !lines.empty() && snap.positionMs < lines.front().ms)
        return snap.positionMs;
    return snap.positionMs + kLyricTransitionLeadMs;
}

const wchar_t* notRunningStatus(const PlaybackState& playback) {
    if (playback.lastPlayer_ == SmtcPlayerType::Soda)
        return L"汽水音乐未运行";
    if (playback.lastPlayer_ == SmtcPlayerType::Spotify)
        return L"Spotify 未运行";
    if (playback.lastPlayer_ == SmtcPlayerType::SaltPlayer)
        return L"椒盐音乐未运行";
    if (playback.lastPlayer_ == SmtcPlayerType::KuGou)
        return L"酷狗音乐未运行";
    if (playback.lastPlayer_ == SmtcPlayerType::Generic)
        return L"播放器未运行";
    return playback.lastPlayer_ == SmtcPlayerType::NetEase ? L"网易云音乐未运行" : L"QQ 音乐未运行";
}

// 歌名、歌手或专辑含假名时视为日文歌曲，曲目信息保留原文。
// 传入 albumOut 时同时输出转换后的专辑名。
void simplifyTrackText(const std::wstring& album, std::wstring& title, std::wstring& artist,
                       std::wstring* albumOut = nullptr) {
    if (chinese_simplify::containsKana(title) || chinese_simplify::containsKana(artist) ||
        chinese_simplify::containsKana(album))
        return;
    title = chinese_simplify::convert(title);
    artist = chinese_simplify::convert(artist);
    if (albumOut)
        *albumOut = chinese_simplify::convert(album);
}

OverlayMediaInfo makeMediaInfo(const SmtcSnapshot& snap, const PlaybackState& playback,
                               const PresentationFrame& previous, bool simplifyText) {
    OverlayMediaInfo mi;
    const bool retainPrevious = snap.sessionAlive && snap.title.empty() && snap.artist.empty() &&
                                previous.frameRevision != 0 &&
                                previous.media.sessionGeneration == snap.sessionGeneration &&
                                previous.media.sourceAppUserModelId == snap.sourceAppUserModelId &&
                                previous.trackKey == playback.currentKey;
    if (retainPrevious) {
        // SMTC 的过渡事件可能暂时没有完整文案，保留当前曲目的媒体字段，
        // 避免用一份不完整快照拼出“旧歌词 + 空标题”的中间画面。
        mi = previous.media;
    } else {
        mi.title = snap.title.empty() ? playback.currentTitle : snap.title;
        mi.artist = snap.artist.empty() ? playback.currentArtist : snap.artist;
        mi.album = snap.album;
        if (simplifyText)
            simplifyTrackText(snap.album, mi.title, mi.artist, &mi.album);
        mi.sourceAppUserModelId = snap.sourceAppUserModelId;
    }
    mi.sessionGeneration = snap.sessionGeneration;
    if (snap.thumbnail && !snap.thumbnail->empty())
        mi.thumbnail = snap.thumbnail;
    else if (playback.lastSmtcThumbnail && !playback.lastSmtcThumbnail->empty())
        mi.thumbnail = playback.lastSmtcThumbnail;
    else
        mi.thumbnail = playback.lastCover_;
    mi.hasDominantColor = playback.hasAlbumColor_;
    mi.dominantColor = playback.albumColor_;
    mi.albumPalette = playback.albumPalette_;
    // QQ 切歌时旧时间线会暂时残留，不能把上一首的总时长带进媒体卡片。
    mi.durationMs = !snap.timelineStale && snap.durationMs > 0 ? snap.durationMs : 0;
    mi.canPrev = snap.canPrev;
    mi.canPlayPause = snap.canPlayPause;
    mi.canSeek = snap.canSeek && !snap.timelineStale;
    mi.canNext = snap.canNext;
    mi.canRepeat = snap.canRepeat;
    mi.canSwitchSource = snap.canSwitchSource;
    mi.repeatMode = snap.playMode();
    mi.playing = snap.status == PlaybackStatus::Playing;
    return mi;
}

DisplayScene displaySceneFor(const SmtcSnapshot& snap, const AppSettings& settings,
                             const PlaybackState& playback, bool idleVisible) {
    if (!snap.sessionAlive)
        return idleVisible ? DisplayScene::Idle : DisplayScene::NoPlayback;
    if (playback.lyricLoading_)
        return DisplayScene::Searching;
    if (!playback.currentLyrics_.empty())
        return DisplayScene::Lyrics;
    return settings.spectrumOn_ ? DisplayScene::Spectrum : DisplayScene::Message;
}

void applyIdleViewState(PresentationFrame& frame, const SmtcSnapshot& snap,
                        const PlaybackState& playback, const IdleFrameInput& idle) {
    const bool alwaysIdleBar = idle.resourcesVisible || idle.keepIdleVisible;
    const bool idleVisible = idle.presentation.hasContent() || alwaysIdleBar ||
                             idle.summaryActive || (idle.summaryPending && idle.tasksEnabled);
    frame.scene = idleVisible ? DisplayScene::Idle : DisplayScene::NoPlayback;
    frame.visible = idleVisible;
    const bool showStartupTaskSummary =
        idle.summaryActive && !snap.sessionAlive && frame.scene == DisplayScene::Idle;
    const bool showStartupTaskLoading = idle.summaryPending && idle.tasksEnabled &&
                                        !snap.sessionAlive && frame.scene == DisplayScene::Idle;
    frame.statusTextOneShot = showStartupTaskSummary;
    frame.statusTextIsTrackInfo = false;
    frame.idleMusicNote = false;
    if (showStartupTaskSummary) {
        frame.statusText = idle.summaryText;
        frame.statusTextOneShot = true;
    } else if (showStartupTaskLoading) {
        frame.statusText = L"正在同步今日任务…";
    } else if (frame.scene == DisplayScene::Idle) {
        if (idle.presentation.showText) {
            frame.statusText = frame.idle.sentence;
        } else if (!alwaysIdleBar && idle.presentation.hasQuickPanel()) {
            // 快捷启动与今日任务共用音符入口，不再显示“快捷启动”“今日任务”占位文字。
            frame.idleMusicNote = true;
            frame.statusText.clear();
        } else {
            frame.statusText.clear();
        }
    } else {
        frame.statusText = notRunningStatus(playback);
    }
}

void fillPresentationFrame(PresentationFrame& frame, const SmtcSnapshot& snap,
                           bool animateTransition, bool copyLyrics, bool durationOnlyUpdate,
                           const AppSettings& settings, const PlaybackState& playback,
                           const IdleFrameInput& idle) {
    frame.requestGeneration = playback.requestGeneration_;
    frame.trackKey = playback.currentKey;
    const bool alwaysIdleBar = idle.resourcesVisible || idle.keepIdleVisible;
    const bool idleVisible = idle.presentation.hasContent() || alwaysIdleBar ||
                             idle.summaryActive || (idle.summaryPending && idle.tasksEnabled);
    frame.scene = displaySceneFor(snap, settings, playback, idleVisible);
    frame.media = makeMediaInfo(snap, playback, frame, settings.convertTraditionalChinese_);
    frame.idle = idle.presentation;
    if (copyLyrics) {
        frame.lyrics = playback.currentLyrics_;
        if (settings.convertTraditionalChinese_)
            chinese_simplify::convertLines(frame.lyrics);
        frame.petChoreography = playback.petChoreography_;
        frame.petRemarks = playback.petRemarks_;
    }
    frame.actualPositionMs = snap.positionMs;
    frame.lineSelectionPositionMs = lyricSelectionPosition(snap, frame.lyrics);
    frame.currentLine = LyricProvider::findLine(frame.lyrics, frame.lineSelectionPositionMs);
    frame.positionSampledAtMs = snap.sampledAtMs;
    frame.visible = snap.sessionAlive || idleVisible;
    frame.animateTransition = animateTransition;
    frame.durationOnlyUpdate = durationOnlyUpdate;
    if (!snap.sessionAlive) {
        applyIdleViewState(frame, snap, playback, idle);
        return;
    }
    frame.statusTextOneShot = false;
    frame.statusTextIsTrackInfo = false;
    frame.idleMusicNote = false;
    if (playback.lyricLoading_ && !player_source::usesMetadataLyricPath(snap.player) &&
        snap.player != SmtcPlayerType::QQMusic && snap.player != SmtcPlayerType::NetEase)
        frame.statusText = L"歌词加载中…";
    else if (player_source::usesMetadataLyricPath(snap.player) ||
             (player_source::showsTrackInfoBeforeLyrics(snap.player) &&
              (playback.lyricLoading_ || !playback.currentLyrics_.empty()))) {
        std::wstring title = snap.title.empty() ? playback.currentTitle : snap.title;
        std::wstring artist = snap.artist.empty() ? playback.currentArtist : snap.artist;
        if (settings.convertTraditionalChinese_)
            simplifyTrackText(snap.album, title, artist);
        frame.statusText = std::move(title);
        if (!artist.empty())
            frame.statusText += L" - " + artist;
        frame.statusTextIsTrackInfo = !frame.statusText.empty();
        if (frame.statusText.empty())
            frame.statusText = L"等待播放…";
    } else if (playback.currentLyrics_.empty()) {
        frame.statusText = playback.currentKey.empty() ? L"等待播放…" : L"暂无歌词";
    } else
        frame.statusText.clear();
}
} // namespace

PresentationFrame PresentationModel::frameForView(const SmtcSnapshot& snap,
                                                  const PlaybackState& playback,
                                                  const IdleFrameInput& idle) const {
    if (snap.sessionAlive)
        return frame_;
    PresentationFrame adjusted = frame_;
    applyIdleViewState(adjusted, snap, playback, idle);
    return adjusted;
}

const PresentationFrame& PresentationModel::update(const SmtcSnapshot& snap,
                                                   const AppSettings& settings,
                                                   const PlaybackState& playback,
                                                   const IdleFrameInput& idle,
                                                   PresentationUpdate update) {
    fillPresentationFrame(frame_, snap, update.animateTransition,
                          revision_ == 0 || update.lyricsChanged, update.durationOnlyUpdate,
                          settings, playback, idle);
    frame_.frameRevision = ++revision_;
    return frame_;
}

PlaybackPatch PresentationModel::updatePlayback(const SmtcSnapshot& snap) {
    frame_.actualPositionMs = snap.positionMs;
    frame_.lineSelectionPositionMs = lyricSelectionPosition(snap, frame_.lyrics);
    frame_.currentLine = LyricProvider::findLine(frame_.lyrics, frame_.lineSelectionPositionMs);
    frame_.positionSampledAtMs = snap.sampledAtMs;
    frame_.media.playing = snap.status == PlaybackStatus::Playing;
    PlaybackPatch playback;
    playback.frameRevision = frame_.frameRevision;
    playback.requestGeneration = frame_.requestGeneration;
    playback.actualPositionMs = frame_.actualPositionMs;
    playback.lineSelectionPositionMs = frame_.lineSelectionPositionMs;
    playback.currentLine = frame_.currentLine;
    playback.playing = frame_.media.playing;
    playback.positionSampledAtMs = frame_.positionSampledAtMs;
    return playback;
}

const PresentationFrame& PresentationModel::updateAlbumColor(COLORREF color,
                                                             const AlbumPalette& palette) {
    frame_.media.hasDominantColor = true;
    frame_.media.dominantColor = color;
    frame_.media.albumPalette = palette;
    frame_.frameRevision = ++revision_;
    frame_.animateTransition = false;
    return frame_;
}
