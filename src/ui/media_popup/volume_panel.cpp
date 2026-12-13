#include "ui/media_popup/volume_panel.h"
#include <algorithm>
#include <cmath>

namespace media_popup_detail {
namespace {
constexpr float kPanelTopDip = 44.0f;      // 来源行（12-34）下方
constexpr float kRowHeightDip = 36.0f;
constexpr float kSeparatorGapDip = 4.0f;
constexpr float kPanelBottomPaddingDip = 8.0f;
constexpr float kHorizontalPaddingDip = 20.0f;
constexpr float kIconSizeDip = 22.0f;
constexpr float kNameLeftGapDip = 12.0f;
constexpr float kNameWidthDip = 116.0f;
constexpr float kTrackGapDip = 14.0f;
constexpr float kValueWidthDip = 44.0f;
constexpr float kValueGapDip = 10.0f;
constexpr float kTrackHitPaddingXDip = 7.0f;
constexpr float kTrackHitHalfHeightDip = 10.0f;
constexpr float kIconHitPaddingDip = 5.0f;
} // namespace

VolumePanelLayout volumePanelLayout(float width, std::size_t otherCount) {
    VolumePanelLayout layout;
    layout.currentRow = D2D1::RectF(0.0f, kPanelTopDip, width, kPanelTopDip + kRowHeightDip);
    layout.separatorY = layout.currentRow.bottom + kSeparatorGapDip;
    layout.list = D2D1::RectF(0.0f, layout.separatorY + kSeparatorGapDip, width,
                              kPopupHeightDip - kPanelBottomPaddingDip);
    const float content = kRowHeightDip * static_cast<float>(otherCount);
    layout.maxScroll = std::max(0.0f, content - (layout.list.bottom - layout.list.top));
    return layout;
}

D2D1_RECT_F volumeOtherRowRect(const VolumePanelLayout& layout, std::size_t index, float scroll) {
    const float top = layout.list.top + kRowHeightDip * static_cast<float>(index) - scroll;
    return D2D1::RectF(layout.list.left, top, layout.list.right, top + kRowHeightDip);
}

VolumeRowGeometry volumeRowGeometry(const D2D1_RECT_F& row) {
    VolumeRowGeometry geometry;
    const float cy = (row.top + row.bottom) * 0.5f;
    const float iconLeft = row.left + kHorizontalPaddingDip;
    geometry.centerY = cy;
    geometry.icon = D2D1::RectF(iconLeft, cy - kIconSizeDip * 0.5f, iconLeft + kIconSizeDip,
                                cy + kIconSizeDip * 0.5f);
    const float nameLeft = geometry.icon.right + kNameLeftGapDip;
    geometry.name = D2D1::RectF(nameLeft, cy - 11.0f, nameLeft + kNameWidthDip, cy + 11.0f);
    const float valueRight = row.right - kHorizontalPaddingDip;
    geometry.value = D2D1::RectF(valueRight - kValueWidthDip, cy - 11.0f, valueRight, cy + 11.0f);
    geometry.track = D2D1::RectF(geometry.name.right + kTrackGapDip, cy - 2.0f,
                                 geometry.value.left - kValueGapDip, cy + 2.0f);
    return geometry;
}

int volumeRowAt(const VolumePanelLayout& layout, std::size_t otherCount, float localY,
                float scroll) {
    if (localY >= layout.currentRow.top && localY < layout.currentRow.bottom)
        return kVolumeRowCurrent;
    if (localY < layout.list.top || localY >= layout.list.bottom)
        return kVolumeRowNone;
    const auto index =
        static_cast<std::size_t>(std::floor((localY - layout.list.top + scroll) / kRowHeightDip));
    return index < otherCount ? static_cast<int>(index) : kVolumeRowNone;
}

bool hitVolumeRowTrack(const VolumeRowGeometry& row, float x, float localY) {
    return x >= row.track.left - kTrackHitPaddingXDip &&
           x <= row.track.right + kTrackHitPaddingXDip &&
           std::fabs(localY - row.centerY) <= kTrackHitHalfHeightDip;
}

bool hitVolumeRowIcon(const VolumeRowGeometry& row, float x, float localY) {
    return x >= row.icon.left - kIconHitPaddingDip && x <= row.icon.right + kIconHitPaddingDip &&
           localY >= row.icon.top - kIconHitPaddingDip &&
           localY <= row.icon.bottom + kIconHitPaddingDip;
}

int volumePercentAt(const VolumeRowGeometry& row, float x) {
    const float fraction = std::clamp(
        (x - row.track.left) / std::max(1.0f, row.track.right - row.track.left), 0.0f, 1.0f);
    return static_cast<int>(std::lround(fraction * 100.0f));
}
} // namespace media_popup_detail

namespace media_popup_paint {
namespace {
using namespace media_popup_detail;

void drawRowSlider(const PagePaintContext& context, ID2D1DeviceContext* rt,
                   const VolumeRowGeometry& row, int percent, bool enabled, bool muted,
                   bool dragging) {
    auto* brushTrack = context.resources.brushProgressTrack;
    auto* brushAccent = context.resources.brushAccent;
    auto* brushKnobCenter = context.resources.brushTextOnAccent;
    const auto& track = row.track;
    const float trackOpacity = brushTrack->GetOpacity();
    brushTrack->SetOpacity(trackOpacity * (enabled ? 1.0f : 0.5f));
    rt->FillRoundedRectangle(D2D1::RoundedRect(track, 2.0f, 2.0f), brushTrack);
    brushTrack->SetOpacity(trackOpacity);
    if (!enabled)
        return;
    const float fillRight =
        track.left + (track.right - track.left) * (std::clamp(percent, 0, 100) / 100.0f);
    if (!muted && fillRight > track.left) {
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(track.left, track.top, fillRight, track.bottom), 2.0f,
                              2.0f),
            brushAccent);
    }
    const auto center = D2D1::Point2F(fillRight, row.centerY);
    rt->FillEllipse(D2D1::Ellipse(center, 7.0f, 7.0f), brushAccent);
    if (brushKnobCenter) {
        const float inner = dragging ? 2.2f : 2.8f;
        rt->FillEllipse(D2D1::Ellipse(center, inner, inner), brushKnobCenter);
    }
}

void drawRowValue(const PagePaintContext& context, ID2D1DeviceContext* rt,
                  const VolumeRowGeometry& row, int percent, bool enabled, bool muted) {
    const std::wstring text = !enabled ? L"--" : muted ? L"静音" : std::to_wstring(percent) + L"%";
    drawText(rt, text, context.resources.fmtTimeRight, row.value,
             enabled ? context.resources.brushSecondary : context.resources.brushDisabled);
}

void drawFallbackIcon(const PagePaintContext& context, ID2D1DeviceContext* rt,
                      const VolumeRowGeometry& row, ID2D1SolidColorBrush* brush, int level,
                      float opacity) {
    const float previous = brush->GetOpacity();
    brush->SetOpacity(previous * opacity);
    media_control::drawVolume(rt,
                              D2D1::Point2F((row.icon.left + row.icon.right) * 0.5f, row.centerY),
                              7.0f, brush, level);
    brush->SetOpacity(previous);
}

void drawRowName(ID2D1DeviceContext* rt, const std::wstring& name, IDWriteTextFormat* format,
                 const D2D1_RECT_F& rect, ID2D1Brush* brush) {
    if (!format || name.empty())
        return;
    rt->DrawTextW(name.c_str(), static_cast<UINT32>(name.size()), format, rect, brush,
                  D2D1_DRAW_TEXT_OPTIONS_CLIP);
}
} // namespace

void drawVolumePanel(const PagePaintContext& context, ID2D1DeviceContext* rt,
                     const VolumePanelPaint& panel) {
    if (!rt)
        return;
    auto* brushText = context.resources.brushText;
    auto* brushSecondary = context.resources.brushSecondary;
    auto* brushDisabled = context.resources.brushDisabled;
    const auto& layout = panel.layout;

    // 当前播放器
    {
        const auto row = volumeRowGeometry(layout.currentRow);
        const bool enabled = panel.current.available;
        const int level = !enabled || panel.current.muted ? 0
                          : panel.current.percent == 0      ? 1
                          : panel.current.percent < 50      ? 2
                                                            : 3;
        drawFallbackIcon(context, rt, row, enabled ? brushText : brushDisabled, level, 1.0f);
        drawRowName(rt, panel.currentName, panel.fmtName, row.name,
                    enabled ? brushText : brushDisabled);
        drawRowSlider(context, rt, row, panel.current.percent, enabled, panel.current.muted,
                      panel.dragRow == kVolumeRowCurrent);
        drawRowValue(context, rt, row, panel.current.percent, enabled, panel.current.muted);
    }

    const float inset = 20.0f;
    rt->DrawLine(D2D1::Point2F(layout.currentRow.left + inset, layout.separatorY),
                 D2D1::Point2F(layout.currentRow.right - inset, layout.separatorY),
                 context.resources.brushProgressTrack, 1.0f);

    if (panel.rows.empty()) {
        drawRowName(rt, L"暂无其他应用在播放", panel.fmtName,
                    D2D1::RectF(layout.list.left + inset, layout.list.top,
                                layout.list.right - inset, layout.list.top + 36.0f),
                    brushSecondary);
        return;
    }

    rt->PushAxisAlignedClip(layout.list, D2D1_ANTIALIAS_MODE_ALIASED);
    for (std::size_t i = 0; i < panel.rows.size(); ++i) {
        const auto rect = volumeOtherRowRect(layout, i, panel.scroll);
        if (rect.bottom <= layout.list.top || rect.top >= layout.list.bottom)
            continue;
        const auto& item = panel.rows[i];
        const auto row = volumeRowGeometry(rect);
        const bool enabled = item.present;
        const float iconOpacity = !enabled || item.app.muted ? 0.45f : 1.0f;
        ID2D1Bitmap* icon = i < panel.icons.size() ? panel.icons[i].Get() : nullptr;
        if (icon) {
            rt->DrawBitmap(icon, row.icon, iconOpacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        } else {
            drawFallbackIcon(context, rt, row, brushSecondary, item.app.muted ? 0 : 3,
                             iconOpacity);
        }
        // 正在发声的应用用正文色，已暂停的用次要色，会话已消失的用禁用色。
        ID2D1Brush* nameBrush = !enabled         ? brushDisabled
                                : item.app.active ? brushText
                                                  : brushSecondary;
        drawRowName(rt, item.app.name, panel.fmtName, row.name, nameBrush);
        drawRowSlider(context, rt, row, item.app.percent, enabled, item.app.muted,
                      panel.dragRow == static_cast<int>(i));
        drawRowValue(context, rt, row, item.app.percent, enabled, item.app.muted);
    }
    rt->PopAxisAlignedClip();

    if (layout.maxScroll > 0.0f) {
        const float viewport = layout.list.bottom - layout.list.top;
        const float content = viewport + layout.maxScroll;
        const float thumbHeight = std::max(16.0f, viewport * viewport / content);
        const float thumbTop = layout.list.top + (viewport - thumbHeight) *
                                                     (std::clamp(panel.scroll, 0.0f,
                                                                 layout.maxScroll) /
                                                      layout.maxScroll);
        const float right = layout.list.right - 6.0f;
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(right - 3.0f, thumbTop, right, thumbTop + thumbHeight),
                              1.5f, 1.5f),
            brushDisabled);
    }
}
} // namespace media_popup_paint
