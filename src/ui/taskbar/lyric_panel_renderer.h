#pragma once

#include "lyric/lyric_types.h"
#include "model/display_types.h"

#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <deque>
#include <span>

namespace taskbar_detail {

// 非焦点行沿用歌词与辅助歌词的字体格式；格式由排版组件持有，这里只在同步调用期间借用。
struct LyricPanelTextFormats {
    IDWriteFactory* factory = nullptr;
    IDWriteTextFormat* lyric = nullptr;
    IDWriteTextFormat* secondary = nullptr;
    IDWriteInlineObject* aiMarker = nullptr;
    bool translation = false;
    bool romanization = false;
};

struct LyricPanelRowDrawInput {
    ID2D1DeviceContext* rt = nullptr;
    int line = -1;
    float areaX = 0.0f;
    float centerY = 0.0f;
    float areaWidth = 0.0f;
    // 非焦点行悬停避让时间戳时传入收窄后的拟合宽度；<= 0 时沿用 areaWidth。
    float fitWidth = 0.0f;
    LyricAlignment alignment = LyricAlignment::Center;
    float scale = 1.0f;
    float opacity = 1.0f;
    float blurSigma = 0.0f;
    ID2D1Brush* primaryBrush = nullptr;
    ID2D1Brush* secondaryBrush = nullptr;
};

struct LyricPanelRowHoverInput {
    ID2D1DeviceContext* rt = nullptr;
    float areaX = 0.0f;
    float centerY = 0.0f;
    float areaWidth = 0.0f;
    float rowHeight = 0.0f;
    float opacity = 1.0f;
    bool pressed = false;
    ID2D1SolidColorBrush* hoverBrush = nullptr;
};

struct LyricPanelRowTimestampInput {
    ID2D1DeviceContext* rt = nullptr;
    IDWriteFactory* factory = nullptr;
    float areaX = 0.0f;
    float centerY = 0.0f;
    float areaWidth = 0.0f;
    float rowHeight = 0.0f;
    LyricAlignment alignment = LyricAlignment::Center;
    float opacity = 1.0f;
    float fontSizeDip = 11.0f;
    int64_t timestampMs = -1;
    ID2D1Brush* timeBrush = nullptr;
};

// 对齐锚点：左对齐取可视区左缘，右对齐取右缘，居中取中线；行的缩放也以此为原点，
// 缩小时文字始终贴住同一条边。
float lyricPanelAnchorX(float areaX, float areaWidth, LyricAlignment alignment);

// 歌词区边缘遮罩实际推入的内容：两层渐变不透明度层，或画刷创建失败时退回的硬裁剪。
struct LyricPanelEdgeFadeScope {
    int layers = 0;
    bool clip = false;
};

// 歌词面板非焦点行的排版缓存与绘制。焦点行仍由 LyricTypesetter 排版，走逐字高亮与歌词特效；
// 这里的布局按当前焦点行前后的滑动窗口缓存，窗口外自动淘汰，歌词、字号或辅助歌词类型变化时由宿主调用 invalidate()。
class LyricPanelRenderer {
public:
    static constexpr float kSecondaryGapDip = 1.0f;

    void invalidate();
    void ensureRows(const LyricPanelTextFormats& formats, std::span<const LyricLine> lines,
                    int first, int last);
    // 主行与辅助歌词的合计高度，不含行距；未排版的行按单行高度估算。
    float rowHeight(int line) const;
    void drawRow(const LyricPanelRowDrawInput& input);
    void drawRowHoverBackground(const LyricPanelRowHoverInput& input) const;
    void drawRowTimestamp(const LyricPanelRowTimestampInput& input);
    float timestampReserveDip(float fontSizeDip, int64_t timestampMs) const;
    // 歌词区四边渐隐：bounds 内左右各 horizontalBand、上下各 verticalBand 从透明过渡到不透明，
    // 扇形转出或缩放越界的文字在边缘淡出，不再被硬裁剪。坐标为推入时的当前变换空间。
    LyricPanelEdgeFadeScope pushEdgeFade(ID2D1DeviceContext* rt, const D2D1_RECT_F& bounds,
                                         float horizontalBand, float verticalBand);
    void popEdgeFade(ID2D1DeviceContext* rt, const LyricPanelEdgeFadeScope& scope) const;
    void discardDeviceResources();

private:
    struct Row {
        Microsoft::WRL::ComPtr<IDWriteTextLayout> primary;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> secondary;
        float primaryWidth = 0.0f;
        float primaryHeight = 0.0f;
        float secondaryWidth = 0.0f;
        float secondaryHeight = 0.0f;
        bool built = false;
        // 景深模糊缓存：保存锐利离屏文字位图，滚动期间直接喂给高斯模糊效果，避免每帧重绘文字。
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap;
        float bitmapDpiX = 0.0f;
        float bitmapDpiY = 0.0f;
        float bitmapAreaWidth = 0.0f;
        LyricAlignment bitmapAlignment = LyricAlignment::Center;
        D2D1_COLOR_F bitmapPrimaryColor{};
        D2D1_COLOR_F bitmapSecondaryColor{};
        bool hasPrimaryColor = false;
        bool hasSecondaryColor = false;
        float bitmapOriginX = 0.0f;
        float bitmapOriginY = 0.0f;
    };

    Row* rowAt(int line);
    const Row* rowAt(int line) const;
    void buildRow(const LyricPanelTextFormats& formats, const LyricLine& line, Row& row) const;
    bool ensureBlurPipeline(ID2D1DeviceContext* rt);
    bool drawRowBlurred(const LyricPanelRowDrawInput& input, Row& row, float anchorX, float top,
                        const D2D1_MATRIX_3X2_F& rowTransform);
    ID2D1LinearGradientBrush* ensureFadeBrush(ID2D1DeviceContext* rt,
                                              Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush>& brush,
                                              float& cachedRatio, float ratio);
    IDWriteTextFormat* ensureTimestampFormat(IDWriteFactory* factory, float fontSizeDip);

    std::deque<Row> rows_;
    int windowBegin_ = 0;
    size_t totalLines_ = 0;
    float lineHeight_ = 0.0f;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> timestampFormat_;
    float timestampFontSize_ = 0.0f;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> horizontalFade_;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> verticalFade_;
    float horizontalFadeRatio_ = -1.0f;
    float verticalFadeRatio_ = -1.0f;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> blurContext_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> blurBrush_;
    Microsoft::WRL::ComPtr<ID2D1Effect> blurEffect_;
    Microsoft::WRL::ComPtr<ID2D1Effect> opacityEffect_;
};

} // namespace taskbar_detail
