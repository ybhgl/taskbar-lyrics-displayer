#pragma once

#include "model/display_types.h"
#include "monitor/resource_types.h"
#include "ui/popup_background_theme.h"

#include <windows.h>

#include <functional>
#include <memory>
#include <string>

// 任务栏资源指标点击后的详情弹窗：未固定时贴任务栏自动收起，固定后可拖动并常驻，
// 直到点击关闭按钮。独立非激活置顶浮窗，由任务栏宿主线程拥有。
class ResourceDetailPopup {
public:
    ResourceDetailPopup();
    ~ResourceDetailPopup();

    ResourceDetailPopup(const ResourceDetailPopup&) = delete;
    ResourceDetailPopup& operator=(const ResourceDetailPopup&) = delete;

    bool create(HINSTANCE inst);
    void destroy();

    void setData(const system_monitor::ResourceSnapshot& snapshot,
                 const ResourceHardwareSelection& selection);
    void setCardTheme(const PopupCardTheme& theme);
    // anchorRect 为任务栏宿主矩形（用于排除任务栏上的点击关闭判定），anchorPoint 为点击光标
    // 屏幕坐标（详情以它居中弹出）；preferredDeviceId 为任务栏点击格当前展示的设备/电池选项 ID。
    void openForMetric(DockResourceMetric metric, const RECT& anchorRect, POINT anchorPoint,
                       bool verticalTaskbar, bool popupOnRight,
                       const std::wstring& preferredDeviceId = {});
    void close();
    // 立即隐藏（不带收起动画），用于右键菜单等外部弹窗抢占层级前。
    void closeNow();
    bool isVisible() const;
    bool isPinned() const;
    bool holdsPointer(POINT screenPoint) const;
    void notifyAnchorHover(bool hover);
    // 非管理员时网络详情卡片显示「以管理员权限启动」按钮，点击后回主线程触发提权重启。
    void setElevatedStartCallback(std::function<void()> cb);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
