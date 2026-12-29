#include "settings_icons.h"
#include "media_control_icons.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <iterator>

namespace settings_icon {
namespace {

constexpr float kPi = 3.14159265f;

struct Canvas {
    ID2D1RenderTarget* target = nullptr;
    ID2D1Brush* brush = nullptr;
    ID2D1Factory* factory = nullptr;
    // 圆头圆角线条：折线拐点连续、端点圆润，整套图标保持统一笔触。
    ID2D1StrokeStyle* round = nullptr;
    float cx = 0.0f;
    float cy = 0.0f;
    float scale = 1.0f;
    float stroke = 1.25f;

    D2D1_POINT_2F point(float x, float y) const {
        return D2D1::Point2F(cx + (x - 10.0f) * scale, cy + (y - 10.0f) * scale);
    }

    D2D1_RECT_F rect(float left, float top, float right, float bottom) const {
        const auto a = point(left, top);
        const auto b = point(right, bottom);
        return D2D1::RectF(a.x, a.y, b.x, b.y);
    }

    void line(float x1, float y1, float x2, float y2, float width = -1.0f) const {
        target->DrawLine(point(x1, y1), point(x2, y2), brush,
                         width > 0.0f ? width * scale : stroke, round);
    }

    void ellipse(float left, float top, float right, float bottom, float width = -1.0f) const {
        const auto r = rect(left, top, right, bottom);
        target->DrawEllipse(
            D2D1::Ellipse(D2D1::Point2F((r.left + r.right) * 0.5f,
                                        (r.top + r.bottom) * 0.5f),
                          (r.right - r.left) * 0.5f, (r.bottom - r.top) * 0.5f),
            brush, width > 0.0f ? width * scale : stroke, round);
    }

    void fillEllipse(float left, float top, float right, float bottom) const {
        const auto r = rect(left, top, right, bottom);
        target->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F((r.left + r.right) * 0.5f,
                                        (r.top + r.bottom) * 0.5f),
                          (r.right - r.left) * 0.5f, (r.bottom - r.top) * 0.5f),
            brush);
    }

    void rounded(float left, float top, float right, float bottom, float radius,
                 float width = -1.0f) const {
        target->DrawRoundedRectangle(
            D2D1::RoundedRect(rect(left, top, right, bottom), radius * scale, radius * scale),
            brush, width > 0.0f ? width * scale : stroke, round);
    }

    void fillRounded(float left, float top, float right, float bottom, float radius) const {
        target->FillRoundedRectangle(
            D2D1::RoundedRect(rect(left, top, right, bottom), radius * scale, radius * scale),
            brush);
    }

    // 以下路径辅助函数的坐标均为 20×20 网格坐标。
    template <typename Build>
    void path(bool filled, bool closed, Build build, float width = -1.0f) const {
        if (!factory)
            return;
        ID2D1PathGeometry* geometry = nullptr;
        if (FAILED(factory->CreatePathGeometry(&geometry)))
            return;
        ID2D1GeometrySink* sink = nullptr;
        if (SUCCEEDED(geometry->Open(&sink))) {
            build(sink, filled ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
            if (SUCCEEDED(sink->Close())) {
                if (filled)
                    target->FillGeometry(geometry, brush);
                else
                    target->DrawGeometry(geometry, brush, width > 0.0f ? width * scale : stroke,
                                         round);
            }
            sink->Release();
        }
        geometry->Release();
        (void)closed;
    }

    void polyline(std::initializer_list<D2D1_POINT_2F> points, bool closed = false,
                  bool filled = false, float width = -1.0f) const {
        if (points.size() < 2)
            return;
        path(filled, closed,
             [&](ID2D1GeometrySink* sink, D2D1_FIGURE_BEGIN begin) {
                 auto it = points.begin();
                 sink->BeginFigure(point(it->x, it->y), begin);
                 for (++it; it != points.end(); ++it)
                     sink->AddLine(point(it->x, it->y));
                 sink->EndFigure(closed || filled ? D2D1_FIGURE_END_CLOSED
                                                  : D2D1_FIGURE_END_OPEN);
             },
             width);
    }

    void fillPolygon(std::initializer_list<D2D1_POINT_2F> points) const {
        polyline(points, true, true);
    }

    // 起点后每三个点为一段三次贝塞尔曲线的两个控制点和终点。
    void curve(std::initializer_list<D2D1_POINT_2F> points, bool filled = false,
               float width = -1.0f) const {
        if (points.size() < 4)
            return;
        path(filled, filled,
             [&](ID2D1GeometrySink* sink, D2D1_FIGURE_BEGIN begin) {
                 auto it = points.begin();
                 sink->BeginFigure(point(it->x, it->y), begin);
                 ++it;
                 while (std::distance(it, points.end()) >= 3) {
                     const auto a = *it++;
                     const auto b = *it++;
                     const auto c = *it++;
                     sink->AddBezier(D2D1::BezierSegment(point(a.x, a.y), point(b.x, b.y),
                                                         point(c.x, c.y)));
                 }
                 sink->EndFigure(filled ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
             },
             width);
    }

    D2D1_POINT_2F polar(float x, float y, float radius, float degrees) const {
        const float radians = degrees * kPi / 180.0f;
        return D2D1::Point2F(x + radius * std::cos(radians), y + radius * std::sin(radians));
    }

    // 角度以 0° 为正右方、顺时针递增，从 startDegrees 顺时针画到 endDegrees。
    void arc(float x, float y, float radius, float startDegrees, float endDegrees,
             float width = -1.0f) const {
        const auto start = polar(x, y, radius, startDegrees);
        const auto end = polar(x, y, radius, endDegrees);
        path(false, false,
             [&](ID2D1GeometrySink* sink, D2D1_FIGURE_BEGIN begin) {
                 sink->BeginFigure(point(start.x, start.y), begin);
                 sink->AddArc(D2D1::ArcSegment(
                     point(end.x, end.y), D2D1::SizeF(radius * scale, radius * scale), 0.0f,
                     D2D1_SWEEP_DIRECTION_CLOCKWISE,
                     endDegrees - startDegrees > 180.0f ? D2D1_ARC_SIZE_LARGE
                                                        : D2D1_ARC_SIZE_SMALL));
                 sink->EndFigure(D2D1_FIGURE_END_OPEN);
             },
             width);
    }

    // 填充圆的左半边。
    void fillLeftHalf(float x, float y, float radius) const {
        path(true, true, [&](ID2D1GeometrySink* sink, D2D1_FIGURE_BEGIN begin) {
            sink->BeginFigure(point(x, y - radius), begin);
            sink->AddArc(D2D1::ArcSegment(point(x, y + radius),
                                          D2D1::SizeF(radius * scale, radius * scale), 0.0f,
                                          D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                                          D2D1_ARC_SIZE_SMALL));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        });
    }

    // 四角星：outer 为尖角半径，内凹半径取其 0.36。
    void sparkle(float x, float y, float outer, bool filled = true) const {
        const float inner = outer * 0.36f;
        polyline({D2D1::Point2F(x, y - outer), D2D1::Point2F(x + inner, y - inner),
                  D2D1::Point2F(x + outer, y), D2D1::Point2F(x + inner, y + inner),
                  D2D1::Point2F(x, y + outer), D2D1::Point2F(x - inner, y + inner),
                  D2D1::Point2F(x - outer, y), D2D1::Point2F(x - inner, y - inner)},
                 true, filled);
    }

    void dot(float x, float y, float radius) const {
        fillEllipse(x - radius, y - radius, x + radius, y + radius);
    }
};

D2D1_POINT_2F pt(float x, float y) {
    return D2D1::Point2F(x, y);
}

} // namespace

void draw(ID2D1RenderTarget* target, Kind kind, const D2D1_RECT_F& bounds, ID2D1Brush* brush,
          float strokeWidth) {
    if (!target || !brush || kind == Kind::None || bounds.right <= bounds.left ||
        bounds.bottom <= bounds.top)
        return;

    const float width = bounds.right - bounds.left;
    const float height = bounds.bottom - bounds.top;
    Canvas c;
    c.target = target;
    c.brush = brush;
    c.cx = (bounds.left + bounds.right) * 0.5f;
    c.cy = (bounds.top + bounds.bottom) * 0.5f;
    c.scale = std::min(width, height) / 20.0f;
    c.stroke = strokeWidth * c.scale;
    target->GetFactory(&c.factory);
    if (c.factory)
        c.factory->CreateStrokeStyle(
            D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                        D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND),
            nullptr, 0, &c.round);

    switch (kind) {
    case Kind::Display:
        c.rounded(2.5f, 3.0f, 17.5f, 14.0f, 1.6f);
        c.line(7.0f, 17.0f, 13.0f, 17.0f);
        c.line(10.0f, 14.0f, 10.0f, 17.0f);
        c.line(6.0f, 17.0f, 14.0f, 17.0f);
        break;
    case Kind::Performance:
        c.ellipse(3.0f, 3.0f, 17.0f, 17.0f);
        c.line(10.0f, 10.0f, 13.7f, 6.6f, 1.35f);
        c.fillEllipse(8.6f, 8.6f, 11.4f, 11.4f);
        c.line(5.0f, 15.2f, 15.0f, 15.2f);
        break;
    case Kind::Media:
        c.rounded(2.0f, 3.0f, 18.0f, 17.0f, 2.0f);
        c.line(4.5f, 6.5f, 15.5f, 6.5f);
        c.line(6.0f, 11.0f, 8.3f, 9.5f);
        c.line(8.3f, 9.5f, 8.3f, 12.5f);
        c.line(8.3f, 12.5f, 6.0f, 11.0f);
        c.line(11.5f, 10.0f, 15.0f, 10.0f);
        c.line(11.5f, 12.5f, 15.0f, 12.5f);
        break;
    case Kind::Spectrum:
        c.fillRounded(3.0f, 10.0f, 5.5f, 16.0f, 1.0f);
        c.fillRounded(6.2f, 7.0f, 8.7f, 16.0f, 1.0f);
        c.fillRounded(9.4f, 4.0f, 11.9f, 16.0f, 1.0f);
        c.fillRounded(12.6f, 8.0f, 15.1f, 16.0f, 1.0f);
        c.fillRounded(15.8f, 6.0f, 18.0f, 16.0f, 1.0f);
        break;
    case Kind::Lyrics:
        c.line(5.0f, 5.0f, 17.0f, 5.0f);
        c.line(5.0f, 9.0f, 15.0f, 9.0f);
        c.line(5.0f, 13.0f, 12.0f, 13.0f);
        c.line(14.5f, 10.0f, 14.5f, 15.0f);
        c.line(14.5f, 10.0f, 17.0f, 9.2f);
        c.fillEllipse(12.5f, 14.0f, 15.0f, 16.2f);
        break;
    case Kind::Toast:
        // 屏幕上方弹出的歌曲信息条：封面方块加两行文字。
        c.rounded(2.5f, 3.0f, 17.5f, 11.0f, 2.0f);
        c.fillRounded(4.5f, 5.0f, 8.5f, 9.0f, 1.0f);
        c.line(10.5f, 5.8f, 15.5f, 5.8f);
        c.line(10.5f, 8.3f, 14.0f, 8.3f);
        c.line(5.0f, 15.0f, 15.0f, 15.0f, 0.9f);
        c.line(7.0f, 17.5f, 13.0f, 17.5f, 0.9f);
        break;
    case Kind::Font:
        c.line(4.0f, 16.0f, 9.5f, 4.0f);
        c.line(9.5f, 4.0f, 15.0f, 16.0f);
        c.line(6.0f, 11.5f, 13.0f, 11.5f);
        c.line(3.0f, 16.0f, 7.0f, 16.0f);
        c.line(12.0f, 16.0f, 16.0f, 16.0f);
        break;
    case Kind::SongInfo:
        // 音符加歌名、歌手两行文字。
        c.line(6.2f, 4.0f, 6.2f, 11.0f);
        c.line(6.2f, 4.0f, 8.8f, 5.0f);
        c.dot(4.4f, 11.2f, 1.9f);
        c.line(11.0f, 6.0f, 17.0f, 6.0f);
        c.line(11.0f, 10.0f, 15.5f, 10.0f);
        c.line(3.0f, 15.5f, 17.0f, 15.5f);
        break;
    case Kind::AlbumCover:
        c.rounded(3.0f, 3.0f, 17.0f, 17.0f, 1.5f);
        c.fillEllipse(5.0f, 5.0f, 8.0f, 8.0f);
        c.line(4.5f, 15.0f, 8.0f, 11.5f);
        c.line(8.0f, 11.5f, 10.5f, 14.0f);
        c.line(10.5f, 14.0f, 13.0f, 10.5f);
        c.line(13.0f, 10.5f, 16.0f, 15.0f);
        break;
    case Kind::Platform:
        c.rounded(3.0f, 3.0f, 17.0f, 17.0f, 3.0f);
        c.fillEllipse(7.0f, 7.0f, 13.0f, 13.0f);
        c.line(5.0f, 14.5f, 15.0f, 14.5f);
        break;
    case Kind::Vinyl:
        c.ellipse(3.0f, 3.0f, 17.0f, 17.0f);
        c.ellipse(6.0f, 6.0f, 14.0f, 14.0f, 0.9f);
        c.fillEllipse(8.7f, 8.7f, 11.3f, 11.3f);
        c.line(11.0f, 5.0f, 14.8f, 8.8f, 0.9f);
        break;
    case Kind::RenderMode:
        c.line(3.0f, 5.0f, 17.0f, 5.0f);
        c.line(3.0f, 10.0f, 17.0f, 10.0f);
        c.line(3.0f, 15.0f, 17.0f, 15.0f);
        c.fillEllipse(6.0f, 3.2f, 8.8f, 6.8f);
        c.fillEllipse(12.0f, 8.2f, 14.8f, 11.8f);
        c.fillEllipse(8.0f, 13.2f, 10.8f, 16.8f);
        break;
    case Kind::Hover:
        c.line(4.0f, 3.5f, 4.0f, 15.8f);
        c.line(4.0f, 3.5f, 14.5f, 12.0f);
        c.line(4.0f, 15.8f, 8.5f, 12.5f);
        c.line(8.5f, 12.5f, 11.0f, 17.0f);
        c.line(11.0f, 17.0f, 13.0f, 15.8f);
        c.line(13.0f, 15.8f, 10.7f, 11.8f);
        c.line(10.7f, 11.8f, 14.5f, 12.0f);
        break;
    case Kind::Control:
        // 上方为内嵌控件条，下方为媒体卡片，表示两种控件样式。
        c.rounded(2.5f, 2.5f, 17.5f, 7.0f, 2.25f);
        c.dot(10.0f, 4.75f, 0.9f);
        c.rounded(2.5f, 9.5f, 17.5f, 17.5f, 1.8f);
        c.fillRounded(4.5f, 11.5f, 8.5f, 15.5f, 0.9f);
        c.line(10.5f, 12.6f, 15.5f, 12.6f);
        c.line(10.5f, 14.8f, 13.5f, 14.8f);
        break;
    case Kind::Trigger:
        c.fillEllipse(8.0f, 8.0f, 12.0f, 12.0f);
        c.ellipse(5.0f, 5.0f, 15.0f, 15.0f, 0.9f);
        c.line(10.0f, 2.5f, 10.0f, 5.0f);
        c.line(15.0f, 10.0f, 17.5f, 10.0f);
        break;
    case Kind::Color:
        // 调色盘：外圈、三个颜料点和拇指孔。
        c.ellipse(2.5f, 2.5f, 17.5f, 17.5f);
        c.dot(6.7f, 7.7f, 1.25f);
        c.dot(10.2f, 5.7f, 1.25f);
        c.dot(13.7f, 7.7f, 1.25f);
        c.ellipse(10.6f, 11.4f, 14.4f, 15.2f);
        break;
    case Kind::Progress:
        // 已填充一部分的进度条。
        c.rounded(2.5f, 7.0f, 17.5f, 13.0f, 3.0f);
        c.fillRounded(4.0f, 8.5f, 11.0f, 11.5f, 1.5f);
        break;
    case Kind::Opacity:
        // 棋盘格表示透明度。
        c.rounded(3.0f, 3.0f, 17.0f, 17.0f, 2.0f);
        c.fillRounded(4.6f, 4.6f, 10.0f, 10.0f, 0.6f);
        c.fillRounded(10.0f, 10.0f, 15.4f, 15.4f, 0.6f);
        break;
    case Kind::Quote:
        c.fillEllipse(3.5f, 5.0f, 7.0f, 8.5f);
        c.line(5.2f, 8.0f, 4.0f, 11.5f);
        c.fillEllipse(11.5f, 5.0f, 15.0f, 8.5f);
        c.line(13.2f, 8.0f, 12.0f, 11.5f);
        c.line(4.0f, 15.0f, 16.0f, 15.0f);
        break;
    case Kind::Language:
        c.line(3.5f, 16.0f, 8.5f, 4.0f);
        c.line(8.5f, 4.0f, 13.5f, 16.0f);
        c.line(5.5f, 11.5f, 11.5f, 11.5f);
        c.line(14.0f, 6.0f, 17.0f, 6.0f);
        c.line(15.5f, 4.5f, 15.5f, 8.0f);
        c.line(14.0f, 8.0f, 17.0f, 11.0f);
        break;
    case Kind::Download:
        c.line(10.0f, 2.5f, 10.0f, 12.0f);
        c.line(6.0f, 8.0f, 10.0f, 12.0f);
        c.line(10.0f, 12.0f, 14.0f, 8.0f);
        c.line(3.0f, 11.5f, 3.0f, 17.0f);
        c.line(3.0f, 17.0f, 17.0f, 17.0f);
        c.line(17.0f, 17.0f, 17.0f, 11.5f);
        break;
    case Kind::Restart: {
        ID2D1Factory* factory = nullptr;
        target->GetFactory(&factory);
        ID2D1PathGeometry* geometry = nullptr;
        if (SUCCEEDED(factory->CreatePathGeometry(&geometry))) {
            ID2D1GeometrySink* sink = nullptr;
            if (SUCCEEDED(geometry->Open(&sink))) {
                sink->BeginFigure(c.point(4.5f, 13.5f), D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddArc(D2D1::ArcSegment(
                    c.point(4.5f, 6.5f), D2D1::SizeF(6.5f * c.scale, 6.5f * c.scale),
                    0.0f, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                if (SUCCEEDED(sink->Close()))
                    target->DrawGeometry(geometry, brush, c.stroke);
                sink->Release();
            }
            geometry->Release();
        }
        factory->Release();
        c.line(4.5f, 2.5f, 4.5f, 6.5f);
        c.line(4.5f, 6.5f, 8.5f, 6.5f);
        break;
    }
    case Kind::Refresh:
        c.ellipse(4.0f, 4.0f, 16.0f, 16.0f);
        c.line(14.0f, 4.0f, 17.0f, 4.0f);
        c.line(17.0f, 4.0f, 17.0f, 7.0f);
        c.line(6.0f, 16.0f, 3.0f, 16.0f);
        c.line(3.0f, 16.0f, 3.0f, 13.0f);
        break;
    case Kind::Apps:
        c.fillRounded(3.0f, 3.0f, 8.0f, 8.0f, 1.0f);
        c.fillRounded(12.0f, 3.0f, 17.0f, 8.0f, 1.0f);
        c.fillRounded(3.0f, 12.0f, 8.0f, 17.0f, 1.0f);
        c.fillRounded(12.0f, 12.0f, 17.0f, 17.0f, 1.0f);
        break;
    case Kind::QuickLaunch:
        // 小窗口叠加斜向启动箭头，和“应用收纳”的四宫格、托盘图标保持区分。
        c.rounded(2.0f, 2.5f, 12.5f, 17.5f, 1.7f);
        c.line(4.5f, 6.0f, 10.5f, 6.0f);
        c.line(4.5f, 10.0f, 9.5f, 10.0f);
        c.line(9.0f, 15.5f, 17.5f, 7.0f, 1.5f);
        c.line(13.5f, 7.0f, 17.5f, 7.0f, 1.5f);
        c.line(17.5f, 7.0f, 17.5f, 11.0f, 1.5f);
        break;
    case Kind::Tray:
        c.rounded(2.5f, 4.0f, 17.5f, 16.5f, 1.8f);
        c.line(2.5f, 8.0f, 17.5f, 8.0f);
        c.fillEllipse(6.0f, 10.5f, 7.8f, 12.3f);
        c.fillEllipse(9.1f, 10.5f, 10.9f, 12.3f);
        c.fillEllipse(12.2f, 10.5f, 14.0f, 12.3f);
        break;
    case Kind::Connect:
        // 插头：两根插脚、插头本体和线缆。
        c.rounded(6.0f, 7.0f, 14.0f, 12.5f, 1.5f);
        c.line(8.0f, 7.0f, 8.0f, 3.5f);
        c.line(12.0f, 7.0f, 12.0f, 3.5f);
        c.curve({pt(10.0f, 12.5f), pt(10.0f, 15.5f), pt(14.0f, 14.5f), pt(14.0f, 17.5f)});
        break;
    case Kind::Sync:
        c.line(4.0f, 7.0f, 15.5f, 7.0f);
        c.line(15.5f, 7.0f, 13.0f, 4.5f);
        c.line(15.5f, 7.0f, 13.0f, 9.5f);
        c.line(16.0f, 13.0f, 4.5f, 13.0f);
        c.line(4.5f, 13.0f, 7.0f, 10.5f);
        c.line(4.5f, 13.0f, 7.0f, 15.5f);
        break;
    case Kind::Disconnect:
        c.ellipse(3.0f, 3.0f, 17.0f, 17.0f);
        c.line(5.0f, 15.0f, 15.0f, 5.0f);
        break;
    case Kind::Duration:
        c.ellipse(3.0f, 3.0f, 17.0f, 17.0f);
        c.line(10.0f, 6.0f, 10.0f, 10.0f);
        c.line(10.0f, 10.0f, 13.0f, 12.0f);
        c.line(7.0f, 2.5f, 13.0f, 2.5f, 0.9f);
        break;
    case Kind::Fullscreen:
        c.line(3.0f, 7.0f, 3.0f, 3.0f);
        c.line(3.0f, 3.0f, 7.0f, 3.0f);
        c.line(13.0f, 3.0f, 17.0f, 3.0f);
        c.line(17.0f, 3.0f, 17.0f, 7.0f);
        c.line(3.0f, 13.0f, 3.0f, 17.0f);
        c.line(3.0f, 17.0f, 7.0f, 17.0f);
        c.line(13.0f, 17.0f, 17.0f, 17.0f);
        c.line(17.0f, 17.0f, 17.0f, 13.0f);
        break;
    case Kind::Position:
        c.line(3.0f, 5.0f, 17.0f, 5.0f);
        c.line(3.0f, 15.0f, 17.0f, 15.0f);
        c.line(10.0f, 7.0f, 10.0f, 13.0f);
        c.line(10.0f, 7.0f, 7.5f, 9.5f);
        c.line(10.0f, 7.0f, 12.5f, 9.5f);
        c.line(10.0f, 13.0f, 7.5f, 10.5f);
        c.line(10.0f, 13.0f, 12.5f, 10.5f);
        break;
    case Kind::Pet:
        c.fillEllipse(4.6f, 4.4f, 7.0f, 7.6f);
        c.fillEllipse(8.3f, 3.4f, 10.7f, 6.6f);
        c.fillEllipse(12.1f, 4.4f, 14.5f, 7.6f);
        c.fillEllipse(6.2f, 8.6f, 13.8f, 16.0f);
        break;
    case Kind::DoubleLine:
        c.line(3.0f, 6.0f, 10.0f, 6.0f);
        c.line(3.0f, 9.0f, 17.0f, 9.0f);
        c.line(3.0f, 13.0f, 9.0f, 13.0f);
        c.line(3.0f, 16.0f, 14.0f, 16.0f);
        break;
    case Kind::Alignment:
        // 居中对齐的文字行，与普通文本行图标区分。
        c.line(4.0f, 5.0f, 16.0f, 5.0f);
        c.line(6.5f, 9.0f, 13.5f, 9.0f);
        c.line(3.0f, 13.0f, 17.0f, 13.0f);
        c.line(7.0f, 17.0f, 13.0f, 17.0f);
        break;
    case Kind::LocalLyrics:
        c.rounded(4.0f, 3.0f, 16.0f, 17.0f, 1.2f);
        c.line(7.0f, 7.0f, 13.0f, 7.0f);
        c.line(7.0f, 10.0f, 13.0f, 10.0f);
        c.line(12.0f, 11.0f, 12.0f, 15.0f);
        c.line(12.0f, 11.0f, 14.5f, 10.3f);
        c.fillEllipse(10.0f, 14.0f, 12.7f, 16.2f);
        break;
    case Kind::Search:
        c.ellipse(3.5f, 3.5f, 12.5f, 12.5f);
        c.line(10.5f, 10.5f, 16.5f, 16.5f, 1.5f);
        break;
    case Kind::Log:
        c.rounded(4.0f, 2.5f, 16.0f, 17.5f, 1.5f);
        c.line(7.0f, 7.0f, 13.0f, 7.0f);
        c.line(7.0f, 10.0f, 13.0f, 10.0f);
        c.line(7.0f, 13.0f, 11.5f, 13.0f);
        break;
    case Kind::Settings:
        c.ellipse(5.0f, 5.0f, 15.0f, 15.0f);
        c.ellipse(8.0f, 8.0f, 12.0f, 12.0f, 1.0f);
        c.line(10.0f, 2.5f, 10.0f, 5.0f);
        c.line(10.0f, 15.0f, 10.0f, 17.5f);
        c.line(2.5f, 10.0f, 5.0f, 10.0f);
        c.line(15.0f, 10.0f, 17.5f, 10.0f);
        c.line(4.7f, 4.7f, 6.5f, 6.5f);
        c.line(13.5f, 13.5f, 15.3f, 15.3f);
        c.line(15.3f, 4.7f, 13.5f, 6.5f);
        c.line(6.5f, 13.5f, 4.7f, 15.3f);
        break;
    case Kind::Info:
        c.ellipse(3.0f, 3.0f, 17.0f, 17.0f);
        c.fillEllipse(9.0f, 5.5f, 11.0f, 7.5f);
        c.line(10.0f, 9.0f, 10.0f, 14.0f, 1.5f);
        break;
    case Kind::Exit:
        c.rounded(3.0f, 3.0f, 11.0f, 17.0f, 1.2f);
        c.line(9.0f, 10.0f, 17.0f, 10.0f);
        c.line(17.0f, 10.0f, 13.5f, 6.5f);
        c.line(17.0f, 10.0f, 13.5f, 13.5f);
        break;
    case Kind::Folder:
        c.line(2.5f, 6.0f, 7.0f, 6.0f);
        c.line(7.0f, 6.0f, 8.5f, 4.0f);
        c.line(8.5f, 4.0f, 14.0f, 4.0f);
        c.line(14.0f, 4.0f, 15.0f, 6.0f);
        c.rounded(2.5f, 6.0f, 17.5f, 16.5f, 1.5f);
        c.line(3.5f, 8.5f, 16.5f, 8.5f, 0.9f);
        break;
    case Kind::Persist:
        c.rounded(4.0f, 3.0f, 16.0f, 17.0f, 1.5f);
        c.rounded(7.0f, 4.5f, 13.0f, 8.0f, 0.7f);
        c.fillEllipse(7.0f, 11.0f, 13.0f, 17.0f);
        c.fillEllipse(9.0f, 13.0f, 11.0f, 15.0f);
        break;
    case Kind::Gradient:
        // 由实到虚的条纹表示颜色渐变。
        c.rounded(3.0f, 3.0f, 17.0f, 17.0f, 2.0f);
        c.fillRounded(4.6f, 4.6f, 8.0f, 15.4f, 0.6f);
        c.line(10.0f, 4.8f, 10.0f, 15.2f, 1.3f);
        c.line(12.4f, 4.8f, 12.4f, 15.2f, 0.9f);
        c.line(14.6f, 4.8f, 14.6f, 15.2f, 0.55f);
        break;
    case Kind::Wave:
        c.line(2.5f, 11.0f, 5.0f, 7.0f);
        c.line(5.0f, 7.0f, 7.5f, 13.0f);
        c.line(7.5f, 13.0f, 10.0f, 5.0f);
        c.line(10.0f, 5.0f, 12.5f, 14.0f);
        c.line(12.5f, 14.0f, 15.0f, 8.0f);
        c.line(15.0f, 8.0f, 17.5f, 11.0f);
        break;
    case Kind::MusicNote:
        media_control::drawMusicNote(target, D2D1::Point2F(c.cx, c.cy),
                                     std::min(width, height) * 0.80f, brush);
        break;
    case Kind::WordByWord:
        // 上排前两块实心、末块空心表达逐字高亮，下排右向箭头表达随时间推进。
        c.fillRounded(2.5f, 5.0f, 6.2f, 9.6f, 1.0f);
        c.fillRounded(8.1f, 5.0f, 11.8f, 9.6f, 1.0f);
        c.rounded(13.7f, 5.0f, 17.4f, 9.6f, 1.0f);
        c.line(2.5f, 14.2f, 16.5f, 14.2f);
        c.line(13.8f, 11.8f, 16.5f, 14.2f);
        c.line(13.8f, 16.6f, 16.5f, 14.2f);
        break;
    case Kind::Ai:
        // 大小两颗四角星，AI 生成内容的通用符号。
        c.sparkle(8.5f, 11.0f, 6.5f, false);
        c.sparkle(15.2f, 4.8f, 2.8f);
        break;
    case Kind::Book:
        c.line(10.0f, 5.5f, 10.0f, 16.5f);
        c.line(2.5f, 4.0f, 10.0f, 5.5f);
        c.line(2.5f, 4.0f, 2.5f, 15.0f);
        c.line(2.5f, 15.0f, 10.0f, 16.5f);
        c.line(17.5f, 4.0f, 10.0f, 5.5f);
        c.line(17.5f, 4.0f, 17.5f, 15.0f);
        c.line(17.5f, 15.0f, 10.0f, 16.5f);
        break;
    case Kind::Feedback:
        c.rounded(2.5f, 3.5f, 17.5f, 13.5f, 2.5f);
        c.line(6.0f, 13.5f, 6.0f, 17.0f);
        c.line(6.0f, 17.0f, 9.5f, 13.5f);
        c.line(6.0f, 7.5f, 14.0f, 7.5f);
        c.line(6.0f, 10.0f, 11.5f, 10.0f);
        break;
    // ---- 设置页专用图标 ----
    case Kind::Layout:
        c.rounded(2.5f, 3.5f, 17.5f, 16.5f, 1.8f);
        c.line(2.5f, 13.0f, 17.5f, 13.0f);
        c.fillRounded(6.0f, 6.8f, 14.0f, 9.4f, 1.3f);
        break;
    case Kind::FloatingCard:
        c.polyline({pt(5.0f, 2.5f), pt(15.0f, 2.5f), pt(17.0f, 4.5f), pt(17.0f, 10.5f),
                    pt(15.0f, 12.5f), pt(9.5f, 12.5f), pt(7.5f, 15.0f), pt(6.5f, 12.5f),
                    pt(5.0f, 12.5f), pt(3.0f, 10.5f), pt(3.0f, 4.5f)},
                   true);
        c.line(6.5f, 6.0f, 13.5f, 6.0f);
        c.line(6.5f, 9.0f, 11.0f, 9.0f);
        c.line(3.0f, 17.5f, 17.0f, 17.5f);
        break;
    case Kind::PlayControls:
        c.rounded(2.0f, 5.0f, 18.0f, 15.0f, 5.0f);
        c.fillPolygon({pt(8.4f, 7.3f), pt(13.0f, 10.0f), pt(8.4f, 12.7f)});
        break;
    case Kind::PlayerDetect:
        c.polyline({pt(3.0f, 7.0f), pt(3.0f, 3.0f), pt(7.0f, 3.0f)});
        c.polyline({pt(13.0f, 3.0f), pt(17.0f, 3.0f), pt(17.0f, 7.0f)});
        c.polyline({pt(17.0f, 13.0f), pt(17.0f, 17.0f), pt(13.0f, 17.0f)});
        c.polyline({pt(7.0f, 17.0f), pt(3.0f, 17.0f), pt(3.0f, 13.0f)});
        c.line(11.6f, 6.3f, 11.6f, 12.4f);
        c.line(11.6f, 6.3f, 14.0f, 7.4f);
        c.dot(9.8f, 12.6f, 1.9f);
        break;
    case Kind::SongSwitch:
        c.fillPolygon({pt(3.0f, 5.5f), pt(9.0f, 10.0f), pt(3.0f, 14.5f)});
        c.fillPolygon({pt(9.0f, 5.5f), pt(15.0f, 10.0f), pt(9.0f, 14.5f)});
        c.line(16.6f, 5.5f, 16.6f, 14.5f, 1.5f);
        break;
    case Kind::Coffee:
        c.polyline({pt(4.0f, 8.0f), pt(14.0f, 8.0f), pt(13.4f, 14.0f), pt(12.0f, 16.5f),
                    pt(6.0f, 16.5f), pt(4.6f, 14.0f)},
                   true);
        c.arc(14.0f, 11.0f, 2.3f, -90.0f, 90.0f);
        c.polyline({pt(7.0f, 2.8f), pt(7.8f, 4.1f), pt(7.0f, 5.6f)});
        c.polyline({pt(10.6f, 2.8f), pt(11.4f, 4.1f), pt(10.6f, 5.6f)});
        break;
    case Kind::Guide:
        c.ellipse(2.5f, 2.5f, 17.5f, 17.5f);
        c.fillPolygon({pt(13.2f, 6.8f), pt(11.3f, 11.3f), pt(6.8f, 13.2f), pt(8.7f, 8.7f)});
        break;
    case Kind::ThemeMode:
        c.ellipse(4.0f, 2.5f, 16.0f, 14.5f);
        c.fillLeftHalf(10.0f, 8.5f, 6.0f);
        c.line(3.0f, 17.5f, 17.0f, 17.5f);
        break;
    case Kind::WindowTheme:
        c.rounded(2.5f, 3.0f, 17.5f, 17.0f, 1.8f);
        c.line(2.5f, 6.5f, 17.5f, 6.5f);
        c.ellipse(6.6f, 8.4f, 13.4f, 15.2f);
        c.fillLeftHalf(10.0f, 11.8f, 3.4f);
        break;
    case Kind::Link:
        c.rounded(2.5f, 7.0f, 11.5f, 13.0f, 3.0f);
        c.rounded(8.5f, 7.0f, 17.5f, 13.0f, 3.0f);
        break;
    case Kind::UiFont:
        c.rounded(2.5f, 3.0f, 17.5f, 17.0f, 1.8f);
        c.line(2.5f, 6.5f, 17.5f, 6.5f);
        c.polyline({pt(7.0f, 15.0f), pt(10.0f, 8.8f), pt(13.0f, 15.0f)});
        c.line(8.2f, 12.6f, 11.8f, 12.6f);
        break;
    case Kind::AppBadge:
        c.rounded(2.5f, 4.5f, 14.0f, 16.0f, 3.0f);
        c.dot(14.5f, 5.5f, 3.0f);
        break;
    case Kind::ContextMenu:
        c.rounded(6.0f, 5.0f, 17.5f, 17.5f, 1.8f);
        c.line(9.0f, 9.0f, 14.5f, 9.0f);
        c.line(9.0f, 12.0f, 14.5f, 12.0f);
        c.line(9.0f, 15.0f, 12.5f, 15.0f);
        c.fillPolygon({pt(2.0f, 1.8f), pt(2.0f, 8.4f), pt(3.6f, 6.8f), pt(4.8f, 9.3f),
                       pt(6.0f, 8.7f), pt(4.8f, 6.3f), pt(7.0f, 6.3f)});
        break;
    case Kind::Layers:
        c.polyline({pt(10.0f, 3.0f), pt(17.0f, 7.0f), pt(10.0f, 11.0f), pt(3.0f, 7.0f)}, true);
        c.polyline({pt(3.0f, 10.5f), pt(10.0f, 14.5f), pt(17.0f, 10.5f)});
        c.polyline({pt(3.0f, 14.0f), pt(10.0f, 18.0f), pt(17.0f, 14.0f)});
        break;
    case Kind::Particles:
        c.rounded(2.5f, 3.0f, 17.5f, 17.0f, 2.0f);
        c.sparkle(7.2f, 8.0f, 3.0f);
        c.dot(13.0f, 6.6f, 0.9f);
        c.dot(12.5f, 12.6f, 1.2f);
        c.dot(6.8f, 13.8f, 0.8f);
        break;
    case Kind::SelectArea:
        for (const float from : {3.0f, 8.5f, 14.0f}) {
            c.line(from, 3.0f, from + 3.0f, 3.0f);
            c.line(from, 17.0f, from + 3.0f, 17.0f);
            c.line(3.0f, from, 3.0f, from + 3.0f);
            c.line(17.0f, from, 17.0f, from + 3.0f);
        }
        c.fillRounded(7.0f, 7.0f, 13.0f, 13.0f, 1.2f);
        break;
    case Kind::Filter:
        c.polyline({pt(3.0f, 4.0f), pt(17.0f, 4.0f), pt(11.5f, 10.5f), pt(11.5f, 16.0f),
                    pt(8.5f, 14.5f), pt(8.5f, 10.5f)},
                   true);
        break;
    case Kind::Order:
        c.dot(4.0f, 10.0f, 2.0f);
        c.line(6.5f, 10.0f, 7.8f, 10.0f);
        c.ellipse(8.0f, 8.0f, 12.0f, 12.0f);
        c.line(12.2f, 10.0f, 13.5f, 10.0f);
        c.ellipse(14.0f, 8.0f, 18.0f, 12.0f);
        break;
    case Kind::DockEdge:
        c.rounded(2.5f, 3.5f, 17.5f, 16.5f, 1.8f);
        c.fillRounded(4.0f, 5.0f, 16.0f, 7.4f, 0.8f);
        c.line(10.0f, 10.0f, 10.0f, 14.5f);
        c.polyline({pt(7.8f, 12.0f), pt(10.0f, 9.8f), pt(12.2f, 12.0f)});
        break;
    case Kind::Orientation:
        c.rounded(2.5f, 7.5f, 17.5f, 12.5f, 2.5f);
        c.rounded(7.5f, 2.5f, 12.5f, 17.5f, 2.5f);
        break;
    case Kind::Collapse:
        c.line(3.0f, 3.0f, 17.0f, 3.0f);
        c.polyline({pt(7.5f, 7.6f), pt(10.0f, 5.4f), pt(12.5f, 7.6f)});
        c.rounded(4.5f, 10.0f, 15.5f, 15.0f, 2.5f);
        break;
    case Kind::SidePlacement:
        c.rounded(2.5f, 6.5f, 17.5f, 13.5f, 2.0f);
        c.fillRounded(4.3f, 8.3f, 8.0f, 11.7f, 0.8f);
        c.rounded(12.0f, 8.3f, 15.7f, 11.7f, 0.8f, 0.9f);
        break;
    case Kind::Width:
        c.line(3.0f, 4.0f, 3.0f, 16.0f);
        c.line(17.0f, 4.0f, 17.0f, 16.0f);
        c.line(5.8f, 10.0f, 14.2f, 10.0f);
        c.polyline({pt(7.8f, 8.0f), pt(5.8f, 10.0f), pt(7.8f, 12.0f)});
        c.polyline({pt(12.2f, 8.0f), pt(14.2f, 10.0f), pt(12.2f, 12.0f)});
        break;
    case Kind::FloatingBar:
        c.rounded(2.5f, 5.5f, 17.5f, 12.5f, 3.5f);
        c.line(6.0f, 9.0f, 14.0f, 9.0f);
        c.line(6.0f, 16.0f, 14.0f, 16.0f, 0.9f);
        break;
    case Kind::Scale:
        c.rounded(3.0f, 9.0f, 11.0f, 17.0f, 1.2f);
        c.line(9.5f, 10.5f, 16.0f, 4.0f);
        c.polyline({pt(11.5f, 4.0f), pt(16.0f, 4.0f), pt(16.0f, 8.5f)});
        break;
    case Kind::Invert:
        c.fillRounded(3.0f, 3.0f, 11.0f, 11.0f, 1.5f);
        c.rounded(9.0f, 9.0f, 17.0f, 17.0f, 1.5f);
        break;
    case Kind::Pin:
        c.polyline({pt(7.0f, 2.5f), pt(13.0f, 2.5f), pt(12.0f, 7.5f), pt(15.0f, 11.0f),
                    pt(5.0f, 11.0f), pt(8.0f, 7.5f)},
                   true);
        c.line(10.0f, 11.0f, 10.0f, 17.5f);
        break;
    case Kind::Shield:
        c.curve({pt(10.0f, 2.5f), pt(12.0f, 3.8f), pt(14.5f, 4.6f), pt(16.0f, 4.8f),
                 pt(16.0f, 11.0f), pt(13.5f, 15.5f), pt(10.0f, 17.5f), pt(6.5f, 15.5f),
                 pt(4.0f, 11.0f), pt(4.0f, 4.8f), pt(5.5f, 4.6f), pt(8.0f, 3.8f),
                 pt(10.0f, 2.5f)});
        c.polyline({pt(7.2f, 10.0f), pt(9.2f, 12.0f), pt(12.8f, 8.0f)});
        break;
    case Kind::Lock:
        c.rounded(4.0f, 9.0f, 16.0f, 17.0f, 1.8f);
        c.arc(10.0f, 7.0f, 3.5f, 180.0f, 360.0f);
        c.line(6.5f, 7.0f, 6.5f, 9.0f);
        c.line(13.5f, 7.0f, 13.5f, 9.0f);
        c.line(10.0f, 12.0f, 10.0f, 14.2f, 1.6f);
        break;
    case Kind::Tune:
        c.line(3.0f, 7.0f, 17.0f, 7.0f);
        c.line(3.0f, 13.0f, 17.0f, 13.0f);
        c.dot(13.0f, 7.0f, 2.2f);
        c.dot(7.0f, 13.0f, 2.2f);
        break;
    case Kind::Blur:
        c.dot(10.0f, 10.0f, 3.2f);
        for (int index = 0; index < 8; ++index) {
            const auto at = c.polar(10.0f, 10.0f, 6.6f, 45.0f * static_cast<float>(index));
            c.dot(at.x, at.y, 0.85f);
        }
        break;
    case Kind::Chip:
        c.rounded(5.0f, 5.0f, 15.0f, 15.0f, 1.6f);
        c.rounded(8.0f, 8.0f, 12.0f, 12.0f, 0.6f, 0.9f);
        for (const float at : {8.0f, 12.0f}) {
            c.line(at, 2.5f, at, 5.0f);
            c.line(at, 15.0f, at, 17.5f);
            c.line(2.5f, at, 5.0f, at);
            c.line(15.0f, at, 17.5f, at);
        }
        break;
    case Kind::Checklist:
        c.polyline({pt(3.0f, 5.6f), pt(4.7f, 7.2f), pt(7.4f, 4.3f)});
        c.line(10.0f, 5.8f, 17.0f, 5.8f);
        c.polyline({pt(3.0f, 11.6f), pt(4.7f, 13.2f), pt(7.4f, 10.3f)});
        c.line(10.0f, 11.8f, 17.0f, 11.8f);
        c.line(10.0f, 16.6f, 15.0f, 16.6f);
        break;
    case Kind::Compact:
        c.polyline({pt(7.5f, 3.0f), pt(10.0f, 5.5f), pt(12.5f, 3.0f)});
        c.line(3.0f, 8.5f, 17.0f, 8.5f);
        c.line(3.0f, 11.5f, 17.0f, 11.5f);
        c.polyline({pt(7.5f, 17.0f), pt(10.0f, 14.5f), pt(12.5f, 17.0f)});
        break;
    case Kind::Tag:
        c.polyline({pt(3.0f, 3.0f), pt(10.0f, 3.0f), pt(17.0f, 10.0f), pt(10.0f, 17.0f),
                    pt(3.0f, 10.0f)},
                   true);
        c.dot(6.6f, 6.6f, 1.1f);
        break;
    case Kind::Frosted:
        c.rounded(3.0f, 3.0f, 17.0f, 17.0f, 2.5f);
        c.line(6.0f, 10.0f, 10.0f, 6.0f, 0.9f);
        c.line(6.0f, 14.0f, 14.0f, 6.0f, 0.9f);
        c.line(10.0f, 14.0f, 14.0f, 10.0f, 0.9f);
        break;
    case Kind::Swatch:
        c.rounded(3.0f, 3.0f, 17.0f, 17.0f, 2.5f);
        c.fillRounded(5.0f, 5.0f, 15.0f, 11.0f, 1.2f);
        c.line(6.0f, 14.0f, 14.0f, 14.0f);
        break;
    case Kind::Dropper:
        c.line(4.5f, 15.5f, 10.5f, 9.5f, 2.4f);
        c.line(9.0f, 8.0f, 12.0f, 11.0f, 1.4f);
        c.dot(13.6f, 6.4f, 2.6f);
        c.line(3.5f, 16.5f, 4.5f, 15.5f);
        break;
    case Kind::TextColor:
        c.polyline({pt(5.0f, 13.0f), pt(10.0f, 3.0f), pt(15.0f, 13.0f)});
        c.line(7.0f, 9.5f, 13.0f, 9.5f);
        c.fillRounded(3.0f, 15.0f, 17.0f, 17.6f, 0.8f);
        break;
    case Kind::AlbumColor:
        c.rounded(2.5f, 2.5f, 12.5f, 12.5f, 1.6f);
        c.ellipse(5.5f, 5.5f, 9.5f, 9.5f, 0.9f);
        c.curve({pt(14.5f, 9.0f), pt(15.5f, 11.0f), pt(17.2f, 12.6f), pt(17.2f, 14.6f),
                 pt(17.2f, 16.2f), pt(16.0f, 17.4f), pt(14.5f, 17.4f), pt(13.0f, 17.4f),
                 pt(11.8f, 16.2f), pt(11.8f, 14.6f), pt(11.8f, 12.6f), pt(13.5f, 11.0f),
                 pt(14.5f, 9.0f)},
                true);
        break;
    case Kind::TextContrast:
        c.polyline({pt(3.0f, 14.0f), pt(6.5f, 5.0f), pt(10.0f, 14.0f)});
        c.line(4.4f, 10.8f, 8.6f, 10.8f);
        c.ellipse(11.0f, 9.0f, 17.0f, 15.0f);
        c.fillLeftHalf(14.0f, 12.0f, 3.0f);
        break;
    case Kind::PlayCircle:
        c.ellipse(2.5f, 2.5f, 17.5f, 17.5f);
        c.fillPolygon({pt(8.2f, 6.6f), pt(13.6f, 10.0f), pt(8.2f, 13.4f)});
        break;
    case Kind::Eye:
        c.curve({pt(2.5f, 10.0f), pt(5.0f, 5.5f), pt(15.0f, 5.5f), pt(17.5f, 10.0f),
                 pt(15.0f, 14.5f), pt(5.0f, 14.5f), pt(2.5f, 10.0f)});
        c.ellipse(7.5f, 7.5f, 12.5f, 12.5f);
        c.dot(10.0f, 10.0f, 1.0f);
        break;
    case Kind::MediaSession:
        c.line(7.2f, 4.5f, 7.2f, 13.0f);
        c.line(7.2f, 4.5f, 10.0f, 5.6f);
        c.dot(5.2f, 13.0f, 2.2f);
        c.arc(10.5f, 10.0f, 3.2f, -50.0f, 50.0f);
        c.arc(10.5f, 10.0f, 6.2f, -50.0f, 50.0f);
        break;
    case Kind::Shapes:
        c.ellipse(2.5f, 2.5f, 9.5f, 9.5f);
        c.rounded(10.5f, 10.5f, 17.5f, 17.5f, 1.2f);
        c.polyline({pt(14.0f, 2.5f), pt(17.5f, 8.8f), pt(10.5f, 8.8f)}, true);
        c.polyline({pt(6.0f, 10.5f), pt(9.5f, 14.0f), pt(6.0f, 17.5f), pt(2.5f, 14.0f)}, true);
        break;
    case Kind::Glow:
        c.dot(10.0f, 10.0f, 3.0f);
        for (int index = 0; index < 8; ++index) {
            const float angle = 45.0f * static_cast<float>(index);
            const auto from = c.polar(10.0f, 10.0f, 5.3f, angle);
            const auto to = c.polar(10.0f, 10.0f, 7.3f, angle);
            c.line(from.x, from.y, to.x, to.y);
        }
        break;
    case Kind::Afterimage:
        c.rounded(3.5f, 9.0f, 6.5f, 16.5f, 1.0f, 0.9f);
        c.rounded(8.5f, 6.5f, 11.5f, 16.5f, 1.0f, 0.9f);
        c.fillRounded(13.5f, 4.0f, 16.5f, 16.5f, 1.0f);
        break;
    case Kind::PeakDots:
        c.fillRounded(3.5f, 10.0f, 6.5f, 17.0f, 1.0f);
        c.fillRounded(8.5f, 7.5f, 11.5f, 17.0f, 1.0f);
        c.fillRounded(13.5f, 11.0f, 16.5f, 17.0f, 1.0f);
        c.dot(5.0f, 6.6f, 0.9f);
        c.dot(10.0f, 3.8f, 0.9f);
        c.dot(15.0f, 7.6f, 0.9f);
        c.dot(12.5f, 5.0f, 0.7f);
        break;
    case Kind::Shine:
        c.rounded(3.5f, 5.0f, 11.5f, 17.0f, 1.6f);
        c.line(5.8f, 11.5f, 9.2f, 8.1f);
        c.line(5.8f, 14.8f, 9.2f, 11.4f, 0.9f);
        c.sparkle(15.0f, 5.0f, 2.8f);
        break;
    case Kind::Stardust:
        c.sparkle(8.0f, 8.5f, 5.5f);
        c.dot(13.6f, 13.4f, 1.1f);
        c.dot(16.0f, 15.8f, 0.75f);
        c.dot(15.6f, 11.0f, 0.6f);
        break;
    case Kind::Streak:
        c.line(3.0f, 14.0f, 17.0f, 14.0f, 0.9f);
        c.line(7.0f, 14.0f, 12.5f, 14.0f, 2.6f);
        c.sparkle(13.0f, 7.0f, 3.0f);
        break;
    case Kind::Underline:
        c.line(4.0f, 6.0f, 16.0f, 6.0f);
        c.line(4.0f, 9.5f, 12.0f, 9.5f);
        c.curve({pt(3.0f, 14.5f), pt(6.0f, 12.0f), pt(8.0f, 17.0f), pt(10.5f, 14.5f),
                 pt(13.0f, 12.0f), pt(15.0f, 17.0f), pt(17.5f, 14.5f)},
                false, 1.6f);
        break;
    case Kind::Ripple:
        c.dot(10.0f, 13.0f, 1.4f);
        c.arc(10.0f, 13.0f, 4.0f, 200.0f, 340.0f);
        c.arc(10.0f, 13.0f, 7.2f, 205.0f, 335.0f);
        c.line(3.0f, 17.0f, 17.0f, 17.0f, 0.9f);
        break;
    case Kind::FloatWave:
        c.fillRounded(2.5f, 9.5f, 5.3f, 12.3f, 0.7f);
        c.fillRounded(6.6f, 6.8f, 9.4f, 9.6f, 0.7f);
        c.fillRounded(10.7f, 8.6f, 13.5f, 11.4f, 0.7f);
        c.fillRounded(14.8f, 6.0f, 17.6f, 8.8f, 0.7f);
        c.curve({pt(2.5f, 15.5f), pt(6.0f, 13.0f), pt(9.0f, 18.0f), pt(12.5f, 15.5f),
                 pt(14.5f, 14.0f), pt(16.0f, 14.5f), pt(17.5f, 15.0f)});
        break;
    case Kind::LongGlow:
        c.fillRounded(3.0f, 8.6f, 17.0f, 11.4f, 1.4f);
        for (const float x : {6.0f, 10.0f, 14.0f}) {
            const float reach = x == 10.0f ? 2.0f : 1.4f;
            c.line(x, 6.4f - reach, x, 6.4f);
            c.line(x, 13.6f, x, 13.6f + reach);
        }
        break;
    case Kind::Spotlight:
        c.fillRounded(7.0f, 2.2f, 13.0f, 4.8f, 1.0f);
        c.line(8.2f, 5.2f, 4.0f, 14.6f);
        c.line(11.8f, 5.2f, 16.0f, 14.6f);
        c.ellipse(3.5f, 13.5f, 16.5f, 17.5f);
        break;
    case Kind::PopIn:
        c.fillRounded(7.0f, 7.0f, 13.0f, 13.0f, 1.5f);
        c.line(10.0f, 2.5f, 10.0f, 4.5f);
        c.line(10.0f, 15.5f, 10.0f, 17.5f);
        c.line(2.5f, 10.0f, 4.5f, 10.0f);
        c.line(15.5f, 10.0f, 17.5f, 10.0f);
        c.line(4.7f, 4.7f, 5.9f, 5.9f);
        c.line(15.3f, 4.7f, 14.1f, 5.9f);
        c.line(4.7f, 15.3f, 5.9f, 14.1f);
        c.line(15.3f, 15.3f, 14.1f, 14.1f);
        break;
    case Kind::LiquidFill:
        // 水滴外轮廓加底部柔和液面填充，表达逐字液态浸润填充。
        c.curve({pt(10.0f, 2.6f), pt(12.2f, 6.2f), pt(15.6f, 9.2f), pt(15.6f, 12.2f),
                 pt(15.6f, 15.3f), pt(13.1f, 17.5f), pt(10.0f, 17.5f), pt(6.9f, 17.5f),
                 pt(4.4f, 15.3f), pt(4.4f, 12.2f), pt(4.4f, 9.2f), pt(7.8f, 6.2f),
                 pt(10.0f, 2.6f)});
        c.path(true, true, [&](ID2D1GeometrySink* sink, D2D1_FIGURE_BEGIN begin) {
            sink->BeginFigure(c.point(5.4f, 12.4f), begin);
            sink->AddBezier(D2D1::BezierSegment(c.point(7.8f, 10.6f), c.point(11.8f, 13.8f),
                                                c.point(14.6f, 12.0f)));
            sink->AddBezier(D2D1::BezierSegment(c.point(14.6f, 14.9f), c.point(12.6f, 16.5f),
                                                c.point(10.0f, 16.5f)));
            sink->AddBezier(D2D1::BezierSegment(c.point(7.4f, 16.5f), c.point(5.4f, 15.0f),
                                                c.point(5.4f, 12.4f)));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        });
        break;
    case Kind::InterludePulse:
        // 三点递进呼吸脉动：左侧已充能实心点、中央呼吸光环脉动点、右侧待充能空心点。
        c.dot(3.8f, 10.0f, 1.65f);
        c.dot(10.0f, 10.0f, 1.75f);
        c.ellipse(6.7f, 6.7f, 13.3f, 13.3f, 0.95f);
        c.ellipse(14.55f, 8.35f, 17.85f, 11.65f, 1.15f);
        break;
    case Kind::DepthBlur:
        // 中央焦点行清晰实心，上下远离焦点的歌词行呈虚化散点，呼应歌词面板景深模糊。
        c.fillRounded(3.0f, 8.8f, 17.0f, 11.2f, 1.2f);
        for (const float x : {5.4f, 8.5f, 11.5f, 14.6f}) {
            c.dot(x, 4.6f, 0.95f);
            c.dot(x, 15.4f, 0.95f);
        }
        break;
    case Kind::BlurStrength:
        // 由左到右从清晰实线过渡到轻度与重度散焦，表示模糊强度的递进调节。
        c.line(4.5f, 4.2f, 4.5f, 15.8f, 1.75f);
        for (const float y : {5.2f, 10.0f, 14.8f})
            c.dot(9.8f, y, 1.2f);
        c.dot(14.3f, 4.6f, 0.85f);
        c.dot(16.3f, 7.3f, 0.85f);
        c.dot(14.3f, 10.0f, 0.85f);
        c.dot(16.3f, 12.7f, 0.85f);
        c.dot(14.3f, 15.4f, 0.85f);
        break;
    case Kind::Translate:
        c.rounded(2.5f, 2.5f, 11.0f, 11.0f, 1.5f);
        c.polyline({pt(4.6f, 9.4f), pt(6.75f, 4.3f), pt(8.9f, 9.4f)});
        c.line(5.4f, 7.6f, 8.1f, 7.6f);
        c.rounded(9.0f, 9.0f, 17.5f, 17.5f, 1.5f);
        c.line(13.25f, 10.6f, 13.25f, 11.8f);
        c.line(11.0f, 11.8f, 15.5f, 11.8f);
        c.line(11.6f, 16.0f, 14.9f, 12.8f);
        c.line(11.6f, 12.8f, 14.9f, 16.0f);
        break;
    case Kind::MusicFolder:
        c.polyline({pt(2.5f, 6.0f), pt(7.0f, 6.0f), pt(8.5f, 4.0f), pt(14.0f, 4.0f),
                    pt(15.0f, 6.0f)});
        c.rounded(2.5f, 6.0f, 17.5f, 16.5f, 1.5f);
        c.line(11.4f, 8.6f, 11.4f, 13.2f);
        c.line(11.4f, 8.6f, 13.6f, 9.5f);
        c.dot(9.8f, 13.4f, 1.6f);
        break;
    case Kind::History: {
        c.arc(10.0f, 10.0f, 6.5f, 200.0f, 490.0f);
        const auto start = c.polar(10.0f, 10.0f, 6.5f, 200.0f);
        c.polyline({pt(start.x - 0.6f, start.y - 3.0f), start, pt(start.x + 3.0f, start.y - 0.6f)});
        c.polyline({pt(10.0f, 6.5f), pt(10.0f, 10.0f), pt(12.5f, 11.5f)});
        break;
    }
    case Kind::Globe:
        c.ellipse(2.5f, 2.5f, 17.5f, 17.5f);
        c.ellipse(6.8f, 2.5f, 13.2f, 17.5f);
        c.line(2.5f, 10.0f, 17.5f, 10.0f);
        c.line(3.8f, 6.2f, 16.2f, 6.2f, 0.9f);
        c.line(3.8f, 13.8f, 16.2f, 13.8f, 0.9f);
        break;
    case Kind::Key:
        c.ellipse(2.5f, 5.5f, 9.5f, 12.5f);
        c.dot(6.0f, 9.0f, 1.0f);
        c.line(9.5f, 9.0f, 17.0f, 9.0f);
        c.line(14.0f, 9.0f, 14.0f, 12.0f);
        c.line(16.6f, 9.0f, 16.6f, 11.4f);
        break;
    case Kind::Cube:
        c.polyline({pt(10.0f, 2.5f), pt(16.5f, 6.0f), pt(16.5f, 14.0f), pt(10.0f, 17.5f),
                    pt(3.5f, 14.0f), pt(3.5f, 6.0f)},
                   true);
        c.polyline({pt(3.5f, 6.0f), pt(10.0f, 9.5f), pt(16.5f, 6.0f)});
        c.line(10.0f, 9.5f, 10.0f, 17.5f);
        break;
    case Kind::Infinity:
        c.curve({pt(10.0f, 10.0f), pt(12.0f, 7.0f), pt(16.8f, 7.0f), pt(16.8f, 10.0f),
                 pt(16.8f, 13.0f), pt(12.0f, 13.0f), pt(10.0f, 10.0f), pt(8.0f, 7.0f),
                 pt(3.2f, 7.0f), pt(3.2f, 10.0f), pt(3.2f, 13.0f), pt(8.0f, 13.0f),
                 pt(10.0f, 10.0f)});
        break;
    case Kind::Stack:
        c.rounded(2.5f, 6.5f, 13.5f, 17.5f, 1.6f);
        c.polyline({pt(6.5f, 6.5f), pt(6.5f, 4.0f), pt(8.0f, 2.5f), pt(16.0f, 2.5f),
                    pt(17.5f, 4.0f), pt(17.5f, 12.0f), pt(16.0f, 13.5f), pt(13.5f, 13.5f)});
        break;
    case Kind::Metronome:
        c.polyline({pt(7.5f, 2.5f), pt(12.5f, 2.5f), pt(16.0f, 17.0f), pt(4.0f, 17.0f)}, true);
        c.line(5.2f, 13.5f, 14.8f, 13.5f);
        c.line(10.0f, 13.5f, 14.5f, 5.0f);
        c.dot(12.6f, 8.6f, 1.2f);
        break;
    case Kind::Egg:
        c.curve({pt(10.0f, 2.5f), pt(13.8f, 2.5f), pt(16.5f, 8.5f), pt(16.5f, 12.0f),
                 pt(16.5f, 15.6f), pt(13.6f, 17.5f), pt(10.0f, 17.5f), pt(6.4f, 17.5f),
                 pt(3.5f, 15.6f), pt(3.5f, 12.0f), pt(3.5f, 8.5f), pt(6.2f, 2.5f),
                 pt(10.0f, 2.5f)});
        c.polyline({pt(4.0f, 10.8f), pt(6.4f, 12.6f), pt(8.4f, 10.6f), pt(10.4f, 12.6f),
                    pt(12.4f, 10.6f), pt(14.4f, 12.6f), pt(16.0f, 11.0f)});
        break;
    case Kind::Transition:
        c.rounded(7.5f, 4.0f, 17.5f, 15.0f, 1.6f);
        c.line(2.5f, 6.8f, 5.0f, 6.8f);
        c.line(1.8f, 9.5f, 5.0f, 9.5f);
        c.line(3.2f, 12.2f, 5.0f, 12.2f);
        break;
    case Kind::PlayWindow:
        c.rounded(2.5f, 3.0f, 17.5f, 17.0f, 1.8f);
        c.line(2.5f, 6.5f, 17.5f, 6.5f);
        c.fillPolygon({pt(8.4f, 9.0f), pt(12.6f, 11.75f), pt(8.4f, 14.5f)});
        break;
    case Kind::Film:
        c.rounded(3.0f, 2.5f, 17.0f, 17.5f, 1.5f);
        c.line(6.5f, 2.5f, 6.5f, 17.5f);
        c.line(13.5f, 2.5f, 13.5f, 17.5f);
        for (const float y : {6.0f, 10.0f, 14.0f}) {
            c.line(3.0f, y, 6.5f, y, 0.9f);
            c.line(13.5f, y, 17.0f, y, 0.9f);
        }
        break;
    case Kind::Bolt:
        c.polyline({pt(11.5f, 2.0f), pt(4.5f, 11.0f), pt(9.5f, 11.0f), pt(8.5f, 18.0f),
                    pt(15.5f, 9.0f), pt(10.5f, 9.0f)},
                   true);
        break;
    case Kind::Target:
        c.ellipse(2.5f, 2.5f, 17.5f, 17.5f);
        c.ellipse(6.0f, 6.0f, 14.0f, 14.0f);
        c.dot(10.0f, 10.0f, 1.5f);
        break;
    case Kind::Trash:
        c.line(3.0f, 5.5f, 17.0f, 5.5f);
        c.polyline({pt(8.0f, 5.5f), pt(8.0f, 3.0f), pt(12.0f, 3.0f), pt(12.0f, 5.5f)});
        c.polyline({pt(4.8f, 5.5f), pt(5.8f, 17.0f), pt(14.2f, 17.0f), pt(15.2f, 5.5f)});
        c.line(8.3f, 8.6f, 8.5f, 14.0f);
        c.line(11.7f, 8.6f, 11.5f, 14.0f);
        break;
    case Kind::DailyQuote:
        c.polyline({pt(4.5f, 3.0f), pt(15.5f, 3.0f), pt(17.5f, 5.0f), pt(17.5f, 12.0f),
                    pt(15.5f, 14.0f), pt(9.5f, 14.0f), pt(5.8f, 17.5f), pt(6.0f, 14.0f),
                    pt(4.5f, 14.0f), pt(2.5f, 12.0f), pt(2.5f, 5.0f)},
                   true);
        c.dot(7.4f, 7.6f, 1.2f);
        c.line(8.4f, 8.0f, 7.4f, 10.6f);
        c.dot(12.4f, 7.6f, 1.2f);
        c.line(13.4f, 8.0f, 12.4f, 10.6f);
        break;
    case Kind::Pencil:
        c.polyline({pt(4.0f, 16.0f), pt(4.5f, 12.5f), pt(13.0f, 4.0f), pt(16.0f, 7.0f),
                    pt(7.5f, 15.5f)},
                   true);
        c.line(11.5f, 5.5f, 14.5f, 8.5f);
        break;
    case Kind::Feed:
        c.dot(4.6f, 15.4f, 1.6f);
        c.arc(4.0f, 16.0f, 6.0f, 270.0f, 360.0f);
        c.arc(4.0f, 16.0f, 11.0f, 270.0f, 360.0f);
        break;
    case Kind::CheckSquare:
        c.rounded(3.0f, 3.0f, 17.0f, 17.0f, 2.5f);
        c.polyline({pt(6.5f, 10.2f), pt(9.0f, 12.7f), pt(13.8f, 7.5f)});
        break;
    case Kind::Unplug:
        c.rounded(6.0f, 7.0f, 14.0f, 12.5f, 1.5f);
        c.line(8.0f, 7.0f, 8.0f, 3.5f);
        c.line(12.0f, 7.0f, 12.0f, 3.5f);
        c.line(10.0f, 12.5f, 10.0f, 17.5f);
        c.line(3.0f, 3.0f, 17.0f, 17.0f);
        break;
    case Kind::Power:
        // 电源符号：顶部开口的圆弧加竖线，用于开机自启动。
        c.arc(10.0f, 11.0f, 6.5f, 300.0f, 600.0f);
        c.line(10.0f, 2.5f, 10.0f, 9.5f);
        break;
    case Kind::Drive:
        // 硬盘：圆角盘体 + 指示灯 + 盘片弧线。
        c.rounded(2.5f, 5.0f, 17.5f, 15.0f, 1.8f);
        c.line(2.5f, 11.0f, 17.5f, 11.0f);
        c.dot(13.6f, 13.0f, 0.9f);
        c.arc(9.0f, 8.0f, 2.6f, 200.0f, 340.0f, 0.9f);
        c.line(4.5f, 8.0f, 7.5f, 8.0f, 0.9f);
        break;
    case Kind::Battery:
        // 电池：圆角外壳 + 正极凸起 + 电量填充。
        c.rounded(2.5f, 5.5f, 15.5f, 14.5f, 1.6f);
        c.rounded(16.2f, 8.2f, 17.8f, 11.8f, 0.8f);
        c.fillRounded(4.3f, 7.3f, 9.2f, 12.7f, 0.7f);
        c.fillRounded(9.8f, 7.3f, 13.6f, 12.7f, 0.7f);
        break;
    case Kind::None:
        break;
    }
    if (c.round)
        c.round->Release();
    if (c.factory)
        c.factory->Release();
}

} // namespace settings_icon
