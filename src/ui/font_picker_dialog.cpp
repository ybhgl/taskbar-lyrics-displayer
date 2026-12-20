#include "font_picker_dialog.h"
#include "ui/font_sizes.h"

#include "ui/app_icon.h"
#include "ui/dialog_notify.h"
#include "ui/fluent_chrome.h"
#include "ui/fluent_dialog_surface.h"
#include "ui/fluent_theme.h"
#include "ui/text_edit_buffer.h"

#include <windowsx.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cwctype>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr int kIdFilterEdit = 201;
constexpr int kIdFamilyList = 202;
constexpr int kIdSizeEdit = 203;
constexpr int kIdSizeList = 204;
constexpr int kIdOk = 206;
constexpr int kIdCancel = 207;
constexpr int kIdWeightSlider = 211;
constexpr int kIdItalicToggle = 212;
constexpr int kIdStyleGroup = 213; // 仅界面字体模式

constexpr DWORD kDialogStyle = WS_CAPTION | WS_SYSMENU | WS_THICKFRAME;
constexpr DWORD kDialogExStyle = WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE;
constexpr float kMinClientWidthDip = 520.0f;
constexpr float kMinClientHeightDip = 468.0f;
// 最小尺寸更宽，比例下限保留原设计比例。
constexpr float kAspectWidthDip = 600.0f;
constexpr float kAspectHeightDip = 560.0f;
constexpr UINT_PTR kMotionTimer = 0x4C02;

constexpr float kListRowHeight = 32.0f;
constexpr float kScrollBarWidth = 3.0f;
constexpr float kScrollBarHitWidth = 12.0f;
constexpr float kScrollBarInset = 8.0f;

// 字重滑杆：配置值 100-900，拖动步进 10；方向键半档，Shift 微调一档。
constexpr int kWeightStep = 10;
constexpr int kWeightKeyStep = 50;
constexpr int kWeightFineKeyStep = 10;
constexpr float kWeightTrackHeight = 4.0f;
constexpr float kWeightThumbRadius = 7.0f;
constexpr float kWeightThumbRadiusActive = 8.0f;
constexpr float kWeightLabelWidth = 48.0f;
constexpr float kWeightValueWidth = 64.0f;
constexpr float kItalicToggleWidth = 56.0f;
constexpr float kItalicCircleSize = 16.0f;
constexpr float kItalicTextGap = 8.0f;

constexpr int kSizePresets[] = {8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 20,
                                22, 24, 26, 28, 32, 36, 40, 48};

constexpr fluent::TextEditOptions kFilterEditOptions{
    .digitsOnly = false,
    .decimalOnly = false,
    .printableOnly = true,
    .maxLength = 0,
    .allowUndo = false,
};

constexpr fluent::TextEditOptions kSizeEditOptions{
    .digitsOnly = false,
    .decimalOnly = true,
    .printableOnly = false,
    .maxLength = 0,
    .allowUndo = false,
};

// 界面字体仍沿用四选一样式；歌词字体的加粗已由字重滑杆表达。
const std::array<const wchar_t*, 4>& styleNames() {
    static const std::array<const wchar_t*, 4> names = {L"常规", L"加粗", L"斜体", L"粗斜体"};
    return names;
}

std::wstring lowerOf(const std::wstring& s) {
    std::wstring r = s;
    for (auto& c : r)
        c = static_cast<wchar_t>(std::towlower(c));
    return r;
}

// 字体名比对用的归一化：忽略大小写与空格/连字符/下划线/点，
// 旧配置里的本地化名或全名常和 GetFamilyNames 取到的主名有这些差异。
std::wstring normalizedFamilyName(const std::wstring& name) {
    std::wstring out;
    out.reserve(name.size());
    for (wchar_t ch : name) {
        if (std::iswspace(ch) || ch == L'-' || ch == L'_' || ch == L'.')
            continue;
        out.push_back(static_cast<wchar_t>(std::towlower(ch)));
    }
    return out;
}

struct ScrollBarGeometry {
    float trackTop = 0.0f;
    float thumbHeight = 0.0f;
    float usable = 0.0f;
};

ScrollBarGeometry scrollBarGeometry(float viewHeight, float contentHeight) {
    float trackHeight = std::max(0.0f, viewHeight - kScrollBarInset * 2.0f);
    float thumbHeight = std::min(
        trackHeight, std::max(20.0f, trackHeight * viewHeight / std::max(1.0f, contentHeight)));
    return {kScrollBarInset, thumbHeight, std::max(0.0f, trackHeight - thumbHeight)};
}

float scrollBarThumbY(const ScrollBarGeometry& bar, float scrollY, float maxScroll) {
    if (maxScroll <= 0.0f || bar.usable <= 0.0f)
        return bar.trackTop;
    return bar.trackTop + scrollY / maxScroll * bar.usable;
}

} // namespace

struct FontPickerDialog::Impl {
    struct TextField {
        fluent::TextEditBuffer buffer;
        std::wstring cue;
    };

    HWND hwnd = nullptr;
    HWND notifyHwnd = nullptr; // 关闭时向托盘窗口投递 kMsgDialogClosed
    bool backdrop = false;
    // 关闭收尾期间忽略缩放/DPI 触发的重排，只让窗口先缩到 1×1 再销毁。
    bool closing = false;

    fluent::FluentDialogSurface surface;
    fluent::CompositedScrollView familyScrollView;
    fluent::CompositedScrollView sizeScrollView;
    bool scrollOnlyPaint = false;

    std::wstring initFamily;
    float initSize = fluent::font_sizes::taskbar::pickerInitial;
    LyricFontStyle initStyle = LyricFontStyle::Normal;
    int initWeight = kDefaultFontWeight;
    bool interfaceFont = false;

    TextField filterEdit;
    TextField sizeEdit;
    std::vector<std::wstring> families;
    std::vector<int> filtered;
    std::map<int, IDWriteTextFormat*> familyFormats;
    int familySelected = -1;
    int sizeSelected = -1;
    int weightValue = kDefaultFontWeight;
    bool italic = false;
    int styleSelected = 0; // 仅界面字体模式使用
    bool initialRevealPending = false; // 首帧布局完成后需要把当前字体/字号滚动到中部

    fluent::CaptionBar caption;
    fluent::ControlMotion motion{kMotionTimer};
    D2D1_RECT_F titleRect{};
    D2D1_RECT_F subtitleRect{};
    D2D1_RECT_F filterRect{};
    D2D1_RECT_F weightLabelRect{};
    D2D1_RECT_F weightSliderRect{};
    D2D1_RECT_F weightValueRect{};
    D2D1_RECT_F italicRect{};
    D2D1_RECT_F styleLabelRect{};
    D2D1_RECT_F styleRect{};
    D2D1_RECT_F familyListRect{};
    D2D1_RECT_F sizeEditRect{};
    D2D1_RECT_F sizeListRect{};
    int recommendedSize = 0;
    int suggestedMaxSize = -1;
    float supportedMinSize = fluent::font_sizes::taskbar::minimum;
    float supportedMaxSize = fluent::font_sizes::taskbar::maximum;
    bool sizeAdviceChanged = false;
    D2D1_RECT_F previewRect{};
    D2D1_RECT_F okRect{};
    D2D1_RECT_F cancelRect{};
    std::vector<D2D1_RECT_F> styleOptionRects; // 仅界面字体模式使用

    float familyScroll = 0.0f;
    float sizeScroll = 0.0f;
    int familyWheelAccum = 0;
    int sizeWheelAccum = 0;
    bool scrollDragging = false;
    bool draggingFamily = false;
    bool draggingWeight = false;
    float scrollDragGrabDy = 0.0f;

    int hoverId = 0;
    int hoverRow = -1;
    int hoverOption = -1;
    int pressedId = 0;
    int pressedOption = -1;
    int focusedId = kIdFilterEdit;
    bool focusVisible = false;

    ApplyCallback onApply;
    SizeContextCallback sizeContext;

    ~Impl() {
        for (auto& [_, format] : familyFormats) {
            if (format)
                format->Release();
        }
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
            // 窗口销毁的最后一条消息：清除实例指针，并以真实句柄交给默认处理。
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            return DefWindowProcW(h, msg, wp, lp);
        }
        // WM_DESTROY 已置空实例句柄，其后的残余消息直接以真实句柄交给默认处理。
        if (self && self->hwnd)
            return self->handle(msg, wp, lp);
        return DefWindowProcW(h, msg, wp, lp);
    }

    static bool contains(const D2D1_RECT_F& rect, float x, float y) {
        return x >= rect.left && x <= rect.right && y >= rect.top && y <= rect.bottom;
    }

    static bool isCtrlDown() {
        return (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    }

    static bool isShiftDown() {
        return (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    }

    TextField* editFor(int id) {
        if (id == kIdFilterEdit)
            return &filterEdit;
        if (id == kIdSizeEdit)
            return &sizeEdit;
        return nullptr;
    }

    const TextField* editFor(int id) const {
        if (id == kIdFilterEdit)
            return &filterEdit;
        if (id == kIdSizeEdit)
            return &sizeEdit;
        return nullptr;
    }

    static const fluent::TextEditOptions& editOptionsFor(int id) {
        return id == kIdSizeEdit ? kSizeEditOptions : kFilterEditOptions;
    }

    void editChanged(int id) {
        if (id == kIdFilterEdit)
            rebuildFamilyList(filterEdit.buffer.text);
        surface.invalidate();
    }

    bool handleEditKey(WPARAM key) {
        TextField* field = editFor(focusedId);
        if (!field)
            return false;
        bool modified = false;
        if (!field->buffer.handleKey(hwnd, key, isCtrlDown(), isShiftDown(),
                                     editOptionsFor(focusedId), &modified))
            return false;
        if (modified)
            editChanged(focusedId);
        else
            surface.invalidate();
        return true;
    }

    bool handleCharacter(wchar_t character) {
        TextField* field = editFor(focusedId);
        if (!field || character < L' ' || character == 0x7f)
            return false;
        if (field->buffer.replaceSelection(std::wstring(1, character), editOptionsFor(focusedId)))
            editChanged(focusedId);
        return true;
    }

    void enumerateFonts() {
        families.clear();
        for (auto& [_, format] : familyFormats) {
            if (format)
                format->Release();
        }
        familyFormats.clear();

        IDWriteFactory* dw = nullptr;
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown**>(&dw))) ||
            !dw)
            return;
        IDWriteFontCollection* collection = nullptr;
        if (SUCCEEDED(dw->GetSystemFontCollection(&collection, FALSE)) && collection) {
            const UINT32 count = collection->GetFontFamilyCount();
            for (UINT32 i = 0; i < count; ++i) {
                IDWriteFontFamily* family = nullptr;
                if (FAILED(collection->GetFontFamily(i, &family)) || !family)
                    continue;
                IDWriteLocalizedStrings* names = nullptr;
                if (SUCCEEDED(family->GetFamilyNames(&names)) && names) {
                    UINT32 index = 0;
                    BOOL exists = FALSE;
                    if (FAILED(names->FindLocaleName(L"zh-cn", &index, &exists)) || !exists) {
                        if (FAILED(names->FindLocaleName(L"en-us", &index, &exists)) || !exists)
                            index = 0;
                    }
                    UINT32 length = 0;
                    names->GetStringLength(index, &length);
                    std::wstring name(length + 1, L'\0');
                    names->GetString(index, name.data(), length + 1);
                    name.resize(length);
                    if (!name.empty())
                        families.push_back(std::move(name));
                    names->Release();
                }
                family->Release();
            }
            collection->Release();
        }
        dw->Release();
        std::sort(families.begin(), families.end());
        families.erase(std::unique(families.begin(), families.end()), families.end());
    }

    void createControls() {
        filterEdit.cue = L"输入以筛选字体";
        sizeEdit.cue = L"字号";
        filterEdit.buffer.reset();

        wchar_t buf[32];
        swprintf_s(buf, L"%g", static_cast<double>(initSize));
        sizeEdit.buffer.reset(buf, false);

        familySelected = -1;
        sizeSelected = -1;
        styleSelected = static_cast<int>(initStyle);
        weightValue = clampFontWeight(initWeight);
        italic = isItalicFontStyle(initStyle);
        focusedId = kIdFilterEdit;
        focusVisible = false;
        familyScroll = 0.0f;
        sizeScroll = 0.0f;
        familyScrollView.setOffset(0.0f);
        sizeScrollView.setOffset(0.0f);
        familyWheelAccum = 0;
        sizeWheelAccum = 0;
        rebuildFamilyList(L"");
        syncSizeListSelection();
    }

    void rebuildFamilyList(const std::wstring& filter) {
        const std::wstring previous = currentFamily();
        const std::wstring loweredFilter = lowerOf(filter);
        filtered.clear();
        for (int i = 0; i < static_cast<int>(families.size()); ++i) {
            if (loweredFilter.empty() ||
                lowerOf(families[i]).find(loweredFilter) != std::wstring::npos)
                filtered.push_back(i);
        }

        familySelected = -1;
        const std::wstring wanted = normalizedFamilyName(previous);
        if (!wanted.empty()) {
            for (int i = 0; i < static_cast<int>(filtered.size()); ++i) {
                if (normalizedFamilyName(families[filtered[i]]) == wanted) {
                    familySelected = i;
                    break;
                }
            }
            // 归一化后仍对不上时，先找前缀一致、再找包含关系，最后才退回第一行。
            for (int pass = 0; pass < 2 && familySelected < 0; ++pass) {
                for (int i = 0; i < static_cast<int>(filtered.size()); ++i) {
                    const std::wstring candidate = normalizedFamilyName(families[filtered[i]]);
                    const bool hit = pass == 0 ? candidate.starts_with(wanted)
                                               : candidate.find(wanted) != std::wstring::npos;
                    if (hit) {
                        familySelected = i;
                        break;
                    }
                }
            }
        }
        if (familySelected < 0 && !filtered.empty())
            familySelected = 0;
        familyScroll = 0.0f;
        familyScrollView.setOffset(0.0f);
        // 布局尚未完成时先记下来，等 layout() 拿到真实高度再定位，避免按空矩形计算滚动量。
        if (listsLaidOut())
            centerRow(true, familySelected);
        else
            initialRevealPending = true;
    }

    std::wstring currentFamily() const {
        if (familySelected >= 0 && familySelected < static_cast<int>(filtered.size()))
            return families[filtered[familySelected]];
        return initFamily;
    }

    float currentSize() const {
        if (interfaceFont)
            return initSize;
        try {
            const float size = std::stof(sizeEdit.buffer.text);
            return std::isfinite(size) ? std::clamp(size, 4.0f, 96.0f) : initSize;
        } catch (...) {
            return initSize;
        }
    }

    LyricFontStyle currentStyle() const {
        // 歌词字体只有斜体一个样式位（加粗已由字重表达）；界面字体仍取四选一结果。
        if (!interfaceFont)
            return italic ? LyricFontStyle::Italic : LyricFontStyle::Normal;
        if (styleSelected < 0 || styleSelected >= static_cast<int>(styleNames().size()))
            return initStyle;
        return static_cast<LyricFontStyle>(styleSelected);
    }

    std::wstring weightText() const {
        return std::to_wstring(weightValue) + L" " + fontWeightName(weightValue);
    }

    // 预览取主歌词的基准字重（400 平移后即用户值）；界面字体仍按样式换算。
    int currentWeight() const {
        return interfaceFont ? legacyFontStyleWeight(currentStyle()) : weightValue;
    }

    float weightTrackLeft() const { return weightSliderRect.left + kWeightThumbRadiusActive; }

    float weightTrackRight() const { return weightSliderRect.right - kWeightThumbRadiusActive; }

    // 点击/拖动位置换算为步进 10 的字重，保证滑杆不会落在无意义的奇数上。
    int weightAtX(float x) const {
        const float left = weightTrackLeft();
        const float right = weightTrackRight();
        if (right <= left)
            return weightValue;
        const float t = std::clamp((x - left) / (right - left), 0.0f, 1.0f);
        const int steps = static_cast<int>(std::lround(
            t * (kMaximumFontWeight - kMinimumFontWeight) / kWeightStep));
        return clampFontWeight(kMinimumFontWeight + steps * kWeightStep);
    }

    void setWeight(int weight) {
        weight = clampFontWeight(weight);
        if (weight == weightValue)
            return;
        weightValue = weight;
        surface.invalidate();
    }

    void toggleItalic() {
        italic = !italic;
        surface.invalidate();
    }

    void syncSizeListSelection() {
        const int rounded = static_cast<int>(currentSize() + 0.5f);
        sizeSelected = -1;
        for (int i = 0; i < static_cast<int>(_countof(kSizePresets)); ++i) {
            if (kSizePresets[i] == rounded) {
                sizeSelected = i;
                break;
            }
        }
        ensureVisible(false, sizeSelected);
    }

    float listContentHeight(bool family) const {
        const int count = family ? static_cast<int>(filtered.size())
                                 : static_cast<int>(_countof(kSizePresets));
        return count * kListRowHeight;
    }

    const D2D1_RECT_F& listRect(bool family) const {
        return family ? familyListRect : sizeListRect;
    }

    float& listScroll(bool family) {
        return family ? familyScroll : sizeScroll;
    }

    const float& listScroll(bool family) const {
        return family ? familyScroll : sizeScroll;
    }

    float listMaxScroll(bool family) const {
        const auto& rect = listRect(family);
        return std::max(0.0f, listContentHeight(family) - (rect.bottom - rect.top));
    }

    void clampScroll(bool family) {
        listScroll(family) = std::clamp(listScroll(family), 0.0f, listMaxScroll(family));
    }

    void ensureVisible(bool family, int row) {
        if (row < 0)
            return;
        const auto& rect = listRect(family);
        const float viewHeight = rect.bottom - rect.top;
        const float top = row * kListRowHeight;
        const float bottom = top + kListRowHeight;
        float& scroll = listScroll(family);
        if (top < scroll)
            scroll = top;
        else if (bottom > scroll + viewHeight)
            scroll = bottom - viewHeight;
        clampScroll(family);
    }

    bool listsLaidOut() const {
        return familyListRect.bottom > familyListRect.top &&
               familyListRect.right > familyListRect.left;
    }

    // 打开窗口时把当前字体/字号放到列表中部，比贴边更接近“定位到当前位置”。
    void centerRow(bool family, int row) {
        if (row < 0)
            return;
        const auto& rect = listRect(family);
        const float viewHeight = rect.bottom - rect.top;
        if (viewHeight <= 0.0f)
            return;
        float& scroll = listScroll(family);
        scroll = row * kListRowHeight - (viewHeight - kListRowHeight) * 0.5f;
        clampScroll(family);
    }

    int rowAt(bool family, float x, float y) const {
        const auto& rect = listRect(family);
        if (!contains(rect, x, y))
            return -1;
        const float localY = y - rect.top + listScroll(family);
        const int row = static_cast<int>(localY / kListRowHeight);
        const int count = family ? static_cast<int>(filtered.size())
                                 : static_cast<int>(_countof(kSizePresets));
        return row >= 0 && row < count ? row : -1;
    }

    void invalidateListScroll(bool family, bool redraw) {
        const auto& rect = listRect(family);
        const float scale = surface.dipScale();
        const RECT dirty{
            static_cast<LONG>(std::floor((redraw ? rect.left : rect.right - kScrollBarHitWidth) * scale)),
            static_cast<LONG>(std::floor(rect.top * scale)),
            static_cast<LONG>(std::ceil(rect.right * scale)),
            static_cast<LONG>(std::ceil(rect.bottom * scale))};
        surface.invalidate(&dirty);
    }

    void scrollBy(bool family, int delta) {
        auto& view = family ? familyScrollView : sizeScrollView;
        view.scrollBy(-static_cast<float>(delta) / WHEEL_DELTA * 3.0f * kListRowHeight);
    }

    bool listHasScroll(bool family) const {
        return listContentHeight(family) > listRect(family).bottom - listRect(family).top;
    }

    bool isScrollBarHit(bool family, float x) const {
        const auto& rect = listRect(family);
        return listHasScroll(family) && x >= rect.right - kScrollBarHitWidth;
    }

    int styleOptionAt(float x, float y) const {
        for (int i = 0; i < static_cast<int>(styleOptionRects.size()); ++i) {
            if (contains(styleOptionRects[i], x, y))
                return i;
        }
        return -1;
    }

    IDWriteTextFormat* familyFormat(IDWriteFactory* dw, int familyIndex) {
        auto it = familyFormats.find(familyIndex);
        if (it != familyFormats.end())
            return it->second;
        if (!dw || familyIndex < 0 || familyIndex >= static_cast<int>(families.size()))
            return nullptr;

        IDWriteTextFormat* format = nullptr;
        if (FAILED(dw->CreateTextFormat(families[familyIndex].c_str(), nullptr,
                                         DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                         DWRITE_FONT_STRETCH_NORMAL, fluent::font_sizes::fontPicker::familySample, L"zh-cn", &format)) ||
            !format)
            return nullptr;
        fluent::applyUiFontFallback(format);
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        familyFormats.emplace(familyIndex, format);
        return format;
    }

    void drawTextField(fluent::FluentDialogSurface::Painter& painter,
                       const D2D1_RECT_F& rect, const TextField& field, int id) {
        const auto& p = fluent::palette();
        const bool focused = focusedId == id;
        painter.fillRoundRect(p.cardFill, rect, fluent::metrics::controlRadius);
        painter.strokeRoundRect(p.controlStroke, rect, 1.0f, fluent::metrics::controlRadius);

        const float underlineHeight = focused ? 2.0f : 1.0f;
        if (auto* br = painter.brush(focused ? p.accent : p.textSecondary)) {
            painter.target()->FillRectangle(
                D2D1::RectF(rect.left + 1.0f, rect.bottom - underlineHeight, rect.right - 1.0f,
                            rect.bottom),
                br);
        }

        auto* format = painter.textFormat(fluent::font_sizes::label, 400, false, true);
        if (!format)
            return;
        const D2D1_RECT_F textRect = D2D1::RectF(rect.left + 12.0f, rect.top,
                                                 rect.right - 12.0f, rect.bottom);
        const size_t selStart = field.buffer.selectionStart();
        const size_t selEnd = field.buffer.selectionEnd();
        if (!field.buffer.text.empty() && selStart != selEnd) {
            const std::wstring before = field.buffer.text.substr(0, selStart);
            const std::wstring selected = field.buffer.text.substr(selStart, selEnd - selStart);
            const float left = textRect.left + painter.measureTextWidth(before, format);
            const float right = std::min(textRect.right,
                                         left + painter.measureTextWidth(selected, format));
            if (right > left)
                painter.target()->FillRectangle(
                    D2D1::RectF(left, textRect.top + 6.0f, right, textRect.bottom - 6.0f),
                    painter.brush(p.listSelected));
        }

        if (field.buffer.text.empty())
            painter.drawText(field.cue, format, textRect, p.textSecondary);
        else
            painter.drawText(field.buffer.text, format, textRect, p.text);

        if (focused) {
            const std::wstring before = field.buffer.text.substr(0, field.buffer.caret);
            const float caretX = std::clamp(textRect.left + painter.measureTextWidth(before, format),
                                            textRect.left, textRect.right - 1.0f);
            if (auto* br = painter.brush(p.accent))
                painter.target()->FillRectangle(
                    D2D1::RectF(caretX, textRect.top + 7.0f, caretX + 1.0f,
                                textRect.bottom - 7.0f),
                    br);
        }
    }

    void drawStyleGroup(fluent::FluentDialogSurface::Painter& painter) {
        auto* format = painter.textFormat(fluent::font_sizes::label, 600, false, true);
        if (!format)
            return;
        // 样式以分段选择器呈现；各段宽度按最长的样式名统一。
        const auto& names = styleNames();
        std::vector<std::wstring> options(names.begin(), names.end());
        float optionW = 72.0f;
        for (const auto& option : options)
            optionW = std::max(optionW, std::ceil(painter.measureTextWidth(option, format)) + 28.0f);
        const D2D1_RECT_F track = D2D1::RectF(
            styleRect.left, styleRect.top,
            std::min(styleRect.right, styleRect.left + optionW * static_cast<float>(options.size())),
            styleRect.bottom);
        styleOptionRects.clear();
        for (size_t i = 0; i < options.size(); ++i)
            styleOptionRects.push_back(fluent::segmentedOptionRect(track, options.size(), i));
        fluent::SegmentedState state;
        state.selected = styleSelected;
        state.position = motion.segmentPosition(kIdStyleGroup, styleSelected);
        state.pressed = pressedId == kIdStyleGroup ? pressedOption : -1;
        state.focused = focusedId == kIdStyleGroup && focusVisible;
        fluent::drawSegmented(painter, track, options, state, [this](int option) {
            return motion.hover(kIdStyleGroup, option);
        });
    }

    void drawWeightRow(fluent::FluentDialogSurface::Painter& painter) {
        const auto& p = fluent::palette();
        auto* format = painter.textFormat(fluent::font_sizes::label, 400, false, true);
        if (!format)
            return;

        painter.drawText(L"字重", format, weightLabelRect, p.textSecondary);

        const float cy = (weightSliderRect.top + weightSliderRect.bottom) * 0.5f;
        const float left = weightTrackLeft();
        const float right = weightTrackRight();
        const float fraction = (weightValue - kMinimumFontWeight) /
                               static_cast<float>(kMaximumFontWeight - kMinimumFontWeight);
        const float thumbX = left + std::max(0.0f, right - left) * fraction;
        const float trackTop = cy - kWeightTrackHeight * 0.5f;
        const float trackBottom = cy + kWeightTrackHeight * 0.5f;

        painter.fillRoundRect(p.controlStroke,
                              D2D1::RectF(left, trackTop, right, trackBottom),
                              kWeightTrackHeight * 0.5f);
        if (thumbX > left)
            painter.fillRoundRect(p.accent,
                                  D2D1::RectF(left, trackTop, thumbX, trackBottom),
                                  kWeightTrackHeight * 0.5f);

        const bool active = draggingWeight || hoverId == kIdWeightSlider;
        const float radius = active ? kWeightThumbRadiusActive : kWeightThumbRadius;
        painter.target()->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumbX, cy), radius, radius),
                                      painter.brush(draggingWeight ? p.accentPressed
                                                   : active          ? p.accentHover
                                                                     : p.accent));

        painter.drawText(weightText(), format, weightValueRect, p.text);

        // 斜体与字重共用一行，选中态沿用原样式组的实心圆。
        const float textLeft = italicRect.left + kItalicCircleSize + kItalicTextGap;
        const float textWidth = painter.measureTextWidth(L"斜体", format);
        const D2D1_ELLIPSE circle{D2D1::Point2F(italicRect.left + kItalicCircleSize * 0.5f, cy),
                                  kItalicCircleSize * 0.5f, kItalicCircleSize * 0.5f};
        const bool italicHover = hoverId == kIdItalicToggle;
        const bool italicPressed = pressedId == kIdItalicToggle;
        if (italic) {
            painter.target()->FillEllipse(
                circle,
                painter.brush(italicHover || italicPressed ? p.accentHover : p.accent));
            painter.target()->FillEllipse(D2D1::Ellipse(circle.point, 4.0f, 4.0f),
                                          painter.brush(p.textOnAccent));
        } else {
            if (italicHover)
                painter.target()->FillEllipse(circle, painter.brush(p.listHover));
            painter.target()->DrawEllipse(circle, painter.brush(p.textSecondary),
                                          italicPressed ? 1.5f : 1.0f);
        }
        painter.drawText(L"斜体", format,
                         D2D1::RectF(textLeft, italicRect.top, textLeft + textWidth + 1.0f,
                                     italicRect.bottom),
                         p.text);

        if (focusVisible && focusedId == kIdWeightSlider) {
            painter.strokeRoundRect(
                p.accent,
                D2D1::RectF(weightSliderRect.left, weightSliderRect.top + 4.0f,
                            weightSliderRect.right, weightSliderRect.bottom - 4.0f),
                1.5f, fluent::metrics::controlRadius);
        } else if (focusVisible && focusedId == kIdItalicToggle) {
            painter.strokeRoundRect(
                p.accent,
                D2D1::RectF(italicRect.left + 1.5f, italicRect.top + 1.5f, italicRect.right - 1.5f,
                            italicRect.bottom - 1.5f),
                1.5f, std::max(1.0f, fluent::metrics::controlRadius - 1.0f));
        }
    }

    void drawList(fluent::FluentDialogSurface::Painter& painter, bool family) {
        const auto& p = fluent::palette();
        const auto& rect = listRect(family);
        const float height = rect.bottom - rect.top;
        float& scroll = listScroll(family);
        clampScroll(family);

        painter.fillRoundRect(p.cardFill, rect, fluent::metrics::cardRadius);
        painter.strokeRoundRect(p.cardStroke, rect, 1.0f, fluent::metrics::cardRadius);
        if (focusedId == (family ? kIdFamilyList : kIdSizeList) && focusVisible) {
            painter.strokeRoundRect(
                p.accent,
                D2D1::RectF(rect.left + 1.5f, rect.top + 1.5f, rect.right - 1.5f,
                            rect.bottom - 1.5f),
                1.5f, fluent::metrics::cardRadius - 1.0f);
        }

        auto& view = family ? familyScrollView : sizeScrollView;
        view.layout(D2D1::RectF(rect.left + 2.0f, rect.top + 2.0f,
                                rect.right - kScrollBarHitWidth, rect.bottom - 2.0f),
                    std::max(0.0f, listContentHeight(family) - 4.0f), surface.dpi());
        if (!view.animating())
            view.setOffset(scroll);
        scroll = view.offset();
        view.paint([&](fluent::FluentDialogSurface::Painter& painter,
                       const D2D1_RECT_F& paintBounds, float position) {
        painter.fillRoundRect(p.cardFill, paintBounds, 0.0f);
        const int count = family ? static_cast<int>(filtered.size())
                                 : static_cast<int>(_countof(kSizePresets));
        for (int i = 0; i < count; ++i) {
            const float y = rect.top + i * kListRowHeight - position;
            const D2D1_RECT_F rowRect = D2D1::RectF(rect.left, y, rect.right, y + kListRowHeight);
            if (rowRect.bottom < paintBounds.top || rowRect.top > paintBounds.bottom)
                continue;
            const bool selected = i == (family ? familySelected : sizeSelected);
            const bool hovered = hoverId == (family ? kIdFamilyList : kIdSizeList) &&
                                 hoverRow == i;
            const wchar_t* sizeLabel = nullptr;
            D2D1_COLOR_F ratingFill{};
            D2D1_COLOR_F ratingText = p.textSecondary;
            if (!family && !interfaceFont) {
                const int size = kSizePresets[i];
                const bool dark = fluent::isDarkMode();
                if (size < supportedMinSize || size > supportedMaxSize ||
                    (suggestedMaxSize >= 0 && size > suggestedMaxSize)) {
                    sizeLabel = L"影响显示效果";
                    ratingFill = D2D1::ColorF(0.90f, 0.28f, 0.32f, 0.14f);
                    ratingText = dark ? D2D1::ColorF(1.0f, 0.64f, 0.66f)
                                      : D2D1::ColorF(0.66f, 0.14f, 0.18f);
                } else if (size == suggestedMaxSize) {
                    sizeLabel = L"建议最大值";
                    ratingFill = D2D1::ColorF(0.97f, 0.74f, 0.15f, 0.20f);
                    ratingText = dark ? D2D1::ColorF(1.0f, 0.83f, 0.42f)
                                      : D2D1::ColorF(0.53f, 0.36f, 0.03f);
                } else if (size == recommendedSize) {
                    sizeLabel = L"推荐";
                    ratingFill = D2D1::ColorF(0.23f, 0.70f, 0.38f, 0.15f);
                    ratingText = dark ? D2D1::ColorF(0.57f, 0.88f, 0.65f)
                                      : D2D1::ColorF(0.12f, 0.43f, 0.22f);
                }
            }
            if (sizeLabel) {
                if (selected || hovered)
                    ratingFill.a += selected ? 0.08f : 0.04f;
                painter.fillRoundRect(ratingFill,
                    D2D1::RectF(rect.left + 4.0f, y + 2.0f, rect.right - 4.0f,
                                y + kListRowHeight - 2.0f));
            } else if (selected)
                painter.fillRoundRect(
                    p.listSelected,
                    D2D1::RectF(rect.left + 4.0f, y + 2.0f, rect.right - 4.0f,
                                y + kListRowHeight - 2.0f));
            else if (hovered)
                painter.fillRoundRect(
                    p.listHover,
                    D2D1::RectF(rect.left + 4.0f, y + 2.0f, rect.right - 4.0f,
                                y + kListRowHeight - 2.0f));
            if (selected)
                painter.fillRoundRect(
                    p.accent,
                    D2D1::RectF(rect.left + 7.0f, y + kListRowHeight * 0.5f - 8.0f,
                                rect.left + 10.0f, y + kListRowHeight * 0.5f + 8.0f),
                    1.5f);

            if (family) {
                const int familyIndex = filtered[i];
                if (auto* format = familyFormat(painter.dwrite(), familyIndex))
                    painter.drawTrimmedText(families[familyIndex], format,
                                            D2D1::RectF(rect.left + 16.0f, y,
                                                        rect.right - 12.0f,
                                                        y + kListRowHeight),
                                            p.text);
            } else {
                float numberRight = rect.right - 18.0f;
                if (sizeLabel) {
                    auto* labelFormat = painter.textFormat(fluent::font_sizes::smallText, 400, false, true);
                    const float labelWidth = painter.measureTextWidth(sizeLabel, labelFormat);
                    numberRight -= labelWidth + 8.0f;
                    painter.drawText(sizeLabel, labelFormat,
                        D2D1::RectF(rect.right - 18.0f - labelWidth, y,
                                    rect.right - 18.0f, y + kListRowHeight), ratingText);
                }
                painter.drawText(std::to_wstring(kSizePresets[i]),
                                 painter.textFormat(fluent::font_sizes::label, 400, false, true),
                                 D2D1::RectF(rect.left + 16.0f, y, numberRight,
                                             y + kListRowHeight),
                                 p.text);
            }
        }

        }, !scrollOnlyPaint || (!family && sizeAdviceChanged));
        const float contentHeight = listContentHeight(family);
        if (contentHeight > height && height > 0.0f) {
            const auto bar = scrollBarGeometry(height, contentHeight);
            const float thumbY = rect.top + scrollBarThumbY(bar, scroll, listMaxScroll(family));
            painter.fillRoundRect(
                p.textSecondary,
                D2D1::RectF(rect.right - kScrollBarInset - kScrollBarWidth, thumbY,
                            rect.right - kScrollBarInset, thumbY + bar.thumbHeight),
                kScrollBarWidth * 0.5f);
        }
    }

    void updateSizeAdvice(fluent::FluentDialogSurface::Painter& painter, IDWriteTextFormat* format) {
        const auto contexts = sizeContext ? sizeContext() : std::vector<LyricFontSizeContext>{};
        if (contexts.empty() || !format || !painter.dwrite())
            return;
        IDWriteTextLayout* sample = nullptr;
        if (FAILED(painter.dwrite()->CreateTextLayout(
                L"永Ag", 3, format, 4096.0f, 4096.0f, &sample)))
            return;
        DWRITE_TEXT_METRICS metrics{};
        const bool measured = SUCCEEDED(sample->GetMetrics(&metrics));
        sample->Release();
        if (!measured || metrics.height <= 0.0f || currentSize() <= 0.0f)
            return;
        const float lineRatio = metrics.height / currentSize();
        for (const auto& context : contexts) {
            supportedMinSize = std::max(supportedMinSize, context.minSize);
            supportedMaxSize = std::min(supportedMaxSize, context.maxSize);
        }
        suggestedMaxSize = 0;
        for (int size = static_cast<int>(std::ceil(supportedMinSize));
             size <= static_cast<int>(std::floor(supportedMaxSize)); ++size) {
            bool fits = true;
            for (const auto& context : contexts) {
                float needed = lineRatio * size * (context.mainScale + context.extraScale)
                               + context.gapDip;
                if (context.star) {
                    const float headroom = 2.0f * std::clamp(size * 0.40f, 5.5f, 8.5f)
                                           + 1.25f + 3.0f;
                    needed += std::max(headroom, 2.0f * (headroom - 8.0f));
                }
                fits = fits && needed <= context.availableDip;
            }
            if (fits)
                suggestedMaxSize = size;
        }
        if (suggestedMaxSize > 0)
            recommendedSize = std::max(static_cast<int>(std::ceil(supportedMinSize)),
                static_cast<int>(std::floor(suggestedMaxSize * 0.85f)));
    }

    void drawPreview(fluent::FluentDialogSurface::Painter& painter) {
        recommendedSize = 0;
        suggestedMaxSize = -1;
        supportedMinSize = fluent::font_sizes::taskbar::minimum;
        supportedMaxSize = fluent::font_sizes::taskbar::maximum;
        const auto& p = fluent::palette();
        painter.fillRoundRect(p.cardFill, previewRect, fluent::metrics::cardRadius);
        painter.strokeRoundRect(p.cardStroke, previewRect, 1.0f, fluent::metrics::cardRadius);

        const std::wstring family = currentFamily();
        if (family.empty() || currentSize() <= 0.0f || !painter.dwrite())
            return;

        IDWriteTextFormat* format = nullptr;
        if (SUCCEEDED(painter.dwrite()->CreateTextFormat(
                family.c_str(), nullptr, dwriteWeightOf(currentWeight()), dwriteStyleOf(currentStyle()),
                DWRITE_FONT_STRETCH_NORMAL, currentSize(), L"zh-cn", &format)) &&
            format) {
            fluent::applyUiFontFallback(format);
            if (!interfaceFont)
                updateSizeAdvice(painter, format);
            format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            painter.drawText(L"AaBb 永字八法 0123", format,
                             D2D1::RectF(previewRect.left + 12.0f, previewRect.top,
                                         previewRect.right - 12.0f, previewRect.bottom),
                             p.text);
            format->Release();
        }
    }

    void drawButton(fluent::FluentDialogSurface::Painter& painter,
                    const D2D1_RECT_F& rect, const wchar_t* text, bool accent, int id) {
        const D2D1_COLOR_F textColor =
            fluent::drawButtonFace(painter, rect, accent, true, motion.hover(id), pressedId == id,
                                   focusedId == id && focusVisible);
        painter.drawText(text, painter.textFormat(fluent::font_sizes::button, 400, true, true),
                         D2D1::RectF(rect.left + 4.0f, rect.top, rect.right - 4.0f, rect.bottom),
                         textColor);
    }

    void paint(fluent::FluentDialogSurface::Painter& painter, float, float) {
        // 首次定位必须放在 WM_SIZE 之后：WM_SIZE 会用滚动视图的 offset 回写滚动值，
        // 而视图在首次绘制前尚未布局，offset 仍是 0，提前居中会被它冲掉。
        if (initialRevealPending && listsLaidOut()) {
            initialRevealPending = false;
            centerRow(true, familySelected);
            centerRow(false, sizeSelected);
        }
        const auto& p = fluent::palette();
        painter.drawText(interfaceFont ? L"界面字体" : L"选择字体",
                         painter.textFormat(fluent::font_sizes::title, 600), titleRect, p.text);
        painter.drawText(interfaceFont ? L"选择字体、粗细和斜体并实时预览"
                                      : L"搜索字体、字号与字重并实时预览",
                         painter.textFormat(fluent::font_sizes::label, 400),
                         subtitleRect, p.textSecondary);
        drawTextField(painter, filterRect, filterEdit, kIdFilterEdit);
        if (interfaceFont) {
            painter.drawText(L"样式",
                             painter.textFormat(fluent::font_sizes::label, 400, false, true),
                             styleLabelRect, p.textSecondary);
            drawStyleGroup(painter);
        } else {
            drawWeightRow(painter);
        }
        const int previousRecommended = recommendedSize;
        const int previousMaximum = suggestedMaxSize;
        const float previousMin = supportedMinSize;
        const float previousMax = supportedMaxSize;
        drawPreview(painter);
        sizeAdviceChanged = previousRecommended != recommendedSize || previousMaximum != suggestedMaxSize ||
                            previousMin != supportedMinSize || previousMax != supportedMaxSize;
        drawList(painter, true);
        if (!interfaceFont) {
            drawTextField(painter, sizeEditRect, sizeEdit, kIdSizeEdit);
            drawList(painter, false);
        }
        drawButton(painter, okRect, L"确定", true, kIdOk);
        drawButton(painter, cancelRect, L"取消", false, kIdCancel);
        caption.paint(painter);
    }

    int hitTest(float x, float y, int* row = nullptr, int* option = nullptr) const {
        if (row)
            *row = -1;
        if (option)
            *option = -1;
        if (contains(filterRect, x, y))
            return kIdFilterEdit;
        if (contains(familyListRect, x, y)) {
            if (row)
                *row = rowAt(true, x, y);
            return kIdFamilyList;
        }
        if (interfaceFont) {
            if (contains(styleRect, x, y)) {
                if (option)
                    *option = styleOptionAt(x, y);
                return kIdStyleGroup;
            }
        } else {
            if (contains(weightSliderRect, x, y))
                return kIdWeightSlider;
            if (contains(italicRect, x, y))
                return kIdItalicToggle;
        }
        if (!interfaceFont && contains(sizeEditRect, x, y))
            return kIdSizeEdit;
        if (!interfaceFont && contains(sizeListRect, x, y)) {
            if (row)
                *row = rowAt(false, x, y);
            return kIdSizeList;
        }
        if (contains(okRect, x, y))
            return kIdOk;
        if (contains(cancelRect, x, y))
            return kIdCancel;
        return 0;
    }

    std::vector<int> focusOrder() const {
        if (interfaceFont)
            return {kIdFilterEdit, kIdFamilyList, kIdStyleGroup, kIdOk, kIdCancel};
        return {kIdFilterEdit, kIdFamilyList, kIdWeightSlider, kIdItalicToggle, kIdSizeEdit,
                kIdSizeList, kIdOk, kIdCancel};
    }

    void focusStep(int direction) {
        const auto order = focusOrder();
        auto it = std::find(order.begin(), order.end(), focusedId);
        int index = it == order.end() ? (direction > 0 ? -1 : 0)
                                      : static_cast<int>(it - order.begin());
        index = (index + direction + static_cast<int>(order.size())) %
                static_cast<int>(order.size());
        focusedId = order[index];
        focusVisible = true;
        surface.invalidate();
    }

    void selectFamily(int row) {
        if (row < 0 || row >= static_cast<int>(filtered.size()))
            return;
        familySelected = row;
        ensureVisible(true, familySelected);
        surface.invalidate();
    }

    void selectSize(int row) {
        if (row < 0 || row >= static_cast<int>(_countof(kSizePresets)))
            return;
        sizeSelected = row;
        sizeEdit.buffer.reset(std::to_wstring(kSizePresets[row]), false);
        ensureVisible(false, sizeSelected);
        surface.invalidate();
    }

    void selectStyle(int option) {
        if (option < 0 || option >= static_cast<int>(styleNames().size()))
            return;
        if (option != styleSelected)
            motion.beginSegment(kIdStyleGroup,
                                motion.segmentPosition(kIdStyleGroup, styleSelected), option);
        styleSelected = option;
        surface.invalidate();
    }

    bool beginScrollDrag(bool family, float x, float y) {
        if (!isScrollBarHit(family, x))
            return false;
        const auto& rect = listRect(family);
        const float viewHeight = rect.bottom - rect.top;
        const float contentHeight = listContentHeight(family);
        const auto bar = scrollBarGeometry(viewHeight, contentHeight);
        const float thumbY = rect.top + scrollBarThumbY(bar, listScroll(family),
                                                        listMaxScroll(family));
        if (y >= thumbY && y <= thumbY + bar.thumbHeight) {
            scrollDragging = true;
            draggingFamily = family;
            scrollDragGrabDy = y - thumbY;
            SetCapture(hwnd);
        } else {
            float& scroll = listScroll(family);
            scroll = std::clamp(scroll + (y < thumbY ? -viewHeight : viewHeight), 0.0f,
                                listMaxScroll(family));
            surface.invalidate();
        }
        return true;
    }

    void updateScrollDrag(float y) {
        if (!scrollDragging)
            return;
        const auto& rect = listRect(draggingFamily);
        const float viewHeight = rect.bottom - rect.top;
        const float contentHeight = listContentHeight(draggingFamily);
        const auto bar = scrollBarGeometry(viewHeight, contentHeight);
        if (bar.usable > 0.0f) {
            const float localY = y - rect.top;
            listScroll(draggingFamily) = std::clamp(
                (localY - bar.trackTop - scrollDragGrabDy) / bar.usable *
                    listMaxScroll(draggingFamily),
                0.0f, listMaxScroll(draggingFamily));
        }
        surface.invalidate();
    }

    void applyAndClose() {
        if (onApply)
            onApply(currentFamily(), currentSize(), currentStyle(), currentWeight());
        destroy();
    }

    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp) {
        if (LRESULT result = 0; caption.handle(msg, wp, lp, result))
            return result;
        switch (msg) {
        case WM_TIMER:
            if (motion.onTimer(wp))
                return 0;
            if (familyScrollView.tick(wp) || sizeScrollView.tick(wp))
                return 0;
            break;
        case WM_CREATE:
            backdrop = fluent::styleDialogWindow(hwnd);
            surface.initialize(hwnd, backdrop);
            if (!familyScrollView.create(hwnd, 0x6201, [this](float position, bool redraw) {
                    familyScroll = position;
                    invalidateListScroll(true, redraw);
                }) ||
                (!interfaceFont && !sizeScrollView.create(hwnd, 0x6202, [this](float position, bool redraw) {
                    sizeScroll = position;
                    invalidateListScroll(false, redraw);
                })))
                return -1;
            motion.attach(hwnd, [this] { surface.invalidate(); });
            caption.attach(hwnd, surface, kDialogStyle, kDialogExStyle,
                           [this](float x, float y) { return hitTest(x, y) != 0; });
            caption.setTitle(interfaceFont ? settings_icon::Kind::UiFont : settings_icon::Kind::Font,
                             interfaceFont ? L"界面字体" : L"选择字体");
            enumerateFonts();
            createControls();
            layout();
            caption.update(backdrop);
            return 0;
        case WM_SIZE:
            if (closing)
                return 0;
            familyScroll = familyScrollView.offset();
            sizeScroll = sizeScrollView.offset();
            familyScrollView.stop();
            sizeScrollView.stop();
            layout();
            surface.invalidate();
            return 0;
        case WM_DPICHANGED: {
            if (closing)
                return 0;
            fluent::applyDialogDpiChange(hwnd, wp, reinterpret_cast<RECT*>(lp), kDialogStyle,
                                         kDialogExStyle, kMinClientWidthDip,
                                         kMinClientHeightDip);
            layout();
            surface.invalidate();
            return 0;
        }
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
                                                         kAspectWidthDip, kAspectHeightDip));
            return TRUE;
        case WM_SETTINGCHANGE:
        case WM_THEMECHANGED:
            familyScroll = familyScrollView.offset();
            sizeScroll = sizeScrollView.offset();
            familyScrollView.stop();
            sizeScrollView.stop();
            backdrop = fluent::restyleDialogWindow(hwnd, backdrop);
            surface.setBackdrop(backdrop);
            caption.update(backdrop);
            layout();
            surface.invalidate();
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            if (closing) {
                EndPaint(hwnd, &ps);
                return 0;
            }
            const float scale = surface.dipScale();
            const auto onlyBar = [&](const D2D1_RECT_F& rect) {
                return ps.rcPaint.left >= std::floor((rect.right - kScrollBarHitWidth) * scale) &&
                       ps.rcPaint.right <= std::ceil(rect.right * scale);
            };
            scrollOnlyPaint = onlyBar(familyListRect) || onlyBar(sizeListRect);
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
            const float s = surface.dipScale();
            const float x = GET_X_LPARAM(lp) / s;
            const float y = GET_Y_LPARAM(lp) / s;
            if (draggingWeight) {
                setWeight(weightAtX(x));
                return 0;
            }
            if (scrollDragging) {
                updateScrollDrag(y);
                return 0;
            }
            if (!GetCapture()) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
            }
            int row = -1;
            int option = -1;
            const int id = hitTest(x, y, &row, &option);
            // 只有按钮与样式选择使用悬停淡入淡出；字体列表重绘成本高，保持即时悬停。
            if (id == kIdStyleGroup)
                motion.setHover(id, option);
            else
                motion.setHover(id == kIdOk || id == kIdCancel ? id : 0);
            if (id != hoverId || row != hoverRow || option != hoverOption) {
                hoverId = id;
                hoverRow = row;
                hoverOption = option;
                surface.invalidate();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            motion.setHover(0);
            hoverId = 0;
            hoverRow = -1;
            hoverOption = -1;
            surface.invalidate();
            return 0;
        case WM_LBUTTONDOWN: {
            familyScroll = familyScrollView.offset();
            sizeScroll = sizeScrollView.offset();
            familyScrollView.stop();
            sizeScrollView.stop();
            SetFocus(hwnd);
            focusVisible = false;
            const float s = surface.dipScale();
            const float x = GET_X_LPARAM(lp) / s;
            const float y = GET_Y_LPARAM(lp) / s;
            int row = -1;
            int option = -1;
            const int id = hitTest(x, y, &row, &option);
            focusedId = id;
            pressedId = id;
            pressedOption = option;

            if (id == kIdFamilyList || id == kIdSizeList) {
                const bool family = id == kIdFamilyList;
                if (beginScrollDrag(family, x, y)) {
                    pressedId = 0;
                    pressedOption = -1;
                    return 0;
                }
                if (row >= 0) {
                    if (family)
                        selectFamily(row);
                    else
                        selectSize(row);
                    SetCapture(hwnd);
                }
            } else if (id == kIdWeightSlider) {
                draggingWeight = true;
                SetCapture(hwnd);
                setWeight(weightAtX(x));
            } else if (id == kIdItalicToggle) {
                toggleItalic();
                SetCapture(hwnd);
            } else if (id == kIdStyleGroup) {
                if (option >= 0) {
                    selectStyle(option);
                    SetCapture(hwnd);
                }
            } else if (id == kIdOk || id == kIdCancel) {
                SetCapture(hwnd);
            }
            surface.invalidate();
            return 0;
        }
        case WM_LBUTTONUP: {
            const float s = surface.dipScale();
            const float x = GET_X_LPARAM(lp) / s;
            const float y = GET_Y_LPARAM(lp) / s;
            if (draggingWeight) {
                draggingWeight = false;
                if (GetCapture() == hwnd)
                    ReleaseCapture();
                surface.invalidate();
                return 0;
            }
            if (scrollDragging) {
                scrollDragging = false;
                if (GetCapture() == hwnd)
                    ReleaseCapture();
                surface.invalidate();
                return 0;
            }
            int option = -1;
            const int hit = hitTest(x, y, nullptr, &option);
            const int pressed = pressedId;
            const int pressedOptionValue = pressedOption;
            pressedId = 0;
            pressedOption = -1;
            if (GetCapture() == hwnd)
                ReleaseCapture();
            if (pressed == kIdStyleGroup && hit == pressed && option == pressedOptionValue)
                selectStyle(option);
            else if (pressed == kIdOk && hit == pressed)
                applyAndClose();
            else if (pressed == kIdCancel && hit == pressed)
                destroy();
            surface.invalidate();
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            const float s = surface.dipScale();
            int row = -1;
            const int id = hitTest(GET_X_LPARAM(lp) / s, GET_Y_LPARAM(lp) / s, &row);
            if (id == kIdFamilyList && row >= 0)
                applyAndClose();
            return 0;
        }
        case WM_CAPTURECHANGED:
            scrollDragging = false;
            draggingWeight = false;
            pressedId = 0;
            pressedOption = -1;
            surface.invalidate();
            return 0;
        case WM_MOUSEWHEEL: {
            POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &point);
            const float s = surface.dipScale();
            const float x = point.x / s;
            const float y = point.y / s;
            if (contains(familyListRect, x, y))
                scrollBy(true, GET_WHEEL_DELTA_WPARAM(wp));
            else if (!interfaceFont && contains(sizeListRect, x, y))
                scrollBy(false, GET_WHEEL_DELTA_WPARAM(wp));
            return 0;
        }
        case WM_GETDLGCODE:
            return DLGC_WANTALLKEYS | DLGC_WANTTAB | DLGC_WANTCHARS;
        case WM_KEYDOWN:
            familyScroll = familyScrollView.offset();
            sizeScroll = sizeScrollView.offset();
            familyScrollView.stop();
            sizeScrollView.stop();
            if (wp == VK_TAB) {
                focusStep(isShiftDown() ? -1 : 1);
                return 0;
            }
            if (wp == VK_ESCAPE) {
                destroy();
                return 0;
            }
            if (handleEditKey(wp))
                return 0;
            if ((wp == VK_UP || wp == VK_DOWN) &&
                (focusedId == kIdFamilyList || focusedId == kIdSizeList)) {
                const bool family = focusedId == kIdFamilyList;
                int& selected = family ? familySelected : sizeSelected;
                const int count = family ? static_cast<int>(filtered.size())
                                         : static_cast<int>(_countof(kSizePresets));
                if (count > 0) {
                    selected = selected < 0 ? (wp == VK_DOWN ? 0 : count - 1)
                                           : std::clamp(selected + (wp == VK_DOWN ? 1 : -1), 0,
                                                        count - 1);
                    ensureVisible(family, selected);
                    if (!family)
                        selectSize(selected);
                    else
                        surface.invalidate();
                }
                return 0;
            }
            if ((wp == VK_PRIOR || wp == VK_NEXT) &&
                (focusedId == kIdFamilyList || focusedId == kIdSizeList)) {
                const bool family = focusedId == kIdFamilyList;
                int& selected = family ? familySelected : sizeSelected;
                const int count = family ? static_cast<int>(filtered.size())
                                         : static_cast<int>(_countof(kSizePresets));
                if (count <= 0)
                    return 0;
                const int page = std::max(1, static_cast<int>((listRect(family).bottom -
                                                               listRect(family).top) /
                                                              kListRowHeight) -
                                         1);
                const int direction = wp == VK_NEXT ? 1 : -1;
                selected = selected < 0 ? (direction > 0 ? 0 : count - 1)
                                       : std::clamp(selected + direction * page, 0, count - 1);
                ensureVisible(family, selected);
                if (!family)
                    selectSize(selected);
                else
                    surface.invalidate();
                return 0;
            }
            if ((wp == VK_HOME || wp == VK_END) &&
                (focusedId == kIdFamilyList || focusedId == kIdSizeList)) {
                const bool family = focusedId == kIdFamilyList;
                int& selected = family ? familySelected : sizeSelected;
                const int count = family ? static_cast<int>(filtered.size())
                                         : static_cast<int>(_countof(kSizePresets));
                if (count > 0) {
                    selected = wp == VK_HOME ? 0 : count - 1;
                    ensureVisible(family, selected);
                    if (!family)
                        selectSize(selected);
                    else
                        surface.invalidate();
                }
                return 0;
            }
            if (focusedId == kIdWeightSlider &&
                (wp == VK_LEFT || wp == VK_RIGHT || wp == VK_HOME || wp == VK_END)) {
                if (wp == VK_HOME)
                    setWeight(kMinimumFontWeight);
                else if (wp == VK_END)
                    setWeight(kMaximumFontWeight);
                else
                    setWeight(weightValue + (wp == VK_RIGHT ? 1 : -1) *
                                                (isShiftDown() ? kWeightFineKeyStep
                                                               : kWeightKeyStep));
                return 0;
            }
            if (focusedId == kIdItalicToggle && (wp == VK_SPACE || wp == VK_RETURN)) {
                toggleItalic();
                return 0;
            }
            if ((wp == VK_LEFT || wp == VK_RIGHT) && focusedId == kIdStyleGroup) {
                const int direction = wp == VK_RIGHT ? 1 : -1;
                selectStyle((styleSelected + direction + static_cast<int>(styleNames().size())) %
                            static_cast<int>(styleNames().size()));
                return 0;
            }
            if (wp == VK_SPACE || wp == VK_RETURN) {
                if (focusedId == kIdOk)
                    applyAndClose();
                else if (focusedId == kIdCancel)
                    destroy();
                return 0;
            }
            break;
        case WM_CHAR:
            if (handleCharacter(static_cast<wchar_t>(wp)))
                return 0;
            break;
        case WM_IME_CHAR:
            if (handleCharacter(static_cast<wchar_t>(wp)))
                return 0;
            break;
        case WM_SETFOCUS:
            surface.invalidate();
            return 0;
        case WM_KILLFOCUS:
            focusVisible = false;
            surface.invalidate();
            return 0;
        case WM_CLOSE:
            destroy();
            return 0;
        case WM_DESTROY:
            motion.stop();
            familyScrollView.reset();
            sizeScrollView.reset();
            surface.discard();
            hwnd = nullptr;
            if (notifyHwnd)
                PostMessageW(notifyHwnd, kMsgDialogClosed,
                             static_cast<WPARAM>(DialogKind::FontPicker), 0);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    void layout() {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const float s = surface.dipScale();
        const float clientWidth = std::max(0.0f, static_cast<float>(rc.right - rc.left) / s);
        const auto content = fluent::centeredDialogLayout(clientWidth);
        const float w = content.width;
        const float h = std::max(0.0f, static_cast<float>(rc.bottom - rc.top) / s);
        const float pad = fluent::metrics::pagePadding;
        const float gap = fluent::metrics::controlGap;

        const float contentTop = caption.contentTop(pad);
        const float titleH = fluent::metrics::titleHeight;
        const float subtitleH = fluent::metrics::subtitleHeight;
        titleRect = D2D1::RectF(pad, contentTop, std::max(pad, w - pad), contentTop + titleH);
        subtitleRect = D2D1::RectF(pad, contentTop + titleH, std::max(pad, w - pad),
                                   contentTop + titleH + subtitleH);
        const float filterY = contentTop + titleH + subtitleH + gap;
        filterRect = D2D1::RectF(pad, filterY, std::max(pad, w - pad),
                                 filterY + fluent::metrics::controlHeight);

        const float weightY = filterY + fluent::metrics::controlHeight + gap;
        const float rowLeft = pad + kWeightLabelWidth;
        const float rowRight = std::max(rowLeft, w - pad);
        weightLabelRect = D2D1::RectF(pad, weightY, pad + kWeightLabelWidth,
                                      weightY + fluent::metrics::controlHeight);
        styleLabelRect = weightLabelRect; // 界面字体复用同一位置的样式标题
        italicRect = D2D1::RectF(std::max(rowLeft, rowRight - kItalicToggleWidth), weightY, rowRight,
                                 weightY + fluent::metrics::controlHeight);
        weightValueRect = D2D1::RectF(
            std::max(rowLeft, italicRect.left - gap - kWeightValueWidth), weightY,
            std::max(rowLeft, italicRect.left - gap), weightY + fluent::metrics::controlHeight);
        weightSliderRect = D2D1::RectF(
            rowLeft + gap, weightY, std::max(rowLeft + gap, weightValueRect.left - gap),
            weightY + fluent::metrics::controlHeight);
        styleRect = D2D1::RectF(rowLeft + gap, weightY, rowRight,
                                weightY + fluent::metrics::controlHeight);

        const float previewH = 96.0f;
        const float buttonH = fluent::metrics::controlHeight;
        const float buttonY = h - pad - buttonH;
        previewRect = D2D1::RectF(pad, buttonY - gap - previewH, std::max(pad, w - pad),
                                  buttonY - gap);

        const float listTop = weightY + fluent::metrics::controlHeight + gap;
        const float listHeight = std::max(0.0f, previewRect.top - gap - listTop);
        const float listWidth = std::max(0.0f, w - pad * 2.0f - gap);
        const float familyWidth = interfaceFont ? std::max(0.0f, w - pad * 2.0f)
                                               : listWidth * 0.58f;
        familyListRect = D2D1::RectF(pad, listTop, pad + familyWidth, listTop + listHeight);

        const float rightX = familyListRect.right + gap;
        const float rightWidth = std::max(0.0f, w - pad - rightX);
        sizeEditRect = D2D1::RectF(rightX, listTop, rightX + rightWidth,
                                   listTop + fluent::metrics::controlHeight);
        sizeListRect = D2D1::RectF(
            rightX, sizeEditRect.bottom + fluent::metrics::compactGap, rightX + rightWidth,
            listTop + listHeight);
        if (interfaceFont) {
            sizeEditRect = {};
            sizeListRect = {};
        }

        const float cancelW = 88.0f;
        const float okW = 96.0f;
        cancelRect = D2D1::RectF(w - pad - cancelW, buttonY, w - pad, buttonY + buttonH);
        okRect = D2D1::RectF(w - pad - cancelW - gap - okW, buttonY,
                             w - pad - cancelW - gap, buttonY + buttonH);
        fluent::offsetDialogRects(content.offsetX, {
            &titleRect, &subtitleRect, &filterRect, &weightLabelRect, &weightSliderRect,
            &weightValueRect, &italicRect, &styleLabelRect, &styleRect, &familyListRect,
            &sizeEditRect, &sizeListRect, &previewRect, &okRect, &cancelRect});
        styleOptionRects.clear();
        clampScroll(true);
        clampScroll(false);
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

FontPickerDialog::FontPickerDialog() : impl_(std::make_unique<Impl>()) {}

FontPickerDialog::~FontPickerDialog() {
    destroy();
}

bool FontPickerDialog::create(HINSTANCE inst, HWND parent, const std::wstring& family,
                              float sizePt, LyricFontStyle style, int weight,
                              bool interfaceFont) {
    impl_->notifyHwnd = parent; // 仅用于关闭通知；托盘窗口是消息窗口，不能作为所有者
    impl_->initFamily = family;
    impl_->initSize = sizePt;
    impl_->initStyle = style;
    impl_->initWeight = weight;
    impl_->interfaceFont = interfaceFont;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = Impl::wndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"QQMusicLyricFontPicker";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = app_icon::windowIcon();
    RegisterClassExW(&wc);

    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    UINT dpi = GetDpiForSystem();
    float s = fluent::dipScale(dpi);
    RECT rc{0, 0, static_cast<LONG>(std::lround(680.0f * s)),
            static_cast<LONG>(std::lround(630.0f * s))};
    AdjustWindowRectExForDpi(&rc, kDialogStyle, FALSE, kDialogExStyle, dpi);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    int x = work.left + ((work.right - work.left) - w) / 2;
    int y = work.top + ((work.bottom - work.top) - h) / 2;

    impl_->hwnd = CreateWindowExW(kDialogExStyle, L"QQMusicLyricFontPicker",
                                  interfaceFont ? L"界面字体" : L"选择字体",
                                  kDialogStyle, x, y, w, h, nullptr, nullptr, inst, impl_.get());
    if (impl_->hwnd) {
        fluent::ensureDialogMinimumSize(impl_->hwnd, kDialogStyle, kDialogExStyle,
                                         kMinClientWidthDip, kMinClientHeightDip);
        app_icon::applyWindowIcon(impl_->hwnd);
    }
    return impl_->hwnd != nullptr;
}

void FontPickerDialog::show() {
    if (impl_->hwnd) {
        ShowWindow(impl_->hwnd, SW_SHOW);
        SetForegroundWindow(impl_->hwnd);
        SetFocus(impl_->hwnd);
    }
}

void FontPickerDialog::destroy() {
    impl_->destroy();
}

bool FontPickerDialog::isOpen() const {
    return impl_->hwnd != nullptr && IsWindow(impl_->hwnd);
}

HWND FontPickerDialog::hwnd() const {
    return impl_->hwnd;
}

void FontPickerDialog::setApplyCallback(ApplyCallback cb) {
    impl_->onApply = std::move(cb);
}

void FontPickerDialog::setSizeContextCallback(SizeContextCallback cb) {
    impl_->sizeContext = std::move(cb);
    if (impl_->hwnd)
        InvalidateRect(impl_->hwnd, nullptr, FALSE);
}
