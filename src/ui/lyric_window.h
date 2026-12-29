#pragma once

#include "model/display_types.h"
#include "media/app_volume_types.h"
#include "ui/font_style.h"
#include "idle/idle_types.h"
#include "lyric/lyric_types.h"
#include "lyric/pet_choreography_types.h"
#include "lyric/pet_remark_types.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <windows.h>

// 底部控制条操作
enum class MediaControl { Prev = 0, PlayPause = 1, Next = 2, Repeat = 3,
                          NextSource = 5, PreviousSource = 6, Seek };

// 悬浮媒体卡片的背景材质

// 底部控制条显示的媒体信息
struct OverlayMediaInfo {
    uint64_t sessionGeneration = 0;
    std::wstring title;
    std::wstring artist; // 只含歌手；专辑单独保存，由各展示方按需要拼接
    std::wstring album;
    std::wstring sourceAppUserModelId; // SMTC 当前来源应用标识，用于平台图标和打开入口
    std::shared_ptr<const std::vector<uint8_t>> thumbnail; // 专辑封面图片字节
    bool hasDominantColor = false;                         // 当前封面是否已提取到专辑主色
    COLORREF dominantColor = RGB(49, 194, 124);            // 媒体卡片动态背景使用的专辑主色
    AlbumPalette albumPalette{};                           // 动态凝光调色板，与主色同时有效
    int64_t durationMs = 0;                                // 当前歌曲总时长；未知时为 0
    bool canPrev = false;
    bool canPlayPause = false;
    bool canNext = false;
    bool canSeek = false;
    bool canRepeat = false;
    bool canSwitchSource = false;
    int repeatMode = 0;   // 播放模式：0 顺序播放、1 列表循环、2 单曲循环、3 随机播放
    bool playing = false;
};

// 媒体卡片与切歌弹窗的副标题：歌手 · 专辑。
inline std::wstring mediaArtistAlbumText(const OverlayMediaInfo& info) {
    if (info.album.empty())
        return info.artist;
    return info.artist + L" · " + info.album;
}

// 媒体卡片歌词面板只消费行起始时间与原文，不复制逐字时间轴、翻译等字段。
struct MediaPopupLyricLine {
    int64_t ms = 0;
    std::wstring text;
    bool operator==(const MediaPopupLyricLine&) const = default;
};

// 频谱属于高频展示数据，不进入完整展示帧；TaskbarHost 与 AudioSpectrum 共用 12 段。
constexpr int kPresentationSpectrumBands = 12;

// 高频播放补丁只携带逐字高亮和行过渡所需的字段。
// frameRevision 用于阻止旧完整帧之后产生的补丁回写当前宿主。
struct PlaybackPatch {
    uint64_t frameRevision = 0;
    uint64_t requestGeneration = 0;
    int64_t actualPositionMs = 0;
    int64_t lineSelectionPositionMs = 0;
    int currentLine = -1;
    bool playing = false;
    // 主线程采样播放位置时的单调时钟（taskbar_detail::monotonicNowMs）；宿主按它推进进度，
    // 补丁在宿主线程排队的时间不能让进度回退。
    uint64_t positionSampledAtMs = 0;
};

// 高频频谱补丁不复制歌词、媒体信息或状态文字。
struct SpectrumPatch {
    uint64_t frameRevision = 0;
    uint64_t requestGeneration = 0;
    std::array<float, kPresentationSpectrumBands> bands{};
};

// 一次低频展示提交所需的完整状态。它只描述 UI 状态，不持有播放器、网络或 provider 对象。
struct PresentationFrame {
    uint64_t frameRevision = 0;
    uint64_t requestGeneration = 0;
    std::wstring trackKey;

    DisplayScene scene = DisplayScene::NoPlayback;
    OverlayMediaInfo media;
    IdlePresentation idle;
    std::vector<LyricLine> lyrics;
    // AI 宠物编排；valid 为 false 时宠物保持原有随机行为。与歌词同属内容事务，随 lyrics 一同复制。
    PetChoreography petChoreography;
    // AI 宠物评论候选；valid 为 false 时宠物不说话。复制时机与 petChoreography 相同。
    PetRemarks petRemarks;
    std::wstring statusText;
    bool statusTextIsTrackInfo = false;
    // 空闲时以音符图标代替快捷启动和今日任务的占位文字；为 true 时 statusText 为空。
    bool idleMusicNote = false;

    // 真实播放位置用于逐字高亮；行选择位置单独包含提前量。
    int64_t actualPositionMs = 0;
    int64_t lineSelectionPositionMs = 0;
    int currentLine = -1;
    // 与 PlaybackPatch::positionSampledAtMs 含义相同。
    uint64_t positionSampledAtMs = 0;

    bool visible = false;
    bool animateTransition = true;
    // 临时状态文字的超长文案滚动三轮；完成后由宿主通知上游切回普通空闲文案。
    bool statusTextOneShot = false;
    // QQ 时长从未知补齐为有效值时，trackKey 会变化，但这不是换歌；
    // 宿主据此跳过整卡切换动画，即使封面或专辑字段也在同一帧更新。
    bool durationOnlyUpdate = false;
};

// 窗口宿主抽象：TaskbarHost（任务栏内嵌歌词）实现此接口
class ILyricHost {
public:
    virtual ~ILyricHost() = default;
    virtual bool create(HINSTANCE inst) = 0;
    virtual HWND hwnd() const = 0;

    virtual void setTickCallback(std::function<void()> cb) = 0;
    virtual void applyPresentationFrame(const PresentationFrame& frame) = 0;
    virtual void applyPlaybackPatch(const PlaybackPatch& patch) = 0;
    virtual void applySpectrumPatch(const SpectrumPatch& patch) = 0;
    virtual void setControlCallback(std::function<void(MediaControl, uint64_t, int64_t)> cb) = 0;

    // 应用音量：state 由宿主缓存展示；用户请求携带版本，回写沿用该版本。
    virtual void setAppVolume(const AppVolumeState& state) = 0;
    virtual void setAppVolumeCallback(std::function<void(AppVolumeRequest)> cb) = 0;
    // 其他应用的音量（设置「音量控制显示其他应用」）；请求按应用分组键携带各自版本。
    virtual void setAudioMixer(const AudioMixerState& state) = 0;
    virtual void setOtherAppVolumeCallback(std::function<void(OtherAppVolumeRequest)> cb) = 0;

    virtual std::vector<LyricLine> lyrics() const = 0;

    virtual bool isTaskbar() const = 0;
    virtual int currentLine() const = 0;
    virtual std::wstring statusText() const = 0;

    virtual void changeFont(float delta) = 0;
    virtual void setFont(const std::wstring& family, float size, LyricFontStyle style,
                         int weight) = 0;
    // 歌词颜色：已播放色 + 逐字未播放色（含不透明度，单位 %）。LRC 单行歌词只用已播放色

    virtual void show() = 0;
    virtual void hide() = 0;
    // 翻译与罗马音互斥；两者均 false 时只显示原文。
};
