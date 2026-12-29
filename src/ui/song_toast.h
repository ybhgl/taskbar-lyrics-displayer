#pragma once

#include "lyric_window.h"
#include "ui/popup_background_theme.h"
#include "ui/ui_dispatcher.h"

#include <functional>
#include <memory>

#include <windows.h>

// 切歌时在所选显示器短暂弹出的圆角歌曲卡片。
// 独立置顶窗口：圆角封面 + 两行标题与艺术家 + 底边倒计时进度条 + 专辑主色微光描边，
// 磨砂半透明背景并依据背后内容明暗自动切换文字颜色；默认鼠标穿透，开启交互模式后
// 悬停暂停倒计时并在右侧显示上一首、播放/暂停与下一首按钮。
// 窗口、设备链与绘制资源由专用 UI 线程拥有：创建与销毁同步等待，其余操作按值异步投递，
// 切歌时主线程不再等待设备创建、背景采样与画面提交。
class SongToast {
public:
    SongToast();
    ~SongToast();

    SongToast(const SongToast&) = delete;
    SongToast& operator=(const SongToast&) = delete;

    bool create(HINSTANCE inst);
    void destroy();

    void setEnabled(bool enabled);
    // 自动收起前的停留秒数（1~10）
    void setDurationSec(int seconds);
    // 目标显示器停靠位置：中上、中下与四个角落
    void setPosition(SongToastPosition position);
    void setFollowMouseMonitor(bool follow);
    void setCardTheme(const PopupCardTheme& theme);
    // true 允许悬停暂停倒计时并点击播放控制按钮，false 保持鼠标穿透
    void setInteractive(bool interactive);
    // 播放控制回调：自动切回构造 SongToast 的主线程执行
    void setControlCallback(std::function<void(MediaControl, uint64_t)> cb);
    // 切歌触发：更新内容并从下方滑入，停留设定时长后自动收起
    void showSong(const OverlayMediaInfo& info);
    // 可见期间异步补齐媒体字段（封面、主色、播放状态等）；空标题视为无播放，立即收起
    void setMedia(const OverlayMediaInfo& info);
    void hideImmediate();
    void refreshTheme();
    // 后端切换后重建设备链。
    void resetRenderDevice();

private:
    struct Impl;
    void post(std::function<void()> action);

    std::unique_ptr<UiDispatcher> callbacks_;
    std::unique_ptr<UiThread> thread_;
    std::unique_ptr<Impl> impl_;
};
