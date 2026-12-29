#include "ui/taskbar/resource_icons.h"

#include <wrl/client.h>

#include <algorithm>
#include <initializer_list>

namespace resource_icon {
namespace {

using Microsoft::WRL::ComPtr;

struct Canvas {
    ID2D1RenderTarget* target = nullptr;
    ID2D1Brush* brush = nullptr;
    ID2D1Factory* factory = nullptr;
    ID2D1StrokeStyle* round = nullptr;
    float cx = 0.0f;
    float cy = 0.0f;
    float scale = 1.0f;
    float stroke = 1.15f;

    // 16×16 归一化图标网格。
    D2D1_POINT_2F point(float x, float y) const {
        return D2D1::Point2F(cx + (x - 8.0f) * scale, cy + (y - 8.0f) * scale);
    }

    D2D1_RECT_F rect(float left, float top, float right, float bottom) const {
        const auto a = point(left, top);
        const auto b = point(right, bottom);
        return D2D1::RectF(a.x, a.y, b.x, b.y);
    }

    void line(float x1, float y1, float x2, float y2, float widthScale = 1.0f) const {
        target->DrawLine(point(x1, y1), point(x2, y2), brush, stroke * widthScale, round);
    }

    void rounded(float left, float top, float right, float bottom, float radius,
                 float widthScale = 1.0f) const {
        target->DrawRoundedRectangle(
            D2D1::RoundedRect(rect(left, top, right, bottom), radius * scale, radius * scale),
            brush, stroke * widthScale, round);
    }

    void fillRounded(float left, float top, float right, float bottom, float radius) const {
        target->FillRoundedRectangle(
            D2D1::RoundedRect(rect(left, top, right, bottom), radius * scale, radius * scale),
            brush);
    }

    void ellipse(float left, float top, float right, float bottom, float widthScale = 1.0f) const {
        const auto r = rect(left, top, right, bottom);
        target->DrawEllipse(
            D2D1::Ellipse(D2D1::Point2F((r.left + r.right) * 0.5f, (r.top + r.bottom) * 0.5f),
                          (r.right - r.left) * 0.5f, (r.bottom - r.top) * 0.5f),
            brush, stroke * widthScale, round);
    }

    void dot(float x, float y, float radius) const {
        target->FillEllipse(D2D1::Ellipse(point(x, y), radius * scale, radius * scale), brush);
    }

    void polyline(std::initializer_list<D2D1_POINT_2F> points, float widthScale = 1.0f) const {
        if (!factory || points.size() < 2)
            return;
        ComPtr<ID2D1PathGeometry> geometry;
        if (FAILED(factory->CreatePathGeometry(&geometry)))
            return;
        ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(geometry->Open(&sink)))
            return;
        auto it = points.begin();
        sink->BeginFigure(point(it->x, it->y), D2D1_FIGURE_BEGIN_HOLLOW);
        for (++it; it != points.end(); ++it)
            sink->AddLine(point(it->x, it->y));
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        if (SUCCEEDED(sink->Close()))
            target->DrawGeometry(geometry.Get(), brush, stroke * widthScale, round);
    }
};

constexpr D2D1_POINT_2F pt(float x, float y) { return D2D1_POINT_2F{x, y}; }

} // namespace

void draw(ID2D1RenderTarget* target, Kind kind, const D2D1_RECT_F& bounds, ID2D1Brush* brush) {
    if (!target || !brush || bounds.right <= bounds.left || bounds.bottom <= bounds.top)
        return;

    const float size = std::min(bounds.right - bounds.left, bounds.bottom - bounds.top);
    if (size <= 1.0f)
        return;

    ComPtr<ID2D1Factory> factory;
    target->GetFactory(&factory);
    ComPtr<ID2D1StrokeStyle> round;
    if (factory) {
        D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
            D2D1_LINE_JOIN_ROUND);
        factory->CreateStrokeStyle(props, nullptr, 0, &round);
    }

    const Canvas c{
        target,
        brush,
        factory.Get(),
        round.Get(),
        (bounds.left + bounds.right) * 0.5f,
        (bounds.top + bounds.bottom) * 0.5f,
        size / 16.0f,
        std::clamp(size * 0.088f, 1.15f, 1.45f),
    };

    switch (kind) {
    case Kind::Cpu:
        // 芯片外框 + 中心核心 + 四周引脚
        c.rounded(3.5f, 3.5f, 12.5f, 12.5f, 1.5f);
        c.fillRounded(6.0f, 6.0f, 10.0f, 10.0f, 0.7f);
        for (const float p : {5.8f, 10.2f}) {
            c.line(p, 1.0f, p, 3.5f);
            c.line(p, 12.5f, p, 15.0f);
            c.line(1.0f, p, 3.5f, p);
            c.line(12.5f, p, 15.0f, p);
        }
        break;
    case Kind::Memory:
        // 横向内存条 + 双颗粒 + 底部金手指引脚
        c.rounded(1.0f, 3.4f, 15.0f, 10.8f, 1.3f);
        c.fillRounded(3.4f, 5.4f, 6.8f, 8.8f, 0.5f);
        c.fillRounded(9.2f, 5.4f, 12.6f, 8.8f, 0.5f);
        for (const float x : {3.6f, 6.5f, 9.5f, 12.4f})
            c.line(x, 10.8f, x, 14.0f);
        break;
    case Kind::Upload:
        // 向上箭头
        c.line(8.0f, 2.0f, 8.0f, 14.2f, 1.08f);
        c.polyline({pt(3.2f, 6.6f), pt(8.0f, 1.8f), pt(12.8f, 6.6f)}, 1.08f);
        break;
    case Kind::Download:
        // 向下箭头（与上行镜像）
        c.line(8.0f, 1.8f, 8.0f, 14.0f, 1.08f);
        c.polyline({pt(3.2f, 9.4f), pt(8.0f, 14.2f), pt(12.8f, 9.4f)}, 1.08f);
        break;
    case Kind::Gpu:
        // 显卡轮廓：左侧挡板折角 + 散热条 + 右侧风扇 + 底部接口
        c.polyline({pt(1.0f, 2.4f), pt(2.8f, 2.4f), pt(2.8f, 14.0f)});
        c.rounded(2.8f, 3.6f, 15.0f, 12.4f, 1.4f);
        c.line(5.2f, 5.6f, 5.2f, 10.4f);
        c.ellipse(7.7f, 5.1f, 13.3f, 10.7f);
        c.dot(10.5f, 7.9f, 0.95f);
        c.line(5.2f, 14.2f, 12.2f, 14.2f);
        break;
    case Kind::CpuFrequency:
        // 时钟脉冲波形
        c.polyline({pt(1.0f, 8.6f), pt(4.1f, 8.6f), pt(6.2f, 2.0f), pt(9.8f, 14.0f),
                    pt(11.9f, 8.6f), pt(15.0f, 8.6f)},
                   1.05f);
        break;
    case Kind::Disk:
        // 磁盘盘片 + 中心轴 + 内圈 + 底部托架
        c.ellipse(2.0f, 2.0f, 14.0f, 14.0f);
        c.ellipse(4.8f, 4.8f, 11.2f, 11.2f, 0.85f);
        c.dot(8.0f, 8.0f, 1.35f);
        c.line(2.0f, 14.6f, 14.0f, 14.6f);
        break;
    case Kind::Battery:
        // 电池外框 + 右侧正极凸点 + 内部电量条
        c.rounded(1.5f, 4.5f, 12.5f, 11.5f, 1.4f);
        c.line(13.4f, 6.9f, 13.4f, 9.1f, 1.5f);
        c.fillRounded(3.3f, 6.3f, 8.2f, 9.7f, 0.6f);
        break;
    }
}

} // namespace resource_icon
