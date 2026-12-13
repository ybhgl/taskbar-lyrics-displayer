#pragma once

#include "model/display_types.h"

#include <cstdint>
#include <optional>
#include <vector>

#include <windows.h>

struct AlbumColors {
    // 已播放歌词等文字使用的主色：取最高频色后只做亮度钳制，保持封面原本的色相与饱和度。
    COLORREF dominant{};
    // 动态凝光背景使用的多色调色板：按面积挑选差异明显的颜色并调成适合发光的明度。
    AlbumPalette palette{};
};

// 从封面图片字节流（PNG/JPEG）一次统计出主色与凝光调色板。
std::optional<AlbumColors> extractAlbumColors(const std::vector<uint8_t>& imageBytes);

// 由单一颜色按色相与明度偏移推导凝光调色板，用于尚无专辑色时的强调色。
AlbumPalette deriveAlbumPalette(COLORREF base);
