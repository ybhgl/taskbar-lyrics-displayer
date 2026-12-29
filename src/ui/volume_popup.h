#pragma once

#include "media/app_volume_types.h"

#include <functional>
#include <memory>

#include <windows.h>

// 任务栏内嵌控件音量按钮悬停时弹出的小型音量滑块浮窗。首行为当前播放器；
// 开启「音量控制显示其他应用」且存在其他应用时，在下方列出其他应用的滑块，并按行数调整高度。
// 独立的非激活置顶弹出窗，只消费宿主推送的音量状态并通过回调上报拖动结果。
class VolumePopup {
public:
    VolumePopup();
    ~VolumePopup();

    VolumePopup(const VolumePopup&) = delete;
    VolumePopup& operator=(const VolumePopup&) = delete;

    bool create(HINSTANCE inst);
    void destroy();

    void setVolume(const AppVolumeState& state);
    // 拖动/滚轮调整音量（percent 0-100）
    void setCallback(std::function<void(AppVolumeRequest)> cb);
    void setMixer(const AudioMixerState& state);
    // 其他应用的拖动、滚轮与静音切换
    void setOtherCallback(std::function<void(OtherAppVolumeRequest)> cb);

    // 横向任务栏显示在锚点上方/下方；侧边任务栏贴着任务栏左右显示，并按锚点垂直居中
    void showNear(const RECT& anchorRect, bool verticalTaskbar, bool popupOnRight);
    void hide();
    bool isVisible() const;
    // 浮窗可见且光标位于浮窗上，或浮窗正持有鼠标捕获（拖动滑块中）。
    bool holdsPointer(POINT screenPoint) const;

    // 锚点（音量按钮）悬停状态，配合浮窗自身悬停决定延迟隐藏
    void onAnchorEnter();
    void onAnchorLeave();
    void resetRenderDevice();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
