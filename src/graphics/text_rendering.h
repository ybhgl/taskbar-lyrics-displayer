#pragma once
#include <d2d1.h>
#include <dwrite_3.h>
#include <wrl/client.h>

namespace graphics {

// 透明画布只能使用灰度抗锯齿。光栅化字形在灰度下边缘发硬、笔画密集处糊成一片，
// 改按字形外形几何抗锯齿并关闭栅格对齐，gamma 取 1.5，与 MacType 的 DirectWrite 配置一致；
// 外形绘制的位置不对齐像素，浮波等亚像素位移也能连续移动。
inline void configureTextRendering(ID2D1RenderTarget* target, IDWriteFactory* factory,
                                   HMONITOR monitor) {
    using Microsoft::WRL::ComPtr;
    constexpr float kTextGamma = 1.5f;
    ComPtr<IDWriteFactory3> factory3;
    ComPtr<IDWriteRenderingParams> defaults;
    ComPtr<IDWriteRenderingParams2> display;
    if (FAILED(factory->QueryInterface(IID_PPV_ARGS(factory3.GetAddressOf()))) ||
        FAILED(factory->CreateMonitorRenderingParams(monitor, defaults.GetAddressOf())) ||
        FAILED(defaults.As(&display)))
        return;

    ComPtr<IDWriteRenderingParams3> params;
    if (SUCCEEDED(factory3->CreateCustomRenderingParams(
            kTextGamma, display->GetEnhancedContrast(),
            display->GetGrayscaleEnhancedContrast(), display->GetClearTypeLevel(),
            display->GetPixelGeometry(), DWRITE_RENDERING_MODE1_OUTLINE,
            DWRITE_GRID_FIT_MODE_DISABLED, params.GetAddressOf()))) {
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        target->SetTextRenderingParams(params.Get());
    }
}

// 合成表面每次 BeginDraw 都可能返回不同的上下文，和离屏位图一样须继承主画布的文字参数。
inline void inheritTextRendering(ID2D1RenderTarget* source, ID2D1RenderTarget* target) {
    if (source == target)
        return;
    Microsoft::WRL::ComPtr<IDWriteRenderingParams> params;
    source->GetTextRenderingParams(params.GetAddressOf());
    target->SetTextAntialiasMode(source->GetTextAntialiasMode());
    target->SetTextRenderingParams(params.Get());
}

} // namespace graphics
