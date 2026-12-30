#pragma once

#include "ui/popup_background_theme.h"
#include "ui/ui_dispatcher.h"

#include <functional>
#include <memory>
#include <string>

#include <windows.h>

// 低电量提醒弹窗的展示信息。
struct BatteryAlertToastInfo {
    std::wstring subtitle;   // 类型 · 品牌 型号（电脑电池为设备名）
    std::wstring deviceType; // 设备分类：mouse/keyboard/headset/controller/audio 等
    bool system = false;     // 电脑电池
    int percent = 0;         // 当前电量百分比
};

// 低电量提醒浮窗：样式与切歌弹窗一致（独立置顶、鼠标穿透、圆角卡片、无描边、背景采样自动黑白字），
// 左侧显示按电量分档的圆环进度与设备类型图标，多条提醒依次展示。
// 窗口、设备链与绘制资源由专用 UI 线程拥有：创建与销毁同步等待，其余操作按值异步投递。
class BatteryAlertToast {
public:
    BatteryAlertToast();
    ~BatteryAlertToast();

    BatteryAlertToast(const BatteryAlertToast&) = delete;
    BatteryAlertToast& operator=(const BatteryAlertToast&) = delete;

    bool create(HINSTANCE inst);
    void destroy();

    void setEnabled(bool enabled);
    // 自动收起前的停留秒数（1~10）
    void setDurationSec(int seconds);
    // 目标显示器停靠位置：左上、中上、右上、左下、中下、右下
    void setPosition(ToastPosition position);
    void setFollowMouseMonitor(bool follow);
    void setCardTheme(const PopupCardTheme& theme);
    // 展出一条低电量提醒；已有提醒正在展示时按顺序排队。
    void showAlert(const BatteryAlertToastInfo& info);
    void hideImmediate();
    void refreshTheme();

private:
    struct Impl;
    void post(std::function<void()> action);

    std::unique_ptr<UiThread> thread_;
    std::unique_ptr<Impl> impl_;
};
