#pragma once

#include "lyric_window.h"
#include "ui/popup_background_theme.h"
#include "ui/ui_dispatcher.h"

#include <functional>
#include <memory>

#include <windows.h>

// 切歌时在所选显示器短暂弹出的圆角歌曲卡片。
// 独立置顶窗口：圆角封面 + 两行标题与艺术家，磨砂半透明背景，
// 始终依据背后内容的明暗自动切换文字颜色；窗口固定鼠标穿透、不可交互。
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
    // true 显示在目标显示器中上方（与中下对称，出入场动画方向相反），false 中下方
    void setPlacementTop(bool top);
    void setFollowMouseMonitor(bool follow);
    void setCardTheme(const PopupCardTheme& theme);
    // 切歌触发：更新内容并从下方滑入，停留设定时长后自动收起
    void showSong(const OverlayMediaInfo& info);
    // 可见期间异步补齐媒体字段（封面等）；空标题视为无播放，立即收起
    void setMedia(const OverlayMediaInfo& info);
    void hideImmediate();
    void refreshTheme();
    // 后端切换后重建设备链。
    void resetRenderDevice();

private:
    struct Impl;
    void post(std::function<void()> action);

    std::unique_ptr<UiThread> thread_;
    std::unique_ptr<Impl> impl_;
};
