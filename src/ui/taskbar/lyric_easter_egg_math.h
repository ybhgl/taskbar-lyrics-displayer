#pragma once

#include <d2d1.h>
#include <cstdint>

// 彩蛋绘制共用的确定性随机与曲线采样，仅供 lyric_easter_egg*.cpp 使用。
namespace lyric_egg_math {

inline constexpr float kPi = 3.14159265358979323846f;

// 固定种子决定一次彩蛋的构图，不在每次重绘时重新随机生成对象。
inline float variation(uint32_t seed, uint32_t index) {
    uint32_t value = seed ^ ((index + 1) * 0x9e3779b9u);
    value ^= value >> 16;
    value *= 0x7feb352du;
    value ^= value >> 15;
    return static_cast<float>(value & 65535u) / 65535.0f;
}

inline D2D1_POINT_2F cubic(D2D1_POINT_2F a, D2D1_POINT_2F b, D2D1_POINT_2F c,
                           D2D1_POINT_2F d, float t) {
    const float s = 1 - t;
    return {s * s * s * a.x + 3 * s * s * t * b.x + 3 * s * t * t * c.x + t * t * t * d.x,
            s * s * s * a.y + 3 * s * s * t * b.y + 3 * s * t * t * c.y + t * t * t * d.y};
}

} // namespace lyric_egg_math
