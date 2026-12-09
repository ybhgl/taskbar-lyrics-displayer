#pragma once

#include "ui/taskbar/floating_controller.h"

#include <d2d1_1.h>
#include <wrl/client.h>

#include <span>

namespace taskbar_detail {

struct FloatingPanelRenderInput {
    ID2D1DeviceContext* rt = nullptr;
    ID2D1Factory* factory = nullptr;
    ID2D1SolidColorBrush* brushBackground = nullptr;
    const D2D1_ROUNDED_RECT* rounded = nullptr;
    float widthDip = 0.0f;
    float heightDip = 0.0f;
    float scale = 1.0f;
    float alpha = 0.0f;
    bool lightTheme = false;
    bool islandShrunk = false;
    float islandProgress = 1.0f;
    FloatingDockEdge islandDockEdge = FloatingDockEdge::None;
};

struct FloatingToolsRenderInput {
    ID2D1DeviceContext* rt = nullptr;
    ID2D1Factory* factory = nullptr;
    ID2D1SolidColorBrush* brushBtn = nullptr;
    ID2D1SolidColorBrush* brushHover = nullptr;
    std::span<const D2D1_RECT_F> rects;
    bool locked = false;
    int hoverIndex = -1;
    int pressedIndex = -1;
};

// 悬浮模式面板、圆角梯形几何缓存与快捷按钮绘制器。
class FloatingRenderer {
public:
    ID2D1PathGeometry* ensureIslandGeometry(ID2D1Factory* factory, float wDip, float hDip,
                                            float progress, FloatingDockEdge dockEdge);

    void drawPanel(const FloatingPanelRenderInput& input);

    void fillPanel(ID2D1DeviceContext* rt, ID2D1SolidColorBrush* brushBackground,
                   ID2D1Geometry* geometry, const D2D1_ROUNDED_RECT* rounded, float scale,
                   float alpha, bool lightTheme) const;

    void drawTools(const FloatingToolsRenderInput& input);

    void discardDeviceResources();

private:
    ID2D1PathGeometry* ensureLockShackleGeometry(ID2D1Factory* factory, float w, float h,
                                                 bool locked);
    void drawLockIcon(ID2D1DeviceContext* rt, ID2D1Factory* factory, const D2D1_RECT_F& r,
                      bool locked, ID2D1Brush* brush);

    struct IslandKey {
        ID2D1Factory* factory = nullptr;
        float w = 0.0f;
        float h = 0.0f;
        float progress = -1.0f;
        FloatingDockEdge edge = FloatingDockEdge::None;
    };
    struct LockKey {
        ID2D1Factory* factory = nullptr;
        float w = 0.0f;
        float h = 0.0f;
        bool locked = false;
    };

    IslandKey islandKey_{};
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> islandGeometry_;
    LockKey lockKey_{};
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> lockShackleGeometry_;
};

} // namespace taskbar_detail
