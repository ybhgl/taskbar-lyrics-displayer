#pragma once
#include "graphics/color_contrast.h"
#include "ui/taskbar/lyric_typesetter.h"
#include "ui/taskbar/lyric_effects_renderer.h"
#include "ui/taskbar/text_effects_cache.h"
#include <d2d1_1.h>
#include <optional>
#include <wrl/client.h>

struct LyricTextDrawContext {
    ID2D1DeviceContext* target;
    const LyricTypesetter::Resources* resources;
    LyricEffectsRenderer& effects;
    UINT dpi;
    float fontSize, width, starTextShift;
    int currentLine, outgoingLine;
    uint32_t effectsMask;
    bool playedGradient = false;
    D2D1_COLOR_F playedColor{49.0f / 255.0f, 194.0f / 255.0f, 124.0f / 255.0f, 1.0f};
    bool playedColorAnimating = false;
    ID2D1Brush* playedTextBrush = nullptr;
    bool liquidFill = false;
    float liquidPhase = 0.0f;
    graphics::BackdropContrastContext backdropContrast{};
};

// 独占文字离屏缓存、渐隐画刷和裁剪层；输入只在当前同步绘制期间借用。
class LyricTextRenderer {
    struct VerticalEdgeFades {
        float outBand = 0.0f;      // 滚出侧可视区内羽化宽度，0 表示不渐隐
        float inBand = 0.0f;       // 滚入侧可视区内羽化宽度（无外借留白时启用）
        float borrowExtend = 0.0f; // 滚入侧向可视区外借用的留白羽化宽度
        bool outAtTop = false;     // 滚出侧是否在可视区顶部
        bool inAtTop = false;      // 滚入侧是否在可视区顶部
    };

public:
    ID2D1Bitmap* textFxBitmap(const LyricTextDrawContext& context, IDWriteTextLayout* layout,
                              float textW, float textH, ID2D1Brush* brush, ID2D1Brush* outline,
                              ID2D1Brush* glow);
    void drawScrollingText(const LyricTextDrawContext& context, IDWriteTextLayout* layout,
                           float textW, float textH, float areaW, float x, float y, float offset,
                           ID2D1Brush* brush, ID2D1Brush* outline = nullptr,
                           ID2D1Brush* glow = nullptr, ID2D1Brush* karaokeBrush = nullptr,
                           float karaokeX = 0.0f, float opacity = 1.0f,
                           LyricAlignment alignment = LyricAlignment::Center,
                           bool singleCopy = false, float rightExtend = 0.0f,
                           float leftFadeDip = 0.0f, float centerAnchor = -1.0f);
    void drawVerticalScrollingText(const LyricTextDrawContext& context, IDWriteTextLayout* layout,
                                   float textW, float textH, float areaH, float x, float y,
                                   float offset, ID2D1Brush* brush, ID2D1Brush* outline = nullptr,
                                   ID2D1Brush* glow = nullptr, ID2D1Brush* karaokeBrush = nullptr,
                                   float karaokeX = 0.0f, float opacity = 1.0f,
                                   LyricAlignment alignment = LyricAlignment::Center,
                                   bool singleCopy = false, bool rotated = false,
                                   float topExtend = 0.0f, float bottomExtend = 0.0f,
                                   bool skipSlotClip = false, float slotY = -1.0f,
                                   int effectLine = -1, float effectRangeStart = 0.0f,
                                   float effectRangeSize = 1.0f, float effectProgress = -1.0f,
                                   bool scrollUp = false);
    void drawVerticalLyricParts(const LyricTextDrawContext& context,
                                const std::vector<VerticalLyricPart>& parts, float blockH,
                                float areaH, float railW, float y, float offset, ID2D1Brush* brush,
                                ID2D1Brush* outline = nullptr, ID2D1Brush* glow = nullptr,
                                ID2D1Brush* karaokeBrush = nullptr, float karaokeProgress = 0.0f,
                                float opacity = 1.0f, bool singleCopy = false,
                                float topExtend = 0.0f, float bottomExtend = 0.0f,
                                float slotY = -1.0f, float railX = 0.0f, bool scrollUp = false);

    void createDeviceResources(ID2D1DeviceContext* target);
    void discardDeviceResources();
    void invalidate() { textEffectsCache_.invalidate(); }

private:
    ID2D1Brush* playedBrush(const LyricTextDrawContext& context, ID2D1Brush* solid,
                           D2D1_POINT_2F bottom, D2D1_POINT_2F top);
    ID2D1LinearGradientBrush* ensureLyricEdgeFadeBrush(const LyricTextDrawContext& context);
    ID2D1LinearGradientBrush* lyricEdgeFadeBrush(const LyricTextDrawContext& context, float x,
                                                 float band);
    ID2D1LinearGradientBrush* ensureLyricRightFadeBrush(const LyricTextDrawContext& context);
    ID2D1LinearGradientBrush* lyricRightFadeBrush(const LyricTextDrawContext& context,
                                                  float startX, float endX);
    VerticalEdgeFades verticalEdgeFades(bool outAtTop, float outOffset, float contentH,
                                        float areaH, bool dualCopy, float topExtend,
                                        float bottomExtend) const;
    ID2D1LinearGradientBrush* verticalOutFadeBrush(const LyricTextDrawContext& context, float edgeY,
                                                   float band, bool atTop);
    ID2D1LinearGradientBrush* verticalInFadeBrush(const LyricTextDrawContext& context,
                                                  float startY, float endY);
    ID2D1LinearGradientBrush* ensureLiquidMaskBrush(const LyricTextDrawContext& context);
    LyricTextEffectsCache textEffectsCache_;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> playedGradientBrush_;
    D2D1_COLOR_F playedGradientColor_{};
    float playedGradientBgLuminance_ = -1.0f;
    float playedGradientBgSpread_ = -1.0f;
    bool playedGradientOutline_ = false;
    std::optional<bool> playedGradientPreferDark_;
    bool playedGradientLockPolarity_ = false;
    bool playedGradientColorValid_ = false;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> lyricEdgeFadeBrush_, lyricRightFadeBrush_;
    Microsoft::WRL::ComPtr<ID2D1Layer> lyricEdgeFadeLayer_, lyricRightFadeLayer_;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> liquidMaskBrush_;
    Microsoft::WRL::ComPtr<ID2D1Layer> liquidLayer_;
};
