#pragma once

#include "model/display_types.h"
#include "ui/card_material.h"

#include <d2d1_1.h>
#include <wrl/client.h>

#include <array>
#include <memory>

namespace card_style {

// 单张卡片实例的 Mica / Mica Alt 背景纹理缓存：
// 按卡片所在显示器从模糊壁纸空间场生成 64×36 D2D 位图，并用位图画刷按屏幕位置采样，
// 使卡片移动时背景色彩随下方壁纸区域变化。
class MicaTexture {
public:
    MicaTexture();
    ~MicaTexture();
    MicaTexture(const MicaTexture&) = delete;
    MicaTexture& operator=(const MicaTexture&) = delete;

    void releaseDeviceResources();
    bool prepare(ID2D1DeviceContext* rt, const RECT& cardRectPx, UINT dpi,
                 MediaPopupBackground mode, bool dark);
    bool available() const { return valid_ && bitmap_ && brush_; }
    void draw(ID2D1DeviceContext* rt, const D2D1_ROUNDED_RECT& card) const;
    float luminance() const { return luminance_; }

private:
    std::shared_ptr<const MicaFieldSnapshot> field_;
    std::shared_ptr<const MicaFieldSnapshot> syntheticField_;
    bool syntheticDark_ = false;
    RECT syntheticMonitor_{};
    Microsoft::WRL::ComPtr<ID2D1Device> device_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap_;
    Microsoft::WRL::ComPtr<ID2D1BitmapBrush> brush_;
    MediaPopupBackground builtMode_ = MediaPopupBackground::Mica;
    bool builtDark_ = false;
    bool hasBuilt_ = false;
    RECT monitorRect_{};
    RECT cardRectPx_{};
    UINT dpi_ = 96;
    float luminance_ = 0.5f;
    bool valid_ = false;
    std::array<float, MicaFieldSnapshot::kWidth * MicaFieldSnapshot::kHeight> luminanceGrid_{};
};

} // namespace card_style
