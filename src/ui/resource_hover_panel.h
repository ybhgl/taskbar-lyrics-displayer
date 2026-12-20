#pragma once

#include "idle/idle_types.h"
#include "model/display_types.h"
#include "monitor/resource_types.h"
#include "ui/popup_background_theme.h"

#include <windows.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

// 任务栏资源监视区域悬停时显示的统一浮窗：快捷启动页与资源监视全信息页可切换。
// 独立非激活置顶浮窗，由任务栏宿主线程拥有；只消费宿主推送的数据并通过回调上报操作。
class ResourceHoverPanel {
public:
    enum class Page {
        QuickStart,
        Resources,
    };

    ResourceHoverPanel();
    ~ResourceHoverPanel();

    ResourceHoverPanel(const ResourceHoverPanel&) = delete;
    ResourceHoverPanel& operator=(const ResourceHoverPanel&) = delete;

    bool create(HINSTANCE inst);
    void destroy();

    void setResourceData(const system_monitor::ResourceSnapshot& snapshot,
                         const ResourceHardwareSelection& selection);
    void setQuickStartEnabled(bool enabled);
    void setQuickStartApps(const std::vector<IdleAppInfo>& apps);
    void setLaunchAppCallback(std::function<void(const std::wstring&)> cb);
    void setCardTheme(const PopupCardTheme& theme);
    // 头部切换按钮由宿主驱动：快捷启动 ↔ 资源监视互切；nextLabel 返回按钮文案。
    void setSwitchCardHandler(std::function<void()> onSwitch, std::function<std::wstring()> nextLabel);
    // 手动切换卡片时立即显示（跳过悬停延迟）；anchorPoint 为触发瞬间的光标屏幕坐标。
    void showNow(POINT anchorPoint, bool verticalTaskbar, bool popupOnRight);
    // 页间切换过渡：当前页整卡滑出完成后切页，新页整卡滑入。
    void switchPageAnimated(Page next);

    // 锚点悬停期间调用：首次调用启动短暂停留延迟后显示，已显示则更新定位。
    void showNear(POINT anchorPoint, bool verticalTaskbar, bool popupOnRight);
    void hide();
    // 立即隐藏（不带收起动画），用于右键菜单等外部弹窗抢占层级前。
    void hideNow();
    bool isVisible() const;
    bool holdsPointer(POINT screenPoint) const;

    void onAnchorEnter();
    void onAnchorLeave();

    Page page() const;
    void setPage(Page page);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
