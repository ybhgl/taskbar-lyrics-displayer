#include "ui/taskbar/lyric_panel_renderer.h"

#include "ui/taskbar/ai_marker_inline.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace taskbar_detail {
namespace {

// 超出可视宽度的非焦点行先等比缩小，缩到下限后由调用方的裁剪收边。
constexpr float kMinFitScale = 0.72f;

bool createLineLayout(IDWriteFactory* factory, IDWriteTextFormat* format,
                      const std::wstring& text, IDWriteInlineObject* aiMarker,
                      Microsoft::WRL::ComPtr<IDWriteTextLayout>& layout, float& width,
                      float& height) {
    layout.Reset();
    width = 0.0f;
    height = 0.0f;
    if (!factory || !format || text.empty())
        return false;
    if (FAILED(factory->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format,
                                         100000.0f, 100.0f, layout.GetAddressOf())) ||
        !layout)
        return false;
    if (aiMarker)
        ai_marker::bind(layout.Get(), text, aiMarker);
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    DWRITE_TEXT_METRICS metrics{};
    if (FAILED(layout->GetMetrics(&metrics))) {
        layout.Reset();
        return false;
    }
    width = metrics.width;
    height = metrics.height;
    return true;
}

} // namespace

float lyricPanelAnchorX(float areaX, float areaWidth, LyricAlignment alignment) {
    switch (alignment) {
    case LyricAlignment::Left:
        return areaX;
    case LyricAlignment::Right:
        return areaX + areaWidth;
    case LyricAlignment::Center:
    default:
        return areaX + areaWidth * 0.5f;
    }
}

void LyricPanelRenderer::invalidate() {
    rows_.clear();
    lineHeight_ = 0.0f;
}

void LyricPanelRenderer::buildRow(const LyricPanelTextFormats& formats, const LyricLine& line,
                                  Row& row) const {
    row.built = true;
    createLineLayout(formats.factory, formats.lyric, line.text, nullptr, row.primary,
                     row.primaryWidth, row.primaryHeight);
    std::wstring secondary;
    bool fromAi = false;
    if (formats.translation) {
        secondary = line.translation;
        fromAi = line.translationAi;
    } else if (formats.romanization) {
        secondary = line.romanization;
        fromAi = line.romanizationAi;
    }
    IDWriteInlineObject* marker = nullptr;
    if (fromAi && !secondary.empty() && formats.aiMarker) {
        secondary.insert(secondary.begin(), ai_marker::kPlaceholder);
        marker = formats.aiMarker;
    }
    createLineLayout(formats.factory, formats.secondary, secondary, marker, row.secondary,
                     row.secondaryWidth, row.secondaryHeight);
}

void LyricPanelRenderer::ensureRows(const LyricPanelTextFormats& formats,
                                    std::span<const LyricLine> lines, int first, int last) {
    if (rows_.size() != lines.size()) {
        rows_.clear();
        rows_.resize(lines.size());
    }
    // 格式尚未就绪时不标记为已排版，下次格式可用后再构建。
    if (!formats.factory || !formats.lyric)
        return;
    if (lineHeight_ <= 0.0f) {
        Microsoft::WRL::ComPtr<IDWriteTextLayout> sample;
        float sampleWidth = 0.0f;
        createLineLayout(formats.factory, formats.lyric, L"永Ag", nullptr, sample, sampleWidth,
                         lineHeight_);
    }
    if (lines.empty())
        return;
    const int begin = std::max(0, first);
    const int end = std::min(last, static_cast<int>(lines.size()) - 1);
    for (int i = begin; i <= end; ++i) {
        Row& row = rows_[static_cast<size_t>(i)];
        if (!row.built)
            buildRow(formats, lines[static_cast<size_t>(i)], row);
    }
}

float LyricPanelRenderer::rowHeight(int line) const {
    if (line < 0 || static_cast<size_t>(line) >= rows_.size() ||
        !rows_[static_cast<size_t>(line)].built)
        return lineHeight_;
    const Row& row = rows_[static_cast<size_t>(line)];
    const float primary = row.primary ? row.primaryHeight : lineHeight_;
    return row.secondary ? primary + kSecondaryGapDip + row.secondaryHeight : primary;
}

void LyricPanelRenderer::drawRow(const LyricPanelRowDrawInput& input) const {
    auto* rt = input.rt;
    if (!rt || input.line < 0 || static_cast<size_t>(input.line) >= rows_.size() ||
        input.opacity <= 0.0f)
        return;
    const Row& row = rows_[static_cast<size_t>(input.line)];
    if (!row.built || (!row.primary && !row.secondary))
        return;
    D2D1_MATRIX_3X2_F previous{};
    rt->GetTransform(&previous);
    const float anchorX = lyricPanelAnchorX(input.areaX, input.areaWidth, input.alignment);
    const D2D1_MATRIX_3X2_F rowTransform =
        D2D1::Matrix3x2F::Scale(input.scale, input.scale, D2D1::Point2F(anchorX, input.centerY)) *
        previous;
    const float top = input.centerY - rowHeight(input.line) * 0.5f;
    const auto drawLayout = [&](IDWriteTextLayout* layout, float width, float height, float y,
                                ID2D1Brush* brush, float opacity) {
        if (!layout || !brush)
            return;
        const float fit = width > input.areaWidth && width > 0.0f
                              ? std::max(kMinFitScale, input.areaWidth / width)
                              : 1.0f;
        rt->SetTransform(
            D2D1::Matrix3x2F::Scale(fit, fit, D2D1::Point2F(anchorX, y + height * 0.5f)) *
            rowTransform);
        const float x = input.alignment == LyricAlignment::Left    ? anchorX
                        : input.alignment == LyricAlignment::Right ? anchorX - width
                                                                   : anchorX - width * 0.5f;
        const float previousOpacity = brush->GetOpacity();
        brush->SetOpacity(previousOpacity * opacity);
        rt->DrawTextLayout(D2D1::Point2F(x, y), layout, brush);
        brush->SetOpacity(previousOpacity);
    };
    const float primaryHeight = row.primary ? row.primaryHeight : lineHeight_;
    drawLayout(row.primary.Get(), row.primaryWidth, row.primaryHeight, top, input.primaryBrush,
               input.opacity);
    drawLayout(row.secondary.Get(), row.secondaryWidth, row.secondaryHeight,
               top + primaryHeight + kSecondaryGapDip, input.secondaryBrush, input.opacity);
    rt->SetTransform(previous);
}

ID2D1LinearGradientBrush* LyricPanelRenderer::ensureFadeBrush(
    ID2D1DeviceContext* rt, Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush>& brush,
    float& cachedRatio, float ratio) {
    ratio = std::clamp(ratio, 0.001f, 0.5f);
    if (brush && std::abs(cachedRatio - ratio) < 0.001f)
        return brush.Get();
    brush.Reset();
    cachedRatio = -1.0f;
    const D2D1_GRADIENT_STOP stops[4] = {
        {0.0f, D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f)},
        {ratio, D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f)},
        {1.0f - ratio, D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f)},
        {1.0f, D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f)},
    };
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> collection;
    if (FAILED(rt->CreateGradientStopCollection(stops, 4, collection.GetAddressOf())) ||
        FAILED(rt->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(), D2D1::Point2F()),
            collection.Get(), brush.GetAddressOf()))) {
        brush.Reset();
        return nullptr;
    }
    cachedRatio = ratio;
    return brush.Get();
}

LyricPanelEdgeFadeScope LyricPanelRenderer::pushEdgeFade(ID2D1DeviceContext* rt,
                                                         const D2D1_RECT_F& bounds,
                                                         float horizontalBand,
                                                         float verticalBand) {
    LyricPanelEdgeFadeScope scope;
    if (!rt)
        return scope;
    const float width = std::max(1.0f, bounds.right - bounds.left);
    const float height = std::max(1.0f, bounds.bottom - bounds.top);
    auto* horizontal =
        ensureFadeBrush(rt, horizontalFade_, horizontalFadeRatio_, horizontalBand / width);
    auto* vertical = ensureFadeBrush(rt, verticalFade_, verticalFadeRatio_, verticalBand / height);
    if (!horizontal || !vertical) {
        rt->PushAxisAlignedClip(bounds, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        scope.clip = true;
        return scope;
    }
    const float middleX = (bounds.left + bounds.right) * 0.5f;
    const float middleY = (bounds.top + bounds.bottom) * 0.5f;
    horizontal->SetStartPoint(D2D1::Point2F(bounds.left, middleY));
    horizontal->SetEndPoint(D2D1::Point2F(bounds.right, middleY));
    vertical->SetStartPoint(D2D1::Point2F(middleX, bounds.top));
    vertical->SetEndPoint(D2D1::Point2F(middleX, bounds.bottom));
    for (ID2D1Brush* mask : {static_cast<ID2D1Brush*>(horizontal),
                             static_cast<ID2D1Brush*>(vertical)}) {
        rt->PushLayer(D2D1::LayerParameters1(bounds, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                             D2D1::Matrix3x2F::Identity(), 1.0f, mask),
                      nullptr);
        ++scope.layers;
    }
    return scope;
}

void LyricPanelRenderer::popEdgeFade(ID2D1DeviceContext* rt,
                                     const LyricPanelEdgeFadeScope& scope) const {
    if (!rt)
        return;
    for (int i = 0; i < scope.layers; ++i)
        rt->PopLayer();
    if (scope.clip)
        rt->PopAxisAlignedClip();
}

void LyricPanelRenderer::discardDeviceResources() {
    horizontalFade_.Reset();
    verticalFade_.Reset();
    horizontalFadeRatio_ = -1.0f;
    verticalFadeRatio_ = -1.0f;
}

} // namespace taskbar_detail
