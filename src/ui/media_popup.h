#pragma once

#include "lyric_window.h"
#include "ui/ui_dispatcher.h"

#include <atomic>
#include <functional>
#include <memory>

#include <windows.h>

// 任务栏歌词悬浮时展开的媒体卡片。它是独立的非激活窗口，
// 在独立 UI 线程消费宿主按值提交的媒体快照，不直接访问播放器或歌词提供器。
class MediaPopup {
public:
    MediaPopup();
    ~MediaPopup();

    MediaPopup(const MediaPopup&) = delete;
    MediaPopup& operator=(const MediaPopup&) = delete;

    bool create(HINSTANCE inst, HWND anchor);
    void destroy();

    void setControlCallback(std::function<void(MediaControl, uint64_t, int64_t)> cb);
    void setSourceOpenCallback(std::function<void(const std::wstring&)> cb);
    void setIdleAppOpenCallback(std::function<void(const std::wstring&)> cb);
    void setIdleTaskOpenCallback(std::function<void(const IdleTaskInfo&)> cb);
    void setIdleTaskCompleteCallback(std::function<void(const IdleTaskInfo&)> cb);
    // 面板完成一次隐藏到可见的打开时触发；悬浮和点击打开共用此回调。
    void setPanelOpenedCallback(std::function<void()> cb);
    // 手动切换卡片时立即展开/立即收起（忽略触发方式与悬停延迟）。
    // anchorScreenPoint 为任务栏统一卡片触发瞬间的光标坐标，卡片以它为中心弹出。
    void showNow(POINT anchorScreenPoint);
    void hideAnimatedNow();
    // 应用音量：图标+数值常驻显示；点击图标展开/收起卡内滑块，拖动经回调上报
    void setAppVolume(const AppVolumeState& state);
    void setAppVolumeCallback(std::function<void(AppVolumeRequest)> cb);
    // 其他应用的音量：开启后点击音量图标改为打开卡内音量面板（当前播放器 + 其他应用）。
    void setAudioMixer(const AudioMixerState& state);
    void setOtherAppVolumeCallback(std::function<void(OtherAppVolumeRequest)> cb);
    void setEnabled(bool enabled);
    // 触发方式：true 悬浮停留片刻后展开（默认），false 由点击展开（onAnchorClick）
    void setTriggerOnHover(bool on);
    // 媒体卡片与无播放组合面板共用的背景模式和纯色背景颜色。
    void setBackgroundMode(MediaPopupBackground mode);
    void setBackgroundColor(COLORREF color, bool customized);
    // 媒体卡片与无播放组合面板共用的专辑色和文字对比度设置。
    void setFollowAlbumBackground(bool on);
    void setAutoTextContrast(bool on);
    // 低渲染模式下动态凝光保持静态渐变，不驱动流动定时器。
    void setAlbumGlowStatic(bool on);
    // 渲染/省电档位（RenderMode 整数值），限制亚克力抓屏等背景刷新最高帧率。
    void setRenderMode(int mode);
    void setSongTransitionEnabled(bool on);
    void setSongTransitionStyle(SongTransitionStyle style);
    // 歌词面板开关（设置「媒体卡片歌词面板」）；关闭时收起已打开的面板。
    void setLyricPanelEnabled(bool enabled);
    void refreshTheme();
    // 后端切换后重建设备链。
    void resetRenderDevice();
    // animateSongTransition 只由完整展示帧在确认切歌时传入；媒体字段异步补齐不触发转场。
    void setMedia(const OverlayMediaInfo& info, bool available,
                  bool animateSongTransition = false);
    void setIdleContent(const IdlePresentation& content, bool available);
    // 在调用方收集同一完整展示帧，结束后作为一个任务交给窗口线程绘制/提交。
    void beginPresentationUpdate();
    void endPresentationUpdate();
    // 展示类别与具体内容分开同步：scene 不为 Idle 时表示播放媒体；
    // 悬浮控件样式下，播放中的弹窗允许临时切到“每日一言 + 快捷启动与今日任务”
    // 组合面板，关闭后回到媒体卡片。
    // 内嵌控件展开时使用与无播放状态相同的组合页面。
    void setPresentationMode(DisplayScene scene, bool available, bool inlineControls);
    // lyricLine 为宿主按当前歌词算出的行号，供歌词面板高亮与跟随。
    void setProgress(int64_t positionMs, int lyricLine);
    // 歌词面板的歌词与无歌词时的提示；宿主在完整展示帧中歌词或状态文字变化时提交。
    void setLyrics(std::shared_ptr<const std::vector<MediaPopupLyricLine>> lines,
                   const std::wstring& placeholder);
    void setAnchor(HWND anchor);

    void onAnchorEnter();
    void onAnchorLeave();
    // 点击锚点（任务栏歌词区域任意位置）：立即展开，不走悬浮延迟
    void onAnchorClick();
    void hideImmediate();
    // 供宿主线程判断卡片是否仍在屏幕上（含退场动画），只读取窗口线程写入的原子标志。
    bool isVisible() const;

private:
    struct Impl;
    void enqueue(std::function<void()> action);
    void logEnqueueFailure();
    std::unique_ptr<UiThread> thread_;
    std::unique_ptr<Impl> impl_;
    unsigned updateDepth_ = 0;
    std::vector<std::function<void()>> updateActions_;
    std::atomic<int64_t> pendingProgressMs_{-1};
    std::atomic<int> pendingLyricLine_{-1};
    std::atomic<bool> progressDispatchQueued_{false};
    ULONGLONG lastEnqueueFailureLogMs_ = 0;
};
