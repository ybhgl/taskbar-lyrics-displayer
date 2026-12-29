#pragma once

#include "model/display_types.h"

#include <cstdint>
#include <optional>
#include <vector>

#include <windows.h>

struct AlbumColors {
    // 封面原始主色种子：保留真实色相、彩度与明暗倾向，由各渲染端按背景明暗做 APCA 对比度约束。
    COLORREF dominant{};
    // 动态凝光背景使用的多色调色板：按面积挑选差异明显的颜色并在 Oklch 下调成适合发光的明度。
    AlbumPalette palette{};
};

// 从封面图片字节流（PNG/JPEG）一次统计出主色与凝光调色板。
std::optional<AlbumColors> extractAlbumColors(const std::vector<uint8_t>& imageBytes);

// 由单一颜色按色相与明度偏移推导凝光调色板，用于尚无专辑色时的强调色。
AlbumPalette deriveAlbumPalette(COLORREF base);
