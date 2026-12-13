#pragma once
#include <d2d1.h>
#include <dwrite.h>
#include <array>
#include <cstdint>

// 歌词光晕/描边的 GPU 缓存，独立管理资源与失效代次。转场时新旧主行与透明歌词条的
// 新旧第二行可能同帧带效果，保留四个槽位，避免同帧布局互相驱逐。
class LyricTextEffectsCache {
public:
    LyricTextEffectsCache() = default;
    ~LyricTextEffectsCache() { clear(); }
    LyricTextEffectsCache(const LyricTextEffectsCache&) = delete;
    LyricTextEffectsCache& operator=(const LyricTextEffectsCache&) = delete;
    void clear();
    void invalidate() { ++textFxGen_; }
    // 成功时返回持有一份引用的 bitmap，调用方负责 Release。
    // brush 为空时只缓存光晕与描边，文字填充由调用方单独绘制。
    ID2D1Bitmap* bitmap(ID2D1RenderTarget* target, UINT dpi, IDWriteTextLayout* layout, float textW,
                        float textH, ID2D1Brush* brush, ID2D1Brush* outline, ID2D1Brush* glow);

private:
    struct TextFxCacheEntry {
        ID2D1BitmapRenderTarget* target = nullptr;
        const IDWriteTextLayout* layout = nullptr;
        ID2D1Brush* brush = nullptr;
        ID2D1Brush* outline = nullptr;
        ID2D1Brush* glow = nullptr;
        uint64_t generation = 0;
        uint64_t lastUse = 0;
        UINT dpi = 0;
        float w = 0.0f;
        float h = 0.0f;
        float pad = 0.0f;
    };
    std::array<TextFxCacheEntry, 4> textFxCaches_{};
    uint64_t textFxUse_ = 0;
    uint64_t textFxGen_ = 0;
};
