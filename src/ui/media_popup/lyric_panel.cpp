#include "ui/media_popup/lyric_panel.h"
#include <algorithm>
#include <cmath>
#include <utility>

namespace media_popup_detail {
namespace {
constexpr float kPanelTopDip = 44.0f; // 来源行（12-34）下方，与音量面板一致
constexpr float kPanelBottomGapDip = 6.0f;
constexpr float kHorizontalPaddingDip = 20.0f;
} // namespace

LyricPanelLayout lyricPanelLayout(float width, float controlsTop) {
    LyricPanelLayout layout;
    const float bottom = std::max(kPanelTopDip, controlsTop - kPanelBottomGapDip);
    layout.list = D2D1::RectF(kHorizontalPaddingDip, kPanelTopDip,
                              std::max(kHorizontalPaddingDip, width - kHorizontalPaddingDip),
                              bottom);
    layout.centerY = (layout.list.top + layout.list.bottom) * 0.5f;
    return layout;
}

D2D1_RECT_F lyricRowRect(const LyricPanelLayout& layout, std::size_t index, float scroll) {
    const float top = layout.centerY - kLyricRowHeightDip * 0.5f +
                      kLyricRowHeightDip * static_cast<float>(index) - scroll;
    return D2D1::RectF(layout.list.left, top, layout.list.right, top + kLyricRowHeightDip);
}

int lyricRowAt(const LyricPanelLayout& layout, std::size_t count, float x, float localY,
               float scroll) {
    const auto& list = layout.list;
    if (x < list.left || x > list.right || localY < list.top || localY >= list.bottom)
        return -1;
    const float firstTop = layout.centerY - kLyricRowHeightDip * 0.5f - scroll;
    const float index = std::floor((localY - firstTop) / kLyricRowHeightDip);
    if (index < 0.0f || index >= static_cast<float>(count))
        return -1;
    return static_cast<int>(index);
}

float lyricScrollForLine(int line) {
    return kLyricRowHeightDip * static_cast<float>(std::max(line, 0));
}

float lyricMaxScroll(std::size_t count) {
    return count > 1 ? kLyricRowHeightDip * static_cast<float>(count - 1) : 0.0f;
}
} // namespace media_popup_detail

namespace media_popup_paint {
namespace {
using namespace media_popup_detail;

constexpr float kTextInsetDip = 12.0f;
// 图标按 200 单位的设计稿缩放为 15 DIP 的方框；描边略粗于原稿，保证小尺寸下清晰。
constexpr float kIconHalfDip = 7.5f;
constexpr float kIconCornerDip = 2.2f;
constexpr float kIconStrokeDip = 1.25f;
// 图标会随 DPI 放大，展平容差取得比默认值细，避免圆角和音符出现折线。
constexpr float kIconTolerance = 0.02f;

HRESULT widenGeometry(ID2D1Factory* factory, ID2D1Geometry* source, ID2D1StrokeStyle* style,
                      Microsoft::WRL::ComPtr<ID2D1PathGeometry>& out) {
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    HRESULT hr = factory->CreatePathGeometry(&out);
    if (SUCCEEDED(hr))
        hr = out->Open(&sink);
    if (SUCCEEDED(hr)) {
        // 描边轮廓在拐角处会自相交，按非零环绕填充才不会出现空洞。
        sink->SetFillMode(D2D1_FILL_MODE_WINDING);
        hr = source->Widen(kIconStrokeDip, style, nullptr, kIconTolerance, sink.Get());
    }
    if (SUCCEEDED(hr))
        hr = sink->Close();
    return hr;
}

HRESULT combineGeometry(ID2D1Factory* factory, ID2D1Geometry* first, ID2D1Geometry* second,
                        D2D1_COMBINE_MODE mode, Microsoft::WRL::ComPtr<ID2D1PathGeometry>& out) {
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    HRESULT hr = factory->CreatePathGeometry(&out);
    if (SUCCEEDED(hr))
        hr = out->Open(&sink);
    if (SUCCEEDED(hr))
        hr = first->CombineWithGeometry(second, mode, nullptr, kIconTolerance, sink.Get());
    if (SUCCEEDED(hr))
        hr = sink->Close();
    return hr;
}

// 方框内部的两道横线与音符（音符头为圆，符干在右侧向上，顶端向右收一笔）。
HRESULT createIconMarks(ID2D1Factory* factory, Microsoft::WRL::ComPtr<ID2D1PathGeometry>& out) {
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    HRESULT hr = factory->CreatePathGeometry(&out);
    if (SUCCEEDED(hr))
        hr = out->Open(&sink);
    if (FAILED(hr))
        return hr;
    auto line = [&](D2D1_POINT_2F from, D2D1_POINT_2F to) {
        sink->BeginFigure(from, D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddLine(to);
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
    };
    line(D2D1::Point2F(-4.3f, -3.0f), D2D1::Point2F(0.8f, -3.0f));
    line(D2D1::Point2F(-4.3f, 0.3f), D2D1::Point2F(-2.2f, 0.3f));

    const D2D1_POINT_2F head = D2D1::Point2F(1.7f, 3.0f);
    const float radius = 1.5f;
    const auto arcTo = [&](float x) {
        sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(x, head.y), D2D1::SizeF(radius, radius),
                                      0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                      D2D1_ARC_SIZE_SMALL));
    };
    sink->BeginFigure(D2D1::Point2F(head.x - radius, head.y), D2D1_FIGURE_BEGIN_HOLLOW);
    arcTo(head.x + radius);
    arcTo(head.x - radius);
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);

    const float stemX = head.x + radius;
    sink->BeginFigure(D2D1::Point2F(stemX, head.y), D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddLine(D2D1::Point2F(stemX, -1.2f));
    sink->AddLine(D2D1::Point2F(4.7f, -1.2f));
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    return sink->Close();
}

void drawLine(ID2D1DeviceContext* rt, const std::wstring& text, IDWriteTextFormat* format,
              const D2D1_RECT_F& rect, ID2D1Brush* brush) {
    if (text.empty())
        return;
    // 滚动时行位置为小数，关闭像素吸附避免文字逐像素跳动。
    rt->DrawTextW(text.c_str(), static_cast<UINT32>(text.size()), format, rect, brush,
                  D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
}
} // namespace

bool createLyricIcon(ID2D1Factory* factory, LyricIconGeometry& out) {
    out = {};
    if (!factory)
        return false;
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> roundStroke;
    Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> frame;
    Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> solid;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> marks;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> frameStroke;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> markStroke;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> outline;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> filled;
    // 实心方框取描边外缘，与描边样式外轮廓等大，切换时图标尺寸不跳变。
    const float outer = kIconHalfDip + kIconStrokeDip * 0.5f;
    const float outerCorner = kIconCornerDip + kIconStrokeDip * 0.5f;
    HRESULT hr = factory->CreateStrokeStyle(
        D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                    D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND),
        nullptr, 0, &roundStroke);
    if (SUCCEEDED(hr))
        hr = factory->CreateRoundedRectangleGeometry(
            D2D1::RoundedRect(D2D1::RectF(-kIconHalfDip, -kIconHalfDip, kIconHalfDip,
                                          kIconHalfDip),
                              kIconCornerDip, kIconCornerDip),
            &frame);
    if (SUCCEEDED(hr))
        hr = factory->CreateRoundedRectangleGeometry(
            D2D1::RoundedRect(D2D1::RectF(-outer, -outer, outer, outer), outerCorner,
                              outerCorner),
            &solid);
    if (SUCCEEDED(hr))
        hr = createIconMarks(factory, marks);
    if (SUCCEEDED(hr))
        hr = widenGeometry(factory, frame.Get(), roundStroke.Get(), frameStroke);
    if (SUCCEEDED(hr))
        hr = widenGeometry(factory, marks.Get(), roundStroke.Get(), markStroke);
    if (SUCCEEDED(hr))
        hr = combineGeometry(factory, frameStroke.Get(), markStroke.Get(),
                             D2D1_COMBINE_MODE_UNION, outline);
    // 打开态：实心方框减去内部图案的描边轮廓，线条与音符以镂空呈现。
    if (SUCCEEDED(hr))
        hr = combineGeometry(factory, solid.Get(), markStroke.Get(), D2D1_COMBINE_MODE_EXCLUDE,
                             filled);
    if (FAILED(hr))
        return false;
    out.outline = std::move(outline);
    out.filled = std::move(filled);
    return true;
}

void drawLyricPanel(const PagePaintContext& context, ID2D1DeviceContext* rt,
                    const LyricPanelPaint& panel) {
    auto* brushText = context.resources.brushText;
    auto* brushSecondary = context.resources.brushSecondary;
    const auto& list = panel.layout.list;
    if (!rt || !panel.fmtLine || !panel.fmtCurrent || !brushText || !brushSecondary ||
        list.bottom <= list.top)
        return;
    if (panel.lines.empty()) {
        drawText(rt, panel.placeholder, panel.fmtLine, list, brushSecondary);
        return;
    }

    // 可视区上下边缘按透明度渐隐，滚动中的半行不会被硬切。
    if (panel.edgeFade) {
        panel.edgeFade->SetStartPoint(D2D1::Point2F(0.0f, list.top));
        panel.edgeFade->SetEndPoint(D2D1::Point2F(0.0f, list.bottom));
        rt->PushLayer(D2D1::LayerParameters1(list, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                             D2D1::Matrix3x2F::Identity(), 1.0f,
                                             panel.edgeFade),
                      nullptr);
    }
    rt->PushAxisAlignedClip(list, D2D1_ANTIALIAS_MODE_ALIASED);

    const float firstTop = panel.layout.centerY - kLyricRowHeightDip * 0.5f - panel.scroll;
    const int count = static_cast<int>(panel.lines.size());
    const int first =
        std::max(0, static_cast<int>(std::floor((list.top - firstTop) / kLyricRowHeightDip)));
    const int last = std::min(
        count - 1, static_cast<int>(std::ceil((list.bottom - firstTop) / kLyricRowHeightDip)));
    for (int i = first; i <= last; ++i) {
        const D2D1_RECT_F row = lyricRowRect(panel.layout, static_cast<std::size_t>(i),
                                             panel.scroll);
        if (i == panel.hoverLine || i == panel.pressedLine)
            drawAdaptiveControlSurface(
                context, rt, D2D1::RectF(row.left, row.top + 1.0f, row.right, row.bottom - 1.0f),
                6.0f, i == panel.pressedLine, PopupPage::Media);
        const bool current = i == panel.currentLine;
        drawLine(rt, panel.lines[static_cast<std::size_t>(i)].text,
                 current ? panel.fmtCurrent : panel.fmtLine,
                 D2D1::RectF(row.left + kTextInsetDip, row.top, row.right - kTextInsetDip,
                             row.bottom),
                 current ? brushText : brushSecondary);
    }

    rt->PopAxisAlignedClip();
    if (panel.edgeFade)
        rt->PopLayer();
}

void drawLyricButton(const PagePaintContext& context, ID2D1DeviceContext* rt,
                     const D2D1_RECT_F& rect, bool enabled, bool active, bool hovered,
                     bool pressed, const LyricIconGeometry& icon) {
    if (!rt)
        return;
    // 打开状态由实心图标表达，按钮底色只用于悬停与按下反馈。
    if (enabled && (hovered || pressed))
        drawAdaptiveControlSurface(context, rt, rect, 18.0f, pressed, PopupPage::Media);
    ID2D1SolidColorBrush* brush =
        enabled ? context.resources.brushText : context.resources.brushDisabled;
    ID2D1Geometry* geometry = active ? icon.filled.Get() : icon.outline.Get();
    if (!brush || !geometry)
        return;
    const float cx = (rect.left + rect.right) * 0.5f;
    const float cy = (rect.top + rect.bottom) * 0.5f;
    D2D1_MATRIX_3X2_F saved{};
    rt->GetTransform(&saved);
    rt->SetTransform(D2D1::Matrix3x2F::Translation(cx, cy) * saved);
    rt->FillGeometry(geometry, brush);
    rt->SetTransform(saved);
}
} // namespace media_popup_paint
