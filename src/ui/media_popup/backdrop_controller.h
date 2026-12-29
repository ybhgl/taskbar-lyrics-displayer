#pragma once

#include <windows.h>
#include <d2d1_1.h>
#include <wrl/client.h>

namespace media_popup_detail {

/// 管理悬浮卡片材质背景（Mica / Mica Alt / 亚克力）抓屏、高斯模糊与背景亮度采样状态。
class MediaPopupBackdrop {
public:
    void markDirty() { dirty_ = true; }
    void markDynamicBackgroundDirty() { dynamicBackgroundDirty_ = true; }

    bool hasBackdrop() const { return bmp_ != nullptr; }
    float lastLuminance() const { return lastLuminance_; }
    float lastSpread() const { return lastSpread_; }
    bool hasContrastReady() const { return bmp_ != nullptr && lastLuminance_ >= 0.0f; }

    /// 判断本次捕获是否需要重置文字对比度（非脏或正在使用历史快照互切时跳过）。
    bool needsRecapture(bool categoryTransitionActive) const {
        if (!dirty_)
            return false;
        if (categoryTransitionActive && bmp_ && lastLuminance_ >= 0.0f)
            return false;
        return true;
    }

    void releaseCaptureResources();
    void releaseGeometryAndLayer();
    void releaseDynamicBackground();
    void releaseAll();

    /// 卡片宽高变化时重建圆角裁剪，尺寸不变时沿用已有资源。
    bool ensureGeometryAndLayer(ID2D1Factory* factory, ID2D1DeviceContext* rt,
                                float widthDip, float heightDip, float cornerDip);
    bool ensureDynamicTintBrush(ID2D1DeviceContext* rt, D2D1_COLOR_F tintColor);

    // skipSelfHide=true 时窗口已用 WDA_EXCLUDEFROMCAPTURE 从抓屏排除，捕获期间无需隐藏自身（避免周期刷新闪烁）。
    bool capture(HWND hwnd, HWND anchor, const RECT& cardScreenRect, UINT dpi,
                 ID2D1DeviceContext* rt, bool categoryTransitionActive,
                 bool frostedActive, bool force, bool skipSelfHide = false,
                 float blurSigmaDip = 16.0f);

    void drawBackdrop(ID2D1DeviceContext* rt, float widthDip, float heightDip,
                      bool enabled, bool useCachedLayer) const;
    void drawDynamicTint(ID2D1DeviceContext* rt, float widthDip, float heightDip,
                         float cornerDip, bool enabled) const;

private:
    void releaseGdiCapture();

    bool dirty_ = true;
    bool dynamicBackgroundDirty_ = true;
    float lastLuminance_ = -1.0f;
    // 最近一次抓屏位图相对卡片左上角的 DIP 偏移与尺寸，支持卡片部分越出虚拟桌面。
    D2D1_POINT_2F captureOffsetDip_{0.0f, 0.0f};
    D2D1_SIZE_F captureSizeDip_{0.0f, 0.0f};

    // 持久化抓屏缓冲：避免高刷新率下每帧创建/销毁 DIB、内存 DC、位图与模糊效果。
    HDC memoryDc_ = nullptr;
    HBITMAP dib_ = nullptr;
    HGDIOBJ oldBitmap_ = nullptr;
    void* pixels_ = nullptr;
    int captureWidthPx_ = 0;
    int captureHeightPx_ = 0;
    int bitmapWidthPx_ = 0;
    int bitmapHeightPx_ = 0;
    UINT bitmapDpi_ = 0;
    float blurSigmaDip_ = 0.0f;
    float lastSpread_ = 0.0f;
    float clipWidthDip_ = 0.0f;
    float clipHeightDip_ = 0.0f;
    D2D1_RECT_F sourceRect_{};

    Microsoft::WRL::ComPtr<ID2D1Bitmap1> bmp_;
    Microsoft::WRL::ComPtr<ID2D1Effect> blur_;
    Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> clip_;
    Microsoft::WRL::ComPtr<ID2D1Layer> layer_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> dynamicTintBrush_;
};

} // namespace media_popup_detail
