#include "util/dominant_color.h"
#include "graphics/color_contrast.h"

// WIN32_LEAN_AND_MEAN 下 windows.h 不含 COM 声明，gdiplus.h 依赖的 IStream/PROPID 需要 objidl.h 提供
#include <objidl.h>
#include <gdiplus.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>

namespace {

// RGB 各通道量化到 4 bit，共 4096 桶
constexpr int kBucketCount = 4096;

// 凝光调色板在 Oklch 空间收敛至可发光又不刺眼的感知明度带，并为有色相的颜色补足彩度。
constexpr float kPi = 3.14159265358979323846f;
constexpr float kGlowMinOklchL = 0.48f;
constexpr float kGlowMaxOklchL = 0.72f;
constexpr float kGlowChromaticC = 0.035f;
constexpr float kGlowMinChromaticC = 0.11f;
constexpr float kGlowMaxChromaticC = 0.21f;

// 桶中心 RGB 欧氏距离的平方下限，约等于各通道相差 3~4 个量化桶。
constexpr int kPaletteMinDistanceSq = 56 * 56;
constexpr int kChromaticChroma = 24;

COLORREF bucketColor(int index) {
    return RGB((((index >> 8) & 0xF) << 4) + 8, (((index >> 4) & 0xF) << 4) + 8,
               ((index & 0xF) << 4) + 8);
}

int colorChroma(COLORREF color) {
    const int r = GetRValue(color), g = GetGValue(color), b = GetBValue(color);
    return std::max({r, g, b}) - std::min({r, g, b});
}

int colorDistanceSq(COLORREF a, COLORREF b) {
    const int dr = GetRValue(a) - GetRValue(b);
    const int dg = GetGValue(a) - GetGValue(b);
    const int db = GetBValue(a) - GetBValue(b);
    return dr * dr + dg * dg + db * db;
}

// step 为 0 时只把颜色调成发光色调；其余槽位在 Oklch 空间做等感知色相与明度偏移。
COLORREF glowTone(COLORREF color, size_t step) {
    constexpr float kHueShiftDeg[] = {0.0f, 22.0f, -22.0f, 40.0f};
    constexpr float kLightnessShift[] = {0.0f, -0.05f, 0.05f, 0.0f};
    graphics::Oklch lch = graphics::oklabToOklch(graphics::srgbToOklab(graphics::colorFromRef(color)));
    const size_t slot = step % std::size(kHueShiftDeg);
    lch.h += kHueShiftDeg[slot] * (kPi / 180.0f);
    if (lch.c >= kGlowChromaticC)
        lch.c = std::clamp(lch.c, kGlowMinChromaticC, kGlowMaxChromaticC);
    else
        lch.c = 0.0f;
    lch.l = std::clamp(lch.l + kLightnessShift[slot], kGlowMinOklchL, kGlowMaxOklchL);
    return graphics::colorToRef(graphics::oklabToSrgbGamutMapped(graphics::oklchToOklab(lch)));
}

AlbumPalette buildGlowPalette(const uint32_t* buckets, int bucketCount, COLORREF fallback) {
    std::vector<int> order;
    uint32_t total = 0;
    for (int i = 0; i < bucketCount; ++i) {
        if (buckets[i] == 0)
            continue;
        order.push_back(i);
        total += buckets[i];
    }
    std::sort(order.begin(), order.end(),
              [buckets](int a, int b) { return buckets[a] > buckets[b]; });

    AlbumPalette palette{};
    size_t picked = 0;
    // 先挑有色相的颜色，再用面积更大的中性色补位；相近颜色只保留面积最大的一个。
    auto pick = [&](bool chromaticOnly, uint32_t minCount) {
        for (int index : order) {
            if (picked >= palette.size() || buckets[index] < minCount)
                return;
            const COLORREF color = bucketColor(index);
            if (chromaticOnly && colorChroma(color) < kChromaticChroma)
                continue;
            const auto pickedEnd = palette.begin() + static_cast<std::ptrdiff_t>(picked);
            const bool distinct =
                std::all_of(palette.begin(), pickedEnd, [color](COLORREF chosen) {
                    return colorDistanceSq(chosen, color) >= kPaletteMinDistanceSq;
                });
            if (distinct)
                palette[picked++] = color;
        }
    };
    pick(true, std::max(1u, total / 100));
    pick(false, std::max(1u, total / 50));
    if (picked == 0)
        return deriveAlbumPalette(fallback);

    const size_t sourceCount = picked;
    for (size_t i = 0; i < sourceCount; ++i)
        palette[i] = glowTone(palette[i], 0);
    for (size_t i = sourceCount; i < palette.size(); ++i)
        palette[i] = glowTone(palette[i % sourceCount], i);
    return palette;
}

} // namespace

AlbumPalette deriveAlbumPalette(COLORREF base) {
    AlbumPalette palette{};
    for (size_t i = 0; i < palette.size(); ++i)
        palette[i] = glowTone(base, i);
    return palette;
}

std::optional<AlbumColors> extractAlbumColors(const std::vector<uint8_t>& imageBytes) {
    if (imageBytes.empty())
        return std::nullopt;

    HGLOBAL hglobal = GlobalAlloc(GHND, imageBytes.size());
    if (!hglobal)
        return std::nullopt;
    void* ptr = GlobalLock(hglobal);
    if (ptr) {
        memcpy(ptr, imageBytes.data(), imageBytes.size());
        GlobalUnlock(hglobal);
    }
    IStream* stream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(hglobal, TRUE, &stream)) || !stream) {
        GlobalFree(hglobal);
        return std::nullopt;
    }

    Gdiplus::Bitmap bitmap(stream);
    if (bitmap.GetLastStatus() != Gdiplus::Ok) {
        stream->Release();
        return std::nullopt;
    }
    const UINT w = bitmap.GetWidth(), h = bitmap.GetHeight();
    if (w == 0 || h == 0) {
        stream->Release();
        return std::nullopt;
    }
    Gdiplus::BitmapData data{};
    Gdiplus::Rect rect(0, 0, static_cast<INT>(w), static_cast<INT>(h));
    if (bitmap.LockBits(&rect, Gdiplus::ImageLockModeRead, PixelFormat32bppPARGB, &data) !=
        Gdiplus::Ok) {
        stream->Release();
        return std::nullopt;
    }

    // 降采样：总量控制在约 64x64，大图也能瞬间统计完
    const UINT stepX = std::max(1u, w / 64);
    const UINT stepY = std::max(1u, h / 64);
    uint32_t buckets[kBucketCount] = {};
    const auto* base = static_cast<const uint8_t*>(data.Scan0);
    for (UINT y = 0; y < h; y += stepY) {
        const uint8_t* row = base + y * data.Stride;
        for (UINT x = 0; x < w; x += stepX) {
            const uint8_t* px = row + x * 4; // BGRA
            const uint8_t b = px[0], g = px[1], r = px[2], a = px[3];
            if (a < 32) // 跳过近透明像素
                continue;
            const int idx = (r >> 4) << 8 | (g >> 4) << 4 | (b >> 4);
            ++buckets[idx];
        }
    }
    bitmap.UnlockBits(&data);
    stream->Release();

    uint32_t total = 0;
    for (int i = 0; i < kBucketCount; ++i)
        total += buckets[i];
    if (total == 0)
        return std::nullopt;

    int best = -1;
    uint32_t bestCount = 0;
    int chromaticBest = -1;
    double chromaticBestScore = 0.0;
    const uint32_t minChromaticCount = std::max(1u, total / 250);
    for (int i = 0; i < kBucketCount; ++i) {
        const uint32_t count = buckets[i];
        if (count == 0)
            continue;
        if (count > bestCount) {
            bestCount = count;
            best = i;
        }

        // 浅色/暗色封面常有大面积中性留白。优先在具备一定面积且有明显色相的桶中
        // 按面积与彩度综合选主色，保留封面真实氛围倾向；具体对比度留给渲染端按背景 APCA 约束。
        const COLORREF color = bucketColor(i);
        const int chroma = colorChroma(color);
        if (chroma >= kChromaticChroma && count >= minChromaticCount) {
            const double chromaBoost =
                1.0 + std::clamp(static_cast<double>(chroma - kChromaticChroma) / 96.0, 0.0, 0.8);
            const double score = static_cast<double>(count) * chromaBoost;
            if (score > chromaticBestScore) {
                chromaticBestScore = score;
                chromaticBest = i;
            }
        }
    }
    if (chromaticBest >= 0)
        best = chromaticBest;
    if (best < 0)
        return std::nullopt;

    // 保留原始桶中心作为种子色：极白、极黑及高饱和封面交由各展示表面按 APCA 自适应约束。
    const COLORREF dominant = bucketColor(best);
    return AlbumColors{dominant, buildGlowPalette(buckets, kBucketCount, dominant)};
}
