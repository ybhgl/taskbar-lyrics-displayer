#pragma once

#include <windows.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

// 外设轮询时间设置窗口显示的一行设备。
struct BatteryPollDialogDevice {
    std::wstring deviceId;
    std::wstring title;
    int pollSeconds = 60;
};

// 外设轮询时间配置对话框：每台设备一个滑块（0–1200 秒）与秒数输入框，0 表示不轮询。
// 交互只修改窗口内的临时值；点击“保存”才通过回调提交，关闭/X/Esc 均不保存。
class BatteryPollDialog {
public:
    // 点击保存时提交本次窗口中全部设备的最终值。
    using SaveCallback = std::function<void(const std::vector<BatteryPollDialogDevice>&)>;

    BatteryPollDialog();
    ~BatteryPollDialog();

    BatteryPollDialog(const BatteryPollDialog&) = delete;
    BatteryPollDialog& operator=(const BatteryPollDialog&) = delete;

    bool create(HINSTANCE inst, HWND parent, std::vector<BatteryPollDialogDevice> devices);
    void show();
    void destroy();
    bool isOpen() const;
    HWND hwnd() const;

    // 刷新设备列表（连接/断开或重命名）。正在编辑或拖动的行保留本地未提交的值。
    void setDevices(std::vector<BatteryPollDialogDevice> devices);
    void setSaveCallback(SaveCallback cb);
    void refreshTheme();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
