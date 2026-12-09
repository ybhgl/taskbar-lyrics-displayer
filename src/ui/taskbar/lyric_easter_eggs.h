#pragma once

#include "lyric/lyric_types.h"
#include "ui/taskbar/lyric_city_landmarks.h"
#include <d2d1_1.h>
#include <wrl/client.h>
#include <array>
#include <optional>
#include <unordered_map>
#include <vector>

// 拥有彩蛋时间点和装饰轮廓；触发片段来自歌词行的 AI 判定，画刷和设备上下文仅在本次绘制期间借用。
class LyricEasterEggs {
public:
    // 仅清理布局和设备缓存，保留已触发动画。
    void clear();
    void resetPlayback(int64_t positionMs);
    void resetTriggerPosition(int64_t positionMs); // seek 重新定位触发游标，不改变动画进度。
    bool active() const;
    // festival 只改变已触发彩蛋的外观。
    void draw(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
              const LyricLine& line, int lineIndex, D2D1_RECT_F viewport,
              int64_t positionMs, int64_t emitFromMs, bool playing, LyricEggFestival festival);

private:
    using Kind = LyricEggKind;
    enum class Flag { China, HongKong, Macau, Count };
    static constexpr size_t kKindCount = static_cast<size_t>(Kind::Count);
    static constexpr int64_t kDurationMs = 2400;
    static float fade(float age);
    struct Cue {
        Kind kind;
        int64_t startMs;
        size_t textOffset;
        LyricCityLandmarks::City city = LyricCityLandmarks::City::Count;
    };
    struct Animation {
        uint64_t startedMs;
        uint32_t seed;
    };
    const std::vector<Cue>& cues(const LyricLine& line, int lineIndex);
    bool ensureShapes(ID2D1DeviceContext* target);
    bool ensureNatureShapes(ID2D1DeviceContext* target);
    // 圆头描边样式；创建失败时返回空，调用方退回默认方头描边。
    ID2D1StrokeStyle* roundStroke(ID2D1DeviceContext* target);
    bool ensureEdgeFade(ID2D1DeviceContext* target, D2D1_RECT_F viewport);
    bool ensureFlagBitmaps(ID2D1DeviceContext* target);
    void drawClouds(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                    D2D1_RECT_F viewport, float age, float opacity, uint32_t seed);
    void drawFlowers(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                     D2D1_RECT_F viewport, float age, float opacity, uint32_t seed);
    void drawRain(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                  D2D1_RECT_F viewport, float age, float opacity, uint32_t seed);
    void drawSnow(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                  D2D1_RECT_F viewport, float age, float opacity, uint32_t seed);
    void drawWind(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                  D2D1_RECT_F viewport, float age, float opacity, uint32_t seed);
    void drawStars(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                   D2D1_RECT_F viewport, float age, float opacity, uint32_t seed);
    void drawSea(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                 D2D1_RECT_F viewport, float age, float opacity, uint32_t seed);
    void drawButterflies(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                         D2D1_RECT_F viewport, float age, float opacity, uint32_t seed);
    void drawChinaRegionalFlags(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                                D2D1_RECT_F viewport, float age, float opacity, Flag regional);
    void drawMoon(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                  D2D1_RECT_F viewport, float age, float opacity, uint32_t seed, bool full);
    void drawSunshine(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                      D2D1_RECT_F viewport, float age, float opacity, uint32_t seed);
    void drawRainbow(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                     D2D1_RECT_F viewport, float age, float opacity, uint32_t seed);
    void drawLeaves(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                    D2D1_RECT_F viewport, float age, float opacity, uint32_t seed);
    void drawFireflies(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                       D2D1_RECT_F viewport, float age, float opacity, uint32_t seed);
    void drawMeteors(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                     D2D1_RECT_F viewport, float age, float opacity, uint32_t seed);
    void drawBirds(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                   D2D1_RECT_F viewport, float age, float opacity, uint32_t seed);
    void drawBalloons(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                      D2D1_RECT_F viewport, float age, float opacity, uint32_t seed);
    void drawHearts(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                    D2D1_RECT_F viewport, float age, float opacity, uint32_t seed);
    void drawFireworks(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                       D2D1_RECT_F viewport, float age, float opacity, uint32_t seed,
                       bool festive);
    void drawLanterns(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                      D2D1_RECT_F viewport, float age, float opacity, uint32_t seed);
    // compact 为海浪上的端午节日点缀：船身更小，沿海浪起伏。
    void drawDragonBoat(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                        D2D1_RECT_F viewport, float age, float opacity, uint32_t seed,
                        bool compact);
    // 清明节日点缀：雨中从左上角垂下的柳枝。
    void drawWillow(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                    D2D1_RECT_F viewport, float age, float opacity);
    std::unordered_map<int, std::vector<Cue>> cues_;
    // 每类最多一个实例；布局缓存失效不影响已触发动画的独立时间轴。
    std::array<std::optional<Animation>, kKindCount> animations_{};
    std::array<int64_t, kKindCount> emittedThroughMs_ = [] {
        std::array<int64_t, kKindCount> positions;
        positions.fill(-1);
        return positions;
    }();
    LyricCityLandmarks cities_;
    std::array<std::optional<Animation>, LyricCityLandmarks::kCityCount> cityAnimations_{};
    std::array<int64_t, LyricCityLandmarks::kCityCount> cityEmittedThroughMs_ = [] {
        std::array<int64_t, LyricCityLandmarks::kCityCount> positions;
        positions.fill(-1);
        return positions;
    }();
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> cloud_, stem_, leaf_, petal_, tulip_;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> sparkle_, butterflyWing_;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> flagStar_, bauhiniaPetal_, bauhiniaVein_;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> lotusPetal_, macauBridge_;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> crescent_, maple_, heart_, boatHull_, beam_, arc_;
    // 风线分段描边使用圆头，粗细渐变的相邻线段之间不留缝隙。
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> roundStroke_;
    Microsoft::WRL::ComPtr<ID2D1Layer> edgeFadeLayer_;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> edgeFadeBrush_;
    float edgeFadeStop_ = -1.0f;
    std::array<Microsoft::WRL::ComPtr<ID2D1Bitmap>, static_cast<size_t>(Flag::Count)> flagBitmaps_;
};
