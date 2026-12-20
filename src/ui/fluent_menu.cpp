#include "fluent_menu.h"
#include "ui/font_sizes.h"

#include "ui/fluent_theme.h"
#include "graphics/bitmap_renderer.h"
#include "ui/platform_icon.h"
#include "logging/runtime_logger.h"
#include "logging/ui_timing.h"
#include <wrl/client.h>

#include <windowsx.h>
#include <shellscalingapi.h> // GetDpiForMonitor

#include <algorithm>
#include <cmath>

namespace fluent {

namespace {

constexpr float kItemH = 36.0f;
constexpr float kSepH = 11.0f;
constexpr float kPadY = 8.0f;
constexpr float kPadX = 8.0f;
constexpr float kItemRadius = 6.0f;
constexpr float kIconLeft = 18.0f;
constexpr float kIconSize = 16.0f;
constexpr float kIconTextGap = 10.0f;
constexpr float kGutter = kIconLeft + kIconSize + kIconTextGap;

constexpr float kCheckRightPad = 28.0f;
constexpr float kSubmenuCheckRightPad = 48.0f;
constexpr float kMultiCheckBoxSize = 16.0f;
constexpr float kMultiCheckRightInset = 16.0f;
constexpr float kMultiCheckSpace = kMultiCheckRightInset + kMultiCheckBoxSize + 10.0f;
constexpr float kRightPad = 36.0f;
constexpr float kRightTextGap = 24.0f;
// 可排序行：勾选框固定行首，行尾预留拖拽热区，文字区夹在两者之间。
constexpr float kDragHandleWidth = 34.0f;
constexpr float kDragTextLeft = kIconLeft + kMultiCheckBoxSize + kIconTextGap;

float itemTextLeft(const FluentMenuItem& item) {
    if (item.dragHandle)
        return kDragTextLeft;
    return (item.nativeIcon || item.icon != settings_icon::Kind::None) ? kGutter : kIconLeft;
}

float itemStateSpace(const FluentMenuItem& item) {
    if (item.dragHandle)
        return kDragHandleWidth;
    if (item.keepOpen)
        return kMultiCheckSpace;
    return item.checked
        ? (item.submenu.empty() ? kCheckRightPad : kSubmenuCheckRightPad) + 10.0f
        : kRightPad;
}
constexpr float kMinWidth = 208.0f;
constexpr float kSubmenuGap = 6.0f;
constexpr UINT kTimerSubmenu = 1;
constexpr UINT kTimerReveal = 2;
constexpr UINT kTimerAim = 3;
constexpr ULONGLONG kRevealDurationMs = 100;
// 子菜单只保留很短的防误触延迟；菜单内容已经在 UI 线程准备完成，
// 过长的延迟会被感知为打开卡顿。
constexpr UINT kSubmenuDelayMs = 150;
// 安全三角区：指针朝已展开的子菜单移动途中经过其他行时，高亮立即跟随指针，
// 子菜单的关闭或切换暂缓，停顿超过该时长后再按指针所在行结算。
constexpr UINT kAimDelayMs = 250;
// 三角区顶点向远离子菜单方向后移的像素，容忍手部轻微抖动。
constexpr LONG kAimApexSlackPx = 3;
// 链外点击关闭菜单（由 WM_INPUT 监听器投递）
constexpr UINT kMsgOutsideClick = WM_APP + 30;

struct MenuWnd {
    HWND hwnd = nullptr;
    std::vector<FluentMenuItem> items;
    int hover = -1;
    ULONGLONG revealStarted = 0;
    MenuWnd* parent = nullptr;
    int parentRow = -1;
    MenuWnd* child = nullptr;
    FluentMenu::Callback cb; // 仅根菜单持有
    FluentMenu::ReorderCallback reorderCb; // 仅根菜单持有
    // 行尾手柄拖拽排序：只记录被拖行、指针位置与落位槽位，不改动勾选状态。
    bool dragging = false;
    int dragRow = -1;
    int dragTarget = -1;
    float dragPointerY = 0.0f;
    float dragGrabDy = 0.0f;
    BitmapRenderer renderer;
    ID2D1SolidColorBrush* brush = nullptr;
    IDWriteTextFormat* fmt = nullptr;
    std::vector<ID2D1Bitmap*> nativeIconBitmaps;
    struct RowText {
        Microsoft::WRL::ComPtr<IDWriteTextLayout> label;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> detail;
        float detailWidth = 0.0f;
    };
    std::vector<RowText> rowText;
    Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsisSign;
    float textWidthDip = 0.0f;
    bool frameReady = false;
    bool backdrop = false;
    bool closing = false;
    POINT lastMouse{};         // 上一次鼠标移动的屏幕坐标
    bool hasLastMouse = false; // 指针离开窗口后失效，避免用过期位置构造三角区
    bool submenuDeferred = false; // 安全三角区内高亮已切换、子菜单同步尚未结算
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);

    ~MenuWnd() { *alive = false; }

    void prepareRowText(float widthDip) {
        if (rowText.size() == items.size() && textWidthDip == widthDip)
            return;
        rowText.clear();
        rowText.resize(items.size());
        textWidthDip = widthDip;
        auto* dw = renderer.dwrite();
        if (dw && fmt && !ellipsisSign)
            dw->CreateEllipsisTrimmingSign(fmt, ellipsisSign.GetAddressOf());
        const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        const auto applyTrimming = [&](IDWriteTextLayout* layout) {
            if (!layout)
                return;
            layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            layout->SetTrimming(&trimming, ellipsisSign.Get());
        };
        for (size_t i = 0; i < items.size(); ++i) {
            const auto& item = items[i];
            if (item.separator)
                continue;
            const float textLeft = itemTextLeft(item);
            const float stateSpace = itemStateSpace(item);
            float labelRight = widthDip - stateSpace;
            auto& text = rowText[i];
            if (!item.rightText.empty() &&
                SUCCEEDED(dw->CreateTextLayout(item.rightText.c_str(),
                    static_cast<UINT32>(item.rightText.size()), fmt,
                    std::max(1.0f, widthDip - textLeft - stateSpace), kItemH,
                    text.detail.GetAddressOf())) && text.detail) {
                DWRITE_TEXT_METRICS metrics{};
                text.detail->GetMetrics(&metrics);
                text.detailWidth = metrics.width;
                applyTrimming(text.detail.Get());
                labelRight -= text.detailWidth + kRightTextGap;
            }
            dw->CreateTextLayout(item.text.c_str(), static_cast<UINT32>(item.text.size()), fmt,
                                 std::max(1.0f, labelRight - textLeft), kItemH,
                                 text.label.GetAddressOf());
            applyTrimming(text.label.Get());
        }
    }

    MenuWnd* root() {
        MenuWnd* m = this;
        while (m->parent)
            m = m->parent;
        return m;
    }

    bool chainOwns(HWND h) const {
        const MenuWnd* m = this;
        while (m->parent)
            m = m->parent;
        for (; m; m = m->child) {
            if (m->hwnd == h)
                return true;
        }
        return false;
    }

    void closeAll();      // 关闭整条链（含自身）
    void closeChildren(); // 关闭子菜单链
    void closeChain();    // 关闭整棵菜单树
    void closeChainFrom();// 关闭自身及子链（退回父菜单）
    // 刷新后内容变宽时加宽窗口（保持在工作区内），并平移已展开的子菜单链以免重叠。
    void widenToFit();
    void openSubmenu(bool animate = false); // 为当前悬停行打开子菜单
    // 切换悬停行并同步子菜单；deferSubmenu 时只更新高亮，保留已展开的子菜单。
    void setHoverRow(int row, bool deferSubmenu = false);
    // 从 from 移到 to 是否落在指向已展开子菜单近侧边的三角区内。
    bool aimingAtChild(POINT from, POINT to) const;
    LRESULT handleMsg(HWND h, UINT msg, WPARAM wp, LPARAM lp);

    void releaseNativeIconBitmaps() {
        for (auto*& bitmap : nativeIconBitmaps) {
            if (bitmap) {
                bitmap->Release();
                bitmap = nullptr;
            }
        }
        nativeIconBitmaps.clear();
    }

    void releaseDrawingResources() {
        releaseNativeIconBitmaps();
        if (brush) {
            brush->Release();
            brush = nullptr;
        }
    }

    void ensureNativeIconBitmaps(ID2D1RenderTarget* target) {
        if (!target)
            return;
        if (nativeIconBitmaps.size() != items.size()) {
            releaseNativeIconBitmaps();
            nativeIconBitmaps.resize(items.size(), nullptr);
        }
        for (size_t i = 0; i < items.size(); ++i) {
            if (nativeIconBitmaps[i] || !items[i].nativeIcon)
                continue;
            std::vector<BYTE> pixels;
            UINT width = 0;
            UINT height = 0;
            if (!platform_icon::readHiconPixels(items[i].nativeIcon.get(), pixels, width,
                                                height))
                continue;

            const auto properties = D2D1::BitmapProperties(
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                                  D2D1_ALPHA_MODE_PREMULTIPLIED),
                96.0f, 96.0f);
            target->CreateBitmap(D2D1::SizeU(width, height), pixels.data(), width * 4,
                                 &properties, &nativeIconBitmaps[i]);
        }
    }

    bool selectable(int row) const {
        return row >= 0 && row < static_cast<int>(items.size()) && !items[row].separator &&
               items[row].enabled;
    }

    float rowY(int row) const {
        float y = kPadY;
        for (int i = 0; i < row; ++i)
            y += items[i].separator ? kSepH : kItemH;
        return y;
    }

    float heightDip() const {
        float h = kPadY * 2;
        for (const auto& it : items)
            h += it.separator ? kSepH : kItemH;
        return h;
    }

    int rowAt(float yDip) const {
        float y = kPadY;
        for (int i = 0; i < static_cast<int>(items.size()); ++i) {
            float h = items[i].separator ? kSepH : kItemH;
            if (yDip >= y && yDip < y + h)
                return i;
            y += h;
        }
        return -1;
    }

    void measure(IDWriteFactory* dw, float& wDip) {
        float maxRow = 0;
        IDWriteTextFormat* f = nullptr;
        if (dw && SUCCEEDED(createUiTextFormat(dw, fluent::font_sizes::label, DWRITE_FONT_WEIGHT_NORMAL, &f)) &&
            f) {
            applyUiFontFallback(f);
            for (const auto& it : items) {
                if (it.separator)
                    continue;
                IDWriteTextLayout* layout = nullptr;
                const std::wstring measuredText = it.rightText.empty()
                    ? it.text : it.text + it.rightText;
                if (SUCCEEDED(dw->CreateTextLayout(measuredText.c_str(), static_cast<UINT32>(measuredText.size()),
                                                   f, 1000.0f, 100.0f, &layout)) &&
                    layout) {
                    DWRITE_TEXT_METRICS m{};
                    layout->GetMetrics(&m);
                    const float stateSpace = itemStateSpace(it);
                    maxRow = std::max(maxRow, itemTextLeft(it) + m.width + stateSpace +
                        (it.rightText.empty() ? 0.0f : kRightTextGap));
                    layout->Release();
                }
            }
            f->Release();
        }
        wDip = std::max(kMinWidth, maxRow + 18.0f);
    }

    void render() {
        if (!hwnd)
            return;
        HDC hdc = GetDC(hwnd);
        if (!hdc)
            return;
        paint(hdc);
        ReleaseDC(hwnd, hdc);
    }

    void paint(HDC hdc) {
        if (!hwnd || !hdc)
            return;
        const auto started = runtime_log::uiTimeMs();
        frameReady = false;
        RECT rc;
        GetClientRect(hwnd, &rc);
        int w = rc.right - rc.left;
        int h = rc.bottom - rc.top;
        if (w <= 0 || h <= 0)
            return;
        if (!renderer.initialize())
            return;
        UINT dpi = GetDpiForWindow(hwnd);
        renderer.setWindowDpi(hwnd, dpi);
        auto* rt = renderer.renderTarget();
        if (!rt)
            return;
        // 和普通 Mica 对话框一致，直接绑定窗口 DC，避免为小菜单创建 GPU 设备链。
        if (FAILED(rt->BindDC(hdc, &rc))) {
            releaseDrawingResources();
            renderer.discard();
            return;
        }
        float s = dipScale(dpi);
        float wDip = w / s;

        if (!brush)
            rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), &brush);
        if (!fmt) {
            createUiTextFormat(renderer.dwrite(), fluent::font_sizes::label, DWRITE_FONT_WEIGHT_NORMAL, &fmt);
            if (fmt) {
                applyUiFontFallback(fmt);
                fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
        }
        if (!brush || !fmt)
            return;
        ensureNativeIconBitmaps(rt);
        prepareRowText(wDip);

        const Palette& p = palette();
        rt->BeginDraw();
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        // 零 alpha 底面让 DWM 的 Mica 透出；只让内容淡入，材质和系统阴影保持稳定。
        rt->Clear(backdrop ? D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f) : p.windowBg);

        const float reveal = revealStarted == 0 ? 1.0f : std::min(
            1.0f, static_cast<float>(GetTickCount64() - revealStarted) / kRevealDurationMs);
        brush->SetOpacity(reveal);

        float y = kPadY;
        for (int i = 0; i < static_cast<int>(items.size()); ++i) {
            const auto& it = items[i];
            if (it.separator) {
                brush->SetColor(p.separator);
                rt->FillRectangle(D2D1::RectF(kIconLeft, y + kSepH / 2.0f - 0.5f,
                                              wDip - kIconLeft,
                                              y + kSepH / 2.0f + 0.5f),
                                  brush);
                y += kSepH;
                continue;
            }
            const bool floating = dragging && i == dragRow;
            const float rowTop =
                floating ? std::clamp(dragPointerY - dragGrabDy, kPadY,
                                      std::max(kPadY, heightDip() - kPadY - kItemH))
                         : y;
            bool hov = i == hover && it.enabled && !floating;
            if (floating || hov || (it.checked && it.enabled)) {
                auto fill = (floating || hov) ? p.listHover : p.accent;
                if (!hov && !floating)
                    fill.a = 0.07f;
                brush->SetColor(fill);
                rt->FillRoundedRectangle(
                    D2D1::RoundedRect(
                        D2D1::RectF(kPadX, rowTop + 2.0f, wDip - kPadX, rowTop + kItemH - 2.0f),
                        kItemRadius, kItemRadius),
                    brush);
            }
            if (it.keepOpen) {
                const float boxLeft = it.dragHandle
                                          ? kIconLeft
                                          : wDip - kMultiCheckRightInset - kMultiCheckBoxSize;
                const float boxTop = rowTop + (kItemH - kMultiCheckBoxSize) * 0.5f;
                const D2D1_ROUNDED_RECT boxRect = D2D1::RoundedRect(
                    D2D1::RectF(boxLeft, boxTop, boxLeft + kMultiCheckBoxSize,
                                boxTop + kMultiCheckBoxSize),
                    3.5f, 3.5f);
                if (it.checked) {
                    brush->SetColor(it.enabled ? p.accent : p.disabled);
                    rt->FillRoundedRectangle(boxRect, brush);
                    brush->SetColor(p.textOnAccent);
                    rt->DrawLine(D2D1::Point2F(boxLeft + 3.6f, boxTop + 8.2f),
                                 D2D1::Point2F(boxLeft + 6.6f, boxTop + 11.2f), brush, 1.6f);
                    rt->DrawLine(D2D1::Point2F(boxLeft + 6.6f, boxTop + 11.2f),
                                 D2D1::Point2F(boxLeft + 12.4f, boxTop + 5.0f), brush, 1.6f);
                } else {
                    brush->SetColor(it.enabled ? (hov ? p.text : p.textSecondary) : p.disabled);
                    rt->DrawRoundedRectangle(boxRect, brush, 1.25f);
                }
            } else if (it.checked) {
                // 图标已经占用左侧识别区，勾选标记移到右侧状态位，避免挤开文字。
                brush->SetColor(it.enabled ? p.accent : p.disabled);
                const float checkRightPad = it.submenu.empty() ? kCheckRightPad
                                                                : kSubmenuCheckRightPad;
                const float cx = wDip - checkRightPad;
                const float cy = rowTop + kItemH / 2.0f;
                rt->DrawLine(D2D1::Point2F(cx, cy), D2D1::Point2F(cx + 3.5f, cy + 3.5f), brush, 1.6f);
                rt->DrawLine(D2D1::Point2F(cx + 3.5f, cy + 3.5f), D2D1::Point2F(cx + 9.0f, cy - 4.0f),
                             brush, 1.6f);
            }
            const float iconTop = rowTop + (kItemH - kIconSize) * 0.5f;
            const D2D1_RECT_F iconRect =
                D2D1::RectF(kIconLeft, iconTop, kIconLeft + kIconSize,
                            iconTop + kIconSize);
            if (i < static_cast<int>(nativeIconBitmaps.size()) && nativeIconBitmaps[i]) {
                rt->DrawBitmap(nativeIconBitmaps[i], iconRect, reveal * (it.enabled ? 1.0f : 0.45f),
                               D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            } else if (it.icon != settings_icon::Kind::None) {
                brush->SetColor(it.enabled ? (it.checked ? p.accent : p.textSecondary)
                                           : p.disabled);
                settings_icon::draw(
                    rt, it.icon, iconRect,
                    brush, 1.15f);
            }
            brush->SetColor(it.enabled ? p.text : p.disabled);
            const float stateSpace = itemStateSpace(it);
            float labelRight = wDip - stateSpace;
            const auto& text = rowText[static_cast<size_t>(i)];
            if (text.detail) {
                const float detailLeft = labelRight - text.detailWidth;
                brush->SetColor(it.enabled ? p.textSecondary : p.disabled);
                rt->DrawTextLayout(D2D1::Point2F(detailLeft, rowTop), text.detail.Get(), brush);
            }
            brush->SetColor(it.enabled ? p.text : p.disabled);
            if (text.label)
                rt->DrawTextLayout(D2D1::Point2F(itemTextLeft(it), rowTop), text.label.Get(),
                                   brush);
            if (!it.submenu.empty()) {
                // 子菜单箭头
                brush->SetColor(it.enabled ? p.textSecondary : p.disabled);
                float ax = wDip - 22.0f, ay = rowTop + kItemH / 2.0f;
                rt->DrawLine(D2D1::Point2F(ax, ay - 4.0f), D2D1::Point2F(ax + 3.5f, ay), brush, 1.4f);
                rt->DrawLine(D2D1::Point2F(ax + 3.5f, ay), D2D1::Point2F(ax, ay + 4.0f), brush, 1.4f);
            }
            if (it.dragHandle) {
                // 拖拽手柄：两列三点的抓取纹理，热区覆盖整行行尾。
                brush->SetColor(it.enabled ? (hov ? p.text : p.textSecondary) : p.disabled);
                const float cx = wDip - kDragHandleWidth * 0.5f;
                const float cy = rowTop + kItemH / 2.0f;
                for (int col = 0; col < 2; ++col) {
                    for (int dot = 0; dot < 3; ++dot) {
                        const float dx = cx + (col == 0 ? -2.0f : 2.0f);
                        const float dy = cy + (dot - 1) * 4.2f;
                        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dx, dy), 1.15f, 1.15f),
                                        brush);
                    }
                }
            }
            y += kItemH;
        }

        // 拖拽中：在落位槽画插入指示线，明确松手后的新位置。
        if (dragging && dragRow >= 0 && dragRow < static_cast<int>(items.size())) {
            const float lineY = kPadY + static_cast<float>(dragTarget) * kItemH;
            brush->SetColor(p.accent);
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(
                    D2D1::RectF(kPadX + 4.0f, lineY - 1.2f, wDip - kPadX - 4.0f, lineY + 1.2f),
                    1.2f, 1.2f),
                brush);
        }

        HRESULT hr = rt->EndDraw();
        if (FAILED(hr)) {
            releaseDrawingResources();
            renderer.discard();
        } else {
            frameReady = true;
        }
        const auto elapsed = runtime_log::uiTimeMs() - started;
        if (elapsed >= 24) {
            runtime_log::writef(L"[ui][menu-render] rows=%zu elapsed=%llums", items.size(),
                                static_cast<unsigned long long>(elapsed));
        }
    }
};

MenuWnd* g_root = nullptr;
uint64_t g_rootSerial = 0;
constexpr wchar_t kMenuClass[] = L"QQMusicLyricFluentMenu";

// 菜单链关闭期间的嵌套深度。DestroyWindow 会同步切换激活窗口，若此时按 WM_ACTIVATE
// 再关闭整条链，会提前销毁仍在调用栈上的父菜单对象；关闭期间的失焦一律忽略。
int g_closeDepth = 0;

struct CloseScope {
    CloseScope() { ++g_closeDepth; }
    ~CloseScope() { --g_closeDepth; }
};

// 菜单存活期间的全局鼠标点击检测：消隐不能依赖 WM_ACTIVATE（点任务栏空白、
// 托盘区、WS_EX_NOACTIVATE 窗口等不会切换前台窗口，WA_INACTIVE 不触发），
// 通过进程级 RIDEV_INPUTSINK 在根菜单上接收点击通知，避免系统级 WH_MOUSE_LL 钩子在 UI 线程卡顿时冻结全系统鼠标输入
HWND g_rawMouseHwnd = nullptr;

bool pointInsideMenuChain(POINT pt) {
    for (MenuWnd* m = g_root; m; m = m->child) {
        if (!m->hwnd)
            continue;
        RECT rc;
        if (GetWindowRect(m->hwnd, &rc) && PtInRect(&rc, pt))
            return true;
    }
    return false;
}

void registerRawMouseSink(HWND rootHwnd) {
    if (!rootHwnd || g_rawMouseHwnd == rootHwnd)
        return;
    RAWINPUTDEVICE rid{0x01, 0x02, RIDEV_INPUTSINK, rootHwnd};
    if (RegisterRawInputDevices(&rid, 1, sizeof(rid)))
        g_rawMouseHwnd = rootHwnd;
}

void unregisterRawMouseSink(HWND rootHwnd) {
    if (!rootHwnd || g_rawMouseHwnd != rootHwnd)
        return;
    RAWINPUTDEVICE rid{0x01, 0x02, RIDEV_REMOVE, nullptr};
    RegisterRawInputDevices(&rid, 1, sizeof(rid));
    g_rawMouseHwnd = nullptr;
}

bool isOutsideRawMouseClick(LPARAM lp) {
    RAWINPUT raw{};
    UINT size = sizeof(raw);
    if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, &raw, &size, sizeof(RAWINPUTHEADER)) ==
        static_cast<UINT>(-1)) {
        return false;
    }
    if (raw.header.dwType != RIM_TYPEMOUSE)
        return false;
    constexpr USHORT kDownFlags =
        RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_RIGHT_BUTTON_DOWN | RI_MOUSE_MIDDLE_BUTTON_DOWN;
    if ((raw.data.mouse.usButtonFlags & kDownFlags) == 0)
        return false;
    DWORD msgPos = GetMessagePos();
    POINT pt{GET_X_LPARAM(static_cast<LPARAM>(msgPos)), GET_Y_LPARAM(static_cast<LPARAM>(msgPos))};
    return !pointInsideMenuChain(pt);
}

void MenuWnd::closeChildren() {
    if (child) {
        MenuWnd* c = child;
        child = nullptr;
        {
            CloseScope scope;
            c->closeAll();
        }
        // 子菜单持有前台时销毁会把激活交给链外窗口；仍打开的菜单取回前台，
        // 保持键盘操作和之后的链外失焦关闭。
        if (!closing && hwnd && !chainOwns(GetForegroundWindow()))
            SetForegroundWindow(hwnd);
    }
}

void MenuWnd::closeAll() {
    if (closing)
        return;
    CloseScope scope;
    closing = true;
    closeChildren();
    if (this == g_root)
        g_root = nullptr;
    if (parent && parent->child == this)
        parent->child = nullptr;
    if (hwnd)
        DestroyWindow(hwnd); // WM_NCDESTROY 中 delete this
}

// 创建一级菜单窗口（根或子菜单）
MenuWnd* createMenuLevel(HWND owner, MenuWnd* parent, std::vector<FluentMenuItem> items,
                         const FluentMenu::Callback* cb, POINT screenPt, bool animate = true,
                         const FluentMenu::ReorderCallback* reorder = nullptr) {
    auto* mw = new MenuWnd();
    mw->parent = parent;
    mw->parentRow = parent ? parent->hover : -1;
    mw->items = std::move(items);
    if (cb)
        mw->cb = *cb;
    if (reorder)
        mw->reorderCb = *reorder;

    mw->renderer.initialize();
    float wDip = kMinWidth;
    mw->measure(mw->renderer.dwrite(), wDip);
    float hDip = mw->heightDip();

    // 取菜单弹出位置所在显示器的真实 DPI：owner 是不可见托盘窗口，显示 DPI 变化后
    // 隐藏窗口可能收不到 WM_DPICHANGED 导致其 DPI 过期；GetDpiForMonitor 始终返回
    // 显示器当前 DPI，且天然适配多显示器
    HMONITOR mon = MonitorFromPoint(screenPt, MONITOR_DEFAULTTONEAREST);
    UINT dpi = 96;
    GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dpi, &dpi);
    float s = dipScale(dpi);
    // 边界修正：保持在工作区内；过长条目在菜单宽度内用省略号裁切，避免菜单越出屏幕。
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    const float maxWidthDip =
        std::max(kMinWidth, static_cast<float>(mi.rcWork.right - mi.rcWork.left) / s - 16.0f);
    wDip = std::min(wDip, maxWidthDip);
    int w = static_cast<int>(std::lround(wDip * s));
    int h = static_cast<int>(std::lround(hDip * s));
    int x = screenPt.x;
    int y = screenPt.y;
    if (parent) {
        RECT parentRect{};
        GetWindowRect(parent->hwnd, &parentRect);
        const int gap = static_cast<int>(std::lround(kSubmenuGap * s));
        x = parentRect.right + gap;
        if (x + w > mi.rcWork.right)
            x = parentRect.left - w - gap; // 右侧不足时，在父菜单左侧保持同样间距。
    }
    if (x + w > mi.rcWork.right)
        x = mi.rcWork.right - w;
    if (y + h > mi.rcWork.bottom)
        y = mi.rcWork.bottom - h;
    if (x < mi.rcWork.left)
        x = mi.rcWork.left;
    if (y < mi.rcWork.top)
        y = mi.rcWork.top;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    // 外轮廓和阴影统一由 DWM 绘制，不叠加旧式矩形菜单阴影。
    wc.lpfnWndProc = [](HWND h, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
        MenuWnd* self = nullptr;
        if (msg == WM_NCCREATE) {
            self = static_cast<MenuWnd*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            self->hwnd = h;
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<MenuWnd*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        }
        if (msg == WM_NCDESTROY) {
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            if (self) {
                if (self == g_root)
                    g_root = nullptr;
                if (self->parent && self->parent->child == self)
                    self->parent->child = nullptr;
                self->hwnd = nullptr;
                delete self;
            }
            return DefWindowProcW(h, msg, wp, lp);
        }
        if (!self)
            return DefWindowProcW(h, msg, wp, lp);
        return self->handleMsg(h, msg, wp, lp);
    };
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kMenuClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);

    // Mica 保留普通窗口的 caption 样式，由 WM_NCCALCSIZE 隐藏标题栏。
    // 不使用 TOOLWINDOW；已有 owner 关系负责隐藏任务栏入口。
    mw->hwnd = CreateWindowExW(WS_EX_TOPMOST,
                               kMenuClass, L"", WS_POPUP | WS_CAPTION, x, y, w,
                               h, owner, nullptr, GetModuleHandleW(nullptr), mw);
    if (!mw->hwnd) {
        delete mw;
        return nullptr;
    }
    mw->backdrop = styleDialogWindow(mw->hwnd);
    runtime_log::writef(L"[ui][menu-backdrop] mica=%d submenu=%d",
                        mw->backdrop ? 1 : 0, parent ? 1 : 0);
    const auto& p = palette();
    const auto stroke = p.controlStroke;
    const auto borderChannel = [&](float foreground, float background) {
        return static_cast<BYTE>(std::lround(
            std::clamp(foreground * stroke.a + background * (1.0f - stroke.a), 0.0f, 1.0f) * 255.0f));
    };
    applyBorderColor(mw->hwnd, RGB(borderChannel(stroke.r, p.windowBg.r),
                                  borderChannel(stroke.g, p.windowBg.g),
                                  borderChannel(stroke.b, p.windowBg.b)));
    BOOL clientAnimations = TRUE;
    BOOL menuAnimations = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &clientAnimations, 0);
    SystemParametersInfoW(SPI_GETMENUANIMATION, 0, &menuAnimations, 0);
    if (animate && clientAnimations && menuAnimations &&
        SetTimer(mw->hwnd, kTimerReveal, USER_TIMER_MINIMUM, nullptr))
        mw->revealStarted = GetTickCount64();
    mw->render();
    if (!mw->frameReady) {
        DestroyWindow(mw->hwnd);
        return nullptr;
    }
    if (parent)
        parent->child = mw;
    ShowWindow(mw->hwnd, SW_SHOWNA);
    if (mw->backdrop)
        PostMessageW(mw->hwnd, WM_NCACTIVATE, TRUE, -1);
    return mw;
}

} // namespace

// 消息处理放在结构外实现（lambda 转 WNDPROC 需要无捕获静态函数）
LRESULT MenuWnd::handleMsg(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    auto dipY = [&](LPARAM l) {
        return GET_Y_LPARAM(l) / dipScale(GetDpiForWindow(h));
    };
    switch (msg) {
    case WM_NCCALCSIZE:
        // 保留 DWM 所需的窗口样式，整个窗口仍作为菜单客户区使用。
        return 0;
    case WM_NCHITTEST:
        // 隐藏的 caption 和边框不参与拖动、缩放或系统标题栏交互。
        return HTCLIENT;
    case WM_SIZE:
        frameReady = false;
        return 0;
    case WM_THEMECHANGED:
    case WM_SETTINGCHANGE:
    case WM_DWMCOMPOSITIONCHANGED:
        backdrop = styleDialogWindow(hwnd);
        if (backdrop)
            PostMessageW(hwnd, WM_NCACTIVATE, TRUE, -1);
        render();
        return 0;
    case WM_NCACTIVATE:
        // 菜单链共享激活外观：显示及父子菜单切换不能让 DWM 将 Mica 切成实色。
        // 仅更新非客户区外观，不抢占输入焦点；链外失焦仍由 WM_ACTIVATE 关闭菜单。
        return DefWindowProcW(hwnd, msg, backdrop ? TRUE : wp, -1);
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        paint(hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_SETCURSOR:
        // 悬停在行尾拖拽手柄上时提示可上下拖动，其余区域保持箭头。
        if (LOWORD(lp) == HTCLIENT) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(h, &pt);
            const float s = dipScale(GetDpiForWindow(h));
            RECT rc{};
            GetClientRect(h, &rc);
            const int row = dragging ? dragRow : rowAt(pt.y / s);
            if (row >= 0 && row < static_cast<int>(items.size()) && items[row].dragHandle &&
                (dragging || pt.x / s >= rc.right / s - kDragHandleWidth)) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZENS));
                return TRUE;
            }
        }
        break;
    case WM_MOUSEMOVE: {
        if (dragging) {
            const float s = dipScale(GetDpiForWindow(h));
            dragPointerY = GET_Y_LPARAM(lp) / s;
            const int count = static_cast<int>(items.size());
            const int slot = static_cast<int>(
                std::floor((dragPointerY - kPadY) / kItemH + 0.5f));
            dragTarget = std::clamp(slot, 0, std::max(0, count - 1));
            render();
            return 0;
        }
        POINT screen{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ClientToScreen(h, &screen);
        const bool hadPrevious = hasLastMouse;
        const POINT previous = lastMouse;
        lastMouse = screen;
        hasLastMouse = true;
        int row = rowAt(dipY(lp));
        if (!selectable(row))
            row = -1;
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme); // 重复武装是幂等的
        if (hadPrevious && previous.x == screen.x && previous.y == screen.y)
            return 0; // 系统重复投递的同位置移动，不改变暂缓判定
        if (child && hadPrevious &&
            (submenuDeferred || (row != hover && child->parentRow == hover)) &&
            aimingAtChild(previous, screen)) {
            // 高亮跟随指针，保持当前展开的子菜单；每次仍在三角区内的移动都会重新计时。
            SetTimer(hwnd, kTimerAim, kAimDelayMs, nullptr);
            setHoverRow(row, true);
            return 0;
        }
        KillTimer(hwnd, kTimerAim);
        setHoverRow(row);
        return 0;
    }
    case WM_MOUSELEAVE:
        if (dragging)
            return 0; // 拖拽期间指针离开窗口仍由 SetCapture 继续跟踪，不重置悬停行
        hasLastMouse = false;
        submenuDeferred = false;
        KillTimer(hwnd, kTimerAim);
        if (hover != -1) {
            hover = -1;
            KillTimer(hwnd, kTimerSubmenu);
            render();
        }
        return 0;
    case WM_TIMER:
        if (wp == kTimerSubmenu) {
            KillTimer(hwnd, kTimerSubmenu);
            openSubmenu(true);
        } else if (wp == kTimerAim) {
            KillTimer(hwnd, kTimerAim);
            // 指针停在三角区内：按此刻所在行结算；已移出窗口时交给 WM_MOUSELEAVE。
            POINT pt{};
            RECT rc{};
            if (!GetCursorPos(&pt) || !GetWindowRect(hwnd, &rc) || !PtInRect(&rc, pt))
                return 0;
            ScreenToClient(hwnd, &pt);
            int row = rowAt(pt.y / dipScale(GetDpiForWindow(h)));
            if (!selectable(row))
                row = -1;
            setHoverRow(row);
        } else if (wp == kTimerReveal) {
            if (GetTickCount64() - revealStarted >= kRevealDurationMs) {
                revealStarted = 0;
                KillTimer(hwnd, kTimerReveal);
            }
            render();
        }
        return 0;
    case WM_LBUTTONDOWN: {
        if (closing)
            return 0;
        const float s = dipScale(GetDpiForWindow(h));
        const float xDip = GET_X_LPARAM(lp) / s;
        const int row = rowAt(GET_Y_LPARAM(lp) / s);
        if (!selectable(row) || !items[row].dragHandle)
            return 0;
        RECT rc{};
        GetClientRect(h, &rc);
        const float wDip = rc.right / s;
        if (xDip < wDip - kDragHandleWidth)
            return 0; // 手柄之外按下仍按普通点击处理，抬手时切换勾选
        dragging = true;
        dragRow = row;
        dragTarget = row;
        dragPointerY = GET_Y_LPARAM(lp) / s;
        dragGrabDy = dragPointerY - rowY(row);
        hover = row;
        SetCapture(h);
        render();
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (dragging) {
            dragging = false;
            dragRow = -1;
            dragTarget = -1;
            render();
        }
        return 0;
    case WM_LBUTTONUP: {
        if (dragging) {
            dragging = false;
            if (GetCapture() == h)
                ReleaseCapture();
            const int from = dragRow;
            const int to = dragTarget;
            dragRow = -1;
            dragTarget = -1;
            if (from >= 0 && to >= 0 && from != to &&
                from < static_cast<int>(items.size())) {
                const int movedId = items[from].id;
                FluentMenuItem moved = std::move(items[from]);
                items.erase(items.begin() + from);
                items.insert(items.begin() + std::min(to, static_cast<int>(items.size())),
                             std::move(moved));
                rowText.clear();
                textWidthDip = 0.0f;
                releaseNativeIconBitmaps(); // 位图按行索引缓存，重排后需按新顺序重建
                hover = to;
                render();
                if (reorderCb)
                    reorderCb(movedId, to);
            } else {
                render();
            }
            return 0;
        }
        int row = rowAt(dipY(lp));
        if (!selectable(row))
            return 0;
        if (!items[row].submenu.empty()) {
            openSubmenu();
            return 0;
        }
        int id = items[row].id;
        FluentMenu::Callback cb = root()->cb;
        if (items[row].keepOpen) {
            items[row].checked = !items[row].checked;
            render();
            if (cb)
                cb(id);
            return 0;
        }
        closeChain();
        if (cb)
            cb(id);
        return 0;
    }
    case WM_KEYDOWN: {
        if (revealStarted != 0) {
            revealStarted = 0;
            KillTimer(hwnd, kTimerReveal);
            render();
        }
        if (wp == VK_ESCAPE) {
            if (parent) {
                closeChainFrom();
            } else {
                closeChain();
            }
            return 0;
        }
        if (wp == VK_DOWN || wp == VK_UP) {
            submenuDeferred = false;
            KillTimer(h, kTimerAim);
            KillTimer(h, kTimerSubmenu);
            int dir = wp == VK_DOWN ? 1 : -1;
            int n = static_cast<int>(items.size());
            int i = hover;
            for (int step = 0; step < n; ++step) {
                i = (i + dir + n) % n;
                if (selectable(i)) {
                    hover = i;
                    render();
                    break;
                }
            }
            return 0;
        }
        if (wp == VK_RETURN || wp == VK_SPACE) {
            if (selectable(hover)) {
                if (!items[hover].submenu.empty()) {
                    if (wp == VK_RETURN)
                        openSubmenu();
                } else if (items[hover].keepOpen) {
                    int id = items[hover].id;
                    FluentMenu::Callback cb = root()->cb;
                    items[hover].checked = !items[hover].checked;
                    render();
                    if (cb)
                        cb(id);
                } else if (wp == VK_RETURN) {
                    int id = items[hover].id;
                    FluentMenu::Callback cb = root()->cb;
                    closeChain();
                    if (cb)
                        cb(id);
                }
            }
            return 0;
        }
        if (wp == VK_RIGHT) {
            if (selectable(hover) && !items[hover].submenu.empty())
                openSubmenu();
            return 0;
        }
        if (wp == VK_LEFT) {
            if (parent)
                closeChainFrom();
            return 0;
        }
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE && g_closeDepth == 0 && !closing) {
            HWND other = reinterpret_cast<HWND>(lp);
            if (!chainOwns(other))
                closeChain();
        }
        return 0;
    case WM_DPICHANGED:
        // 显示 DPI 变化（切换分辨率/缩放）：菜单是瞬时 UI，直接关闭，
        // 下次弹出时按新 DPI 重建，避免旧尺寸内容被拉伸
        closeChain();
        return 0;
    case WM_INPUT:
        if (!parent && !closing && g_root == this && isOutsideRawMouseClick(lp))
            PostMessageW(h, kMsgOutsideClick, 0, 0);
        // 必须交给 DefWindowProcW 完成 RIM_INPUT 清理，避免遗留原始输入状态
        break;
    case kMsgOutsideClick:
        if (!closing)
            closeChain();
        return 0;
    case WM_DESTROY: {
        closing = true;
        KillTimer(h, kTimerSubmenu);
        KillTimer(h, kTimerReveal);
        KillTimer(h, kTimerAim);
        if (!parent)
            unregisterRawMouseSink(h);
        releaseDrawingResources();
        if (fmt) {
            fmt->Release();
            fmt = nullptr;
            ellipsisSign.Reset();
        }
        if (this == g_root)
            g_root = nullptr;
        if (parent && parent->child == this)
            parent->child = nullptr;
        hwnd = nullptr;
        return 0;
    }
    }
    return DefWindowProcW(h, msg, wp, lp);
}

void MenuWnd::closeChain() {
    root()->closeAll();
}

void MenuWnd::closeChainFrom() {
    // 关闭自身及其子链（Esc/左键 退回父菜单）
    MenuWnd* p = parent;
    closeAll();
    if (p && p->hwnd)
        SetForegroundWindow(p->hwnd);
}

void MenuWnd::setHoverRow(int row, bool deferSubmenu) {
    if (row == hover && !submenuDeferred)
        return;
    if (row != hover) {
        revealStarted = 0;
        KillTimer(hwnd, kTimerReveal);
        hover = row;
        render();
    }
    KillTimer(hwnd, kTimerSubmenu);
    submenuDeferred = deferSubmenu && child && child->parentRow != row;
    if (submenuDeferred)
        return;
    if (selectable(row) && !items[row].submenu.empty() && (!child || child->parentRow != row))
        SetTimer(hwnd, kTimerSubmenu, kSubmenuDelayMs, nullptr);
    if (!selectable(row) || items[row].submenu.empty())
        closeChildren();
}

bool MenuWnd::aimingAtChild(POINT from, POINT to) const {
    if (!child || !child->hwnd || !hwnd)
        return false;
    RECT self{};
    RECT sub{};
    if (!GetWindowRect(hwnd, &self) || !GetWindowRect(child->hwnd, &sub))
        return false;
    // 子菜单在右侧不足时会翻到父菜单左侧，三角区底边取子菜单靠近父菜单的一侧。
    const bool childOnRight = sub.left >= (self.left + self.right) / 2;
    const LONG nearX = childOnRight ? sub.left : sub.right;
    const POINT apex{from.x + (childOnRight ? -kAimApexSlackPx : kAimApexSlackPx), from.y};
    const POINT top{nearX, sub.top};
    const POINT bottom{nearX, sub.bottom};
    auto cross = [](POINT a, POINT b, POINT p) {
        return static_cast<long long>(b.x - a.x) * (p.y - a.y) -
               static_cast<long long>(b.y - a.y) * (p.x - a.x);
    };
    const long long d1 = cross(apex, top, to);
    const long long d2 = cross(top, bottom, to);
    const long long d3 = cross(bottom, apex, to);
    const bool hasNegative = d1 < 0 || d2 < 0 || d3 < 0;
    const bool hasPositive = d1 > 0 || d2 > 0 || d3 > 0;
    return !(hasNegative && hasPositive);
}

void MenuWnd::openSubmenu(bool animate) {
    if (closing || !hwnd || !selectable(hover) || items[hover].submenu.empty())
        return;
    // 返回同一个父菜单项时复用现有子窗口，不重建或重复播放淡入动画。
    if (child && child->parentRow == hover)
        return;
    submenuDeferred = false;
    KillTimer(hwnd, kTimerAim);
    if (child) {
        closeChildren();
        if (closing || !hwnd || !selectable(hover) || items[hover].submenu.empty())
            return;
    }
    float s = dipScale(GetDpiForWindow(hwnd));
    float y = rowY(hover);
    RECT rc;
    GetWindowRect(hwnd, &rc);
    POINT pt{rc.right, rc.top + static_cast<int>((y - kPadY) * s)};
    MenuWnd* created = createMenuLevel(hwnd, this, items[hover].submenu, nullptr, pt, animate);
    if (created && created->hwnd && !created->closing) {
        child = created;
        SetForegroundWindow(created->hwnd);
    }
}

uint64_t FluentMenu::show(HWND owner, POINT screenPt, std::vector<FluentMenuItem> items,
                          Callback cb, ReorderCallback reorder) {
    dismiss();
    g_root = createMenuLevel(owner, nullptr, std::move(items), &cb, screenPt, true,
                             reorder ? &reorder : nullptr);
    if (!g_root)
        return 0;
    const uint64_t serial = ++g_rootSerial;
    if (g_root && g_root->hwnd) {
        HWND rootHwnd = g_root->hwnd;
        SetForegroundWindow(rootHwnd);
        // 菜单存活期间通过 Raw Input 接收点击；确认根菜单未在切换前台期间关闭再注册。
        if (g_root && g_root->hwnd == rootHwnd)
            registerRawMouseSink(rootHwnd);
    }
    return serial;
}

void FluentMenu::refresh(uint64_t serial, const std::vector<FluentMenuItem>& items) {
    if (!isOpen(serial))
        return;
    auto sameShape = [](const std::vector<FluentMenuItem>& a,
                        const std::vector<FluentMenuItem>& b) {
        if (a.size() != b.size())
            return false;
        for (size_t i = 0; i < a.size(); ++i) {
            if (a[i].separator != b[i].separator ||
                a[i].submenu.empty() != b[i].submenu.empty())
                return false;
        }
        return true;
    };
    const std::vector<FluentMenuItem>* next = &items;
    for (MenuWnd* level = g_root; level && next;) {
        auto levelAlive = level->alive;
        const std::vector<FluentMenuItem>* childItems = nullptr;
        if (level->child && level->child->parentRow >= 0 &&
            level->child->parentRow < static_cast<int>(next->size())) {
            const auto& parentItem = (*next)[level->child->parentRow];
            if (!parentItem.enabled || parentItem.submenu.empty()) {
                level->closeChildren();
                if (!*levelAlive || level->closing)
                    return;
            } else {
                childItems = &parentItem.submenu;
            }
        }
        MenuWnd* nextLevel = level->child;
        auto nextLevelAlive = nextLevel ? nextLevel->alive : std::shared_ptr<bool>{};
        if (sameShape(level->items, *next)) {
            for (size_t i = 0; i < next->size(); ++i) {
                auto& current = level->items[i];
                const auto& updated = (*next)[i];
                current.id = updated.id;
                current.text = updated.text;
                current.icon = updated.icon;
                current.nativeIcon = updated.nativeIcon;
                current.rightText = updated.rightText;
                current.checked = updated.checked;
                current.keepOpen = updated.keepOpen;
                current.enabled = updated.enabled;
                current.submenu = updated.submenu;
            }
            level->releaseNativeIconBitmaps();
            level->rowText.clear();
            level->widenToFit();
            if (!*levelAlive || level->closing || g_rootSerial != serial)
                return;
            level->render();
        }
        if (nextLevel && (!nextLevelAlive || !*nextLevelAlive || nextLevel->closing))
            return;
        level = nextLevel;
        next = childItems;
    }
}

void MenuWnd::widenToFit() {
    if (!hwnd)
        return;
    const auto selfAlive = alive;
    float wDip = kMinWidth;
    measure(renderer.dwrite(), wDip);
    const float s = dipScale(GetDpiForWindow(hwnd));
    RECT rc{};
    GetWindowRect(hwnd, &rc);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
    const int maxNeededPx =
        std::max(1, static_cast<int>(static_cast<float>(mi.rcWork.right - mi.rcWork.left) -
                                     16.0f * s));
    const int needed = std::min(static_cast<int>(std::lround(wDip * s)), maxNeededPx);
    if (needed <= rc.right - rc.left)
        return;
    int left = rc.left;
    if (left + needed > mi.rcWork.right)
        left = std::max<int>(mi.rcWork.left, mi.rcWork.right - needed);
    SetWindowPos(hwnd, nullptr, left, rc.top, needed, rc.bottom - rc.top,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    if (!*selfAlive || closing || !hwnd || !child || !child->hwnd)
        return;
    RECT childRect{};
    GetWindowRect(child->hwnd, &childRect);
    const bool childOnRight = childRect.left >= rc.right - 1;
    const int dx = childOnRight ? (left + needed) - rc.right : left - rc.left;
    if (dx == 0)
        return;
    for (MenuWnd* level = child; level && level->hwnd;) {
        auto levelAlive = level->alive;
        MenuWnd* nextLevel = level->child;
        auto nextLevelAlive = nextLevel ? nextLevel->alive : std::shared_ptr<bool>{};
        RECT r{};
        GetWindowRect(level->hwnd, &r);
        MONITORINFO childMi{sizeof(childMi)};
        GetMonitorInfoW(MonitorFromWindow(level->hwnd, MONITOR_DEFAULTTONEAREST), &childMi);
        const int childW = r.right - r.left;
        const int targetX = std::clamp<int>(
            r.left + dx, childMi.rcWork.left,
            std::max<int>(childMi.rcWork.left, childMi.rcWork.right - childW));
        SetWindowPos(level->hwnd, nullptr, targetX, r.top, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        if (!*levelAlive || level->closing)
            return;
        if (nextLevel && (!nextLevelAlive || !*nextLevelAlive || nextLevel->closing))
            return;
        level = nextLevel;
    }
}

bool FluentMenu::isOpen(uint64_t serial) {
    return g_root && !g_root->closing && serial != 0 && serial == g_rootSerial;
}

void FluentMenu::dismiss() {
    if (g_root)
        g_root->closeAll();
}

} // namespace fluent
