#pragma once

#include "graphics/pixel_luminance.h"
#include "model/display_types.h"
#include "ui/fluent_theme.h"

#include <d2d1.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// 悬浮卡片背景（纯色 / Mica / Mica Alt / 亚克力 / 动态凝光）的统一观感参数与配色配方。
// Mica / Mica Alt 采用 Windows 11 官方配方思路：模糊后的桌面壁纸 + Luminosity/Color 混合
// （Tint / Luminosity 颜色与不透明度），失焦或系统不支持时回退官方中性纯色；
// 亚克力继续实时抓屏后方画面并模糊着色；所有卡片共用同一套圆角、位移/转场与材质参数。
namespace card_style {

inline bool isMaterialBackground(MediaPopupBackground mode) {
    return mode == MediaPopupBackground::Mica || mode == MediaPopupBackground::MicaAlt ||
           mode == MediaPopupBackground::Acrylic;
}

// Mica / Mica Alt：模糊桌面壁纸 + 主题色调混合；亚克力：实时抓屏模糊。
inline bool usesWallpaperMaterial(MediaPopupBackground mode) {
    return mode == MediaPopupBackground::Mica || mode == MediaPopupBackground::MicaAlt;
}

inline bool isLiveBackdropMaterial(MediaPopupBackground mode) {
    return mode == MediaPopupBackground::Acrylic;
}

inline float blurSigmaDip(MediaPopupBackground mode) {
    return mode == MediaPopupBackground::Acrylic ? 26.0f : 16.0f;
}

inline float acrylicTintAlpha(MediaPopupBackground mode, bool dark) {
    if (mode != MediaPopupBackground::Acrylic)
        return 0.0f;
    return dark ? 0.34f : 0.44f;
}

inline D2D1_COLOR_F acrylicTint(MediaPopupBackground mode, bool dark) {
    D2D1_COLOR_F color = fluent::palette(fluent::ThemeTarget::Window).cardFillSolid;
    color.a = acrylicTintAlpha(mode, dark);
    return color;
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

// 亚克力卡片最终背景亮度：抓屏亮度叠加亚克力主题着色。
inline float materialLuminance(float backdropLuminance, MediaPopupBackground mode, bool dark) {
    return blendLuminance(backdropLuminance, acrylicTint(mode, dark));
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

// 官方文档定义的失焦 / 透明关闭 / 节电 / 高对比度 / 系统不支持时的中性纯色回退：
// Mica = SolidBackgroundFillColorBase，Mica Alt = SolidBackgroundFillColorBaseAlt。
inline D2D1_COLOR_F micaFallbackFill(MediaPopupBackground mode, bool dark) {
    if (mode == MediaPopupBackground::MicaAlt) {
        return dark ? D2D1::ColorF(10 / 255.0f, 10 / 255.0f, 10 / 255.0f, 1.0f)
                    : D2D1::ColorF(218 / 255.0f, 218 / 255.0f, 218 / 255.0f, 1.0f);
    }
    return dark ? D2D1::ColorF(32 / 255.0f, 32 / 255.0f, 32 / 255.0f, 1.0f)
                : D2D1::ColorF(243 / 255.0f, 243 / 255.0f, 243 / 255.0f, 1.0f);
}

// 当前环境是否允许显示云母材质（关闭透明效果、节电模式、高对比度、旧系统返回 false）。
bool micaMaterialAvailable();

inline D2D1_COLOR_F mixRgb(const D2D1_COLOR_F& from, const D2D1_COLOR_F& to, float amount) {
    const float t = std::clamp(amount, 0.0f, 1.0f);
    return D2D1::ColorF(std::clamp(from.r + (to.r - from.r) * t, 0.0f, 1.0f),
                        std::clamp(from.g + (to.g - from.g) * t, 0.0f, 1.0f),
                        std::clamp(from.b + (to.b - from.b) * t, 0.0f, 1.0f), 1.0f);
}

// W3C/非可分离混合模式，与 D2D BlendEffect 的 Color / Luminosity 语义一致。
inline float w3cLuminosity(const D2D1_COLOR_F& c) {
    return 0.30f * c.r + 0.59f * c.g + 0.11f * c.b;
}

inline D2D1_COLOR_F clipColor(D2D1_COLOR_F c) {
    const float l = w3cLuminosity(c);
    const float n = std::min({c.r, c.g, c.b});
    const float x = std::max({c.r, c.g, c.b});
    if (n < 0.0f) {
        const float d = l - n;
        if (d > 1e-6f) {
            c.r = l + ((c.r - l) * l) / d;
            c.g = l + ((c.g - l) * l) / d;
            c.b = l + ((c.b - l) * l) / d;
        }
    }
    if (x > 1.0f) {
        const float d = x - l;
        if (d > 1e-6f) {
            c.r = l + ((c.r - l) * (1.0f - l)) / d;
            c.g = l + ((c.g - l) * (1.0f - l)) / d;
            c.b = l + ((c.b - l) * (1.0f - l)) / d;
        }
    }
    c.a = 1.0f;
    return c;
}

inline D2D1_COLOR_F setLum(D2D1_COLOR_F c, float lum) {
    const float d = lum - w3cLuminosity(c);
    c.r += d;
    c.g += d;
    c.b += d;
    return clipColor(c);
}

inline float w3cSaturation(const D2D1_COLOR_F& c) {
    return std::max({c.r, c.g, c.b}) - std::min({c.r, c.g, c.b});
}

inline D2D1_COLOR_F setSat(D2D1_COLOR_F c, float sat) {
    float* values[3] = {&c.r, &c.g, &c.b};
    std::sort(values, values + 3,
              [](const float* a, const float* b) { return *a < *b; });
    if (*values[2] > *values[0]) {
        *values[1] = ((*values[1] - *values[0]) * sat) / (*values[2] - *values[0]);
        *values[2] = sat;
    } else {
        *values[1] = 0.0f;
        *values[2] = 0.0f;
    }
    *values[0] = 0.0f;
    return c;
}

inline D2D1_COLOR_F blendColorMode(const D2D1_COLOR_F& backdrop,
                                    const D2D1_COLOR_F& source) {
    return setLum(source, w3cLuminosity(backdrop));
}

inline D2D1_COLOR_F blendLuminosityMode(const D2D1_COLOR_F& backdrop,
                                         const D2D1_COLOR_F& source) {
    return setLum(backdrop, w3cLuminosity(source));
}

struct MicaRecipe {
    D2D1_COLOR_F tintColor{};
    float tintOpacity = 0.90f;
    D2D1_COLOR_F luminosityColor{};
    float luminosityOpacity = 0.92f;
};

// Mica 与 Mica Alt 的配方参数（对齐 WinUI SystemBackdropBrushFactory 口径）：
// 合成底色统一使用主题基底 #F3F3F3 / #202020（MicaAlt 的 #DADADA / #0A0A0A 仅作失焦/不支持回退色）；
// LuminosityOpacity=1.0 让卡片亮度稳定跟随主题底色，不再被壁纸亮度拉亮；
// tintOpacity 越高壁纸饱和度保留越少：Mica 浅色 0.8 / 深色 0.5，MicaAlt 更低以加强壁纸着色。
inline MicaRecipe micaRecipe(MediaPopupBackground mode, bool dark) {
    const D2D1_COLOR_F base =
        dark ? D2D1::ColorF(32 / 255.0f, 32 / 255.0f, 32 / 255.0f, 1.0f)
             : D2D1::ColorF(243 / 255.0f, 243 / 255.0f, 243 / 255.0f, 1.0f);
    MicaRecipe recipe;
    recipe.tintColor = base;
    recipe.luminosityColor = base;
    recipe.luminosityOpacity = 1.0f;
    if (mode == MediaPopupBackground::MicaAlt)
        recipe.tintOpacity = dark ? 0.35f : 0.65f;
    else
        recipe.tintOpacity = dark ? 0.50f : 0.80f;
    return recipe;
}

// 把一张模糊壁纸底色按 Mica 配方合成为最终不透明卡片材质色：
// 先把壁纸明度与 LuminosityColor 混合（W3C Luminosity），再与 TintColor 混合（W3C Color）。
inline D2D1_COLOR_F applyMicaRecipe(const D2D1_COLOR_F& wallpaper,
                                    MediaPopupBackground mode, bool dark) {
    const MicaRecipe recipe = micaRecipe(mode, dark);
    const D2D1_COLOR_F luminosityBlend = blendLuminosityMode(wallpaper, recipe.luminosityColor);
    const D2D1_COLOR_F withLuminosity =
        mixRgb(wallpaper, luminosityBlend, recipe.luminosityOpacity);
    const D2D1_COLOR_F colorBlend = blendColorMode(withLuminosity, recipe.tintColor);
    return mixRgb(withLuminosity, colorBlend, recipe.tintOpacity);
}

// 显示器级别的模糊壁纸空间场：低分辨率网格对应整个显示器矩形，
// 卡片移动时按屏幕位置采样，得到官方 Mica 随壁纸位置变化的空间色彩。
struct MicaFieldSnapshot {
    static constexpr int kWidth = 64;
    static constexpr int kHeight = 36;
    RECT monitorRect{};
    std::array<D2D1_COLOR_F, kWidth * kHeight> colors{};
    uint64_t revision = 0;
    bool valid = false;
};

// 返回卡片所在显示器的模糊壁纸场；壁纸不可用时返回 null（由调用方回退主题色）。
std::shared_ptr<const MicaFieldSnapshot> wallpaperFieldForRect(const RECT& cardRectPx);

#if defined(_DEBUG)
// 仅供 Debug 构建的诊断详情显示：报告参考矩形所在显示器实际解析到的壁纸来源、
// 元数据、Mica 输入场以及原始壁纸缩略图（BGRA）。
struct DebugWallpaperSnapshot {
    enum class Source {
        Unavailable,
        DesktopWallpaper,
        SpiFallback,
    };

    Source source = Source::Unavailable;
    std::wstring path;
    RECT monitorRect{};
    DWORD style = 10;
    int position = -1;
    bool monitorMatched = false;
    HRESULT comHr = E_FAIL;
    HRESULT desktopCreateHr = E_FAIL;
    HRESULT desktopWallpaperHr = E_FAIL;
    bool fieldAvailable = false;
    std::shared_ptr<const MicaFieldSnapshot> field;
    D2D1_COLOR_F averageColor{};
    float averageLuminance = 0.0f;
    int previewWidth = 0;
    int previewHeight = 0;
    std::vector<uint8_t> previewBgra;
};

DebugWallpaperSnapshot debugWallpaperSnapshotForRect(const RECT& referenceRect);
#endif

} // namespace card_style
