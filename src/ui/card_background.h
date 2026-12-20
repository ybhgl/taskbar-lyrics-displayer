#pragma once

#include "graphics/album_glow.h"
#include "ui/media_popup/backdrop_controller.h"
#include "ui/mica_texture.h"
#include "ui/popup_background_theme.h"

#include <d2d1.h>
#include <windows.h>

#include <cstdint>

// 所有悬浮卡片（媒体卡片、资源悬停/详情、切歌弹窗、低电量提醒）共用的背景渲染状态：
// 纯色按自定义/专辑/主题色填充，Mica/Mica Alt 由壁纸或主题色调合成，
// 亚克力实时抓屏模糊，动态凝光绘制专辑色流动光斑；同时维护自动文字对比度所需的亮度。
namespace card_ui {

class CardBackground {
public:
    CardBackground();

    void setTheme(const PopupCardTheme& theme);
    const PopupCardTheme& theme() const { return theme_; }
    bool enabled() const { return theme_.enabled; }

    void setDpi(UINT dpi);
    void resetLayout();
    void releaseDeviceResources();
    void releaseAll();

    // 仅亚克力需要把窗口从抓屏排除；返回当前是否已启用抓屏排除。
    bool syncCaptureExclusion(HWND hwnd);
    void clearCaptureExclusion(HWND hwnd);
    bool captureExcluded() const { return excludeFromCaptureSet_; }

    // 需要调用方定时驱动重绘的间隔（毫秒）：亚克力实时跟随后方画面，动态凝光持续流动。
    // 按窗口所在显示器刷新率与当前渲染/省电档位限制最高帧率。
    int animationIntervalMs(HWND hwnd) const;

    // 绘制前准备：亚克力按需抓屏并更新圆角裁剪几何，动态凝光推进/应用调色板。
    // cardRectPx 为卡片本体在屏幕上的像素矩形（不含窗口阴影留白）。
    void prepare(HWND hwnd, ID2D1DeviceContext* rt, const RECT& cardRectPx, float widthDip,
                 float heightDip, float cornerDip);

    // 绘制完整卡片背景（不含外描边）；scratchBrush 由调用方提供并在返回时恢复颜色。
    void draw(ID2D1DeviceContext* rt, float widthDip, float heightDip, float cornerDip,
              ID2D1SolidColorBrush* scratchBrush);

    D2D1_COLOR_F solidFill(bool dark) const;
    bool hasTextContrastLuminance() const;
    float textLuminance(bool dark) const;

private:
    void ensureAlbumPalette(bool dark);

    PopupCardTheme theme_;
    UINT dpi_ = 96;
    media_popup_detail::MediaPopupBackdrop backdrop_;
    graphics::AlbumGlowPainter albumGlow_;
    card_style::MicaTexture micaTexture_;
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
};

} // namespace card_ui
