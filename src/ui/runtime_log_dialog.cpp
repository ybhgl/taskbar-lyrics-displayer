#include "runtime_log_dialog.h"
#include "ui/font_sizes.h"

#include "ui/app_icon.h"
#include "ui/dialog_notify.h"
#include "ui/fluent_chrome.h"
#include "ui/fluent_dialog_surface.h"
#include "ui/fluent_theme.h"
#include "util/cache_cleanup.h"
#if defined(_DEBUG)
#include "ui/card_material.h"

#include <wrl/client.h>
#endif

#include <objbase.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <utility>
#include <vector>

namespace {

constexpr UINT_PTR kRefreshTimer = 1;
constexpr UINT_PTR kScrollTimer = 2;

constexpr float kWindowW = 780.0f;
constexpr float kWindowH = 780.0f;
constexpr float kMinClientWidthDip = 620.0f;
constexpr float kMinClientHeightDip = 520.0f;
constexpr float kPagePadding = 24.0f;
constexpr float kCardGap = 12.0f;
constexpr float kCardRadius = 8.0f;
constexpr float kCoverImageSizeDip = 40.0f;
constexpr float kCoverToggleWidthDip = 36.0f;
constexpr float kCoverToggleHeightDip = 20.0f;
constexpr DWORD kDialogStyle = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_THICKFRAME;
constexpr DWORD kDialogExStyle = WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE;

constexpr int kHitChooseDirectory = 1;
constexpr int kHitOpenDirectory = 2;
constexpr int kHitRetention = 3;
constexpr int kHitCoverToggle = 4;
constexpr int kHitDiagnostics = 5;
constexpr int kHitExportDiagnostics = 6;
constexpr int kHitIncludeCrashDumps = 7;

#if defined(_DEBUG)
constexpr float kDebugWallpaperBlockHeight = 212.0f;
// 预览块上下各留 12 DIP 间距，展开诊断详情时同步扩展滚动内容高度。
constexpr float kDebugWallpaperExtraHeight = 236.0f;
#endif

const std::array<int, 4> kRetentionDays{0, 7, 30, 90};


ID2D1Bitmap* decodeCoverBitmap(
    ID2D1RenderTarget* target, const std::shared_ptr<const std::vector<uint8_t>>& image,
    UINT dpi, UINT targetPx) {
    if (!target || !image || image->empty() || targetPx == 0)
        return nullptr;

    HGLOBAL hglobal = GlobalAlloc(GHND, image->size());
    if (!hglobal)
        return nullptr;
    void* buffer = GlobalLock(hglobal);
    if (!buffer) {
        GlobalFree(hglobal);
        return nullptr;
    }
    std::memcpy(buffer, image->data(), image->size());
    GlobalUnlock(hglobal);

    IStream* stream = nullptr;
    HRESULT hr = CreateStreamOnHGlobal(hglobal, TRUE, &stream);
    if (FAILED(hr) || !stream) {
        GlobalFree(hglobal);
        return nullptr;
    }

    Gdiplus::Bitmap bitmap(stream);
    if (bitmap.GetLastStatus() != Gdiplus::Ok) {
        stream->Release();
        return nullptr;
    }

    UINT width = bitmap.GetWidth();
    UINT height = bitmap.GetHeight();
    if (width == 0 || height == 0) {
        stream->Release();
        return nullptr;
    }

    Gdiplus::Bitmap scaled(static_cast<INT>(targetPx), static_cast<INT>(targetPx),
                           PixelFormat32bppPARGB);
    Gdiplus::Bitmap* pixels = &bitmap;
    if ((width > targetPx || height > targetPx) && scaled.GetLastStatus() == Gdiplus::Ok) {
        Gdiplus::Graphics graphics(&scaled);
        graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        if (graphics.DrawImage(&bitmap,
                               Gdiplus::Rect(0, 0, static_cast<INT>(targetPx),
                                             static_cast<INT>(targetPx)),
                               0, 0, static_cast<INT>(width), static_cast<INT>(height),
                               Gdiplus::UnitPixel) == Gdiplus::Ok) {
            pixels = &scaled;
            width = targetPx;
            height = targetPx;
        }
    }

    Gdiplus::BitmapData data{};
    Gdiplus::Rect rect(0, 0, static_cast<INT>(width), static_cast<INT>(height));
    if (pixels->LockBits(&rect, Gdiplus::ImageLockModeRead, PixelFormat32bppPARGB, &data) !=
        Gdiplus::Ok) {
        stream->Release();
        return nullptr;
    }

    const auto props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        static_cast<float>(dpi), static_cast<float>(dpi));
    ID2D1Bitmap* decoded = nullptr;
    hr = target->CreateBitmap(D2D1::SizeU(width, height), data.Scan0, data.Stride, &props,
                               &decoded);
    pixels->UnlockBits(&data);
    stream->Release();
    if (FAILED(hr))
        return nullptr;
    return decoded;
}

std::wstring retentionLabel(int days) {
    if (days <= 0)
        return L"定期清理：不清理";
    return L"定期清理：保留 " + std::to_wstring(days) + L" 天";
}

std::wstring percentText(double value) {
    if (value < 0.0)
        return L"不可用";
    wchar_t text[32]{};
    swprintf_s(text, L"%.1f%%", value);
    return text;
}

std::wstring memoryText(uint64_t bytes) {
    if (bytes == 0)
        return L"不可用";
    wchar_t text[32]{};
    swprintf_s(text, L"%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    return text;
}

std::wstring durationText(int64_t durationMs) {
    if (durationMs <= 0)
        return L"未知";
    const int64_t totalSeconds = durationMs / 1000;
    const int64_t hours = totalSeconds / 3600;
    const int64_t minutes = (totalSeconds % 3600) / 60;
    const int64_t seconds = totalSeconds % 60;
    wchar_t text[32]{};
    if (hours > 0)
        swprintf_s(text, L"%lld:%02lld:%02lld", hours, minutes, seconds);
    else
        swprintf_s(text, L"%lld:%02lld", minutes, seconds);
    return text;
}

} // namespace

struct RuntimeLogDialog::Impl {
    HINSTANCE inst = nullptr;
    HWND notifyHwnd = nullptr;
    HWND hwnd = nullptr;
    runtime_log::RuntimeLogger* logger = nullptr;
    PickDirectoryCallback onPickDirectory;
    RetentionCallback onRetentionChanged;
    ExportDiagnosticsCallback onExportDiagnostics;
    bool exportBusy = false;
    size_t crashDumpCount = 0;
    uint64_t crashDumpBytes = 0;
    bool includeCrashDumps = false;
    fluent::FluentDialogSurface surface;
    fluent::CaptionBar caption;
    // 启用自定义标题栏时滚动视口从标题栏下方开始。
    float viewportTop = 0.0f;
    // 首张状态卡片在滚动内容中的顶边，其余卡片与按钮按它依次排布。
    float statusTop = kPagePadding;
    bool backdrop = false;
    // 关闭收尾期间忽略缩放/DPI 触发的重排，只让窗口先缩到 1×1 再销毁。
    bool closing = false;
    int hoverId = 0;
    int pressedId = 0;
    int focusedId = kHitChooseDirectory;
    bool focusVisible = false;
    bool showCover = false;
    bool showDiagnostics = false;
    fluent::CompositedScrollView scrollView;
    float scrollY = 0.0f;
    float maxScroll = 0.0f;
    float clientWidthDip = kWindowW;
    float scrollViewportRight = kWindowW - 12.0f;
    bool scrollDragging = false;
    bool scrollLayerPainted = false;
    bool scrollOnlyPaint = false;
    bool contentDirty = true;
    float scrollGrabY = 0.0f;
    float viewHeight = 0.0f;
    D2D1_RECT_F scrollThumb{};
    D2D1_RECT_F scrollTrack{};
    D2D1_RECT_F chooseRect{};
    D2D1_RECT_F openRect{};
    D2D1_RECT_F exportRect{};
    D2D1_RECT_F retentionRect{};
    D2D1_RECT_F includeDumpsRect{};
    D2D1_RECT_F coverToggleRect{};
    D2D1_RECT_F diagnosticsRect{};
    float frameDetailsHeight = 0;
#if defined(_DEBUG)
    card_style::DebugWallpaperSnapshot debugWallpaper;
    uint64_t debugWallpaperAtMs = 0;
#endif

    float contentHeight(float height) const {
        float bottom = showDiagnostics ? 918.0f : 748.0f;
#if defined(_DEBUG)
        if (showDiagnostics)
            bottom += kDebugWallpaperExtraHeight;
#endif
        return std::max(height, statusTop + bottom + frameDetailsHeight);
    }

    float scrollBarDirtyLeft() const {
        return std::max(scrollViewportRight, scrollThumb.left - 1.5f);
    }

    void updateScrollBarGeometry() {
        const float height = contentHeight(viewHeight);
        maxScroll = std::max(0.0f, height - viewHeight);
        scrollY = std::clamp(scrollY, 0.0f, maxScroll);
        scrollTrack = D2D1::RectF(clientWidthDip - 14.0f, viewportTop + 8.0f,
                                  clientWidthDip - 4.0f,
                                  viewportTop + std::max(8.0f, viewHeight - 8.0f));
        const float trackHeight = scrollTrack.bottom - scrollTrack.top;
        const float thumbHeight =
            std::min(trackHeight, std::max(28.0f, trackHeight * viewHeight / std::max(1.0f, height)));
        const float thumbTop =
            scrollTrack.top +
            (maxScroll > 0.0f ? scrollY / maxScroll * (trackHeight - thumbHeight) : 0.0f);
        scrollThumb = D2D1::RectF(clientWidthDip - 9.0f, thumbTop, clientWidthDip - 6.0f,
                                  thumbTop + thumbHeight);
    }

    void scrollTo(float position, bool smooth = false) {
        scrollView.scrollTo(std::clamp(position, 0.0f, maxScroll), smooth);
    }

    void invalidateContent(bool relayout = false) {
        contentDirty = true;
        if (relayout)
            layout();
        surface.invalidate();
    }

    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            auto* self = static_cast<Impl*>(cs->lpCreateParams);
            self->hwnd = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCDESTROY) {
            // 窗口销毁的最后一条消息：清除实例指针，并以真实句柄交给默认处理。
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            return DefWindowProcW(hwnd, msg, wp, lp);
        }
        // WM_DESTROY 已置空实例句柄，其后的残余消息直接以真实句柄交给默认处理。
        if (!self || !self->hwnd)
            return DefWindowProcW(hwnd, msg, wp, lp);
        return self->handle(msg, wp, lp);
    }

    static bool contains(const D2D1_RECT_F& rect, float x, float y) {
        return x >= rect.left && x <= rect.right && y >= rect.top && y <= rect.bottom;
    }

    int hitTest(float x, float y) const {
        // 自定义标题栏占据视口上方的固定条带，内容坐标从视口顶边开始。
        if (y < viewportTop)
            return 0;
        y += scrollY - viewportTop;
        if (contains(diagnosticsRect, x, y))
            return kHitDiagnostics;
        if (contains(coverToggleRect, x, y))
            return kHitCoverToggle;
        if (contains(chooseRect, x, y))
            return kHitChooseDirectory;
        if (contains(openRect, x, y))
            return kHitOpenDirectory;
        if (!exportBusy && contains(exportRect, x, y))
            return kHitExportDiagnostics;
        if (!exportBusy && crashDumpCount > 0 && contains(includeDumpsRect, x, y))
            return kHitIncludeCrashDumps;
        if (contains(retentionRect, x, y))
            return kHitRetention;
        return 0;
    }

    void updateLayout(size_t frameRateCount, float clientWidth, float clientHeight) {
        clientWidthDip = std::max(1.0f, clientWidth);
        viewportTop = caption.active() ? fluent::CaptionBar::kHeight : 0.0f;
        statusTop = caption.active() ? fluent::CaptionBar::kContentGap : kPagePadding;
        viewHeight = std::max(0.0f, clientHeight - viewportTop);
        // 为右侧滚动条预留独立重绘带，使其在滚动期间与合成层互不覆盖。
        scrollViewportRight = std::max(1.0f, clientWidthDip - 12.0f);
        const auto content = fluent::centeredDialogLayout(clientWidthDip);
        const float width = content.width;
        frameDetailsHeight = static_cast<float>(frameRateCount) * 26.0f;
        const float height = contentHeight(viewHeight);
        scrollView.layout(D2D1::RectF(0.0f, viewportTop, scrollViewportRight,
                                      viewportTop + viewHeight),
                          height, surface.dpi());
        scrollY = scrollView.offset();
        updateScrollBarGeometry();
        diagnosticsRect = D2D1::RectF(kPagePadding, statusTop + 480.0f + frameDetailsHeight,
                                      width - kPagePadding,
                                      statusTop + 512.0f + frameDetailsHeight);

        const float songH = 68.0f;
        const float gridTop = statusTop + songH + kCardGap;
        const float contentWidth = std::max(1.0f, width - kPagePadding * 2.0f);
        const float gridW = (contentWidth - kCardGap * 2.0f) / 3.0f;
        const float coverCardRight =
            kPagePadding + 2.0f * (gridW + kCardGap) + gridW;
        coverToggleRect = D2D1::RectF(
            coverCardRight - 14.0f - kCoverToggleWidthDip, gridTop + 9.0f,
            coverCardRight - 14.0f,
            gridTop + 9.0f + kCoverToggleHeightDip);

        const float settingsTop = std::max(0.0f, height - 218.0f);
        const float buttonTop = settingsTop + 118.0f;
        const float buttonH = 32.0f;
        const float buttonInset = 14.0f;
        const float chooseW = 96.0f;
        const float openW = 96.0f;
        const float exportW = 116.0f;
        const float retentionW = 168.0f;
        const float buttonLeft = kPagePadding + buttonInset;
        chooseRect = D2D1::RectF(buttonLeft, buttonTop, buttonLeft + chooseW,
                                 buttonTop + buttonH);
        openRect = D2D1::RectF(chooseRect.right + 8.0f, buttonTop,
                               chooseRect.right + 8.0f + openW, buttonTop + buttonH);
        exportRect = D2D1::RectF(openRect.right + 8.0f, buttonTop,
                                 openRect.right + 8.0f + exportW, buttonTop + buttonH);
        const float buttonRight = width - kPagePadding - buttonInset;
        retentionRect = D2D1::RectF(buttonRight - retentionW, buttonTop, buttonRight,
                                    buttonTop + buttonH);
        const float checkTop = buttonTop + buttonH + 10.0f;
        includeDumpsRect = D2D1::RectF(buttonLeft, checkTop, buttonRight, checkTop + 22.0f);
        fluent::offsetDialogRects(content.offsetX,
            {&chooseRect, &openRect, &exportRect, &retentionRect, &includeDumpsRect,
             &coverToggleRect, &diagnosticsRect});
    }

    void layout() {
        if (!hwnd)
            return;
        RECT client{};
        GetClientRect(hwnd, &client);
        const float s = surface.dipScale();
        const size_t frameRateCount = logger ? logger->snapshot().taskbarFrameRates.size() : 0;
        updateLayout(frameRateCount, static_cast<float>(client.right - client.left) / s,
                     static_cast<float>(client.bottom - client.top) / s);
    }

    void drawButton(fluent::FluentDialogSurface::Painter& painter,
                    const D2D1_RECT_F& rect, const std::wstring& text, int id,
                    bool accent = false, bool enabled = true) {
        const auto& p = painter.colors();
        // 按钮画在滚动合成层内，悬停直接切换，不为淡入淡出逐帧重绘整层内容。
        const D2D1_COLOR_F textColor = fluent::drawButtonFace(
            painter, rect, accent, enabled, enabled && hoverId == id ? 1.0f : 0.0f,
            enabled && pressedId == id, false);
        painter.drawText(text, painter.textFormat(fluent::font_sizes::label, 600, true, true), rect,
                         textColor);
        if (enabled && focusVisible && focusedId == id)
            painter.strokeRoundRect(p.accent,
                                    D2D1::RectF(rect.left + 1.5f, rect.top + 1.5f,
                                                rect.right - 1.5f, rect.bottom - 1.5f),
                                    1.5f, std::max(1.0f, fluent::metrics::controlRadius - 1.0f));
    }

    void drawCard(fluent::FluentDialogSurface::Painter& painter, const D2D1_RECT_F& rect,
                  const std::wstring& label, const std::wstring& value,
                  bool primary = false) {
        const auto& p = painter.colors();
        painter.fillRoundRect(p.cardFill, rect, kCardRadius);
        painter.strokeRoundRect(p.cardStroke, rect, 1.0f, kCardRadius);
        painter.drawText(label, painter.textFormat(fluent::font_sizes::caption, 500, false, true),
                         D2D1::RectF(rect.left + 14.0f, rect.top + 10.0f, rect.right - 14.0f,
                                     rect.top + 28.0f),
                         p.textSecondary);
        const float valueTop = primary ? rect.top + 30.0f : rect.top + 32.0f;
        const float valueSize = primary ? fluent::font_sizes::log::primaryValue
                                        : fluent::font_sizes::log::value;
        painter.drawTrimmedText(value, painter.textFormat(valueSize, primary ? 600 : 500, false, true),
                                D2D1::RectF(rect.left + 14.0f, valueTop, rect.right - 14.0f,
                                            rect.bottom - 10.0f),
                                p.text);
    }

    void drawCoverToggle(fluent::FluentDialogSurface::Painter& painter, bool checked) {
        fluent::drawToggleSwitch(painter, coverToggleRect, checked ? 1.0f : 0.0f, true,
                                 hoverId == kHitCoverToggle ? 1.0f : 0.0f,
                                 focusedId == kHitCoverToggle && focusVisible);
    }

    void drawCoverCard(fluent::FluentDialogSurface::Painter& painter,
                       const D2D1_RECT_F& rect,
                       bool playbackActive,
                       bool coverLoaded,
                       const std::wstring& coverSource,
                       const std::shared_ptr<const std::vector<uint8_t>>& image) {
        const auto& p = painter.colors();
        painter.fillRoundRect(p.cardFill, rect, kCardRadius);
        painter.strokeRoundRect(p.cardStroke, rect, 1.0f, kCardRadius);
        painter.drawText(L"封面加载", painter.textFormat(fluent::font_sizes::caption, 500, false, true),
                         D2D1::RectF(rect.left + 14.0f, rect.top + 10.0f,
                                     coverToggleRect.left - 8.0f,
                                     rect.top + 28.0f),
                         p.textSecondary);
        drawCoverToggle(painter, showCover);

        if (!showCover) {
            const bool hasSource = coverLoaded && !coverSource.empty();
            painter.drawText(!playbackActive ? L"未加载"
                                             : coverLoaded ? L"加载成功" : L"加载失败",
                             painter.textFormat(fluent::font_sizes::emphasis, 500, true, true),
                             D2D1::RectF(rect.left + 14.0f, rect.top + 32.0f,
                                         rect.right - 14.0f,
                                         hasSource ? rect.top + 52.0f
                                                   : rect.bottom - 10.0f),
                             p.text);
            if (hasSource)
                painter.drawTrimmedText(
                    coverSource, painter.textFormat(fluent::font_sizes::caption, 400, false, true),
                    D2D1::RectF(rect.left + 14.0f, rect.top + 52.0f,
                                rect.right - 14.0f, rect.bottom - 6.0f),
                    p.textSecondary);
            return;
        }

        const float imageSize = std::min(
            kCoverImageSizeDip,
            std::min(rect.right - rect.left - 28.0f, rect.bottom - rect.top - 36.0f));
        const float imageLeft = rect.left + 14.0f;
        const float imageTop = rect.bottom - imageSize - 6.0f;
        const UINT targetPx = std::max(
            1u, static_cast<UINT>(std::ceil(imageSize * surface.dipScale())));
        ID2D1Bitmap* bitmap = playbackActive
                                  ? decodeCoverBitmap(painter.target(), image, surface.dpi(),
                                                      targetPx)
                                  : nullptr;
        if (bitmap) {
            painter.target()->DrawBitmap(
                bitmap, D2D1::RectF(imageLeft, imageTop, imageLeft + imageSize,
                                    imageTop + imageSize),
                1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            bitmap->Release();
            if (!coverSource.empty())
                painter.drawTrimmedText(
                    coverSource, painter.textFormat(fluent::font_sizes::caption, 400, false, true),
                    D2D1::RectF(imageLeft + imageSize + 10.0f, rect.top + 32.0f,
                                rect.right - 14.0f, rect.bottom - 8.0f),
                    p.textSecondary);
            return;
        }

        const bool hasSource = coverLoaded && !coverSource.empty();
        painter.drawText(playbackActive ? L"加载失败" : L"未加载",
                         painter.textFormat(fluent::font_sizes::emphasis, 500, true, true),
                         D2D1::RectF(rect.left + 14.0f, rect.top + 32.0f, rect.right - 14.0f,
                                     hasSource ? rect.top + 52.0f
                                               : rect.bottom - 10.0f),
                         p.text);
        if (hasSource)
            painter.drawTrimmedText(
                coverSource, painter.textFormat(fluent::font_sizes::caption, 400, false, true),
                D2D1::RectF(rect.left + 14.0f, rect.top + 52.0f,
                            rect.right - 14.0f, rect.bottom - 6.0f),
                p.textSecondary);
    }

#if defined(_DEBUG)
    void drawDebugWallpaperBlock(fluent::FluentDialogSurface::Painter& painter, float left,
                                 float right, float top) {
        const auto& p = painter.colors();
        const D2D1_RECT_F block =
            D2D1::RectF(left, top, right, top + kDebugWallpaperBlockHeight);
        painter.fillRoundRect(p.cardFill, block, kCardRadius);
        painter.strokeRoundRect(p.cardStroke, block, 1.0f, kCardRadius);

        const float innerLeft = left + 14.0f;
        const float innerRight = right - 14.0f;
        painter.drawText(L"当前壁纸诊断（Debug）",
                         painter.textFormat(fluent::font_sizes::caption, 600, false, true),
                         D2D1::RectF(innerLeft, top + 8.0f, innerRight, top + 28.0f), p.text);

        const auto& snap = debugWallpaper;
        const float imageTop = top + 32.0f;
        const float thumbW = 224.0f;
        const float thumbH = 140.0f;
        const D2D1_RECT_F thumbRect =
            D2D1::RectF(innerLeft, imageTop, innerLeft + thumbW, imageTop + thumbH);
        painter.fillRoundRect(p.windowBg, thumbRect, 4.0f);
        ID2D1RenderTarget* target = painter.target();
        if (target && snap.previewWidth > 0 && snap.previewHeight > 0 &&
            snap.previewBgra.size() == static_cast<size_t>(snap.previewWidth) *
                                             static_cast<size_t>(snap.previewHeight) * 4) {
            Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
            const D2D1_BITMAP_PROPERTIES bitmapProps = D2D1::BitmapProperties(
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
            if (SUCCEEDED(target->CreateBitmap(
                    D2D1::SizeU(static_cast<UINT32>(snap.previewWidth),
                                static_cast<UINT32>(snap.previewHeight)),
                    snap.previewBgra.data(), static_cast<UINT32>(snap.previewWidth * 4),
                    &bitmapProps, &bitmap)) &&
                bitmap) {
                target->DrawBitmap(bitmap.Get(), thumbRect, 1.0f,
                                   D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }
        }
        painter.strokeRoundRect(p.cardStroke, thumbRect, 1.0f, 4.0f);

        const float fieldLeft = innerLeft + thumbW + 12.0f;
        const float fieldW = 128.0f;
        const float fieldH = 72.0f;
        const D2D1_RECT_F fieldRect =
            D2D1::RectF(fieldLeft, imageTop, fieldLeft + fieldW, imageTop + fieldH);
        painter.fillRoundRect(p.windowBg, fieldRect, 4.0f);
        if (target && snap.fieldAvailable && snap.field && snap.field->valid) {
            if (ID2D1SolidColorBrush* brush =
                    painter.brush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f))) {
                constexpr int W = card_style::MicaFieldSnapshot::kWidth;
                constexpr int H = card_style::MicaFieldSnapshot::kHeight;
                const float cellW = fieldW / static_cast<float>(W);
                const float cellH = fieldH / static_cast<float>(H);
                for (int y = 0; y < H; ++y) {
                    for (int x = 0; x < W; ++x) {
                        brush->SetColor(snap.field->colors[static_cast<size_t>(y * W + x)]);
                        target->FillRectangle(
                            D2D1::RectF(fieldLeft + x * cellW, imageTop + y * cellH,
                                        fieldLeft + (x + 1) * cellW,
                                        imageTop + (y + 1) * cellH),
                            brush);
                    }
                }
            }
        }
        painter.strokeRoundRect(p.cardStroke, fieldRect, 1.0f, 4.0f);
        painter.drawTrimmedText(
            L"64×36 模糊取场",
            painter.textFormat(fluent::font_sizes::caption, 400, false, true),
            D2D1::RectF(fieldLeft, imageTop + fieldH + 4.0f, fieldLeft + fieldW + 32.0f,
                        imageTop + fieldH + 22.0f),
            p.textSecondary);

        const float infoLeft = fieldLeft + fieldW + 16.0f;
        const float lineH = 21.0f;
        std::wstring sourceText = L"未解析到壁纸";
        if (snap.source == card_style::DebugWallpaperSnapshot::Source::DesktopWallpaper) {
            sourceText = L"IDesktopWallpaper";
            sourceText += snap.monitorMatched ? L"（显示器已匹配）" : L"（显示器未匹配）";
        } else if (snap.source == card_style::DebugWallpaperSnapshot::Source::SpiFallback) {
            sourceText = L"SPI 回退";
        }
        const auto caption = [&](int weight = 400) {
            return painter.textFormat(fluent::font_sizes::caption, weight, false, true);
        };
        painter.drawTrimmedText(L"来源：" + sourceText, caption(500),
                                D2D1::RectF(infoLeft, imageTop, innerRight, imageTop + lineH),
                                p.text);
        const std::wstring monitorText =
            L"显示器：" + std::to_wstring(snap.monitorRect.left) + L"," +
            std::to_wstring(snap.monitorRect.top) + L" " +
            std::to_wstring(snap.monitorRect.right - snap.monitorRect.left) + L"×" +
            std::to_wstring(snap.monitorRect.bottom - snap.monitorRect.top);
        painter.drawTrimmedText(
            monitorText, caption(),
            D2D1::RectF(infoLeft, imageTop + lineH, innerRight, imageTop + lineH * 2.0f),
            p.textSecondary);
        std::wstring styleText = L"样式：" + std::to_wstring(snap.style);
        if (snap.position >= 0)
            styleText = L"Position=" + std::to_wstring(snap.position) + L"  " + styleText;
        styleText += fluent::isDarkMode(fluent::ThemeTarget::Window) ? L"  主题：深色"
                                                                     : L"  主题：浅色";
        painter.drawTrimmedText(
            styleText, caption(),
            D2D1::RectF(infoLeft, imageTop + lineH * 2.0f, innerRight, imageTop + lineH * 3.0f),
            p.textSecondary);
        painter.drawTrimmedText(
            L"路径：" + snap.path, caption(),
            D2D1::RectF(infoLeft, imageTop + lineH * 3.0f, innerRight, imageTop + lineH * 4.0f),
            p.textSecondary);

        wchar_t bottomText[256]{};
        swprintf_s(bottomText,
                   L"HRESULT：COM 0x%08lX  创建 0x%08lX  取图 0x%08lX    取场平均 RGB=(%.0f, %.0f, %.0f)  亮度=%.3f",
                   static_cast<unsigned long>(snap.comHr),
                   static_cast<unsigned long>(snap.desktopCreateHr),
                   static_cast<unsigned long>(snap.desktopWallpaperHr),
                   snap.averageColor.r * 255.0f, snap.averageColor.g * 255.0f,
                   snap.averageColor.b * 255.0f, snap.averageLuminance);
        painter.drawTrimmedText(
            bottomText, caption(),
            D2D1::RectF(innerLeft, top + kDebugWallpaperBlockHeight - 26.0f, innerRight,
                        top + kDebugWallpaperBlockHeight - 8.0f),
            p.textSecondary);
    }
#endif

    void paintContent(fluent::FluentDialogSurface::Painter& painter, float width, float height,
                      const runtime_log::RuntimeLogSnapshot& snapshot, float scrollOffset) {
        D2D1_MATRIX_3X2_F previousTransform{};
        painter.target()->GetTransform(&previousTransform);
        // 叠加 CompositedScrollView 的缓存纹理变换，避免覆盖其采样原点；
        // 该变换按客户区坐标绘制，内容坐标需加上视口顶边。
        painter.target()->SetTransform(
            D2D1::Matrix3x2F::Translation(0.0f, viewportTop - scrollOffset) * previousTransform);
        const auto& p = painter.colors();
        const auto content = fluent::centeredDialogLayout(width);
        width = content.width;
        const float contentLeft = content.offsetX + kPagePadding;
        const float contentRight = content.offsetX + width - kPagePadding;
        const float contentWidth = std::max(1.0f, width - kPagePadding * 2.0f);

        const float songH = 68.0f;
        std::wstring songValue = L"暂无播放";
        if (snapshot.playbackActive && !snapshot.currentTitle.empty()) {
            songValue = snapshot.currentTitle;
            if (!snapshot.currentArtist.empty())
                songValue += L" · " + snapshot.currentArtist;
        }
        drawCard(painter, D2D1::RectF(contentLeft, statusTop, contentRight,
                                     statusTop + songH),
                 L"当前播放", songValue, true);

        const float gridTop = statusTop + songH + kCardGap;
        const float gridH = 76.0f;
        const float gridW = (contentWidth - kCardGap * 2.0f) / 3.0f;
        const auto card = [gridTop, gridH, gridW, contentLeft](int column, int row) {
            const float left = contentLeft + column * (gridW + kCardGap);
            const float top = gridTop + row * (gridH + kCardGap);
            return D2D1::RectF(left, top, left + gridW, top + gridH);
        };
        drawCard(painter, card(0, 0), L"歌曲总时长", durationText(snapshot.durationMs));
        drawCard(painter, card(1, 0), L"歌词来源", snapshot.playbackActive ? snapshot.lyricSource
                                                                         : L"未加载");
        drawCoverCard(painter, card(2, 0), snapshot.playbackActive, snapshot.coverLoaded,
                      snapshot.coverSource, snapshot.coverImage);
        drawCard(painter, card(0, 1), L"CPU", percentText(snapshot.cpuPercent));
        drawCard(painter, card(1, 1), L"GPU", percentText(snapshot.gpuPercent));
        drawCard(painter, card(2, 1), L"专用内存", memoryText(snapshot.memoryBytes));

        const float detailsTop = statusTop + 256.0f;
        const D2D1_RECT_F detailsRect = D2D1::RectF(contentLeft, detailsTop, contentRight,
                                                   detailsTop + 212.0f + frameDetailsHeight);
        painter.fillRoundRect(p.cardFill, detailsRect, kCardRadius);
        painter.strokeRoundRect(p.cardStroke, detailsRect, 1.0f, kCardRadius);
        const std::wstring rendering = snapshot.renderMode;
        painter.drawText(L"播放与匹配", painter.textFormat(fluent::font_sizes::body, 600, false, true),
                         D2D1::RectF(contentLeft + 14.0f, detailsTop + 10.0f, contentLeft + 150.0f,
                                     detailsTop + 36.0f),
                         p.text);
        painter.drawTrimmedText(rendering, painter.textFormat(fluent::font_sizes::caption, 400, false, true),
                                D2D1::RectF(contentLeft + 150.0f, detailsTop + 10.0f,
                                            contentRight - 14.0f, detailsTop + 36.0f),
                                p.textSecondary);
        float detailY = detailsTop + 40.0f;
        for (const auto& [label, value] : snapshot.playbackDetails) {
            painter.drawText(label, painter.textFormat(fluent::font_sizes::caption, 500, false, true),
                             D2D1::RectF(contentLeft + 14.0f, detailY, contentLeft + 116.0f, detailY + 26.0f),
                             p.textSecondary);
            painter.drawTrimmedText(value, painter.textFormat(fluent::font_sizes::caption, 400, false, true),
                                    D2D1::RectF(contentLeft + 120.0f, detailY, contentRight - 14.0f, detailY + 26.0f),
                                    p.text);
            detailY += 26.0f;
        }
        for (const auto& rate : snapshot.taskbarFrameRates) {
            std::wstring display = rate.display;
            const auto separator = display.find_last_of(L"\\");
            if (separator != std::wstring::npos)
                display.erase(0, separator + 1);
            const std::wstring value = display + L" · " + std::to_wstring(rate.refreshHz) +
                L" Hz · " + std::to_wstring(static_cast<int>(std::lround(rate.fps))) + L" FPS";
            painter.drawText(L"显示器帧率", painter.textFormat(fluent::font_sizes::caption, 500, false, true),
                             D2D1::RectF(contentLeft + 14.0f, detailY, contentLeft + 116.0f, detailY + 26.0f),
                             p.textSecondary);
            painter.drawTrimmedText(value, painter.textFormat(fluent::font_sizes::caption, 400, false, true),
                                    D2D1::RectF(contentLeft + 120.0f, detailY, contentRight - 14.0f, detailY + 26.0f),
                                    p.text);
            detailY += 26.0f;
        }
        drawButton(painter, diagnosticsRect, showDiagnostics ? L"收起诊断详情" : L"展开诊断详情",
                   kHitDiagnostics);
        if (showDiagnostics) {
            const auto rect =
                D2D1::RectF(contentLeft + 14.0f, statusTop + 520.0f + frameDetailsHeight,
                            contentRight - 14.0f, statusTop + 688.0f + frameDetailsHeight);
            auto* format = painter.textFormat(fluent::font_sizes::caption, 400);
            if (auto* text = painter.textLayout(snapshot.diagnosticText, format,
                                               rect.right - rect.left, rect.bottom - rect.top)) {
                text->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                painter.target()->PushAxisAlignedClip(rect, D2D1_ANTIALIAS_MODE_ALIASED);
                painter.drawTextLayout(text, D2D1::Point2F(rect.left, rect.top), p.textSecondary);
                painter.target()->PopAxisAlignedClip();
            }
#if defined(_DEBUG)
            const uint64_t nowMs = GetTickCount64();
            if (debugWallpaperAtMs == 0 || nowMs - debugWallpaperAtMs >= 1000) {
                RECT windowRect{};
                if (hwnd && GetWindowRect(hwnd, &windowRect)) {
                    debugWallpaper = card_style::debugWallpaperSnapshotForRect(windowRect);
                    debugWallpaperAtMs = nowMs;
                }
            }
            drawDebugWallpaperBlock(painter, contentLeft, contentRight,
                                    statusTop + 700.0f + frameDetailsHeight);
#endif
        }

        const float settingsTop = std::max(0.0f, height - 218.0f);
        const D2D1_RECT_F settingsRect = D2D1::RectF(contentLeft, settingsTop,
                                                     contentRight, height - kPagePadding);
        painter.fillRoundRect(p.cardFill, settingsRect, kCardRadius);
        painter.strokeRoundRect(p.cardStroke, settingsRect, 1.0f, kCardRadius);
        painter.drawText(L"日志文件", painter.textFormat(fluent::font_sizes::body, 600, false, true),
                         D2D1::RectF(settingsRect.left + 14.0f, settingsRect.top + 12.0f,
                                     settingsRect.right - 14.0f, settingsRect.top + 34.0f),
                         p.text);
        painter.drawText(L"保存位置", painter.textFormat(fluent::font_sizes::caption, 500, false, true),
                         D2D1::RectF(settingsRect.left + 14.0f, settingsRect.top + 42.0f,
                                     settingsRect.left + 82.0f, settingsRect.top + 64.0f),
                         p.textSecondary);
        painter.drawTrimmedText(snapshot.logDirectory.empty() ? L"未配置" : snapshot.logDirectory,
                                painter.textFormat(fluent::font_sizes::caption, 400, false, true),
                                D2D1::RectF(settingsRect.left + 86.0f, settingsRect.top + 42.0f,
                                            settingsRect.right - 14.0f, settingsRect.top + 64.0f),
                                p.text);
        std::wstring sessionFileText = L"当前文件：";
        if (snapshot.sessionFileName.empty())
            sessionFileText += L"未创建";
        else
            sessionFileText += snapshot.sessionFileName;
        painter.drawTrimmedText(sessionFileText, painter.textFormat(fluent::font_sizes::caption, 400, false, true),
                                D2D1::RectF(settingsRect.left + 14.0f, settingsRect.top + 68.0f,
                                            settingsRect.right - 14.0f, settingsRect.top + 90.0f),
                                p.textSecondary);
        drawButton(painter, chooseRect, L"选择位置", kHitChooseDirectory, true);
        drawButton(painter, openRect, L"打开位置", kHitOpenDirectory);
        drawButton(painter, exportRect, exportBusy ? L"正在导出…" : L"导出诊断包",
                   kHitExportDiagnostics, false, !exportBusy && static_cast<bool>(onExportDiagnostics));
        drawButton(painter, retentionRect, retentionLabel(snapshot.retentionDays), kHitRetention);
        {
            const bool checkEnabled =
                !exportBusy && crashDumpCount > 0 && static_cast<bool>(onExportDiagnostics);
            const bool checked = includeCrashDumps && crashDumpCount > 0;
            constexpr float kBoxSize = 16.0f;
            const float boxTop =
                includeDumpsRect.top + (includeDumpsRect.bottom - includeDumpsRect.top - kBoxSize) * 0.5f;
            const D2D1_RECT_F boxRect = D2D1::RectF(
                includeDumpsRect.left, boxTop, includeDumpsRect.left + kBoxSize, boxTop + kBoxSize);
            fluent::drawCheckBox(painter, boxRect, checked, checkEnabled,
                                 checkEnabled && hoverId == kHitIncludeCrashDumps ? 1.0f : 0.0f,
                                 checkEnabled && pressedId == kHitIncludeCrashDumps,
                                 checkEnabled && focusVisible && focusedId == kHitIncludeCrashDumps);
            const std::wstring label =
                crashDumpCount > 0
                    ? (L"导出时附带最近 " + std::to_wstring(crashDumpCount) +
                       L" 份崩溃/卡死转储（.dmp，未脱敏，共 " +
                       cache_cleanup::formatBytes(crashDumpBytes) + L"）")
                    : L"暂无本地崩溃/卡死转储（.dmp）";
            painter.drawTrimmedText(
                label, painter.textFormat(fluent::font_sizes::caption, 400, false, true),
                D2D1::RectF(boxRect.right + 8.0f, includeDumpsRect.top, includeDumpsRect.right,
                            includeDumpsRect.bottom),
                checkEnabled ? (checked ? p.text : p.textSecondary) : p.disabled);
        }
        painter.target()->SetTransform(previousTransform);
    }

    void paint(fluent::FluentDialogSurface::Painter& painter, float width, float height) {
        if (!logger)
            return;
        if (scrollOnlyPaint) {
            scrollOnlyPaint = false;
            if (maxScroll > 0.0f)
                painter.fillRoundRect(painter.colors().textSecondary, scrollThumb, 1.5f);
            return;
        }
        const auto snapshot = logger->snapshot();
        updateLayout(snapshot.taskbarFrameRates.size(), width, height);
        const float totalHeight = contentHeight(viewHeight);
        scrollView.paint(
            [&](fluent::FluentDialogSurface::Painter& contentPainter,
                const D2D1_RECT_F&, float position) {
                paintContent(contentPainter, width, totalHeight, snapshot, position);
                scrollLayerPainted = true;
                contentDirty = false;
            },
            true, contentDirty);
        if (maxScroll > 0.0f)
            painter.fillRoundRect(painter.colors().textSecondary, scrollThumb, 1.5f);
        caption.paint(painter);
    }

    void pickDirectory() {
        if (hwnd && onPickDirectory)
            onPickDirectory();
    }

    void onCommand(int id) {
        bool relayout = false;
        if (id == kHitDiagnostics) {
            showDiagnostics = !showDiagnostics;
            relayout = true;
        } else if (id == kHitCoverToggle) {
            showCover = !showCover;
            runtime_log::writef(L"[action][runtime-log] cover-display=%s",
                                showCover ? L"on" : L"off");
        } else if (id == kHitChooseDirectory) {
            pickDirectory();
        } else if (id == kHitOpenDirectory) {
            if (logger)
                logger->openDirectory();
        } else if (id == kHitExportDiagnostics) {
            if (!exportBusy && onExportDiagnostics)
                onExportDiagnostics(includeCrashDumps && crashDumpCount > 0);
        } else if (id == kHitIncludeCrashDumps) {
            if (!exportBusy && crashDumpCount > 0) {
                includeCrashDumps = !includeCrashDumps;
                runtime_log::writef(L"[action][runtime-log] include-crash-dumps=%s",
                                    includeCrashDumps ? L"on" : L"off");
            }
        } else if (id == kHitRetention) {
            const int current = logger ? logger->retentionDays() : 30;
            auto it = std::find(kRetentionDays.begin(), kRetentionDays.end(), current);
            const size_t next = it == kRetentionDays.end()
                                    ? 0
                                    : (static_cast<size_t>(it - kRetentionDays.begin()) + 1) %
                                          kRetentionDays.size();
            if (onRetentionChanged)
                onRetentionChanged(kRetentionDays[next]);
        }
        invalidateContent(relayout);
    }

    void focusStep(int direction) {
        std::vector<int> ids{kHitChooseDirectory, kHitOpenDirectory, kHitExportDiagnostics,
                             kHitRetention};
        if (!exportBusy && crashDumpCount > 0 && onExportDiagnostics)
            ids.push_back(kHitIncludeCrashDumps);
        ids.push_back(kHitCoverToggle);
        ids.push_back(kHitDiagnostics);
        auto it = std::find(ids.begin(), ids.end(), focusedId);
        int index = it == ids.end() ? 0 : static_cast<int>(it - ids.begin());
        index = (index + direction + static_cast<int>(ids.size())) % static_cast<int>(ids.size());
        focusedId = ids[static_cast<size_t>(index)];
        focusVisible = true;
        const auto rect = focusedId == kHitDiagnostics ? diagnosticsRect
            : focusedId == kHitCoverToggle ? coverToggleRect
            : focusedId == kHitChooseDirectory ? chooseRect
            : focusedId == kHitOpenDirectory ? openRect
            : focusedId == kHitExportDiagnostics ? exportRect
            : focusedId == kHitIncludeCrashDumps ? includeDumpsRect : retentionRect;
        scrollY = scrollView.offset();
        const float height = viewHeight;
        if (rect.top < scrollY)
            scrollTo(std::floor(rect.top));
        else if (rect.bottom > scrollY + height)
            scrollTo(std::ceil(rect.bottom - height));
        invalidateContent();
    }

    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp) {
        if (LRESULT result = 0; caption.handle(msg, wp, lp, result))
            return result;
        switch (msg) {
        case WM_CREATE:
            backdrop = fluent::styleDialogWindow(hwnd, false);
            surface.initialize(hwnd, backdrop);
            if (!scrollView.create(hwnd, kScrollTimer, [this](float position, bool redraw) {
                    scrollY = position;
                    updateScrollBarGeometry();
                    const float s = surface.dipScale();
                    const bool fullRedraw = redraw || !scrollLayerPainted;
                    const LONG dirtyLeft =
                        fullRedraw ? 0
                                   : static_cast<LONG>(std::floor(scrollBarDirtyLeft() * s));
                    const RECT dirty{
                        dirtyLeft, static_cast<LONG>(std::floor(viewportTop * s)),
                        static_cast<LONG>(std::ceil(clientWidthDip * s)),
                        static_cast<LONG>(std::ceil((viewportTop + viewHeight) * s))};
                    surface.invalidate(&dirty);
                }))
                return -1;
            caption.attach(hwnd, surface, kDialogStyle, kDialogExStyle, {});
            caption.setTitle(settings_icon::Kind::Log, L"运行日志");
            SetTimer(hwnd, kRefreshTimer, 1000, nullptr);
            layout();
            caption.update(backdrop);
            return 0;
        case WM_TIMER:
            if (scrollView.tick(wp))
                return 0;
            if (wp == kRefreshTimer) {
                invalidateContent();
                return 0;
            }
            break;
        case WM_MOUSEWHEEL:
            scrollView.scrollBy(
                -static_cast<float>(GET_WHEEL_DELTA_WPARAM(wp)) / WHEEL_DELTA * 48.0f, true);
            return 0;
        case WM_SIZE:
            if (closing)
                return 0;
            scrollView.stop();
            scrollY = scrollView.offset();
            if (wp == SIZE_MINIMIZED)
                return 0;
            scrollLayerPainted = false;
            invalidateContent(true);
            return 0;
        case WM_GETMINMAXINFO:
            if (closing) {
                auto* info = reinterpret_cast<MINMAXINFO*>(lp);
                info->ptMinTrackSize.x = 1;
                info->ptMinTrackSize.y = 1;
                return 0;
            }
            fluent::setDialogMinimumTrackSize(hwnd, reinterpret_cast<MINMAXINFO*>(lp),
                                               kDialogStyle, kDialogExStyle,
                                               kMinClientWidthDip, kMinClientHeightDip);
            return 0;
        case WM_SIZING:
            if (closing)
                return TRUE;
            fluent::enforceDialogMinimumAspectRatio(hwnd, wp, reinterpret_cast<RECT*>(lp),
                                                     caption.minClientAspectRatio(
                                                         kMinClientWidthDip, kMinClientHeightDip));
            return TRUE;
        case WM_DPICHANGED: {
            if (closing)
                return 0;
            scrollView.stop();
            scrollY = scrollView.offset();
            scrollLayerPainted = false;
            fluent::applyDialogDpiChange(hwnd, wp, reinterpret_cast<RECT*>(lp), kDialogStyle,
                                         kDialogExStyle, kMinClientWidthDip,
                                         kMinClientHeightDip);
            invalidateContent(true);
            return 0;
        }
        case WM_SETTINGCHANGE:
        case WM_THEMECHANGED:
            scrollView.stop();
            scrollY = scrollView.offset();
            scrollLayerPainted = false;
            backdrop = fluent::restyleDialogWindow(hwnd, backdrop, false);
            surface.setBackdrop(backdrop);
            caption.update(backdrop);
            invalidateContent(true);
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            if (closing) {
                EndPaint(hwnd, &ps);
                return 0;
            }
            const LONG viewportRightPx =
                static_cast<LONG>(std::ceil(scrollViewportRight * surface.dipScale()));
            scrollOnlyPaint = scrollLayerPainted && ps.rcPaint.left >= viewportRightPx;
            surface.paint(hdc, backdrop,
                          [this](fluent::FluentDialogSurface::Painter& painter, float w, float h) {
                              paint(painter, w, h);
                          });
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            if (closing)
                return 1;
            surface.eraseBackground(reinterpret_cast<HDC>(wp), backdrop);
            return 1;
        case WM_MOUSEMOVE: {
            if (scrollDragging) {
                const float y = GET_Y_LPARAM(lp) / surface.dipScale();
                const float travel = scrollTrack.bottom - scrollTrack.top -
                                     (scrollThumb.bottom - scrollThumb.top);
                if (travel > 0.0f && maxScroll > 0.0f) {
                    scrollTo((y - scrollGrabY - scrollTrack.top) / travel * maxScroll);
                }
                return 0;
            }
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            scrollY = scrollView.offset();
            const float s = surface.dipScale();
            const int hit = hitTest(GET_X_LPARAM(lp) / s, GET_Y_LPARAM(lp) / s);
            if (hit != hoverId) {
                hoverId = hit;
                invalidateContent();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            if (hoverId != 0) {
                hoverId = 0;
                invalidateContent();
            }
            return 0;
        case WM_LBUTTONDOWN: {
            scrollY = scrollView.offset();
            SetFocus(hwnd);
            const bool hadFocusRing = focusVisible;
            focusVisible = false;
            const float s = surface.dipScale();
            const float x = GET_X_LPARAM(lp) / s;
            const float y = GET_Y_LPARAM(lp) / s;
            if (maxScroll > 0.0f && contains(scrollTrack, x, y)) {
                if (y >= scrollThumb.top && y <= scrollThumb.bottom) {
                    scrollView.stop();
                    scrollY = scrollView.offset();
                    scrollDragging = true;
                    scrollGrabY = y - scrollThumb.top;
                    SetCapture(hwnd);
                } else {
                    scrollView.scrollBy(y < scrollThumb.top ? -viewHeight : viewHeight, true);
                }
                if (hadFocusRing)
                    invalidateContent();
                return 0;
            }
            pressedId = hitTest(x, y);
            if (pressedId != 0) {
                focusedId = pressedId;
                SetCapture(hwnd);
            }
            if (pressedId != 0 || hadFocusRing)
                invalidateContent();
            return 0;
        }
        case WM_LBUTTONUP: {
            if (scrollDragging) {
                scrollDragging = false;
                if (GetCapture() == hwnd)
                    ReleaseCapture();
                return 0;
            }
            scrollY = scrollView.offset();
            const float s = surface.dipScale();
            const int hit = hitTest(GET_X_LPARAM(lp) / s, GET_Y_LPARAM(lp) / s);
            const int pressed = pressedId;
            pressedId = 0;
            if (GetCapture() == hwnd)
                ReleaseCapture();
            if (pressed != 0 && pressed == hit)
                onCommand(pressed);
            else if (pressed != 0)
                invalidateContent();
            return 0;
        }
        case WM_CAPTURECHANGED: {
            const bool hadPressed = pressedId != 0;
            scrollDragging = false;
            pressedId = 0;
            if (hadPressed)
                invalidateContent();
            return 0;
        }
        case WM_GETDLGCODE:
            return DLGC_WANTALLKEYS | DLGC_WANTTAB;
        case WM_KEYDOWN:
            if (wp == VK_TAB) {
                focusStep((GetKeyState(VK_SHIFT) & 0x8000) ? -1 : 1);
                return 0;
            }
            if (wp == VK_ESCAPE) {
                destroy();
                return 0;
            }
            if (wp == VK_SPACE || wp == VK_RETURN) {
                onCommand(focusedId);
                return 0;
            }
            break;
        case WM_SETFOCUS:
            invalidateContent();
            return 0;
        case WM_KILLFOCUS:
            focusVisible = false;
            invalidateContent();
            return 0;
        case WM_CLOSE:
            destroy();
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, kRefreshTimer);
            KillTimer(hwnd, kScrollTimer);
            scrollView.reset();
            scrollLayerPainted = false;
            surface.discard();
            hwnd = nullptr;
            if (notifyHwnd)
                PostMessageW(notifyHwnd, kMsgDialogClosed,
                             static_cast<WPARAM>(DialogKind::RuntimeLog), 0);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    void destroy() {
        if (hwnd) {
            // 先缩到 1×1 并移出屏幕，避免系统按窗口像素面积为关闭过渡临时分配合成快照。
            closing = true;
            SetWindowPos(hwnd, nullptr, -32000, -32000, 1, 1,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
    }
};

RuntimeLogDialog::RuntimeLogDialog() : impl_(std::make_unique<Impl>()) {}

RuntimeLogDialog::~RuntimeLogDialog() {
    if (impl_ && impl_->hwnd)
        impl_->destroy();
}

bool RuntimeLogDialog::create(HINSTANCE inst, HWND parent, runtime_log::RuntimeLogger* logger,
                              PickDirectoryCallback onPickDirectory,
                              RetentionCallback onRetentionChanged,
                              ExportDiagnosticsCallback onExportDiagnostics, bool exportBusy,
                              size_t crashDumpCount, uint64_t crashDumpBytes) {
    if (!impl_ || impl_->hwnd)
        return impl_ && impl_->hwnd != nullptr;
    impl_->showCover = false;
    impl_->inst = inst;
    impl_->notifyHwnd = parent;
    impl_->logger = logger;
    impl_->onPickDirectory = std::move(onPickDirectory);
    impl_->onRetentionChanged = std::move(onRetentionChanged);
    impl_->onExportDiagnostics = std::move(onExportDiagnostics);
    impl_->exportBusy = exportBusy;
    impl_->crashDumpCount = crashDumpCount;
    impl_->crashDumpBytes = crashDumpBytes;
    impl_->includeCrashDumps = false;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = Impl::wndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"QQMusicLyricRuntimeLogDialog";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = app_icon::windowIcon();
    RegisterClassExW(&wc);

    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    UINT dpi = GetDpiForSystem();
    const float s = fluent::dipScale(dpi);
    RECT rc{0, 0, static_cast<LONG>(std::lround(kWindowW * s)),
            static_cast<LONG>(std::lround(kWindowH * s))};
    AdjustWindowRectExForDpi(&rc, kDialogStyle, FALSE, kDialogExStyle, dpi);
    const int width = rc.right - rc.left;
    const int height = rc.bottom - rc.top;
    const int x = work.left + ((work.right - work.left) - width) / 2;
    const int y = work.top + ((work.bottom - work.top) - height) / 2;
    impl_->hwnd = CreateWindowExW(kDialogExStyle, wc.lpszClassName, L"运行日志", kDialogStyle,
                                  x, y, width, height, nullptr, nullptr, inst, impl_.get());
    if (impl_->hwnd) {
        fluent::ensureDialogMinimumSize(impl_->hwnd, kDialogStyle, kDialogExStyle,
                                         kMinClientWidthDip, kMinClientHeightDip);
        app_icon::applyWindowIcon(impl_->hwnd);
    }
    return impl_->hwnd != nullptr;
}

void RuntimeLogDialog::setExportBusy(bool busy) {
    if (!impl_ || impl_->exportBusy == busy)
        return;
    impl_->exportBusy = busy;
    if (busy) {
        if (impl_->hoverId == kHitExportDiagnostics || impl_->hoverId == kHitIncludeCrashDumps)
            impl_->hoverId = 0;
        if (impl_->pressedId == kHitExportDiagnostics || impl_->pressedId == kHitIncludeCrashDumps)
            impl_->pressedId = 0;
    }
    if (impl_->hwnd)
        impl_->invalidateContent();
}

void RuntimeLogDialog::setCrashDumpSummary(size_t count, uint64_t totalBytes) {
    if (!impl_)
        return;
    if (impl_->crashDumpCount == count && impl_->crashDumpBytes == totalBytes)
        return;
    impl_->crashDumpCount = count;
    impl_->crashDumpBytes = totalBytes;
    if (count == 0) {
        impl_->includeCrashDumps = false;
        if (impl_->hoverId == kHitIncludeCrashDumps)
            impl_->hoverId = 0;
        if (impl_->pressedId == kHitIncludeCrashDumps)
            impl_->pressedId = 0;
    }
    if (impl_->hwnd)
        impl_->invalidateContent();
}

void RuntimeLogDialog::show() {
    if (!impl_ || !impl_->hwnd)
        return;
    ShowWindow(impl_->hwnd, SW_SHOW);
    SetForegroundWindow(impl_->hwnd);
    SetFocus(impl_->hwnd);
}

void RuntimeLogDialog::destroy() {
    if (impl_)
        impl_->destroy();
}

bool RuntimeLogDialog::isOpen() const {
    return impl_ && impl_->hwnd != nullptr && IsWindow(impl_->hwnd);
}

HWND RuntimeLogDialog::hwnd() const {
    return impl_ ? impl_->hwnd : nullptr;
}
