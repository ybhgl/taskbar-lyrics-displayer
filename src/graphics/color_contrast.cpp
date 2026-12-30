#include "graphics/color_contrast.h"

#include <algorithm>
#include <cmath>

namespace graphics {
namespace {

constexpr float kPi = 3.14159265358979323846f;

// APCA-W3 (0.0.98G-4g) 常量
constexpr float kApcaBlkThrs = 0.022f;
constexpr float kApcaBlkClmp = 1.414f;
constexpr float kApcaDeltaYMin = 0.0005f;
constexpr float kApcaNormBg = 0.56f;
constexpr float kApcaNormTxt = 0.57f;
constexpr float kApcaRevBg = 0.65f;
constexpr float kApcaRevTxt = 0.62f;
constexpr float kApcaScaleBoW = 1.14f;
constexpr float kApcaScaleWoB = 1.14f;
constexpr float kApcaLoClip = 0.1f;
constexpr float kApcaLoBoWOffset = 0.027f;
constexpr float kApcaLoWoBOffset = 0.027f;

// 双极性判定滞回余量（Lc 点），防止壁纸亮度在拐点附近微动时文字黑白反复横跳。
constexpr float kPolarityHysteresisLc = 4.0f;

// 近无彩度阈值：极白、极黑、纯灰封面按无彩轴收敛到纯粹深炭灰或雾白，不强行染色。
constexpr float kAchromaticChromaThreshold = 0.015f;

struct LinearRgb {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
};

LinearRgb oklabToLinearRgb(const Oklab& lab) {
    const float lCbrt = lab.l + 0.3963377774f * lab.a + 0.2158037573f * lab.b;
    const float mCbrt = lab.l - 0.1055613458f * lab.a - 0.0638541728f * lab.b;
    const float sCbrt = lab.l - 0.0894841775f * lab.a - 1.2914855480f * lab.b;
    const float l = lCbrt * lCbrt * lCbrt;
    const float m = mCbrt * mCbrt * mCbrt;
    const float s = sCbrt * sCbrt * sCbrt;
    return {
        +4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s,
        -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s,
        -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s,
    };
}

bool inSrgbGamut(const LinearRgb& rgb) {
    constexpr float kEps = 1e-4f;
    return rgb.r >= -kEps && rgb.r <= 1.0f + kEps && rgb.g >= -kEps && rgb.g <= 1.0f + kEps &&
           rgb.b >= -kEps && rgb.b <= 1.0f + kEps;
}

float softClampY(float y) {
    y = std::clamp(y, 0.0f, 1.0f);
    return y < kApcaBlkThrs ? y + std::pow(kApcaBlkThrs - y, kApcaBlkClmp) : y;
}

float normalizeHueDeg(float radians) {
    float deg = radians * (180.0f / kPi);
    deg = std::fmod(deg, 360.0f);
    if (deg < 0.0f)
        deg += 360.0f;
    return deg;
}

float angularDistanceDeg(float a, float b) {
    float d = std::fabs(a - b);
    return d > 180.0f ? 360.0f - d : d;
}

// 文本角色下抑制高饱和纯红（~27°）与纯蓝紫（~264°）在磨砂与子像素渲染下的边缘发虚。
float hueChromaGuard(float hueRadians, float baseMaxChroma, ColorContrastRole role) {
    if (role != ColorContrastRole::LyricPrimary)
        return baseMaxChroma;
    const float deg = normalizeHueDeg(hueRadians);
    auto bandWeight = [deg](float centerDeg, float halfWidthDeg) {
        const float dist = angularDistanceDeg(deg, centerDeg);
        if (dist >= halfWidthDeg)
            return 0.0f;
        const float x = dist / halfWidthDeg;
        return 0.5f * (1.0f + std::cos(kPi * x));
    };
    const float redWeight = bandWeight(27.0f, 22.0f);
    const float blueWeight = bandWeight(264.0f, 28.0f);
    const float tighten = std::max(redWeight, blueWeight);
    constexpr float kRedBlueTightCap = 0.148f;
    return baseMaxChroma + (kRedBlueTightCap - baseMaxChroma) * tighten;
}

struct RoleSpec {
    float targetLc = 64.0f;
    float maxChroma = 0.175f;
};

RoleSpec roleSpecFor(ColorContrastRole role, const BackdropContrastContext& backdrop) {
    const float spread = std::clamp(backdrop.spread, 0.0f, 1.0f);
    switch (role) {
    case ColorContrastRole::LyricPrimary: {
        float lc = 64.0f + spread * 10.0f;
        if (backdrop.hasTextOutline)
            lc -= 8.0f;
        return {std::clamp(lc, 52.0f, 74.0f), 0.175f};
    }
    case ColorContrastRole::UiAccent:
        return {std::clamp(50.0f + spread * 8.0f, 46.0f, 60.0f), 0.21f};
    case ColorContrastRole::GraphicAccent:
        return {std::clamp(38.0f + spread * 6.0f, 35.0f, 48.0f), 0.24f};
    case ColorContrastRole::SurfaceTint:
        return {0.0f, 0.15f};
    }
    return {};
}

D2D1_COLOR_F solveOklchContrast(const Oklch& seedLch, float bgY, bool preferDark, float targetLc,
                                float maxChroma, float alpha) {
    const bool achromatic = seedLch.c < kAchromaticChromaThreshold;
    const float clampedChroma = achromatic ? 0.0f : std::min(seedLch.c, maxChroma);
    const float hue = achromatic ? 0.0f : seedLch.h;

    auto evaluate = [&](float l, float c) {
        const D2D1_COLOR_F candidate =
            oklabToSrgbGamutMapped(oklchToOklab({std::clamp(l, 0.0f, 1.0f), c, hue}), alpha);
        const float lc = apcaContrast(candidate, bgY);
        const float signedLc = preferDark ? lc : -lc;
        return std::pair<D2D1_COLOR_F, float>{candidate, signedLc};
    };

    // 原始亮度若已满足极性与对比度目标，只保留柔和的彩度护栏，尽量不改动专辑原色。
    const auto [initialColor, initialLc] = evaluate(seedLch.l, clampedChroma);
    if (initialLc >= targetLc)
        return initialColor;

    // 向目标极性方向二分查找离原亮度最近的可读解（浅底压暗、深底提亮）。
    const float extremeL = preferDark ? 0.0f : 1.0f;
    const auto [extremeColor, extremeLc] = evaluate(extremeL, clampedChroma);
    if (extremeLc < targetLc) {
        // 极端中灰背景连端点都略低于目标时，在极性边界取最高对比度色，并自然收敛到干净炭灰/雾白。
        const float fallbackL = preferDark ? 0.08f : 0.96f;
        const float fallbackC = achromatic ? 0.0f : std::min(clampedChroma, 0.04f);
        return evaluate(fallbackL, fallbackC).first;
    }

    float lo = preferDark ? extremeL : seedLch.l;
    float hi = preferDark ? seedLch.l : extremeL;
    D2D1_COLOR_F bestColor = extremeColor;
    for (int i = 0; i < 14; ++i) {
        const float mid = (lo + hi) * 0.5f;
        const auto [color, lc] = evaluate(mid, clampedChroma);
        if (preferDark) {
            // 浅底压暗：L 越小对比度越高，尽量保住更高的 L（贴近原色）。
            if (lc >= targetLc) {
                bestColor = color;
                lo = mid;
            } else {
                hi = mid;
            }
        } else {
            // 深底提亮：L 越大对比度越高，尽量保住更低的 L（贴近原色）。
            if (lc >= targetLc) {
                bestColor = color;
                hi = mid;
            } else {
                lo = mid;
            }
        }
    }
    return bestColor;
}

} // namespace

float srgbToLinear(float channel) {
    channel = std::clamp(channel, 0.0f, 1.0f);
    return channel <= 0.04045f ? channel / 12.92f : std::pow((channel + 0.055f) / 1.055f, 2.4f);
}

float linearToSrgb(float channel) {
    channel = std::clamp(channel, 0.0f, 1.0f);
    return channel <= 0.0031308f ? 12.92f * channel
                                 : 1.055f * std::pow(channel, 1.0f / 2.4f) - 0.055f;
}

D2D1_COLOR_F colorFromRef(COLORREF color, float alpha) {
    return D2D1::ColorF(GetRValue(color) / 255.0f, GetGValue(color) / 255.0f,
                        GetBValue(color) / 255.0f, std::clamp(alpha, 0.0f, 1.0f));
}

COLORREF colorToRef(const D2D1_COLOR_F& color) {
    const auto channel = [](float value) -> BYTE {
        return static_cast<BYTE>(std::clamp(std::lround(value * 255.0f), 0L, 255L));
    };
    return RGB(channel(color.r), channel(color.g), channel(color.b));
}

Oklab srgbToOklab(const D2D1_COLOR_F& color) {
    const float r = srgbToLinear(color.r);
    const float g = srgbToLinear(color.g);
    const float b = srgbToLinear(color.b);
    const float l = 0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b;
    const float m = 0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b;
    const float s = 0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b;
    const float lCbrt = std::cbrt(l);
    const float mCbrt = std::cbrt(m);
    const float sCbrt = std::cbrt(s);
    return {
        0.2104542553f * lCbrt + 0.7936177850f * mCbrt - 0.0040720468f * sCbrt,
        1.9779984951f * lCbrt - 2.4285922050f * mCbrt + 0.4505937099f * sCbrt,
        0.0259040371f * lCbrt + 0.7827717662f * mCbrt - 0.8086757660f * sCbrt,
    };
}

D2D1_COLOR_F oklabToSrgb(const Oklab& lab, float alpha) {
    const LinearRgb rgb = oklabToLinearRgb(lab);
    return D2D1::ColorF(linearToSrgb(rgb.r), linearToSrgb(rgb.g), linearToSrgb(rgb.b),
                        std::clamp(alpha, 0.0f, 1.0f));
}

D2D1_COLOR_F oklabToSrgbGamutMapped(const Oklab& lab, float alpha) {
    const float clampedL = std::clamp(lab.l, 0.0f, 1.0f);
    if (clampedL <= 0.0f)
        return D2D1::ColorF(0.0f, 0.0f, 0.0f, std::clamp(alpha, 0.0f, 1.0f));
    if (clampedL >= 1.0f)
        return D2D1::ColorF(1.0f, 1.0f, 1.0f, std::clamp(alpha, 0.0f, 1.0f));

    const Oklab target{clampedL, lab.a, lab.b};
    const LinearRgb direct = oklabToLinearRgb(target);
    if (inSrgbGamut(direct)) {
        return D2D1::ColorF(linearToSrgb(direct.r), linearToSrgb(direct.g), linearToSrgb(direct.b),
                            std::clamp(alpha, 0.0f, 1.0f));
    }

    // 保持 L 与色相不变，二分收缩彩度直到刚好落回 sRGB 立方体，防止通道硬截断引起色相漂移。
    float lo = 0.0f;
    float hi = 1.0f;
    LinearRgb best = oklabToLinearRgb({clampedL, 0.0f, 0.0f});
    for (int i = 0; i < 14; ++i) {
        const float mid = (lo + hi) * 0.5f;
        const LinearRgb candidate = oklabToLinearRgb({clampedL, lab.a * mid, lab.b * mid});
        if (inSrgbGamut(candidate)) {
            best = candidate;
            lo = mid;
        } else {
            hi = mid;
        }
    }
    return D2D1::ColorF(linearToSrgb(best.r), linearToSrgb(best.g), linearToSrgb(best.b),
                        std::clamp(alpha, 0.0f, 1.0f));
}

Oklch oklabToOklch(const Oklab& lab) {
    const float c = std::sqrt(lab.a * lab.a + lab.b * lab.b);
    const float h = c > 1e-6f ? std::atan2(lab.b, lab.a) : 0.0f;
    return {lab.l, c, h};
}

Oklab oklchToOklab(const Oklch& lch) {
    return {lch.l, lch.c * std::cos(lch.h), lch.c * std::sin(lch.h)};
}

float apcaLuminance(const D2D1_COLOR_F& color) {
    const float r = std::pow(std::clamp(color.r, 0.0f, 1.0f), 2.4f);
    const float g = std::pow(std::clamp(color.g, 0.0f, 1.0f), 2.4f);
    const float b = std::pow(std::clamp(color.b, 0.0f, 1.0f), 2.4f);
    return 0.2126729f * r + 0.7151522f * g + 0.0721750f * b;
}

float apcaLuminance(COLORREF color) { return apcaLuminance(colorFromRef(color)); }

float apcaContrast(float textY, float bgY) {
    const float txt = softClampY(textY);
    const float bg = softClampY(bgY);
    if (std::fabs(bg - txt) < kApcaDeltaYMin)
        return 0.0f;

    if (bg > txt) {
        const float sapc =
            (std::pow(bg, kApcaNormBg) - std::pow(txt, kApcaNormTxt)) * kApcaScaleBoW;
        return sapc < kApcaLoClip ? 0.0f : (sapc - kApcaLoBoWOffset) * 100.0f;
    }

    const float sapc =
        (std::pow(bg, kApcaRevBg) - std::pow(txt, kApcaRevTxt)) * kApcaScaleWoB;
    return sapc > -kApcaLoClip ? 0.0f : (sapc + kApcaLoWoBOffset) * 100.0f;
}

float apcaContrast(const D2D1_COLOR_F& textColor, float bgY) {
    return apcaContrast(apcaLuminance(textColor), bgY);
}

bool prefersDarkTextOnBackdrop(float bgY, std::optional<bool> previousPreferDark) {
    const float clampedBg = std::clamp(bgY, 0.0f, 1.0f);
    const float darkScore = std::fabs(apcaContrast(0.0f, clampedBg));
    const float lightScore = std::fabs(apcaContrast(1.0f, clampedBg));
    if (previousPreferDark.has_value()) {
        if (*previousPreferDark)
            return !(lightScore > darkScore + kPolarityHysteresisLc);
        return darkScore > lightScore + kPolarityHysteresisLc;
    }
    return darkScore > lightScore;
}

bool resolvePreferDarkText(const BackdropContrastContext& backdrop) {
    if (backdrop.lockPolarity && backdrop.preferDarkText.has_value())
        return *backdrop.preferDarkText;
    return prefersDarkTextOnBackdrop(backdrop.luminance, backdrop.preferDarkText);
}

float blendBackdropLuminance(float baseY, const D2D1_COLOR_F& overlay) {
    const float alpha = std::clamp(overlay.a, 0.0f, 1.0f);
    if (alpha <= 0.0f)
        return std::clamp(baseY, 0.0f, 1.0f);
    // Direct2D 目标为 sRGB 预乘合成，约等价于 gamma≈2（sqrt(Y) 空间）线性混合。
    const float baseRoot = std::sqrt(std::clamp(baseY, 0.0f, 1.0f));
    const float overlayY = 0.2126f * srgbToLinear(overlay.r) + 0.7152f * srgbToLinear(overlay.g) +
                           0.0722f * srgbToLinear(overlay.b);
    const float overlayRoot = std::sqrt(std::clamp(overlayY, 0.0f, 1.0f));
    const float blendedRoot = baseRoot * (1.0f - alpha) + overlayRoot * alpha;
    return std::clamp(blendedRoot * blendedRoot, 0.0f, 1.0f);
}

D2D1_COLOR_F adaptColorForBackdrop(COLORREF seed, const BackdropContrastContext& backdrop,
                                   ColorContrastRole role, float alpha) {
    const D2D1_COLOR_F seedColor = colorFromRef(seed, alpha);
    const Oklch seedLch = oklabToOklch(srgbToOklab(seedColor));
    const float bgY = std::clamp(backdrop.luminance, 0.0f, 1.0f);
    const bool preferDark = resolvePreferDarkText(backdrop);
    const RoleSpec spec = roleSpecFor(role, backdrop);

    if (role == ColorContrastRole::SurfaceTint) {
        // 背景叠色与进度条底色不套前景文字对比度，仅收敛极端明度与高饱和荧光感，
        // 避免极白封面把暗磨砂洗灰或高饱和色把卡片底板染脏。
        const bool achromatic = seedLch.c < kAchromaticChromaThreshold;
        const float minL = preferDark ? 0.36f : 0.30f;
        const float maxL = preferDark ? 0.68f : 0.62f;
        const float l = std::clamp(seedLch.l, minL, maxL);
        const float c = achromatic ? 0.0f : std::min(seedLch.c, spec.maxChroma);
        return oklabToSrgbGamutMapped(oklchToOklab({l, c, achromatic ? 0.0f : seedLch.h}), alpha);
    }

    const float maxChroma = hueChromaGuard(seedLch.h, spec.maxChroma, role);
    return solveOklchContrast(seedLch, bgY, preferDark, spec.targetLc, maxChroma, alpha);
}

COLORREF adaptColorRefForBackdrop(COLORREF seed, const BackdropContrastContext& backdrop,
                                  ColorContrastRole role) {
    return colorToRef(adaptColorForBackdrop(seed, backdrop, role, 1.0f));
}

std::pair<D2D1_COLOR_F, D2D1_COLOR_F>
adaptGradientEndpoints(const D2D1_COLOR_F& base, const BackdropContrastContext& backdrop,
                       ColorContrastRole role) {
    const Oklch baseLch = oklabToOklch(srgbToOklab(base));
    const float bgY = std::clamp(backdrop.luminance, 0.0f, 1.0f);
    const bool preferDark = resolvePreferDarkText(backdrop);
    const RoleSpec spec = roleSpecFor(role, backdrop);
    const float maxChroma = hueChromaGuard(baseLch.h, spec.maxChroma, role);
    const bool achromatic = baseLch.c < kAchromaticChromaThreshold;
    const float c = achromatic ? 0.0f : std::min(baseLch.c, maxChroma);
    const float h = achromatic ? 0.0f : baseLch.h;

    // 弱端底线比主色目标放宽约 20 Lc，确保可读的同时留出明显的上下层次。
    const float weakEndLc = std::max(36.0f, spec.targetLc - 20.0f);
    const float baseSignedLc = preferDark ? apcaContrast(base, bgY) : -apcaContrast(base, bgY);

    // 按深浅极性非对称拉开两端明度并轻微调整彩度，使靠近背景的一端通透、远离背景的一端扎实。
    float bottomL = 0.0f;
    float topL = 0.0f;
    float bottomC = 0.0f;
    float topC = 0.0f;
    if (preferDark) {
        bottomL = std::max(std::min(baseLch.l, 0.14f), baseLch.l - 0.16f);
        topL = std::min(0.96f, baseLch.l + 0.22f);
        bottomC = achromatic ? 0.0f : std::min(maxChroma, c * 0.95f);
        topC = achromatic ? 0.0f : std::min(maxChroma, c * 1.15f);
    } else {
        bottomL = std::max(0.06f, baseLch.l - 0.20f);
        topL = std::min(0.98f, baseLch.l + 0.18f);
        bottomC = achromatic ? 0.0f : std::min(maxChroma, c * 1.15f);
        topC = achromatic ? 0.0f : std::min(maxChroma, c * 0.92f);
    }

    D2D1_COLOR_F bottom = oklabToSrgbGamutMapped(oklchToOklab({bottomL, bottomC, h}), base.a);
    D2D1_COLOR_F top = oklabToSrgbGamutMapped(oklchToOklab({topL, topC, h}), base.a);
    // 仅当基色本身满足最低可读极性时约束弱端，避免浅底高亮自定义色被压暗造成渐变上下倒置。
    if (baseSignedLc >= 36.0f) {
        const float effectiveWeakLc =
            baseSignedLc < weakEndLc ? std::max(30.0f, baseSignedLc - 12.0f) : weakEndLc;
        if (preferDark) {
            // 浅底深字时保护上端不发虚；若上端被压回导致跨度不足，适当补偿压深下端。
            top = solveOklchContrast({topL, topC, h}, bgY, true, effectiveWeakLc, maxChroma,
                                     base.a);
            const float topGain = std::max(0.0f, oklabToOklch(srgbToOklab(top)).l - baseLch.l);
            if (topGain < 0.16f) {
                bottomL = std::max(std::min(baseLch.l, 0.10f), bottomL - (0.16f - topGain) * 0.5f);
                bottom = oklabToSrgbGamutMapped(oklchToOklab({bottomL, bottomC, h}), base.a);
            }
        } else {
            // 深底浅字时保护下端不融底；若下端被提回导致跨度不足，适当补偿提亮上端。
            bottom = solveOklchContrast({bottomL, bottomC, h}, bgY, false, effectiveWeakLc,
                                        maxChroma, base.a);
            const float bottomGain =
                std::max(0.0f, baseLch.l - oklabToOklch(srgbToOklab(bottom)).l);
            if (bottomGain < 0.16f) {
                topL = std::min(0.98f, topL + (0.16f - bottomGain) * 0.5f);
                top = oklabToSrgbGamutMapped(oklchToOklab({topL, topC, h}), base.a);
            }
        }
    }
    return {bottom, top};
}

} // namespace graphics
