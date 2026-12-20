#pragma once

#include "graphics/pixel_luminance.h"
#include "model/display_types.h"
#include "ui/fluent_theme.h"

#include <d2d1.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

// 悬浮卡片背景（纯色 / Mica / Mica Alt / 亚克力 / 动态凝光）的统一观感参数与文字对比度计算。
// 三种材质在媒体卡片与资源浮窗上都通过抓屏背景 + 不同模糊半径和着色透明度实现，
// 这样两套窗口的圆角、位移/转场动画与材质始终一致，也不依赖会留下窗口级底板的 DWM 材质。
namespace card_style {

inline bool isMaterialBackground(MediaPopupBackground mode) {
    return mode == MediaPopupBackground::Mica || mode == MediaPopupBackground::MicaAlt ||
           mode == MediaPopupBackground::Acrylic;
}

inline float blurSigmaDip(MediaPopupBackground mode) {
    switch (mode) {
    case MediaPopupBackground::Mica:
        return 64.0f;
    case MediaPopupBackground::MicaAlt:
        return 64.0f;
    case MediaPopupBackground::Acrylic:
        return 26.0f;
    default:
        return 16.0f;
    }
}

inline float materialTintAlpha(MediaPopupBackground mode, bool dark) {
    switch (mode) {
    case MediaPopupBackground::Mica:
        return dark ? 0.80f : 0.84f;
    case MediaPopupBackground::MicaAlt:
        return dark ? 0.72f : 0.78f;
    case MediaPopupBackground::Acrylic:
        return dark ? 0.34f : 0.44f;
    default:
        return 0.0f;
    }
}

inline float materialAccentAlpha(MediaPopupBackground mode, bool dark) {
    if (mode == MediaPopupBackground::MicaAlt)
        return dark ? 0.10f : 0.075f;
    return 0.0f;
}

inline D2D1_COLOR_F materialTint(MediaPopupBackground mode, bool dark) {
    D2D1_COLOR_F color = fluent::palette(fluent::ThemeTarget::Window).cardFillSolid;
    color.a = materialTintAlpha(mode, dark);
    return color;
}

inline D2D1_COLOR_F materialAccentTint(MediaPopupBackground mode, bool dark) {
    const COLORREF accent = fluent::accentColor();
    return D2D1::ColorF(GetRValue(accent) / 255.0f, GetGValue(accent) / 255.0f,
                        GetBValue(accent) / 255.0f, materialAccentAlpha(mode, dark));
}

inline float colorLuminance(const D2D1_COLOR_F& color) {
    const auto channel = [](float value) {
        return static_cast<uint8_t>(
            std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
    };
    const uint8_t pixel[] = {channel(color.b), channel(color.g), channel(color.r), 255};
    return graphics::backdropLuminance(pixel, 1, 1);
}

// 与旧磨砂一致：按平方根空间叠加着色透明度，避免深色底上高估亮度。
inline float blendLuminance(float baseLuminance, const D2D1_COLOR_F& tint) {
    const float alpha = std::clamp(tint.a, 0.0f, 1.0f);
    if (alpha <= 0.0f)
        return std::clamp(baseLuminance, 0.0f, 1.0f);
    const float baseRoot = std::sqrt(std::clamp(baseLuminance, 0.0f, 1.0f));
    const float tintRoot = std::sqrt(colorLuminance(tint));
    const float blendedRoot = baseRoot * (1.0f - alpha) + tintRoot * alpha;
    return blendedRoot * blendedRoot;
}

// 材质卡片最终背景亮度：抓屏亮度叠加主题着色与 Mica Alt 强调色。
inline float materialLuminance(float backdropLuminance, MediaPopupBackground mode, bool dark) {
    float luminance = backdropLuminance;
    luminance = blendLuminance(luminance, materialTint(mode, dark));
    if (materialAccentAlpha(mode, dark) > 0.0f)
        luminance = blendLuminance(luminance, materialAccentTint(mode, dark));
    return luminance;
}

// 动态凝光亮度估算：AlbumGlowPainter 先铺压向主题明暗的专辑主色底，再叠四团光斑与主题遮罩。
inline float albumGlowLuminance(const AlbumPalette& palette, bool lightTheme) {
    const auto channel = [](COLORREF color, int shift) {
        return static_cast<float>((color >> shift) & 0xFF) / 255.0f;
    };
    const auto toColor = [&](COLORREF color) {
        return D2D1::ColorF(channel(color, 0), channel(color, 8), channel(color, 16));
    };
    const auto mixToward = [&](COLORREF color, float target, float amount) {
        const D2D1_COLOR_F base = toColor(color);
        return D2D1::ColorF(base.r + (target - base.r) * amount,
                            base.g + (target - base.g) * amount,
                            base.b + (target - base.b) * amount);
    };
    const float baseLuminance =
        colorLuminance(mixToward(palette[0], lightTheme ? 1.0f : 0.0f, lightTheme ? 0.55f : 0.60f));
    const float blobLuminance = colorLuminance(toColor(palette[0])) * 0.32f +
                                colorLuminance(toColor(palette[1])) * 0.28f +
                                colorLuminance(toColor(palette[2])) * 0.22f +
                                colorLuminance(toColor(palette[3])) * 0.18f;
    float luminance = baseLuminance * 0.55f + blobLuminance * 0.45f;
    // 主题遮罩：浅色叠白、深色压黑，按光斑未完全覆盖的等效透明度估算。
    if (lightTheme)
        luminance = luminance * 0.80f + 0.20f;
    else
        luminance = luminance * 0.84f;
    return std::clamp(luminance, 0.0f, 1.0f);
}

inline constexpr float kBlackTextLuminanceThreshold = 0.32f;
inline bool usesBlackText(float luminance) {
    return luminance >= kBlackTextLuminanceThreshold;
}

} // namespace card_style
