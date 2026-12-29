#pragma once

namespace graphics {

struct BackdropMetrics {
    float luminance = 0.0f; // 等效线性亮度 [0, 1]（含暗区惩罚）
    float spread = 0.0f;    // 明暗离散度 [0, 1]，高对比度花壁纸趋近 1
};

// 输入为紧密排列、每像素四字节的 BGRA 截图；保持窗口原有采样与线性化算法。
float backdropLuminance(const void* pixels, int width, int height);
// pixels 指向待采样区域左上角，rowStridePixels 为原始截图每行的像素数。
float backdropLuminance(const void* pixels, int width, int height, int rowStridePixels);

BackdropMetrics sampleBackdropMetrics(const void* pixels, int width, int height);
BackdropMetrics sampleBackdropMetrics(const void* pixels, int width, int height,
                                      int rowStridePixels);

} // namespace graphics
