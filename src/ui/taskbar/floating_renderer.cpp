#include "ui/taskbar/floating_renderer.h"

#include "ui/settings_icons.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace taskbar_detail {

ID2D1PathGeometry* FloatingRenderer::ensureIslandGeometry(ID2D1Factory* factory, float wDip,
                                                          float hDip, float progress,
                                                          FloatingDockEdge dockEdge) {
    if (!factory || wDip <= 0.0f || hDip <= 0.0f)
        return nullptr;
    const float t = std::clamp(progress, 0.0f, 1.0f);
    if (islandGeometry_ && islandKey_.factory == factory &&
        std::abs(islandKey_.w - wDip) < 0.01f && std::abs(islandKey_.h - hDip) < 0.01f &&
        std::abs(islandKey_.progress - t) < 0.0005f && islandKey_.edge == dockEdge) {
        return islandGeometry_.Get();
    }

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> path;
    if (FAILED(factory->CreatePathGeometry(path.GetAddressOf())))
        return nullptr;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(path->Open(sink.GetAddressOf())))
        return nullptr;

    const bool verticalEdge =
        dockEdge == FloatingDockEdge::Left || dockEdge == FloatingDockEdge::Right;
    const float along = verticalEdge ? hDip : wDip;
    const float thickness = verticalEdge ? wDip : hDip;
    const float inset =
        std::min(along * 0.25f, thickness * FloatingController::kIslandSlantRatio) * (1.0f - t);
    const float nearRadius = std::min(FloatingController::kCapsuleRadius * t, thickness * 0.5f);
    const float farRadius =
        std::min(FloatingController::kCapsuleRadius * t +
                     FloatingController::kIslandFarRadius * (1.0f - t),
                 thickness * 0.5f);

    auto map = [&](float u, float v) {
        switch (dockEdge) {
        case FloatingDockEdge::Bottom:
            return D2D1::Point2F(u, hDip - v);
        case FloatingDockEdge::Left:
            return D2D1::Point2F(v, u);
        case FloatingDockEdge::Right:
            return D2D1::Point2F(wDip - v, u);
        default:
            return D2D1::Point2F(u, v);
        }
    };
    const std::array<D2D1_POINT_2F, 4> corners = {
        map(0.0f, 0.0f), map(along, 0.0f), map(along - inset, thickness), map(inset, thickness)};
    const std::array<float, 4> radii = {nearRadius, nearRadius, farRadius, farRadius};
    auto towards = [](D2D1_POINT_2F from, D2D1_POINT_2F to, float distance) {
        const float dx = to.x - from.x;
        const float dy = to.y - from.y;
        const float length = std::max(0.001f, std::sqrt(dx * dx + dy * dy));
        const float ratio = std::min(0.5f, distance / length);
        return D2D1::Point2F(from.x + dx * ratio, from.y + dy * ratio);
    };
    for (size_t i = 0; i < corners.size(); ++i) {
        const D2D1_POINT_2F vertex = corners[i];
        const D2D1_POINT_2F previous = corners[(i + 3) % 4];
        const D2D1_POINT_2F next = corners[(i + 1) % 4];
        const D2D1_POINT_2F entry = towards(vertex, previous, radii[i]);
        const D2D1_POINT_2F exit = towards(vertex, next, radii[i]);
        if (i == 0)
            sink->BeginFigure(entry, D2D1_FIGURE_BEGIN_FILLED);
        else
            sink->AddLine(entry);
        if (radii[i] > 0.01f)
            sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(vertex, exit));
    }
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (FAILED(sink->Close()))
        return nullptr;

    islandGeometry_ = std::move(path);
    islandKey_ = {factory, wDip, hDip, t, dockEdge};
    return islandGeometry_.Get();
}

void FloatingRenderer::fillPanel(ID2D1DeviceContext* rt, ID2D1SolidColorBrush* brushBackground,
                                 ID2D1Geometry* geometry, const D2D1_ROUNDED_RECT* rounded,
                                 float scale, float alpha, bool lightTheme) const {
    if (!rt || !brushBackground || (!geometry && !rounded))
        return;
    const float pixel = 1.0f / std::max(scale, 1.0f);
    if (alpha > 0.0f) {
        brushBackground->SetColor(lightTheme ? D2D1::ColorF(0.98f, 0.98f, 0.98f, alpha)
                                             : D2D1::ColorF(0.13f, 0.13f, 0.13f, alpha));
        if (geometry)
            rt->FillGeometry(geometry, brushBackground);
        else
            rt->FillRoundedRectangle(*rounded, brushBackground);
    }
    const float borderAlpha = std::min(1.0f, alpha * 1.5f);
    if (borderAlpha <= 0.0f)
        return;
    brushBackground->SetColor(lightTheme ? D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.10f * borderAlpha)
                                         : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f * borderAlpha));
    if (geometry) {
        rt->DrawGeometry(geometry, brushBackground, pixel);
        return;
    }
    D2D1_ROUNDED_RECT border = *rounded;
    border.rect = D2D1::RectF(rounded->rect.left + pixel * 0.5f, rounded->rect.top + pixel * 0.5f,
                              rounded->rect.right - pixel * 0.5f,
                              rounded->rect.bottom - pixel * 0.5f);
    border.radiusX = std::max(0.0f, rounded->radiusX - pixel * 0.5f);
    border.radiusY = border.radiusX;
    rt->DrawRoundedRectangle(border, brushBackground, pixel);
}

void FloatingRenderer::drawPanel(const FloatingPanelRenderInput& input) {
    if (!input.rt || !input.rounded)
        return;
    ID2D1Geometry* geometry =
        input.islandShrunk
            ? ensureIslandGeometry(input.factory, input.widthDip, input.heightDip,
                                   input.islandProgress, input.islandDockEdge)
            : nullptr;
    fillPanel(input.rt, input.brushBackground, geometry, input.rounded, input.scale, input.alpha,
              input.lightTheme);
}

ID2D1PathGeometry* FloatingRenderer::ensureLockShackleGeometry(ID2D1Factory* factory, float w,
                                                               float h, bool locked) {
    if (!factory || w <= 0.0f || h <= 0.0f)
        return nullptr;
    if (lockShackleGeometry_ && lockKey_.factory == factory &&
        std::abs(lockKey_.w - w) < 0.01f && std::abs(lockKey_.h - h) < 0.01f &&
        lockKey_.locked == locked) {
        return lockShackleGeometry_.Get();
    }

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> path;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(path.GetAddressOf())) ||
        FAILED(path->Open(sink.GetAddressOf())))
        return nullptr;

    const float bodyTop = h * 0.46f;
    const float left = w * 0.31f;
    const float right = w * 0.69f;
    const float radius = (right - left) * 0.5f;
    const float lift = locked ? 0.0f : h * 0.12f;
    const float archY = h * 0.06f + radius - lift;

    sink->BeginFigure(D2D1::Point2F(left, bodyTop), D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddLine(D2D1::Point2F(left, archY));
    sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(right, archY), D2D1::SizeF(radius, radius), 0.0f,
                                  D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    sink->AddLine(D2D1::Point2F(right, locked ? bodyTop : archY + h * 0.1f));
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    if (FAILED(sink->Close()))
        return nullptr;

    lockShackleGeometry_ = std::move(path);
    lockKey_ = {factory, w, h, locked};
    return lockShackleGeometry_.Get();
}

void FloatingRenderer::drawLockIcon(ID2D1DeviceContext* rt, ID2D1Factory* factory,
                                    const D2D1_RECT_F& r, bool locked, ID2D1Brush* brush) {
    if (!rt || !brush || !factory)
        return;
    const float w = r.right - r.left;
    const float h = r.bottom - r.top;
    const float stroke = std::max(1.2f, w * 0.1f);
    const D2D1_RECT_F body =
        D2D1::RectF(r.left + w * 0.16f, r.top + h * 0.46f, r.right - w * 0.16f, r.bottom - h * 0.04f);
    rt->FillRoundedRectangle(D2D1::RoundedRect(body, w * 0.12f, w * 0.12f), brush);

    ID2D1PathGeometry* shackle = ensureLockShackleGeometry(factory, w, h, locked);
    if (!shackle)
        return;
    D2D1_MATRIX_3X2_F oldTransform{};
    rt->GetTransform(&oldTransform);
    rt->SetTransform(D2D1::Matrix3x2F::Translation(r.left, r.top) * oldTransform);
    rt->DrawGeometry(shackle, brush, stroke);
    rt->SetTransform(oldTransform);
}

void FloatingRenderer::drawTools(const FloatingToolsRenderInput& input) {
    if (!input.rt || !input.brushBtn)
        return;
    for (size_t i = 0; i < input.rects.size(); ++i) {
        const auto& rect = input.rects[i];
        const int idx = static_cast<int>(i);
        const bool hovered = input.hoverIndex == idx || input.pressedIndex == idx;
        if (hovered && input.brushHover) {
            const float radius = (rect.right - rect.left) * 0.3f;
            input.rt->FillRoundedRectangle(D2D1::RoundedRect(rect, radius, radius),
                                           input.brushHover);
        }
        const float opacity =
            hovered || !input.locked ? 1.0f : FloatingController::kLockedToolOpacity;
        input.brushBtn->SetOpacity(opacity);
        const float pad = (rect.right - rect.left) * 0.18f;
        const D2D1_RECT_F inner =
            D2D1::RectF(rect.left + pad, rect.top + pad, rect.right - pad, rect.bottom - pad);
        if (idx == FloatingController::kToolLock)
            drawLockIcon(input.rt, input.factory, inner, input.locked, input.brushBtn);
        else
            settings_icon::draw(input.rt, settings_icon::Kind::Settings, inner, input.brushBtn);
        input.brushBtn->SetOpacity(1.0f);
    }
}

void FloatingRenderer::discardDeviceResources() {
    islandGeometry_.Reset();
    islandKey_ = {};
    lockShackleGeometry_.Reset();
    lockKey_ = {};
}

} // namespace taskbar_detail
