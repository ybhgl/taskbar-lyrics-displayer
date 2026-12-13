#pragma once

#include "model/display_types.h"

#include <array>

#include <d2d1_1.h>
#include <wrl/client.h>

namespace graphics {

// 凝光的绘制范围：rounded 给出外接圆角矩形；geometry 非空时按它裁剪（如灵动岛变形轮廓）。
struct AlbumGlowShape {
    D2D1_ROUNDED_RECT rounded{};
    ID2D1Geometry* geometry = nullptr;
};

struct AlbumGlowStyle {
    bool lightTheme = false;
    float opacity = 1.0f;   // 整体底色覆盖度
    float strokeDip = 1.0f; // 边缘高光线宽
};

/// 动态凝光背景：专辑调色板生成的柔和光斑在形状内缓慢漂移，叠加主题遮罩与沿边流动的高光。
/// 只持有所属窗口设备上的画刷，随宿主设备代次释放；流动时钟只在 flowing 时推进，暂停即静止。
class AlbumGlowPainter {
public:
    bool hasPalette() const { return hasPalette_; }
    // animate 为真时从旧调色板淡入新调色板，否则立即替换。
    void setPalette(const AlbumPalette& palette, bool animate);
    // 每次绘制前调用一次；flowing 为假时只同步时间基准，不推进光斑位置。
    void advance(bool flowing);
    bool fading() const;
    void draw(ID2D1DeviceContext* rt, const AlbumGlowShape& shape, const AlbumGlowStyle& style);
    void discardDeviceResources();

private:
    static constexpr size_t kBlobCount = 4;
    struct Layer {
        AlbumPalette palette{};
        std::array<Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush>, kBlobCount> blobs;
        Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> highlight;
        bool ready() const { return highlight != nullptr; }
        void release();
    };

    bool ensureLayer(ID2D1DeviceContext* rt, Layer& layer);
    void drawLayer(ID2D1DeviceContext* rt, Layer& layer, const AlbumGlowShape& shape,
                   const AlbumGlowStyle& style);
    double fadeProgress() const;

    Layer current_;
    Layer previous_;
    bool hasPalette_ = false;
    bool hasPrevious_ = false;
    double fadeStartMs_ = 0.0;
    double flowMs_ = 0.0;
    double lastAdvanceMs_ = 0.0;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> fill_;
};

} // namespace graphics
