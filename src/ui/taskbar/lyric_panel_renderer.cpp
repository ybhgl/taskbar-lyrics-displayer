#include "ui/taskbar/lyric_panel_renderer.h"

#include "ui/fluent_theme.h"
#include "ui/taskbar/ai_marker_inline.h"

#include <d2d1_1helper.h>
#include <d2d1effects.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <string>

namespace taskbar_detail {
namespace {

// 超出可视宽度的非焦点行先等比缩小，缩到下限后由调用方的裁剪收边。
constexpr float kMinFitScale = 0.72f;
constexpr float kMinBlurSigma = 0.08f;
constexpr float kRowBitmapPadDip = 3.0f;
constexpr int kLayoutKeepMarginRows = 4;
constexpr int kBitmapKeepMarginRows = 2;
constexpr float kHoverPadXDip = 6.0f;
constexpr float kHoverInsetYDip = 2.0f;
constexpr float kHoverCornerRadiusDip = 6.0f;
constexpr float kTimestampSideInsetDip = 8.0f;
constexpr float kTimestampOpacity = 0.78f;

std::wstring formatPanelTimestamp(int64_t ms) {
    const int64_t totalSec = std::max<int64_t>(0, ms) / 1000;
    const int64_t hours = totalSec / 3600;
    const int64_t minutes = (totalSec % 3600) / 60;
    const int64_t seconds = totalSec % 60;
    wchar_t buf[32]{};
    if (hours > 0)
        swprintf_s(buf, L"%lld:%02lld:%02lld", static_cast<long long>(hours),
                   static_cast<long long>(minutes), static_cast<long long>(seconds));
    else
        swprintf_s(buf, L"%02lld:%02lld", static_cast<long long>(minutes),
                   static_cast<long long>(seconds));
    return buf;
}

bool sameColor(const D2D1_COLOR_F& a, const D2D1_COLOR_F& b) {
    return std::abs(a.r - b.r) < 1e-3f && std::abs(a.g - b.g) < 1e-3f &&
           std::abs(a.b - b.b) < 1e-3f && std::abs(a.a - b.a) < 1e-3f;
}

bool readSolidBrushColor(ID2D1Brush* brush, D2D1_COLOR_F& out) {
    if (!brush)
        return false;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> solid;
    if (FAILED(brush->QueryInterface(solid.GetAddressOf())) || !solid)
        return false;
    out = solid->GetColor();
    out.a *= brush->GetOpacity();
    return true;
}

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
    windowBegin_ = 0;
    totalLines_ = 0;
    lineHeight_ = 0.0f;
    timestampFormat_.Reset();
    timestampFontSize_ = 0.0f;
}

LyricPanelRenderer::Row* LyricPanelRenderer::rowAt(int line) {
    if (line < windowBegin_)
        return nullptr;
    const size_t index = static_cast<size_t>(line - windowBegin_);
    return index < rows_.size() ? &rows_[index] : nullptr;
}

const LyricPanelRenderer::Row* LyricPanelRenderer::rowAt(int line) const {
    if (line < windowBegin_)
        return nullptr;
    const size_t index = static_cast<size_t>(line - windowBegin_);
    return index < rows_.size() ? &rows_[index] : nullptr;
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
    if (totalLines_ != lines.size()) {
        rows_.clear();
        windowBegin_ = 0;
        totalLines_ = lines.size();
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
    const int maxIndex = static_cast<int>(lines.size()) - 1;
    const int begin = std::max(0, first);
    const int end = std::min(last, maxIndex);
    if (begin > end) {
        rows_.clear();
        windowBegin_ = 0;
        return;
    }
    // 仅保留当前可视区前后固定边距内的文本布局，防止长篇曲目无界累积 IDWriteTextLayout。
    const int keepBegin = std::max(0, begin - kLayoutKeepMarginRows);
    const int keepEnd = std::min(maxIndex, end + kLayoutKeepMarginRows);
    if (!rows_.empty()) {
        const int oldEnd = windowBegin_ + static_cast<int>(rows_.size()) - 1;
        if (oldEnd < keepBegin || windowBegin_ > keepEnd) {
            rows_.clear();
            windowBegin_ = 0;
        } else {
            while (!rows_.empty() && windowBegin_ < keepBegin) {
                rows_.pop_front();
                ++windowBegin_;
            }
            while (!rows_.empty() &&
                   windowBegin_ + static_cast<int>(rows_.size()) - 1 > keepEnd) {
                rows_.pop_back();
            }
        }
    }
    if (rows_.empty()) {
        windowBegin_ = begin;
        rows_.resize(static_cast<size_t>(end - begin + 1));
    } else {
        while (windowBegin_ > begin) {
            rows_.emplace_front();
            --windowBegin_;
        }
        while (windowBegin_ + static_cast<int>(rows_.size()) - 1 < end) {
            rows_.emplace_back();
        }
    }
    for (int i = begin; i <= end; ++i) {
        Row& row = rows_[static_cast<size_t>(i - windowBegin_)];
        if (!row.built)
            buildRow(formats, lines[static_cast<size_t>(i)], row);
    }
    // 离开可视范围较远的行释放离屏模糊位图，限制常驻显存占用。
    const int bitmapKeepBegin = std::max(0, begin - kBitmapKeepMarginRows);
    const int bitmapKeepEnd = std::min(maxIndex, end + kBitmapKeepMarginRows);
    for (size_t idx = 0; idx < rows_.size(); ++idx) {
        const int line = windowBegin_ + static_cast<int>(idx);
        if (line < bitmapKeepBegin || line > bitmapKeepEnd)
            rows_[idx].bitmap.Reset();
    }
}

float LyricPanelRenderer::rowHeight(int line) const {
    const Row* row = rowAt(line);
    if (!row || !row->built)
        return lineHeight_;
    const float primary = row->primary ? row->primaryHeight : lineHeight_;
    return row->secondary ? primary + kSecondaryGapDip + row->secondaryHeight : primary;
}

bool LyricPanelRenderer::ensureBlurPipeline(ID2D1DeviceContext* rt) {
    if (!rt)
        return false;
    if (blurContext_ && blurBrush_ && blurEffect_ && opacityEffect_)
        return true;
    Microsoft::WRL::ComPtr<ID2D1Device> device;
    rt->GetDevice(device.GetAddressOf());
    if (!device)
        return false;
    if (!blurContext_ && FAILED(device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,
                                                            blurContext_.ReleaseAndGetAddressOf())))
        return false;
    if (!blurBrush_ &&
        FAILED(blurContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f),
                                                   blurBrush_.ReleaseAndGetAddressOf())))
        return false;
    if (!blurEffect_ &&
        FAILED(rt->CreateEffect(CLSID_D2D1GaussianBlur, blurEffect_.ReleaseAndGetAddressOf())))
        return false;
    if (!opacityEffect_ &&
        FAILED(rt->CreateEffect(CLSID_D2D1ColorMatrix, opacityEffect_.ReleaseAndGetAddressOf())))
        return false;
    blurEffect_->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_SOFT);
    blurEffect_->SetValue(D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION,
                          D2D1_GAUSSIANBLUR_OPTIMIZATION_SPEED);
    opacityEffect_->SetValue(D2D1_COLORMATRIX_PROP_ALPHA_MODE,
                             D2D1_COLORMATRIX_ALPHA_MODE_PREMULTIPLIED);
    opacityEffect_->SetInputEffect(0, blurEffect_.Get());
    return true;
}

bool LyricPanelRenderer::drawRowBlurred(const LyricPanelRowDrawInput& input, Row& row,
                                        float anchorX, float top,
                                        const D2D1_MATRIX_3X2_F& rowTransform) {
    auto* rt = input.rt;
    D2D1_COLOR_F primaryColor{};
    D2D1_COLOR_F secondaryColor{};
    const bool hasPrimary = row.primary && readSolidBrushColor(input.primaryBrush, primaryColor);
    const bool hasSecondary =
        row.secondary && readSolidBrushColor(input.secondaryBrush, secondaryColor);
    if ((row.primary && input.primaryBrush && !hasPrimary) ||
        (row.secondary && input.secondaryBrush && !hasSecondary))
        return false;
    if (!hasPrimary && !hasSecondary)
        return true;
    if (!ensureBlurPipeline(rt))
        return false;

    float dpiX = 96.0f;
    float dpiY = 96.0f;
    rt->GetDpi(&dpiX, &dpiY);
    const bool cacheHit =
        row.bitmap && std::abs(row.bitmapDpiX - dpiX) < 0.01f &&
        std::abs(row.bitmapDpiY - dpiY) < 0.01f &&
        std::abs(row.bitmapAreaWidth - input.areaWidth) < 0.5f &&
        row.bitmapAlignment == input.alignment && row.hasPrimaryColor == hasPrimary &&
        row.hasSecondaryColor == hasSecondary &&
        (!hasPrimary || sameColor(row.bitmapPrimaryColor, primaryColor)) &&
        (!hasSecondary || sameColor(row.bitmapSecondaryColor, secondaryColor));

    if (!cacheHit) {
        row.bitmap.Reset();
        const float totalHeight = rowHeight(input.line);
        const float primaryHeight = row.primary ? row.primaryHeight : lineHeight_;
        float minX = 0.0f;
        float maxX = 0.0f;
        bool hasBounds = false;
        auto includeWidth = [&](float width) {
            if (width <= 0.0f)
                return;
            const float fit = width > input.areaWidth
                                  ? std::max(kMinFitScale, input.areaWidth / width)
                                  : 1.0f;
            const float drawnW = width * fit;
            const float left = input.alignment == LyricAlignment::Left    ? 0.0f
                               : input.alignment == LyricAlignment::Right ? -drawnW
                                                                          : -drawnW * 0.5f;
            const float right = left + drawnW;
            if (!hasBounds) {
                minX = left;
                maxX = right;
                hasBounds = true;
            } else {
                minX = std::min(minX, left);
                maxX = std::max(maxX, right);
            }
        };
        if (hasPrimary)
            includeWidth(row.primaryWidth);
        if (hasSecondary)
            includeWidth(row.secondaryWidth);
        if (!hasBounds || totalHeight <= 0.0f)
            return false;

        const float originX = minX - kRowBitmapPadDip;
        const float originY = -kRowBitmapPadDip;
        const float widthDip = (maxX - minX) + kRowBitmapPadDip * 2.0f;
        const float heightDip = totalHeight + kRowBitmapPadDip * 2.0f;
        const auto pixelSize = D2D1::SizeU(
            std::max(1u, static_cast<UINT>(std::ceil(widthDip * dpiX / 96.0f))),
            std::max(1u, static_cast<UINT>(std::ceil(heightDip * dpiY / 96.0f))));
        const auto props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpiX,
            dpiY);
        if (FAILED(blurContext_->CreateBitmap(pixelSize, nullptr, 0, &props,
                                              row.bitmap.ReleaseAndGetAddressOf())) ||
            !row.bitmap)
            return false;

        blurContext_->SetDpi(dpiX, dpiY);
        // 透明离屏位图使用灰度抗锯齿，避免 ClearType 在透明通道上产生色边。
        blurContext_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        blurContext_->SetTarget(row.bitmap.Get());
        blurContext_->BeginDraw();
        blurContext_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
        const D2D1_MATRIX_3X2_F baseTransform =
            D2D1::Matrix3x2F::Translation(-originX, -originY);
        auto drawLocal = [&](IDWriteTextLayout* layout, float width, float height, float y,
                             const D2D1_COLOR_F& color) {
            if (!layout)
                return;
            const float fit = width > input.areaWidth && width > 0.0f
                                  ? std::max(kMinFitScale, input.areaWidth / width)
                                  : 1.0f;
            blurContext_->SetTransform(
                D2D1::Matrix3x2F::Scale(fit, fit, D2D1::Point2F(0.0f, y + height * 0.5f)) *
                baseTransform);
            const float x = input.alignment == LyricAlignment::Left    ? 0.0f
                            : input.alignment == LyricAlignment::Right ? -width
                                                                       : -width * 0.5f;
            blurBrush_->SetColor(color);
            blurContext_->DrawTextLayout(D2D1::Point2F(x, y), layout, blurBrush_.Get());
        };
        if (hasPrimary)
            drawLocal(row.primary.Get(), row.primaryWidth, row.primaryHeight, 0.0f, primaryColor);
        if (hasSecondary)
            drawLocal(row.secondary.Get(), row.secondaryWidth, row.secondaryHeight,
                      primaryHeight + kSecondaryGapDip, secondaryColor);
        const HRESULT hr = blurContext_->EndDraw();
        blurContext_->SetTarget(nullptr);
        if (FAILED(hr)) {
            row.bitmap.Reset();
            return false;
        }
        row.bitmapDpiX = dpiX;
        row.bitmapDpiY = dpiY;
        row.bitmapAreaWidth = input.areaWidth;
        row.bitmapAlignment = input.alignment;
        row.bitmapPrimaryColor = primaryColor;
        row.bitmapSecondaryColor = secondaryColor;
        row.hasPrimaryColor = hasPrimary;
        row.hasSecondaryColor = hasSecondary;
        row.bitmapOriginX = originX;
        row.bitmapOriginY = originY;
    }

    blurEffect_->SetInput(0, row.bitmap.Get());
    blurEffect_->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, input.blurSigma);
    const float alpha = std::clamp(input.opacity, 0.0f, 1.0f);
    const D2D1_MATRIX_5X4_F matrix = D2D1::Matrix5x4F(
        alpha, 0.0f, 0.0f, 0.0f,
        0.0f, alpha, 0.0f, 0.0f,
        0.0f, 0.0f, alpha, 0.0f,
        0.0f, 0.0f, 0.0f, alpha,
        0.0f, 0.0f, 0.0f, 0.0f);
    opacityEffect_->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, matrix);
    rt->SetTransform(rowTransform);
    rt->DrawImage(opacityEffect_.Get(),
                  D2D1::Point2F(anchorX + row.bitmapOriginX, top + row.bitmapOriginY),
                  D2D1_INTERPOLATION_MODE_LINEAR, D2D1_COMPOSITE_MODE_SOURCE_OVER);
    return true;
}

void LyricPanelRenderer::drawRow(const LyricPanelRowDrawInput& input) {
    auto* rt = input.rt;
    if (!rt || input.opacity <= 0.0f)
        return;
    Row* rowPtr = rowAt(input.line);
    if (!rowPtr || !rowPtr->built || (!rowPtr->primary && !rowPtr->secondary))
        return;
    Row& row = *rowPtr;
    D2D1_MATRIX_3X2_F previous{};
    rt->GetTransform(&previous);
    const float anchorX = lyricPanelAnchorX(input.areaX, input.areaWidth, input.alignment);
    const D2D1_MATRIX_3X2_F rowTransform =
        D2D1::Matrix3x2F::Scale(input.scale, input.scale, D2D1::Point2F(anchorX, input.centerY)) *
        previous;
    const float top = input.centerY - rowHeight(input.line) * 0.5f;
    if (input.blurSigma >= kMinBlurSigma && drawRowBlurred(input, row, anchorX, top, rowTransform)) {
        rt->SetTransform(previous);
        return;
    }
    const float effectiveFitWidth =
        input.fitWidth > 0.0f ? input.fitWidth : input.areaWidth;
    const auto drawLayout = [&](IDWriteTextLayout* layout, float width, float height, float y,
                                ID2D1Brush* brush, float opacity) {
        if (!layout || !brush)
            return;
        const float fit = width > effectiveFitWidth && width > 0.0f
                              ? std::max(kMinFitScale, effectiveFitWidth / width)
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

void LyricPanelRenderer::drawRowHoverBackground(const LyricPanelRowHoverInput& input) const {
    if (!input.rt || !input.hoverBrush || input.opacity <= 0.01f || input.rowHeight <= 4.0f)
        return;
    const float top = input.centerY - input.rowHeight * 0.5f + kHoverInsetYDip;
    const float bottom = input.centerY + input.rowHeight * 0.5f - kHoverInsetYDip;
    if (bottom <= top)
        return;
    const D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(
        D2D1::RectF(input.areaX - kHoverPadXDip, top,
                    input.areaX + input.areaWidth + kHoverPadXDip, bottom),
        kHoverCornerRadiusDip, kHoverCornerRadiusDip);
    const D2D1_COLOR_F saved = input.hoverBrush->GetColor();
    D2D1_COLOR_F fill = saved;
    fill.a = std::clamp(saved.a * (input.pressed ? 1.65f : 1.0f) * input.opacity, 0.0f, 1.0f);
    input.hoverBrush->SetColor(fill);
    input.rt->FillRoundedRectangle(pill, input.hoverBrush);
    input.hoverBrush->SetColor(saved);
}

float LyricPanelRenderer::timestampReserveDip(float fontSizeDip, int64_t timestampMs) const {
    const float size = std::max(8.0f, fontSizeDip);
    const bool hasHours = timestampMs >= 3600000;
    return size * (hasHours ? 4.8f : 3.4f) + 12.0f;
}

IDWriteTextFormat* LyricPanelRenderer::ensureTimestampFormat(IDWriteFactory* factory,
                                                             float fontSizeDip) {
    if (!factory || fontSizeDip <= 0.0f)
        return nullptr;
    if (timestampFormat_ && std::abs(timestampFontSize_ - fontSizeDip) < 0.05f)
        return timestampFormat_.Get();
    timestampFormat_.Reset();
    timestampFontSize_ = 0.0f;
    if (FAILED(factory->CreateTextFormat(fluent::uiFontFamily(), nullptr,
                                         DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                         DWRITE_FONT_STRETCH_NORMAL, fontSizeDip, L"zh-cn",
                                         timestampFormat_.ReleaseAndGetAddressOf())) ||
        !timestampFormat_)
        return nullptr;
    fluent::applyUiFontFallback(timestampFormat_.Get());
    timestampFormat_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    timestampFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    timestampFontSize_ = fontSizeDip;
    return timestampFormat_.Get();
}

void LyricPanelRenderer::drawRowTimestamp(const LyricPanelRowTimestampInput& input) {
    if (!input.rt || !input.factory || !input.timeBrush || input.timestampMs < 0 ||
        input.opacity <= 0.01f || input.rowHeight <= 4.0f)
        return;
    IDWriteTextFormat* format = ensureTimestampFormat(input.factory, input.fontSizeDip);
    if (!format)
        return;
    const bool onLeft = input.alignment == LyricAlignment::Right;
    format->SetTextAlignment(onLeft ? DWRITE_TEXT_ALIGNMENT_LEADING
                                    : DWRITE_TEXT_ALIGNMENT_TRAILING);
    const std::wstring text = formatPanelTimestamp(input.timestampMs);
    const float left = input.areaX - kHoverPadXDip + kTimestampSideInsetDip;
    const float right = input.areaX + input.areaWidth + kHoverPadXDip - kTimestampSideInsetDip;
    if (right <= left)
        return;
    const D2D1_RECT_F rect = D2D1::RectF(
        left, input.centerY - input.rowHeight * 0.5f + kHoverInsetYDip,
        right, input.centerY + input.rowHeight * 0.5f - kHoverInsetYDip);
    const float previousOpacity = input.timeBrush->GetOpacity();
    input.timeBrush->SetOpacity(previousOpacity * std::clamp(input.opacity, 0.0f, 1.0f) *
                                kTimestampOpacity);
    input.rt->DrawText(text.c_str(), static_cast<UINT32>(text.size()), format, rect,
                       input.timeBrush);
    input.timeBrush->SetOpacity(previousOpacity);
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
    timestampFormat_.Reset();
    timestampFontSize_ = 0.0f;
    if (blurContext_)
        blurContext_->SetTarget(nullptr);
    opacityEffect_.Reset();
    blurEffect_.Reset();
    blurBrush_.Reset();
    blurContext_.Reset();
    for (auto& row : rows_)
        row.bitmap.Reset();
}

} // namespace taskbar_detail
