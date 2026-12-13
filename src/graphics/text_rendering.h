#pragma once
#include <d2d1.h>
#include <dwrite_3.h>
#include <wrl/client.h>

namespace graphics {

// DirectWrite 3 能区分常规和降采样的双向抗锯齿。高 DPI 下也显式选用常规模式，
// 保留显示器的对比度和栅格对齐设置，透明画布仍使用灰度抗锯齿。
inline void configureTextRendering(ID2D1RenderTarget* target, IDWriteFactory* factory,
                                   HMONITOR monitor) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IDWriteFactory3> factory3;
    ComPtr<IDWriteRenderingParams> defaults;
    ComPtr<IDWriteRenderingParams2> display;
    if (FAILED(factory->QueryInterface(IID_PPV_ARGS(factory3.GetAddressOf()))) ||
        FAILED(factory->CreateMonitorRenderingParams(monitor, defaults.GetAddressOf())) ||
        FAILED(defaults.As(&display)))
        return;

    ComPtr<IDWriteRenderingParams3> params;
    if (SUCCEEDED(factory3->CreateCustomRenderingParams(
            display->GetGamma(), display->GetEnhancedContrast(),
            display->GetGrayscaleEnhancedContrast(), display->GetClearTypeLevel(),
            display->GetPixelGeometry(), DWRITE_RENDERING_MODE1_NATURAL_SYMMETRIC,
            display->GetGridFitMode(), params.GetAddressOf()))) {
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
