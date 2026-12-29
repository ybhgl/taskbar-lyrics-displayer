#include "ui/pet_bubble.h"

#include "graphics/composition_renderer.h"
#include "logging/runtime_logger.h"
#include "ui/anchored_popup.h"
#include "ui/fluent_theme.h"
#include "util/com_release.h"

#include <d2d1_1.h>
#include <dwrite.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace {

constexpr wchar_t kWndClassName[] = L"QQMusicLyricPetBubble";
constexpr UINT_PTR kHideTimer = 1;
constexpr UINT_PTR kCloseTimer = 2;
constexpr UINT kHoverLeaveHideMs = 1500;
constexpr UINT kEnterMs = 180;
constexpr UINT kExitMs = 160;

// 像素风气泡按格子绘制：一格约 2 DIP，取整到物理像素，轮廓、尾巴与投影都落在格线上。
constexpr float kPixelDip = 2.0f;
// 约 16 个汉字一行，20 字左右的评论排成两行。
constexpr float kMaxTextWidthDip = 220.0f;
constexpr int kPadXCells = 5;
constexpr int kPadYCells = 3;
constexpr int kMinBodyCells = 24;
constexpr int kTailCells = 3;   // 尾巴高度，三级台阶
constexpr int kShadowCells = 1; // 向右下错开一格的投影
constexpr int kTailMarginCells = 6;
constexpr float kTravelDip = 6.0f;
constexpr int kAnchorGapPx = 2;

// 配色取自宠物图集：深海军蓝描边与青色高光；底色半透明。
struct BubbleColors {
    D2D1_COLOR_F fill;
    D2D1_COLOR_F outline;
    D2D1_COLOR_F shadow;
    D2D1_COLOR_F text;
};

BubbleColors bubbleColors(bool dark) {
    if (dark)
        return {D2D1::ColorF(0x102040, 0.82f), D2D1::ColorF(0x7AF0FF, 1.0f),
                D2D1::ColorF(0x000000, 0.30f), D2D1::ColorF(0xEAF8FF, 1.0f)};
    return {D2D1::ColorF(0xFFFFFF, 0.84f), D2D1::ColorF(0x102040, 1.0f),
            D2D1::ColorF(0x102040, 0.22f), D2D1::ColorF(0x102040, 1.0f)};
}

enum class Cell : unsigned char { Empty, Shadow, Outline, Fill };

} // namespace

struct PetBubble::Impl {
    HWND hwnd = nullptr;
    CompositionRenderer renderer;
    IDWriteTextFormat* format = nullptr;
    IDWriteTextLayout* layout = nullptr;
    ID2D1SolidColorBrush* fill = nullptr;
    ID2D1SolidColorBrush* outline = nullptr;
    ID2D1SolidColorBrush* shadow = nullptr;
    ID2D1SolidColorBrush* textBrush = nullptr;
    uint64_t brushGeneration = 0;
    uint64_t fontRevision = 0;
    UINT dpi = 96;
    bool visible = false;
    bool closing = false;
    bool hovered = false;
    bool animate = true;
    bool tailDown = true; // 气泡在宠物上方，尾巴朝下
    int bodyCols = 0;
    int bodyRows = 0;
    int tailCol = 0; // 尾巴中心所在的格线
    float textW = 0.0f;
    float textH = 0.0f;
    UINT durationMs = 0;

    float scale() const { return static_cast<float>(dpi) / 96.0f; }
    int cellPx() const { return std::max(1, static_cast<int>(std::lround(kPixelDip * scale()))); }
    float cellDip() const { return static_cast<float>(cellPx()) / scale(); }
    int gridCols() const { return bodyCols + kShadowCells; }
    int gridRows() const { return bodyRows + kTailCells + kShadowCells; }
    int bodyTop() const { return tailDown ? 0 : kTailCells; }

    void releaseBrushes() {
        releaseCom(fill);
        releaseCom(outline);
        releaseCom(shadow);
        releaseCom(textBrush);
        brushGeneration = 0;
    }

    bool ensureFormat() {
        const uint64_t revision = fluent::uiFontRevision();
        if (format && fontRevision == revision)
            return true;
        releaseCom(format);
        IDWriteFactory* dwrite = renderer.dwrite();
        if (!dwrite || FAILED(fluent::createUiTextFormat(dwrite, fluent::font_sizes::caption,
                                                         DWRITE_FONT_WEIGHT_SEMI_BOLD, &format)))
            return false;
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        fluent::applyUiFontFallback(format);
        fontRevision = revision;
        return true;
    }

    bool ensureBrushes(ID2D1DeviceContext* dc) {
        if (fill && brushGeneration == renderer.deviceGeneration())
            return true;
        releaseBrushes();
        const BubbleColors colors = bubbleColors(false);
        if (FAILED(dc->CreateSolidColorBrush(colors.fill, &fill)) ||
            FAILED(dc->CreateSolidColorBrush(colors.outline, &outline)) ||
            FAILED(dc->CreateSolidColorBrush(colors.shadow, &shadow)) ||
            FAILED(dc->CreateSolidColorBrush(colors.text, &textBrush))) {
            releaseBrushes();
            return false;
        }
        brushGeneration = renderer.deviceGeneration();
        return true;
    }

    void discardDevice() {
        releaseBrushes();
        renderer.discard();
    }

    // 气泡主体为两级台阶圆角的矩形；尾巴为三级台阶，宽 6、4、2 格，以 tailCol 格线居中。
    bool outer(int x, int y) const {
        const int top = bodyTop();
        const int by = y - top;
        if (x >= 0 && x < bodyCols && by >= 0 && by < bodyRows) {
            const int dx = std::min(x, bodyCols - 1 - x);
            const int dy = std::min(by, bodyRows - 1 - by);
            return !((dx == 0 && dy < 2) || (dx == 1 && dy == 0));
        }
        const int step = tailDown ? by - bodyRows : top - 1 - y;
        if (step < 0 || step >= kTailCells)
            return false;
        return x >= tailCol - kTailCells + step && x < tailCol + kTailCells - step;
    }

    // 描边为外形内紧贴边界的一圈格子（四邻域判断，台阶处只有一格宽）；
    // 投影为外形向右下错开一格后露出的部分。
    std::vector<Cell> rasterize() const {
        const int cols = gridCols();
        const int rows = gridRows();
        std::vector<Cell> cells(static_cast<size_t>(cols) * rows, Cell::Empty);
        for (int y = 0; y < rows; ++y) {
            for (int x = 0; x < cols; ++x) {
                Cell& cell = cells[static_cast<size_t>(y) * cols + x];
                if (outer(x, y)) {
                    const bool edge = !outer(x - 1, y) || !outer(x + 1, y) || !outer(x, y - 1) ||
                                      !outer(x, y + 1);
                    cell = edge ? Cell::Outline : Cell::Fill;
                } else if (outer(x - kShadowCells, y - kShadowCells)) {
                    cell = Cell::Shadow;
                }
            }
        }
        return cells;
    }

    // 同一行相邻的同类格子合并成一个矩形，每格只绘制一次，半透明底色不会叠加变深。
    void drawCells(ID2D1DeviceContext* dc, const std::vector<Cell>& cells) const {
        const int cols = gridCols();
        const int rows = gridRows();
        const float u = cellDip();
        for (int y = 0; y < rows; ++y) {
            int x = 0;
            while (x < cols) {
                const Cell kind = cells[static_cast<size_t>(y) * cols + x];
                int end = x + 1;
                while (end < cols && cells[static_cast<size_t>(y) * cols + end] == kind)
                    ++end;
                ID2D1SolidColorBrush* brush = kind == Cell::Fill      ? fill
                                              : kind == Cell::Outline ? outline
                                              : kind == Cell::Shadow  ? shadow
                                                                      : nullptr;
                if (brush)
                    dc->FillRectangle(D2D1::RectF(x * u, y * u, end * u, (y + 1) * u), brush);
                x = end;
            }
        }
    }

    bool render() {
        if (!hwnd || !layout)
            return false;
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const int pxW = rc.right - rc.left;
        const int pxH = rc.bottom - rc.top;
        if (pxW <= 0 || pxH <= 0)
            return false;
        renderer.setDpi(dpi);
        if (!renderer.bind(hwnd, pxW, pxH))
            return false;
        ID2D1DeviceContext* dc = renderer.renderTarget();
        if (!dc || !ensureBrushes(dc)) {
            discardDevice();
            return false;
        }
        const BubbleColors colors = bubbleColors(fluent::isDarkMode(fluent::ThemeTarget::Window));
        fill->SetColor(colors.fill);
        outline->SetColor(colors.outline);
        shadow->SetColor(colors.shadow);
        textBrush->SetColor(colors.text);
        const std::vector<Cell> cells = rasterize();
        dc->BeginDraw();
        dc->SetTransform(D2D1::Matrix3x2F::Identity());
        dc->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
        const D2D1_ANTIALIAS_MODE antialias = dc->GetAntialiasMode();
        dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
        drawCells(dc, cells);
        dc->SetAntialiasMode(antialias);
        const float u = cellDip();
        const float s = scale();
        const float textLeft = std::round((bodyCols * u - textW) * 0.5f * s) / s;
        const float textTop = bodyTop() * u + std::round((bodyRows * u - textH) * 0.5f * s) / s;
        dc->DrawTextLayout(D2D1::Point2F(textLeft, textTop), layout, textBrush,
                           D2D1_DRAW_TEXT_OPTIONS_CLIP);
        if (FAILED(dc->EndDraw()) || !renderer.present()) {
            discardDevice();
            return false;
        }
        return true;
    }

    bool layoutText(const std::wstring& text) {
        releaseCom(layout);
        if (text.empty() || !ensureFormat())
            return false;
        IDWriteFactory* dwrite = renderer.dwrite();
        if (!dwrite || FAILED(dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()),
                                                       format, kMaxTextWidthDip, 200.0f, &layout)))
            return false;
        DWRITE_TEXT_METRICS metrics{};
        if (FAILED(layout->GetMetrics(&metrics))) {
            releaseCom(layout);
            return false;
        }
        textW = std::ceil(metrics.widthIncludingTrailingWhitespace);
        textH = std::ceil(metrics.height);
        layout->SetMaxWidth(textW + 1.0f);
        layout->SetMaxHeight(textH + 1.0f);
        const float u = cellDip();
        bodyCols = std::max(kMinBodyCells, static_cast<int>(std::ceil(textW / u)) + 2 * kPadXCells);
        bodyRows = static_cast<int>(std::ceil(textH / u)) + 2 * kPadYCells;
        return true;
    }

    void place(const RECT& anchor) {
        const int unit = cellPx();
        const int winW = gridCols() * unit;
        const int winH = gridRows() * unit;
        const int bodyW = bodyCols * unit;
        HMONITOR monitor = MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        GetMonitorInfoW(monitor, &info);
        const RECT work = info.rcWork;
        const int centerX = (anchor.left + anchor.right) / 2;
        const int x = std::clamp(centerX - bodyW / 2, static_cast<int>(work.left),
                                 std::max(static_cast<int>(work.left),
                                          static_cast<int>(work.right) - winW));
        int y = anchor.top - kAnchorGapPx - winH;
        tailDown = y >= work.top;
        if (!tailDown)
            y = anchor.bottom + kAnchorGapPx;
        // 气泡被工作区边缘推开时，尾巴仍尽量指向宠物，但不越过台阶圆角。
        const int col = static_cast<int>(std::lround(static_cast<float>(centerX - x) / unit));
        tailCol = std::clamp(col, kTailMarginCells,
                             std::max(kTailMarginCells, bodyCols - kTailMarginCells));
        SetWindowPos(hwnd, HWND_TOPMOST, x, y, winW, winH, SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    }

    void armHideTimer(UINT delayMs) {
        if (hwnd && !hovered)
            SetTimer(hwnd, kHideTimer, delayMs, nullptr);
    }

    void show(const std::wstring& text, const RECT& anchor, UINT newDpi, bool animated,
              UINT duration) {
        if (!hwnd)
            return;
        dpi = newDpi != 0 ? newDpi : 96;
        animate = animated;
        durationMs = duration;
        renderer.setDpi(dpi);
        if (!layoutText(text))
            return;
        const bool entering = !visible || closing;
        KillTimer(hwnd, kCloseTimer);
        closing = false;
        place(anchor);
        if (!render()) {
            hideImmediate();
            return;
        }
        if (entering) {
            renderer.resetRoot();
            const float travel = (tailDown ? kTravelDip : -kTravelDip) * scale();
            if (animate && !renderer.animateRoot(0.0f, 0.0f, travel, 0.0f, 0.0f, 1.0f,
                                                 static_cast<float>(kEnterMs) / 1000.0f))
                renderer.resetRoot();
            renderer.commit();
            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            visible = true;
        }
        KillTimer(hwnd, kHideTimer);
        armHideTimer(durationMs);
    }

    void hideAnimated() {
        if (!visible || closing || !hwnd)
            return;
        KillTimer(hwnd, kHideTimer);
        const float travel = (tailDown ? kTravelDip : -kTravelDip) * 0.5f * scale();
        if (!animate ||
            !renderer.animateRoot(0.0f, 0.0f, 0.0f, travel, 1.0f, 0.0f,
                                  static_cast<float>(kExitMs) / 1000.0f) ||
            !renderer.commit() || !SetTimer(hwnd, kCloseTimer, kExitMs, nullptr)) {
            hideImmediate();
            return;
        }
        closing = true;
    }

    void hideImmediate() {
        if (!hwnd)
            return;
        KillTimer(hwnd, kHideTimer);
        KillTimer(hwnd, kCloseTimer);
        closing = false;
        hovered = false;
        if (!visible)
            return;
        visible = false;
        ShowWindow(hwnd, SW_HIDE);
        renderer.resetRoot();
        renderer.releaseWindowResources();
        renderer.commit();
    }

    LRESULT handle(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        if (LRESULT result = 0; anchored_popup::handleFrameMessage(msg, wp, result))
            return result;
        switch (msg) {
        case WM_CREATE:
            return 0;
        case WM_MOUSEMOVE:
            if (!hovered) {
                hovered = true;
                KillTimer(hwnd, kHideTimer);
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
            }
            return 0;
        case WM_MOUSELEAVE:
            hovered = false;
            if (visible && !closing)
                armHideTimer(kHoverLeaveHideMs);
            return 0;
        case WM_LBUTTONUP:
            hideAnimated();
            return 0;
        case WM_TIMER:
            if (wp == kHideTimer) {
                KillTimer(hwnd, kHideTimer);
                if (!hovered)
                    hideAnimated();
            } else if (wp == kCloseTimer) {
                hideImmediate();
            }
            return 0;
        case WM_DPICHANGED:
            // 尺寸由 show() 按宠物所在显示器的 DPI 计算，这里只同步绘制 DPI。
            dpi = HIWORD(wp) != 0 ? HIWORD(wp) : dpi;
            if (visible && !closing)
                render();
            return 0;
        case WM_SETTINGCHANGE:
        case WM_THEMECHANGED:
            if (visible && !closing)
                render();
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            if (visible && !closing)
                render();
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_CLOSE:
            hideImmediate();
            return 0;
        case WM_DESTROY:
            KillTimer(h, kHideTimer);
            KillTimer(h, kCloseTimer);
            releaseCom(layout);
            releaseCom(format);
            releaseBrushes();
            renderer.releaseAll();
            return 0;
        case WM_NCDESTROY:
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            hwnd = nullptr;
            break;
        }
        return DefWindowProcW(h, msg, wp, lp);
    }
};

PetBubble::PetBubble() : impl_(std::make_unique<Impl>()) {}

PetBubble::~PetBubble() {
    destroy();
}

bool PetBubble::create(HINSTANCE inst) {
    if (impl_->hwnd)
        return true;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = anchored_popup::windowProc<Impl>;
    wc.hInstance = inst;
    wc.lpszClassName = kWndClassName;
    wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
    RegisterClassExW(&wc);
    // 不带 WS_THICKFRAME：不要系统阴影和圆角，透明区域显示桌面，只有像素气泡可见。
    const DWORD exStyle =
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP;
    impl_->hwnd = CreateWindowExW(exStyle, kWndClassName, kWndClassName, WS_POPUP, 0, 0, 1, 1,
                                  nullptr, nullptr, inst, impl_.get());
    if (!impl_->hwnd)
        return false;
    const UINT dpi = GetDpiForWindow(impl_->hwnd);
    impl_->dpi = dpi != 0 ? dpi : GetDpiForSystem();
    if (!impl_->renderer.initialize()) {
        runtime_log::writef(L"[pet-bubble] renderer initialization failed");
        destroy();
        return false;
    }
    return true;
}

void PetBubble::destroy() {
    if (!impl_)
        return;
    impl_->hideImmediate();
    if (impl_->hwnd) {
        DestroyWindow(impl_->hwnd);
        impl_->hwnd = nullptr;
    }
    releaseCom(impl_->layout);
    releaseCom(impl_->format);
    impl_->releaseBrushes();
    impl_->renderer.releaseAll();
}

void PetBubble::show(const std::wstring& text, const RECT& anchor, UINT dpi, bool animate,
                     UINT durationMs) {
    if (impl_)
        impl_->show(text, anchor, dpi, animate, durationMs);
}

void PetBubble::hide(bool animate) {
    if (!impl_)
        return;
    if (animate)
        impl_->hideAnimated();
    else
        impl_->hideImmediate();
}

bool PetBubble::isVisible() const {
    return impl_ && impl_->visible && !impl_->closing;
}

void PetBubble::resetRenderDevice() {
    if (!impl_)
        return;
    impl_->discardDevice();
    if (impl_->visible && !impl_->closing && !impl_->render())
        impl_->hideImmediate();
}
