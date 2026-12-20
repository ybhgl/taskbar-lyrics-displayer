#pragma once

#include "graphics/album_glow.h"
#include "graphics/composition_renderer.h"
#include "ui/card_material.h"
#include "ui/media_popup/backdrop_controller.h"
#include "ui/popup_background_theme.h"

#include <d2d1.h>
#include <dwrite.h>
#include <windows.h>

#include <cmath>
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
// 首选一侧放不下时换边。结果限制在锚点所在显示器的工作区内，并与工作区边缘保留 edgeMargin。
POINT placeNear(const RECT& anchorRect, bool verticalTaskbar, bool popupOnRight, SIZE popup,
                int gap, int edgeMargin = 0);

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
    void setDpi(UINT dpi);
    UINT dpi() const { return dpi_; }
    float scale() const { return static_cast<float>(dpi_) / 96.0f; }
    float dip(int px) const { return static_cast<float>(px) / scale(); }
    IDWriteFactory* dwrite() const { return renderer_.dwrite(); }
    uint64_t deviceGeneration() const { return renderer_.deviceGeneration(); }

    // 卡片背景主题（资源监视悬停浮窗 / 详情弹窗）。未启用时沿用 Acrylic / 主题底色回退。
    void setCardBackground(const PopupCardTheme& theme);
    const PopupCardTheme& cardBackground() const { return cardTheme_; }
    bool cardBackgroundEnabled() const { return cardTheme_.enabled; }
    // 需要调用方定时驱动重绘：材质背景实时跟随后方画面，动态凝光持续流动。
    // 返回重绘间隔（毫秒），0 表示无需定时器。
    int cardAnimationIntervalMs() const {
        if (!cardTheme_.enabled)
            return 0;
        if (card_style::isMaterialBackground(cardTheme_.mode))
            return 160;
        if (cardTheme_.mode == MediaPopupBackground::AlbumGlow && cardTheme_.flowEnabled)
            return 33;
        return 0;
    }
    bool cardAnimationActive() const { return cardAnimationIntervalMs() > 0; }

    // 卡片模式（资源悬停浮窗 / 详情弹窗启用卡片背景主题时）：窗口四周额外留出阴影留白，
    // 内容绘制在合成表面上并由 DirectComposition 绘制根阴影、执行进出场根动画。
    static constexpr float kShadowPaddingDip = 12.0f;
    static constexpr int kOpenAnimationMs = 180;
    static constexpr int kCloseAnimationMs = 140;
    bool cardShadowEnabled() const { return cardTheme_.enabled; }
    int shadowPaddingPx() const {
        return cardTheme_.enabled ? static_cast<int>(std::lround(kShadowPaddingDip * scale())) : 0;
    }
    // 客户区像素坐标换算为卡片内部 DIP 坐标（阴影模式扣除四周留白）。
    float cardDip(int px) const { return dip(px - shadowPaddingPx()); }
    // 下一次 endDraw 提交时以根动画从 (fromX, fromY) 滑入原位（像素偏移）。
    void setNextRevealAnimation(float fromX, float fromY, int durationMs);
    // 隐藏/收起时让根视觉滑出到 (toX, toY) 并提交；返回是否已启动动画。
    bool animateCardTo(float toX, float toY, int durationMs);
    // 隐藏窗口：清抓屏排除，卡片模式撤除合成根/阴影表面并提交，再 ShowWindow(SW_HIDE)。
    void hideWindow(HWND hwnd);
    // 清空卡片模式下当前合成根与阴影层的内容并提交：整页退出结束后、窗口改尺寸前调用，
    // 避免窗口放大后在新内容挂载前露出旧页残留画面。
    void clearRootContent();

    // 原生 Acrylic 可用时保留 WS_THICKFRAME，由 DWM 绘制材质、圆角与阴影；不可用时去掉该样式并自绘底板。
    // 启用卡片背景主题时始终自绘，不再使用 DWM Acrylic。
    bool syncBackdrop(HWND hwnd);
    // 隐藏浮窗时取消抓屏排除，避免用户正常截图/录屏看不到浮窗；再次显示时 syncBackdrop 重新开启。
    void clearCaptureExclusion(HWND hwnd);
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
    void resetBrushPalette(bool dark, COLORREF accent);
    void releaseBrushes();
    void prepareCardBackground(HWND hwnd, ID2D1DeviceContext* rt, float widthDip, float heightDip);
    void drawThemedCard(ID2D1DeviceContext* rt, float widthDip, float heightDip);
    bool materialBackdropReady() const { return materialCaptured_; }
    D2D1_COLOR_F solidCardFill(bool dark) const;

    CompositionRenderer renderer_;
    ID2D1RenderTarget* drawing_ = nullptr;
    Brushes brushes_;
    uint64_t brushGeneration_ = 0;
    UINT dpi_ = 96;
    bool nativeAcrylic_ = false;
    bool dark_ = false;
    COLORREF accent_ = 0;

    PopupCardTheme cardTheme_;
    media_popup_detail::MediaPopupBackdrop backdrop_;
    graphics::AlbumGlowPainter albumGlow_;
    bool backdropDirty_ = true;
    bool backdropGeometryReady_ = false;
    bool materialCaptured_ = false;
    float backdropWidth_ = 0.0f;
    float backdropHeight_ = 0.0f;
    RECT lastCaptureRect_{};
    bool hasLastCaptureRect_ = false;
    uint64_t lastMaterialCaptureMs_ = 0;
    bool excludeFromCaptureSet_ = false;
    bool albumPaletteApplied_ = false;
    AlbumPalette appliedAlbumPalette_{};
    uint64_t cardDeviceGeneration_ = 0;
    ID2D1DeviceContext* surfaceDc_ = nullptr;
    int surfaceCardPxW_ = 0;
    int surfaceCardPxH_ = 0;
    bool hasPendingReveal_ = false;
    float pendingRevealX_ = 0.0f;
    float pendingRevealY_ = 0.0f;
    int pendingRevealMs_ = 0;
    // 根动画（入场滑入/退场滑出）进行中时，后续重绘只更新内容表面，
    // 不能 resetRoot，否则会把根偏移重置为 0 导致入场动画瞬间结束。
    uint64_t rootAnimationEndMs_ = 0;
    bool rootAnimationActive(uint64_t nowMs) const {
        return rootAnimationEndMs_ != 0 && nowMs < rootAnimationEndMs_;
    }
};

} // namespace anchored_popup
