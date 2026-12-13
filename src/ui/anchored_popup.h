#pragma once

#include "graphics/composition_renderer.h"

#include <d2d1.h>
#include <dwrite.h>
#include <windows.h>

#include <cstdint>

// 任务栏内嵌控件旁的音量与进度浮窗共用的窗口外壳：窗口创建与消息转发、锚点定位、
// 原生 Acrylic 与自绘回退底板、主题画刷和滑块绘制。内容布局、交互状态与显隐时机由各浮窗负责。
namespace anchored_popup {

// 注册窗口类并创建非激活置顶弹出窗；createParam 经 CREATESTRUCTW::lpCreateParams 传入。
HWND createWindow(HINSTANCE inst, const wchar_t* className, WNDPROC proc, void* createParam);

// Owner 需提供可写的 hwnd 成员与 LRESULT handle(HWND, UINT, WPARAM, LPARAM)。
template <typename Owner>
LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Owner* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<Owner*>(cs->lpCreateParams);
        self->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<Owner*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self)
        return self->handle(hwnd, msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// 客户区占满窗口、不接受激活、不擦背景；已处理时写入 result 并返回 true。
bool handleFrameMessage(UINT msg, WPARAM wp, LRESULT& result);

// 横向任务栏居中放在锚点上方，上方不足时放到下方；竖向任务栏贴锚点左右并按锚点垂直居中，
// 首选一侧放不下时换边。结果限制在锚点所在显示器的工作区内。
POINT placeNear(const RECT& anchorRect, bool verticalTaskbar, bool popupOnRight, SIZE popup,
                int gap);

// 窗口可见时，光标位于窗口内或窗口正持有鼠标捕获。
bool holdsPointer(HWND hwnd, POINT screenPoint);

struct SliderTrack {
    float left = 0.0f;
    float right = 0.0f;
    float knobRadius = 0.0f;
};

class Surface {
public:
    struct Brushes {
        ID2D1SolidColorBrush* background = nullptr;
        ID2D1SolidColorBrush* stroke = nullptr;
        ID2D1SolidColorBrush* text = nullptr;
        ID2D1SolidColorBrush* secondary = nullptr;
        ID2D1SolidColorBrush* track = nullptr;
        ID2D1SolidColorBrush* accent = nullptr;
        ID2D1SolidColorBrush* knob = nullptr;
    };

    Surface() = default;
    ~Surface();
    Surface(const Surface&) = delete;
    Surface& operator=(const Surface&) = delete;

    bool initialize();
    void setDpi(UINT dpi) { dpi_ = dpi; }
    UINT dpi() const { return dpi_; }
    float scale() const { return static_cast<float>(dpi_) / 96.0f; }
    float dip(int px) const { return static_cast<float>(px) / scale(); }
    IDWriteFactory* dwrite() const { return renderer_.dwrite(); }
    uint64_t deviceGeneration() const { return renderer_.deviceGeneration(); }

    // 原生 Acrylic 可用时保留 WS_THICKFRAME，由 DWM 绘制材质、圆角与阴影；不可用时去掉该样式并自绘底板。
    bool syncBackdrop(HWND hwnd);
    bool nativeAcrylic() const { return nativeAcrylic_; }

    // 绑定交换链、备好画刷并开始绘制：清空为透明，无原生 Acrylic 时绘制圆角底板与描边。
    // 返回 nullptr 表示失败（画刷或绘制失败时已释放资源）；size 输出客户区 DIP 尺寸。
    ID2D1RenderTarget* beginDraw(HWND hwnd, D2D1_SIZE_F& size);
    // 结束绘制并提交，失败时释放资源。
    bool endDraw();

    // 画刷只在 beginDraw 成功到 endDraw 之间有效。
    const Brushes& brushes() const { return brushes_; }
    bool darkTheme() const { return dark_; }

    // fraction 位于 [0, 1]；enabled 为 false 时只画淡化轨道，filled 为 false 时不画强调色填充。
    void drawSlider(ID2D1RenderTarget* rt, const SliderTrack& track, float cy, float fraction,
                    bool enabled, bool filled, bool hovered, bool active) const;

    // 释放画刷与设备链，下次 beginDraw 时重建；releaseAll 同时释放工厂。
    void releaseResources();
    void releaseAll();

private:
    bool ensureBrushes();
    void updateBrushColors(bool dark, COLORREF accent);
    void releaseBrushes();

    CompositionRenderer renderer_;
    ID2D1RenderTarget* drawing_ = nullptr;
    Brushes brushes_;
    uint64_t brushGeneration_ = 0;
    UINT dpi_ = 96;
    bool nativeAcrylic_ = false;
    bool dark_ = false;
    COLORREF accent_ = 0;
};

} // namespace anchored_popup
