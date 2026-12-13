#pragma once
#include "ui/media_popup/page_painter.h"
#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <cstddef>
#include <span>
#include <string>

// 媒体卡片歌词面板（设置「媒体卡片歌词面板」开启时由控制行左侧按钮打开）。
// 面板占用来源行与播放按钮之间的区域，当前行固定在可视区中央；坐标均为卡片局部 DIP
// （不含 cardOriginDip）。scroll 为列表偏移：值为 n * 行高时第 n 行居中。
namespace media_popup_detail {
inline constexpr float kLyricRowHeightDip = 26.0f;

struct LyricPanelLayout {
    D2D1_RECT_F list{};
    float centerY = 0.0f;
};

// controlsTop 为播放按钮顶边（卡片局部坐标）。
LyricPanelLayout lyricPanelLayout(float width, float controlsTop);
D2D1_RECT_F lyricRowRect(const LyricPanelLayout& layout, std::size_t index, float scroll);
// 命中的行下标；不在可视区或超出行数时返回 -1。
int lyricRowAt(const LyricPanelLayout& layout, std::size_t count, float x, float localY,
               float scroll);
float lyricScrollForLine(int line);
float lyricMaxScroll(std::size_t count);
} // namespace media_popup_detail

namespace media_popup_paint {
// 歌词按钮图标：圆角方框内两道横线与一个音符，坐标以图标中心为原点（DIP）。
// filled 为面板打开时的实心样式，内部线条与音符从实心方框中镂空，透出卡片背景。
struct LyricIconGeometry {
    Microsoft::WRL::ComPtr<ID2D1Geometry> outline;
    Microsoft::WRL::ComPtr<ID2D1Geometry> filled;
};
bool createLyricIcon(ID2D1Factory* factory, LyricIconGeometry& out);

// 本次绘制借用的歌词面板数据；lines 为空时居中显示 placeholder。
struct LyricPanelPaint {
    const media_popup_detail::LyricPanelLayout& layout;
    std::span<const MediaPopupLyricLine> lines;
    const std::wstring& placeholder;
    IDWriteTextFormat* fmtLine;
    IDWriteTextFormat* fmtCurrent;
    ID2D1LinearGradientBrush* edgeFade;
    float scroll;
    int currentLine;
    int hoverLine;
    int pressedLine;
};
void drawLyricPanel(const PagePaintContext& context, ID2D1DeviceContext* rt,
                    const LyricPanelPaint& panel);
// rect 为卡片局部坐标；active 表示面板已打开。
void drawLyricButton(const PagePaintContext& context, ID2D1DeviceContext* rt,
                     const D2D1_RECT_F& rect, bool enabled, bool active, bool hovered,
                     bool pressed, const LyricIconGeometry& icon);
} // namespace media_popup_paint
