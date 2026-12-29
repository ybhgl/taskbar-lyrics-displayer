#pragma once
#include "model/display_types.h"
#include "lyric/lyric_types.h"
#include "ui/lyric_effects.h"
#include "ui/lyric_star.h"
#include "ui/taskbar/animation_clock.h"
#include "ui/taskbar/karaoke_timeline.h"
#include "ui/taskbar/lyric_easter_eggs.h"
#include "ui/taskbar/word_wave_renderer.h"
#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <array>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>
#include <utility>

struct LyricEffectsContext {
    ID2D1DeviceContext* target = nullptr;
    const std::vector<LyricLine>* lines = nullptr;
    uint32_t effects{};
    bool easterEggs{};
    LyricEggFestival festival = LyricEggFestival::None;
    bool animations{};
    DisplayScene scene{};
    int currentLine{};
    int outgoingLine{};
    IDWriteTextLayout* currentLayout{};
    IDWriteTextLayout* outgoingLayout{};
    float width{};
    float outgoingWidth{};
    int64_t positionMs{};
    bool outgoingDoubleLine{};
    float compactHeight{};
    bool doubleLineEnabled{};
    bool songInfoAbove{}; // 歌曲信息叠放在歌词上方或旁边，没有星尘需要的空间
    D2D1_COLOR_F color{49.0f / 255.0f, 194.0f / 255.0f, 124.0f / 255.0f, 1.0f};
    bool glow{};
    bool outline{};
    float fontSize{};
    ID2D1Brush* outlineBrush{};
    bool playing = false;
    bool minimal = false;
    bool stopped = false;
    bool vertical = false;
    bool currentDoubleLine = false;
};

// Layout 仅借用；布局重建前清理缓存，特效拥有自己的几何和离屏资源。
class LyricEffectsRenderer {
    // tokens 的横向坐标按行宽归一化到 [0, 1]。
    struct LyricFxSource {
        const IDWriteTextLayout* layout = nullptr;
        int line = -1;
        std::vector<KaraokeSpan> tokens;
    };
    struct LyricFxPoint {
        D2D1_POINT_2F center{};
        D2D1_POINT_2F edge{};
        D2D1_RECT_F box{};
        bool valid = false;
    };
    struct LyricFxGeometry {
        int line = -1;
        float width = 0;
        float height = 0;
        float rangeStart = 0;
        float rangeSize = 1;
        bool vertical = false;
        std::vector<LyricFxPoint> tokens;
        LyricFxPoint starAnchor{};
        Microsoft::WRL::ComPtr<ID2D1Bitmap> glyphMask;
        Microsoft::WRL::ComPtr<ID2D1BitmapRenderTarget> glyphTarget;
    };

public:
    // 逐字弹入的当前字：left/right 为布局内横向坐标，scale 为本帧缩放。
    struct LyricPop {
        float left = 0.0f;
        float right = 0.0f;
        float scale = 1.0f;
    };
    static float starRadius(float fontSize);
    void setContext(const LyricEffectsContext& context) { context_ = context; }
    bool consumeRedraw() { return std::exchange(redraw_, false); }
    void createBrushes();
    void updateColor(const D2D1_COLOR_F& color);
    void discardDeviceResources();
    bool lyricEffectEnabled(LyricEffect effect) const;
    void syncLyricEffectClock(int64_t position, bool playing, bool reset = false);
    bool lyricEffectsAnimating() const;
    void clearLyricEffectGeometry();
    bool lyricStarEnabled(int lineIndex) const;
    bool wordWaveEnabled(int lineIndex) const;
    bool prepareWordWave(IDWriteTextLayout* layout, int lineIndex);
    void drawWordWaveText(D2D1_POINT_2F origin, ID2D1Brush* brush) const;
    void drawEasterEggs(D2D1_RECT_F viewport);
    std::optional<LyricPop> lyricPop(int lineIndex, float width);
    const std::vector<KaraokeSpan>& lyricEffectTokens(int lineIndex);
    float lyricEffectProgress(int lineIndex);
    LyricFxGeometry& lyricEffectGeometry(IDWriteTextLayout* layout, int lineIndex, float width,
                                         float height, bool vertical, float rangeStart,
                                         float rangeSize);
    void ensureLyricGlyphMask(IDWriteTextLayout* layout, LyricFxGeometry& geometry);
    void drawLyricOverlay(IDWriteTextLayout* layout, int lineIndex, float x, float y, float width,
                          float height, bool vertical, float opacity, float progress,
                          bool foreground, float rangeStart = 0.0f, float rangeSize = 1.0f);

private:
    float lyricStarRadius() const { return starRadius(context_.fontSize); }
    bool timedEffectLine(int lineIndex) const;
    void drawGlyphs(IDWriteTextLayout* layout, LyricFxGeometry& geometry, bool wave,
                    D2D1_POINT_2F origin, D2D1_RECT_F clip, ID2D1Brush* brush);
    void rebuildFollowBrush(ID2D1DeviceContext* rt, const D2D1_COLOR_F& base);
    void rebuildSpotlightBrush(ID2D1DeviceContext* rt, const D2D1_COLOR_F& base);
    LyricEffectsContext context_;
    bool redraw_ = false;
    void requestFrame() { redraw_ = true; }
    static ULONGLONG monotonicNowMs() { return taskbar_detail::monotonicNowMs(); }
    ID2D1DeviceContext* drawTarget() const { return context_.target; }
    int64_t lyricFxEmitFromMs_ = 0;
    int64_t lyricEggEmitFromMs_ = 0;
    int64_t lyricFxLastPositionMs_ = -1;
    ULONGLONG lyricFxLastClockMs_ = 0;
    ULONGLONG lyricFxPauseMs_ = 0;
    bool lyricFxPlaying_ = false;
    std::array<LyricFxSource, 2> lyricFxSources_{};
    std::unordered_map<const IDWriteTextLayout*, std::unique_ptr<LyricFxGeometry>> lyricFxGeometry_;
    LyricStarShape lyricStar_;
    WordWaveRenderer wordWave_;
    LyricEasterEggs easterEggs_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushLyricFx_;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> brushLyricFollow_;
    Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> brushSpotlight_;
    bool followBrushDirty_ = false;
    bool spotlightBrushDirty_ = false;
    // 长音辉光沿演唱方向两端的透明度渐隐，起止点每次绘制按字框设置。
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> brushGlowFadeIn_, brushGlowFadeOut_;
};
