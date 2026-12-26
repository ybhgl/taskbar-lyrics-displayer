#include "ui/battery_poll_dialog.h"

#include "ui/app_icon.h"
#include "ui/fluent_chrome.h"
#include "ui/fluent_controls.h"
#include "ui/fluent_dialog_surface.h"
#include "ui/fluent_theme.h"
#include "ui/font_sizes.h"
#include "ui/settings_icons.h"
#include "model/display_types.h"

#include <commctrl.h>
#include <dwrite.h>
#include <windowsx.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <string>
#include <utility>

namespace {

constexpr int kIdSave = 512;
constexpr int kIdClose = 511;
constexpr int kIdEditBase = 520;
constexpr UINT_PTR kEditSubclassId = 1;
constexpr DWORD kDialogStyle = WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN;
constexpr DWORD kDialogExStyle = WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE;
constexpr float kClientW = 640.0f;
constexpr float kRowH = 86.0f;
constexpr float kRowGap = 8.0f;
constexpr float kDescH = 44.0f;
constexpr float kHintH = 38.0f;
constexpr float kTitleBarAllowance = 32.0f;
constexpr size_t kMaxVisibleRows = 5;
constexpr float kRowPad = 16.0f;
constexpr float kEditW = 78.0f;
constexpr float kUnitW = 20.0f;
constexpr float kEditGap = 4.0f;
constexpr float kTrackGap = 16.0f;
constexpr float kEditTop = 43.0f;
constexpr float kEditH = 30.0f;

constexpr const wchar_t* kDescriptionText =
    L"按设备设置外设电量轮询间隔（0 秒–20 分钟）。0 秒表示不轮询，仅在检测到设备输入活动时查询；其余按设定间隔查询。";
constexpr const wchar_t* kHintText =
    L"输入框单位为秒（0 表示不轮询）。调整仅暂存于本窗口，点击“保存”才写入配置；关闭窗口或按 Esc 不保存。";
constexpr const wchar_t* kEmptyText = L"当前未检测到可设置的外设电池";

} // namespace

struct BatteryPollDialog::Impl {
    HWND hwnd = nullptr;
    bool backdrop = false;

    fluent::FluentDialogSurface surface;
    fluent::CaptionBar caption;
    fluent::FluentButton saveButton;
    fluent::FluentButton closeButton;

    std::vector<BatteryPollDialogDevice> devices;
    std::vector<std::unique_ptr<fluent::FluentEdit>> edits;
    std::vector<std::wstring> editIds;
    SaveCallback onSave;
    int dragging = -1;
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
               fluent::metrics::sectionGap + listHeightDip() + fluent::metrics::sectionGap +
               kHintH + fluent::metrics::controlGap + fluent::metrics::controlHeight +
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
        layout.contentRight = std::max(layout.contentLeft + 1.0f,
                                       content.offsetX + content.width -
                                           fluent::metrics::pagePadding);
        layout.descTop = caption.contentTop(fluent::metrics::pagePadding);
        layout.listTop = layout.descTop + kDescH + fluent::metrics::sectionGap;
        layout.listBottom = layout.listTop + listHeightDip();
        layout.hintTop = clientH - fluent::metrics::pagePadding -
                         fluent::metrics::controlHeight - fluent::metrics::controlGap -
                         kHintH;
        return layout;
    }

    float rowTopFor(size_t index, const Layout& layout) const {
        return layout.listTop + static_cast<float>(index) * (kRowH + kRowGap) - scrollOffset;
    }

    D2D1_RECT_F editRectFor(size_t index, const Layout& layout) const {
        const float rowTop = rowTopFor(index, layout);
        const float left = layout.contentRight - kRowPad - kUnitW - kEditGap - kEditW;
        return D2D1::RectF(left, rowTop + kEditTop, left + kEditW, rowTop + kEditTop + kEditH);
    }

    float trackLeft(const Layout& layout) const { return layout.contentLeft + kRowPad; }

    float trackRight(const Layout& layout) const {
        return editRectFor(0, layout).left - kTrackGap;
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

    static int clampSeconds(int seconds) { return clampBatteryPollSeconds(seconds); }

    int valueFromX(float dipX, const Layout& layout) const {
        const float left = trackLeft(layout);
        const float right = trackRight(layout);
        const float ratio =
            std::clamp((dipX - left) / std::max(1.0f, right - left), 0.0f, 1.0f);
        return std::clamp(
            static_cast<int>(std::lround(ratio * (kMaxBatteryPollSeconds -
                                                  kMinBatteryPollSeconds))) +
                kMinBatteryPollSeconds,
            kMinBatteryPollSeconds, kMaxBatteryPollSeconds);
    }

    void setEditText(size_t index, int seconds) {
        if (index >= edits.size() || !edits[index] || !edits[index]->hwnd())
            return;
        edits[index]->setText(std::to_wstring(seconds));
    }

    size_t focusedEditIndex() const {
        const HWND focus = GetFocus();
        if (!focus)
            return SIZE_MAX;
        for (size_t i = 0; i < edits.size(); ++i) {
            if (!edits[i] || !edits[i]->hwnd())
                continue;
            if (focus == edits[i]->hwnd() || IsChild(edits[i]->hwnd(), focus))
                return i;
        }
        return SIZE_MAX;
    }

    void rebuildEdits() {
        edits.clear();
        editIds.clear();
        if (!hwnd)
            return;
        for (size_t i = 0; i < devices.size(); ++i) {
            auto edit = std::make_unique<fluent::FluentEdit>();
            const int id = kIdEditBase + static_cast<int>(i);
            if (edit->create(hwnd, id, nullptr, false, fluent::font_sizes::body)) {
                edit->setContentPadding(6.0f, 2.0f);
                if (HWND inner = edit->editHwnd()) {
                    const LONG_PTR style = GetWindowLongPtrW(inner, GWL_STYLE);
                    SetWindowLongPtrW(inner, GWL_STYLE, style | ES_NUMBER | ES_CENTER);
                    SendMessageW(inner, EM_SETLIMITTEXT, 4, 0);
                    SetWindowSubclass(inner, &Impl::editProc, kEditSubclassId,
                                      reinterpret_cast<DWORD_PTR>(this));
                }
                edit->setText(std::to_wstring(devices[i].pollSeconds));
            }
            edits.push_back(std::move(edit));
            editIds.push_back(devices[i].deviceId);
        }
    }

    void commitEdit(size_t index) {
        if (index >= devices.size() || index >= edits.size() || !edits[index] ||
            !edits[index]->hwnd())
            return;
        const std::wstring text = edits[index]->text();
        int parsed = 0;
        bool hasDigit = false;
        for (wchar_t ch : text) {
            if (ch >= L'0' && ch <= L'9') {
                hasDigit = true;
                parsed = parsed * 10 + (ch - L'0');
                if (parsed > 100000)
                    parsed = 100000;
            } else if (ch != L' ' && ch != L'\t') {
                hasDigit = false;
                break;
            }
        }
        const int next = hasDigit ? clampSeconds(parsed) : devices[index].pollSeconds;
        setEditText(index, next);
        if (next == devices[index].pollSeconds)
            return;
        devices[index].pollSeconds = next;
        surface.invalidate();
    }

    void updateFromX(size_t index, float dipX) {
        if (index >= devices.size())
            return;
        const auto layout = computeLayout();
        const int next = valueFromX(dipX, layout);
        if (next == devices[index].pollSeconds)
            return;
        devices[index].pollSeconds = next;
        setEditText(index, next);
        surface.invalidate();
    }

    void finishDrag() {
        if (dragging < 0)
            return;
        dragging = -1;
        if (GetCapture() == hwnd)
            ReleaseCapture();
    }

    void saveAndClose() {
        if (dragging >= 0)
            finishDrag();
        // 先提交输入框里已键入但尚未失焦的文本，再统一回传给应用层保存。
        for (size_t i = 0; i < edits.size(); ++i) {
            const size_t index = i;
            if (index >= devices.size() || !edits[index] || !edits[index]->hwnd())
                continue;
            const std::wstring text = edits[index]->text();
            int parsed = 0;
            bool hasDigit = false;
            for (wchar_t ch : text) {
                if (ch >= L'0' && ch <= L'9') {
                    hasDigit = true;
                    parsed = parsed * 10 + (ch - L'0');
                    if (parsed > 100000)
                        parsed = 100000;
                } else if (ch != L' ' && ch != L'\t') {
                    hasDigit = false;
                    break;
                }
            }
            if (hasDigit)
                devices[index].pollSeconds = clampSeconds(parsed);
        }
        if (onSave)
            onSave(devices);
        destroy();
    }

    void refreshTheme() {
        saveButton.refreshTheme();
        closeButton.refreshTheme();
        for (auto& edit : edits) {
            if (edit)
                edit->refreshTheme();
        }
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
        const int buttonGap = px(8.0f);
        const int closeX = px(layout.contentRight) - buttonW;
        const int saveX = closeX - buttonGap - buttonW;
        const int buttonY =
            px(clientH - fluent::metrics::pagePadding - fluent::metrics::controlHeight);
        saveButton.move(saveX, buttonY, buttonW, buttonH);
        closeButton.move(closeX, buttonY, buttonW, buttonH);

        for (size_t i = 0; i < edits.size(); ++i) {
            if (!edits[i] || !edits[i]->hwnd())
                continue;
            const float rowTop = rowTopFor(i, layout);
            if (rowTop < layout.listTop - 0.5f ||
                rowTop + kRowH > layout.listBottom + 0.5f) {
                ShowWindow(edits[i]->hwnd(), SW_HIDE);
                continue;
            }
            const D2D1_RECT_F rect = editRectFor(i, layout);
            edits[i]->move(px(rect.left), px(rect.top), px(rect.right - rect.left),
                           px(rect.bottom - rect.top));
        }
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
            auto* titleFormat = painter.textFormat(fluent::font_sizes::body, 450, false, true);
            auto* unitFormat = painter.textFormat(fluent::font_sizes::caption, 400, false, true);
            for (size_t i = 0; i < devices.size(); ++i) {
                const float rowTop = rowTopFor(i, layout);
                if (rowTop + kRowH < layout.listTop || rowTop > layout.listBottom)
                    continue;
                const auto& device = devices[i];
                const D2D1_RECT_F row =
                    D2D1::RectF(layout.contentLeft, rowTop, layout.contentRight, rowTop + kRowH);
                painter.fillRoundRect(colors.cardFill, row, 8.0f);
                painter.strokeRoundRect(colors.cardStroke,
                                        D2D1::RectF(row.left + 0.5f, row.top + 0.5f,
                                                    row.right - 0.5f, row.bottom - 0.5f),
                                        1.0f, 8.0f);

                painter.drawTrimmedText(
                    device.title, titleFormat,
                    D2D1::RectF(row.left + kRowPad, rowTop + 10.0f, row.right - kRowPad,
                                rowTop + 34.0f),
                    colors.text);

                const float trackY = rowTop + kEditTop + kEditH * 0.5f;
                const float left = trackLeft(layout);
                const float right = trackRight(layout);
                painter.fillRoundRect(colors.controlFill,
                                      D2D1::RectF(left, trackY - 2.0f, right, trackY + 2.0f),
                                      2.0f);
                const float ratio =
                    std::clamp(static_cast<float>(device.pollSeconds -
                                                  kMinBatteryPollSeconds) /
                                   static_cast<float>(kMaxBatteryPollSeconds -
                                                      kMinBatteryPollSeconds),
                               0.0f, 1.0f);
                const float knobCenterX = left + (right - left) * ratio;
                if (knobCenterX > left + 0.5f) {
                    painter.fillRoundRect(colors.accent,
                                          D2D1::RectF(left, trackY - 2.0f, knobCenterX,
                                                      trackY + 2.0f),
                                          2.0f);
                }
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobCenterX, trackY), 7.0f, 7.0f),
                                painter.brush(colors.accent));
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobCenterX, trackY), 4.5f, 4.5f),
                                painter.brush(colors.cardFillSolid));

                const D2D1_RECT_F editRect = editRectFor(i, layout);
                painter.drawText(L"秒", unitFormat,
                                 D2D1::RectF(editRect.right + kEditGap, editRect.top,
                                             editRect.right + kEditGap + kUnitW,
                                             editRect.bottom),
                                 colors.textSecondary);
            }
            rt->PopAxisAlignedClip();
        }

        auto* hintFormat = painter.textFormat(fluent::font_sizes::caption, 400, false, false);
        painter.drawText(kHintText, hintFormat,
                         D2D1::RectF(layout.contentLeft, layout.hintTop, layout.contentRight,
                                     layout.hintTop + kHintH),
                         colors.textSecondary);
    }

    static LRESULT CALLBACK editProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR subclassId,
                                     DWORD_PTR refData) {
        Impl* self = reinterpret_cast<Impl*>(refData);
        if (msg == WM_NCDESTROY)
            RemoveWindowSubclass(h, &Impl::editProc, subclassId);
        if (self && msg == WM_KEYDOWN && wp == VK_RETURN) {
            if (self->hwnd)
                SetFocus(self->hwnd);
            return 0;
        }
        if (self && msg == WM_CHAR && (wp == L'\r' || wp == L'\n'))
            return 0;
        if (self && msg == WM_KEYDOWN && wp == VK_ESCAPE && self->hwnd) {
            PostMessageW(self->hwnd, WM_CLOSE, 0, 0);
            return 0;
        }
        return DefSubclassProc(h, msg, wp, lp);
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
            caption.setTitle(settings_icon::Kind::Battery, L"外设轮询时间");
            saveButton.create(hwnd, kIdSave, L"保存", true);
            closeButton.create(hwnd, kIdClose, L"关闭", false);
            rebuildEdits();
            layout();
            caption.update(backdrop);
            layout();
            return 0;
        case WM_SIZE:
            layout();
            RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
            return 0;
        case WM_GETMINMAXINFO:
            fluent::setDialogMinimumTrackSize(hwnd, reinterpret_cast<MINMAXINFO*>(lp),
                                              kDialogStyle, kDialogExStyle, kClientW,
                                              clientHeightDip());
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
            SetFocus(hwnd);
            float dipX = 0.0f;
            float dipY = 0.0f;
            if (!clientPosToDip(lp, dipX, dipY))
                return 0;
            const auto layout = computeLayout();
            size_t index = 0;
            if (!deviceIndexAt(dipX, dipY, layout, index))
                return 0;
            const float rowTop = rowTopFor(index, layout);
            if (dipX >= trackLeft(layout) - 8.0f && dipX <= trackRight(layout) + 8.0f &&
                dipY >= rowTop + kEditTop - 8.0f && dipY <= rowTop + kEditTop + kEditH + 8.0f) {
                dragging = static_cast<int>(index);
                SetCapture(hwnd);
                updateFromX(index, dipX);
                return 0;
            }
            return 0;
        }
        case WM_MOUSEMOVE:
            if (dragging >= 0) {
                float dipX = 0.0f;
                float dipY = 0.0f;
                if (clientPosToDip(lp, dipX, dipY))
                    updateFromX(static_cast<size_t>(dragging), dipX);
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
                const float step = kRowH + kRowGap;
                scrollOffset =
                    std::clamp(scrollOffset - static_cast<float>(delta) / WHEEL_DELTA * step,
                               0.0f, maxScroll());
                layout();
                surface.invalidate();
                RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
            }
            return 0;
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) {
                destroy();
                return 0;
            }
            break;
        case WM_COMMAND: {
            const int id = LOWORD(wp);
            const UINT code = HIWORD(wp);
            if (id == kIdClose && code == BN_CLICKED) {
                destroy();
                return 0;
            }
            if (id == kIdSave && code == BN_CLICKED) {
                saveAndClose();
                return 0;
            }
            if (id == IDCANCEL) {
                destroy();
                return 0;
            }
            if (id >= kIdEditBase && id < kIdEditBase + static_cast<int>(devices.size()) &&
                code == EN_KILLFOCUS) {
                commitEdit(static_cast<size_t>(id - kIdEditBase));
                return 0;
            }
            return 0;
        }
        case WM_CLOSE:
            destroy();
            return 0;
        case WM_DESTROY:
            dragging = -1;
            edits.clear();
            editIds.clear();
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

BatteryPollDialog::BatteryPollDialog() : impl_(std::make_unique<Impl>()) {}

BatteryPollDialog::~BatteryPollDialog() {
    destroy();
}

bool BatteryPollDialog::create(HINSTANCE inst, HWND parent,
                               std::vector<BatteryPollDialogDevice> devices) {
    impl_->devices = std::move(devices);
    for (auto& device : impl_->devices)
        device.pollSeconds = Impl::clampSeconds(device.pollSeconds);
    impl_->scrollOffset = 0.0f;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = Impl::wndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"QQMusicLyricBatteryPollDialog";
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
    impl_->hwnd = CreateWindowExW(kDialogExStyle, wc.lpszClassName, L"外设轮询时间",
                                  kDialogStyle | WS_VISIBLE, x, y, w, h, parent, nullptr, inst,
                                  impl_.get());
    if (!impl_->hwnd)
        return false;
    fluent::ensureDialogMinimumSize(impl_->hwnd, kDialogStyle, kDialogExStyle, kClientW,
                                    impl_->clientHeightDip());
    app_icon::applyWindowIcon(impl_->hwnd);
    return true;
}

void BatteryPollDialog::show() {
    if (!impl_->hwnd)
        return;
    ShowWindow(impl_->hwnd, SW_SHOW);
    SetForegroundWindow(impl_->hwnd);
}

void BatteryPollDialog::destroy() {
    impl_->destroy();
}

bool BatteryPollDialog::isOpen() const {
    return impl_->hwnd != nullptr && IsWindow(impl_->hwnd);
}

HWND BatteryPollDialog::hwnd() const {
    return impl_->hwnd;
}

void BatteryPollDialog::setDevices(std::vector<BatteryPollDialogDevice> devices) {
    const size_t before = impl_->devices.size();
    bool structureChanged = impl_->editIds.size() != devices.size();
    if (!structureChanged) {
        for (size_t i = 0; i < devices.size(); ++i) {
            if (impl_->editIds[i] != devices[i].deviceId) {
                structureChanged = true;
                break;
            }
        }
    }
    // 保留当前窗口内的本地值（正在拖动或输入未提交），避免目录刷新覆盖。
    for (auto& device : devices) {
        device.pollSeconds = Impl::clampSeconds(device.pollSeconds);
        for (const auto& old : impl_->devices) {
            if (old.deviceId == device.deviceId) {
                device.pollSeconds = old.pollSeconds;
                break;
            }
        }
    }
    impl_->devices = std::move(devices);
    impl_->scrollOffset = std::clamp(impl_->scrollOffset, 0.0f, impl_->maxScroll());
    if (!impl_->hwnd)
        return;
    if (structureChanged) {
        impl_->rebuildEdits();
        impl_->resizeForDevices();
    } else {
        const size_t focused = impl_->focusedEditIndex();
        for (size_t i = 0; i < impl_->devices.size(); ++i) {
            if (i != focused)
                impl_->setEditText(i, impl_->devices[i].pollSeconds);
        }
        if (impl_->devices.size() != before)
            impl_->resizeForDevices();
        else
            impl_->layout();
    }
    impl_->surface.invalidate();
}

void BatteryPollDialog::setSaveCallback(SaveCallback cb) {
    impl_->onSave = std::move(cb);
}

void BatteryPollDialog::refreshTheme() {
    impl_->refreshTheme();
}
