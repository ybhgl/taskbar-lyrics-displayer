#pragma once

#include <d2d1.h>
#include <windows.h>

#include <optional>
#include <utility>

namespace graphics {

struct Oklab {
    float l = 0.0f;
    float a = 0.0f;
    float b = 0.0f;
};

struct Oklch {
    float l = 0.0f;
    float c = 0.0f;
    float h = 0.0f; // 弧度 [-pi, pi]
};

enum class ColorContrastRole {
    LyricPrimary,
    UiAccent,
    GraphicAccent,
    SurfaceTint,
};

struct BackdropContrastContext {
    float luminance = 0.045f;           // 有效背景线性亮度 [0, 1]
    float spread = 0.0f;                // 背景明暗离散度 [0, 1]，高对比花壁纸接近 1
    bool hasTextOutline = false;        // 文本已开启描边保护时可适度放宽 Lc
    std::optional<bool> preferDarkText; // 上一次极性判定（或锁定极性），用于临界滞回防抖动
    bool lockPolarity = false;          // 为 true 时按 preferDarkText 锁定深浅极性，不因背景亮度翻转
};

float srgbToLinear(float channel);
float linearToSrgb(float channel);

D2D1_COLOR_F colorFromRef(COLORREF color, float alpha = 1.0f);
COLORREF colorToRef(const D2D1_COLOR_F& color);

Oklab srgbToOklab(const D2D1_COLOR_F& color);
D2D1_COLOR_F oklabToSrgb(const Oklab& lab, float alpha = 1.0f);
D2D1_COLOR_F oklabToSrgbGamutMapped(const Oklab& lab, float alpha = 1.0f);

Oklch oklabToOklch(const Oklab& lab);
Oklab oklchToOklab(const Oklch& lch);

// APCA-W3 (0.0.98G-4g) 亮度与极性敏感感知对比度（浅底深字为正，深底浅字为负）。
float apcaLuminance(const D2D1_COLOR_F& color);
float apcaLuminance(COLORREF color);
float apcaContrast(float textY, float bgY);
float apcaContrast(const D2D1_COLOR_F& textColor, float bgY);

// 基于 APCA 双极性余量判定背景更适合深色字（true）还是浅色字（false）。
bool prefersDarkTextOnBackdrop(float bgY, std::optional<bool> previousPreferDark = std::nullopt);

// 解析有效极性：启用 lockPolarity 且给出极性时直接采用，否则按 APCA 双极性余量判定。
bool resolvePreferDarkText(const BackdropContrastContext& backdrop);

// 将半透明前景图层按 sRGB 渲染近似（sqrt(Y) 空间）叠加到已有背景亮度上。
float blendBackdropLuminance(float baseY, const D2D1_COLOR_F& overlay);

// 在 Oklch 空间保持色相，依据背景亮度、离散度与视觉角色求取满足 APCA 约束的适配色。
D2D1_COLOR_F adaptColorForBackdrop(COLORREF seed, const BackdropContrastContext& backdrop,
                                   ColorContrastRole role, float alpha = 1.0f);
COLORREF adaptColorRefForBackdrop(COLORREF seed, const BackdropContrastContext& backdrop,
                                  ColorContrastRole role);

// 为垂直渐变（如歌词已播放渐变）构造上下端点色，确保弱对比度一端同样清晰不发虚。
std::pair<D2D1_COLOR_F, D2D1_COLOR_F>
adaptGradientEndpoints(const D2D1_COLOR_F& base, const BackdropContrastContext& backdrop,
                       ColorContrastRole role);

} // namespace graphics
