#pragma once

#include <windows.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

// 低电量提醒的「提醒设备与阈值」配置窗口显示的一行设备。
struct BatteryAlertDialogDevice {
    std::wstring deviceId;
    std::wstring title;  // 类型 · 品牌 型号（电脑电池为设备名）
    std::wstring status; // 当前电量/充电状态，可为空
    bool enabled = true;
    int thresholdPercent = 20;
};

// 低电量提醒设备与阈值配置对话框。
// 只负责列表展示与交互，自身不保存配置：勾选或拖动阈值结束时通过回调委托应用层保存。
class BatteryAlertDialog {
public:
    // (设备 ID, 是否启用, 阈值百分比 1~100)
    using ChangeCallback = std::function<void(const std::wstring&, bool, int)>;

    BatteryAlertDialog();
    ~BatteryAlertDialog();

    BatteryAlertDialog(const BatteryAlertDialog&) = delete;
    BatteryAlertDialog& operator=(const BatteryAlertDialog&) = delete;

    bool create(HINSTANCE inst, HWND parent, std::vector<BatteryAlertDialogDevice> devices);
    void show();
    void destroy();
    bool isOpen() const;
    HWND hwnd() const;

    // 刷新设备列表（连接/断开或当前电量变化）。正在拖动的行保留本地未提交的值。
    void setDevices(std::vector<BatteryAlertDialogDevice> devices);
    void setChangeCallback(ChangeCallback cb);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
