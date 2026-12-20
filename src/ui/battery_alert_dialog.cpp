#include "battery_alert_dialog.h"
#include "ui/font_sizes.h"

#include "ui/app_icon.h"
#include "ui/fluent_chrome.h"
#include "ui/fluent_controls.h"
#include "ui/fluent_dialog_surface.h"
#include "ui/fluent_theme.h"
#include "ui/settings_icons.h"

#include <dwrite.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace {

constexpr int kIdClose = 510;
constexpr DWORD kDialogStyle = WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN;
constexpr DWORD kDialogExStyle = WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE;
constexpr float kClientW = 600.0f;
constexpr float kRowH = 72.0f;
constexpr float kRowGap = 8.0f;
constexpr float kDescH = 44.0f;
constexpr float kHintH = 38.0f;
constexpr size_t kMaxVisibleRows = 5;
// 启用 Mica 标题栏后内容区顶部会下移，高度预留按标题栏高度估算，避免首次布局挤压按钮。
constexpr float kTitleBarAllowance = 32.0f;

constexpr const wchar_t* kDescriptionText =
    L"选择需要提醒的设备并设置阈值（1%–100%）。当前未连接的设备不会列出；断开后保留设置，重新连接后沿用。";
constexpr const wchar_t* kHintText =
    L"电量低于阈值时在屏幕上弹出提醒；充电中的设备不提醒，每个设备每次运行只提醒一次。修改阈值或检测到充电后会重置该设备的提醒记录。";
constexpr const wchar_t* kEmptyText = L"当前未检测到电池设备";

} // namespace

struct BatteryAlertDialog::Impl {
    HWND hwnd = nullptr;
    bool backdrop = false;

    fluent::FluentDialogSurface surface;
    fluent::CaptionBar caption;
    fluent::FluentButton closeButton;

    std::vector<BatteryAlertDialogDevice> devices;
    ChangeCallback onChange;
    int dragging = -1; // 正在拖动阈值的设备下标
    float scrollOffset = 0.0f;

    struct Layout {
        float contentLeft = 0.0f;
        float contentRight = 0.0f;
        float descTop = 0.0f;
        float listTop = 0.0f;
        float listBottom = 0.0f;
        float hintTop = 0.0f;
    };

    float visibleRows() const {
        return static_cast<float>(std::clamp<size_t>(devices.size(), 1, kMaxVisibleRows));
    }

    float listHeightDip() const {
        const float rows = visibleRows();
        return rows * kRowH + (rows - 1.0f) * kRowGap;
    }

    float totalListHeightDip() const {
        if (devices.empty())
            return 0.0f;
        const float rows = static_cast<float>(devices.size());
        return rows * kRowH + (rows - 1.0f) * kRowGap;
    }

    float maxScroll() const { return std::max(0.0f, totalListHeightDip() - listHeightDip()); }

    float clientHeightDip() const {
        return fluent::metrics::pagePadding + kTitleBarAllowance + kDescH +
               fluent::metrics::sectionGap + listHeightDip() + fluent::metrics::sectionGap + kHintH +
               fluent::metrics::controlGap + fluent::metrics::controlHeight +
               fluent::metrics::pagePadding;
    }

    Layout computeLayout() const {
        const float s = hwnd ? fluent::dipScale(GetDpiForWindow(hwnd)) : 1.0f;
        RECT rc{};
        if (hwnd)
            GetClientRect(hwnd, &rc);
        const float clientW = static_cast<float>(rc.right - rc.left) / s;
        const float clientH = static_cast<float>(rc.bottom - rc.top) / s;
        const auto content = fluent::centeredDialogLayout(std::max(clientW, 1.0f));
        Layout layout;
        layout.contentLeft = content.offsetX + fluent::metrics::pagePadding;
        layout.contentRight =
            std::max(layout.contentLeft + 1.0f, content.offsetX + content.width - fluent::metrics::pagePadding);
        layout.descTop = caption.contentTop(fluent::metrics::pagePadding);
        layout.listTop = layout.descTop + kDescH + fluent::metrics::sectionGap;
        layout.listBottom = layout.listTop + listHeightDip();
        layout.hintTop = clientH - fluent::metrics::pagePadding - fluent::metrics::controlHeight -
                         fluent::metrics::controlGap - kHintH;
        return layout;
    }

    float rowTopFor(size_t index, const Layout& layout) const {
        return layout.listTop + static_cast<float>(index) * (kRowH + kRowGap) - scrollOffset;
    }

    bool clientPosToDip(LPARAM lp, float& x, float& y) const {
        if (!hwnd)
            return false;
        const UINT dpi = GetDpiForWindow(hwnd);
        const float s = fluent::dipScale(dpi ? dpi : 96);
        x = static_cast<float>(GET_X_LPARAM(lp)) / s;
        y = static_cast<float>(GET_Y_LPARAM(lp)) / s;
        return true;
    }

    bool deviceIndexAt(float dipX, float dipY, const Layout& layout, size_t& index) const {
        if (dipX < layout.contentLeft || dipX > layout.contentRight)
            return false;
        if (dipY < layout.listTop || dipY > layout.listBottom)
            return false;
        const float relative = dipY - layout.listTop + scrollOffset;
        if (relative < 0.0f)
            return false;
        const float step = kRowH + kRowGap;
        const size_t candidate = static_cast<size_t>(relative / step);
        if (candidate >= devices.size())
            return false;
        if (relative - static_cast<float>(candidate) * step > kRowH)
            return false;
        index = candidate;
        return true;
    }

    void updateThresholdFromX(size_t index, float dipX) {
        if (index >= devices.size())
            return;
        const auto layout = computeLayout();
        const float trackLeft = layout.contentLeft + 72.0f;
        const float trackRight = layout.contentRight - 76.0f;
        const float ratio = std::clamp((dipX - trackLeft) / std::max(1.0f, trackRight - trackLeft),
                                       0.0f, 1.0f);
        const int next = std::clamp(static_cast<int>(std::lround(ratio * 99.0f)) + 1, 1, 100);
        if (next == devices[index].thresholdPercent)
            return;
        devices[index].thresholdPercent = next;
        surface.invalidate();
    }

    void toggleAt(size_t index) {
        if (index >= devices.size())
            return;
        devices[index].enabled = !devices[index].enabled;
        surface.invalidate();
        if (onChange)
            onChange(devices[index].deviceId, devices[index].enabled,
                     devices[index].thresholdPercent);
    }

    void finishDrag() {
        if (dragging < 0)
            return;
        const size_t index = static_cast<size_t>(dragging);
        dragging = -1;
        if (GetCapture() == hwnd)
            ReleaseCapture();
        if (index < devices.size() && onChange)
            onChange(devices[index].deviceId, devices[index].enabled,
                     devices[index].thresholdPercent);
    }

    void refreshTheme() {
        closeButton.refreshTheme();
    }

    void layout() {
        if (!hwnd)
            return;
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const UINT dpi = GetDpiForWindow(hwnd);
        const float s = fluent::dipScale(dpi ? dpi : 96);
        const auto px = [s](float dip) { return static_cast<int>(std::lround(dip * s)); };
        const auto layout = computeLayout();
        const float clientH = static_cast<float>(rc.bottom - rc.top) / s;
        const int buttonW = px(96.0f);
        const int buttonH = px(fluent::metrics::controlHeight);
        const int buttonX = px(layout.contentRight - 96.0f);
        const int buttonY = px(clientH - fluent::metrics::pagePadding -
                               fluent::metrics::controlHeight);
        closeButton.move(buttonX, buttonY, buttonW, buttonH);
    }

    void resizeForDevices() {
        if (!hwnd)
            return;
        UINT dpi = GetDpiForWindow(hwnd);
        if (dpi == 0)
            dpi = GetDpiForSystem();
        const float s = fluent::dipScale(dpi);
        const float heightDip = clientHeightDip();
        RECT rc{0, 0, static_cast<LONG>(std::lround(kClientW * s)),
                static_cast<LONG>(std::lround(heightDip * s))};
        AdjustWindowRectExForDpi(&rc, kDialogStyle, FALSE, kDialogExStyle, dpi);
        RECT current{};
        if (!GetWindowRect(hwnd, &current))
            return;
        SetWindowPos(hwnd, nullptr, current.left, current.top, rc.right - rc.left,
                     rc.bottom - rc.top, SWP_NOZORDER | SWP_NOACTIVATE);
        layout();
    }

    void drawContents(fluent::FluentDialogSurface::Painter& painter) const {
        const auto& colors = painter.colors();
        const auto layout = computeLayout();
        ID2D1RenderTarget* rt = painter.target();
        if (!rt)
            return;

        auto* descFormat = painter.textFormat(fluent::font_sizes::label, 400, false, false);
        painter.drawText(kDescriptionText, descFormat,
                         D2D1::RectF(layout.contentLeft, layout.descTop, layout.contentRight,
                                     layout.descTop + kDescH),
                         colors.textSecondary);

        if (devices.empty()) {
            auto* emptyFormat = painter.textFormat(fluent::font_sizes::body, 400, true, false);
            painter.drawText(kEmptyText, emptyFormat,
                             D2D1::RectF(layout.contentLeft, layout.listTop + 12.0f,
                                         layout.contentRight, layout.listTop + 44.0f),
                             colors.textSecondary);
        } else {
            rt->PushAxisAlignedClip(
                D2D1::RectF(layout.contentLeft, layout.listTop, layout.contentRight,
                            layout.listBottom),
                D2D1_ANTIALIAS_MODE_ALIASED);
            auto* titleFormat = painter.textFormat(fluent::font_sizes::body, 400, false, true);
            auto* statusFormat = painter.textFormat(fluent::font_sizes::caption, 400, false, true);
            auto* valueFormat = painter.textFormat(fluent::font_sizes::label, 400, false, true);
            for (size_t i = 0; i < devices.size(); ++i) {
                const float rowTop = rowTopFor(i, layout);
                if (rowTop + kRowH < layout.listTop || rowTop > layout.listBottom)
                    continue;
                const auto& device = devices[i];
                const D2D1_RECT_F row =
                    D2D1::RectF(layout.contentLeft, rowTop, layout.contentRight, rowTop + kRowH);
                painter.fillRoundRect(colors.cardFill, row, 8.0f);
                painter.strokeRoundRect(
                    colors.cardStroke,
                    D2D1::RectF(row.left + 0.5f, row.top + 0.5f, row.right - 0.5f,
                                row.bottom - 0.5f),
                    1.0f, 8.0f);

                // 启用开关
                const float toggleLeft = row.left + 16.0f;
                const float toggleTop = rowTop + (kRowH - 20.0f) * 0.5f;
                const D2D1_RECT_F toggle =
                    D2D1::RectF(toggleLeft, toggleTop, toggleLeft + 40.0f, toggleTop + 20.0f);
                if (device.enabled) {
                    painter.fillRoundRect(colors.accent, toggle, 10.0f);
                } else {
                    painter.fillRoundRect(colors.controlFill, toggle, 10.0f);
                    painter.strokeRoundRect(
                        colors.controlStroke,
                        D2D1::RectF(toggle.left + 0.5f, toggle.top + 0.5f, toggle.right - 0.5f,
                                    toggle.bottom - 0.5f),
                        1.0f, 10.0f);
                }
                const float knobX = device.enabled ? toggle.left + 30.0f : toggle.left + 10.0f;
                painter.fillRoundRect(device.enabled ? colors.textOnAccent : colors.textSecondary,
                                      D2D1::RectF(knobX - 6.0f, toggleTop + 4.0f, knobX + 6.0f,
                                                  toggleTop + 16.0f),
                                      6.0f);

                // 设备标题与当前状态
                const float textLeft = row.left + 72.0f;
                const float statusWidth = device.status.empty() ? 0.0f : 112.0f;
                const float titleRight = std::max(textLeft + 1.0f, row.right - 16.0f - statusWidth -
                                                                     (device.status.empty() ? 0.0f : 8.0f));
                painter.drawTrimmedText(
                    device.title, titleFormat,
                    D2D1::RectF(textLeft, rowTop + 11.0f, titleRight, rowTop + 35.0f), colors.text);
                if (!device.status.empty()) {
                    if (auto* statusLayout =
                            painter.textLayout(device.status, statusFormat, statusWidth, 22.0f)) {
                        statusLayout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                        painter.drawTextLayout(statusLayout,
                                               D2D1::Point2F(row.right - 16.0f - statusWidth,
                                                             rowTop + 12.0f),
                                               colors.textSecondary);
                    }
                }

                // 阈值滑块
                const float trackY = rowTop + 54.0f;
                const float trackLeft = textLeft;
                const float trackRight = row.right - 76.0f;
                painter.fillRoundRect(colors.controlFill,
                                      D2D1::RectF(trackLeft, trackY - 2.0f, trackRight,
                                                  trackY + 2.0f),
                                      2.0f);
                const float ratio = std::clamp(
                    static_cast<float>(device.thresholdPercent - 1) / 99.0f, 0.0f, 1.0f);
                const float knobCenterX = trackLeft + (trackRight - trackLeft) * ratio;
                if (knobCenterX > trackLeft + 0.5f) {
                    painter.fillRoundRect(colors.accent,
                                          D2D1::RectF(trackLeft, trackY - 2.0f, knobCenterX,
                                                      trackY + 2.0f),
                                          2.0f);
                }
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobCenterX, trackY), 7.0f, 7.0f),
                                painter.brush(colors.accent));
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobCenterX, trackY), 4.5f, 4.5f),
                                painter.brush(colors.cardFillSolid));

                wchar_t percentText[16]{};
                swprintf_s(percentText, L"%d%%", device.thresholdPercent);
                painter.drawText(percentText, valueFormat,
                                 D2D1::RectF(row.right - 66.0f, rowTop + 43.0f, row.right - 16.0f,
                                             rowTop + 65.0f),
                                 colors.text);
            }
            rt->PopAxisAlignedClip();
        }

        auto* hintFormat = painter.textFormat(fluent::font_sizes::caption, 400, false, false);
        painter.drawText(kHintText, hintFormat,
                         D2D1::RectF(layout.contentLeft, layout.hintTop, layout.contentRight,
                                     layout.hintTop + kHintH),
                         colors.textSecondary);
    }

    static LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        Impl* self = nullptr;
        if (msg == WM_NCCREATE) {
            self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            self->hwnd = h;
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<Impl*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        }
        if (msg == WM_NCDESTROY) {
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            return DefWindowProcW(h, msg, wp, lp);
        }
        if (self && self->hwnd)
            return self->handle(msg, wp, lp);
        return DefWindowProcW(h, msg, wp, lp);
    }

    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp) {
        if (LRESULT result = 0; caption.handle(msg, wp, lp, result))
            return result;
        switch (msg) {
        case WM_CREATE:
            backdrop = fluent::styleDialogWindow(hwnd);
            surface.initialize(hwnd, backdrop);
            caption.attach(hwnd, surface, kDialogStyle, kDialogExStyle, {});
            caption.setTitle(settings_icon::Kind::Battery, L"低电量提醒");
            closeButton.create(hwnd, kIdClose, L"关闭", true);
            layout();
            caption.update(backdrop);
            layout();
            return 0;
        case WM_SIZE:
            layout();
            RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
            return 0;
        case WM_GETMINMAXINFO:
            fluent::setDialogMinimumTrackSize(hwnd, reinterpret_cast<MINMAXINFO*>(lp), kDialogStyle,
                                              kDialogExStyle, kClientW, clientHeightDip());
            return 0;
        case WM_DPICHANGED:
            fluent::applyDialogDpiChange(hwnd, wp, reinterpret_cast<RECT*>(lp), kDialogStyle,
                                         kDialogExStyle, kClientW, clientHeightDip());
            layout();
            return 0;
        case WM_SETTINGCHANGE:
        case WM_THEMECHANGED:
            backdrop = fluent::restyleDialogWindow(hwnd, backdrop);
            surface.setBackdrop(backdrop);
            caption.update(backdrop);
            layout();
            refreshTheme();
            RedrawWindow(hwnd, nullptr, nullptr,
                         RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            surface.paint(hdc, backdrop,
                          [this](fluent::FluentDialogSurface::Painter& painter, float, float) {
                              caption.paint(painter);
                              drawContents(painter);
                          });
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            surface.eraseBackground(reinterpret_cast<HDC>(wp), backdrop);
            return 1;
        case WM_LBUTTONDOWN: {
            float dipX = 0.0f;
            float dipY = 0.0f;
            if (!clientPosToDip(lp, dipX, dipY))
                return 0;
            const auto layout = computeLayout();
            size_t index = 0;
            if (!deviceIndexAt(dipX, dipY, layout, index))
                return 0;
            const float rowTop = rowTopFor(index, layout);
            const float toggleLeft = layout.contentLeft + 12.0f;
            const float toggleRight = layout.contentLeft + 62.0f;
            const float toggleTop = rowTop + (kRowH - 20.0f) * 0.5f - 6.0f;
            if (dipX >= toggleLeft && dipX <= toggleRight && dipY >= toggleTop &&
                dipY <= toggleTop + 32.0f) {
                toggleAt(index);
                return 0;
            }
            if (dipX >= layout.contentLeft + 64.0f && dipX <= layout.contentRight - 60.0f &&
                dipY >= rowTop + 36.0f && dipY <= rowTop + 70.0f) {
                dragging = static_cast<int>(index);
                SetCapture(hwnd);
                updateThresholdFromX(index, dipX);
                return 0;
            }
            return 0;
        }
        case WM_MOUSEMOVE:
            if (dragging >= 0) {
                float dipX = 0.0f;
                float dipY = 0.0f;
                if (clientPosToDip(lp, dipX, dipY))
                    updateThresholdFromX(static_cast<size_t>(dragging), dipX);
            }
            return 0;
        case WM_LBUTTONUP:
            finishDrag();
            return 0;
        case WM_CAPTURECHANGED:
            if (dragging >= 0)
                finishDrag();
            return 0;
        case WM_MOUSEWHEEL:
            if (maxScroll() > 0.0f) {
                const int delta = GET_WHEEL_DELTA_WPARAM(wp);
                const float step = (kRowH + kRowGap) * 0.5f;
                scrollOffset =
                    std::clamp(scrollOffset - static_cast<float>(delta) / WHEEL_DELTA * step, 0.0f,
                               maxScroll());
                surface.invalidate();
            }
            return 0;
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) {
                destroy();
                return 0;
            }
            break;
        case WM_COMMAND:
            if ((LOWORD(wp) == kIdClose && HIWORD(wp) == BN_CLICKED) ||
                LOWORD(wp) == IDCANCEL)
                destroy();
            return 0;
        case WM_CLOSE:
            destroy();
            return 0;
        case WM_DESTROY:
            dragging = -1;
            surface.discard();
            hwnd = nullptr;
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    void destroy() {
        if (hwnd)
            DestroyWindow(hwnd);
    }
};

BatteryAlertDialog::BatteryAlertDialog() : impl_(std::make_unique<Impl>()) {}

BatteryAlertDialog::~BatteryAlertDialog() {
    destroy();
}

bool BatteryAlertDialog::create(HINSTANCE inst, HWND parent,
                                std::vector<BatteryAlertDialogDevice> devices) {
    impl_->devices = std::move(devices);
    impl_->scrollOffset = 0.0f;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = Impl::wndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"QQMusicLyricBatteryAlertDialog";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = app_icon::windowIcon();
    RegisterClassExW(&wc);

    UINT dpi = parent ? GetDpiForWindow(parent) : GetDpiForSystem();
    if (dpi == 0)
        dpi = GetDpiForSystem();
    const float s = fluent::dipScale(dpi);
    RECT rc{0, 0, static_cast<LONG>(std::lround(kClientW * s)),
            static_cast<LONG>(std::lround(impl_->clientHeightDip() * s))};
    AdjustWindowRectExForDpi(&rc, kDialogStyle, FALSE, kDialogExStyle, dpi);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;

    RECT ownerRect{};
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const bool hasOwnerRect = parent && GetWindowRect(parent, &ownerRect);
    const RECT& base = hasOwnerRect ? ownerRect : work;
    const int x = base.left + ((base.right - base.left) - w) / 2;
    const int y = base.top + ((base.bottom - base.top) - h) / 2;
    impl_->hwnd = CreateWindowExW(kDialogExStyle, wc.lpszClassName, L"低电量提醒",
                                  kDialogStyle | WS_VISIBLE, x, y, w, h, parent, nullptr, inst,
                                  impl_.get());
    if (!impl_->hwnd)
        return false;
    fluent::ensureDialogMinimumSize(impl_->hwnd, kDialogStyle, kDialogExStyle, kClientW,
                                    impl_->clientHeightDip());
    app_icon::applyWindowIcon(impl_->hwnd);
    return true;
}

void BatteryAlertDialog::show() {
    if (!impl_->hwnd)
        return;
    ShowWindow(impl_->hwnd, SW_SHOW);
    SetForegroundWindow(impl_->hwnd);
}

void BatteryAlertDialog::destroy() {
    impl_->destroy();
}

bool BatteryAlertDialog::isOpen() const {
    return impl_->hwnd != nullptr && IsWindow(impl_->hwnd);
}

HWND BatteryAlertDialog::hwnd() const {
    return impl_->hwnd;
}

void BatteryAlertDialog::setDevices(std::vector<BatteryAlertDialogDevice> devices) {
    // 正在拖动的行保留本地未提交的值，避免刷新电量时打断拖动。
    if (impl_->dragging >= 0) {
        const size_t index = static_cast<size_t>(impl_->dragging);
        if (index < impl_->devices.size() && index < devices.size() &&
            devices[index].deviceId == impl_->devices[index].deviceId) {
            devices[index].enabled = impl_->devices[index].enabled;
            devices[index].thresholdPercent = impl_->devices[index].thresholdPercent;
        }
    }
    const size_t before = impl_->devices.size();
    impl_->devices = std::move(devices);
    impl_->scrollOffset = std::clamp(impl_->scrollOffset, 0.0f, impl_->maxScroll());
    if (!impl_->hwnd)
        return;
    if (impl_->devices.size() != before)
        impl_->resizeForDevices();
    else
        impl_->layout();
    impl_->surface.invalidate();
}

void BatteryAlertDialog::setChangeCallback(ChangeCallback cb) {
    impl_->onChange = std::move(cb);
}
