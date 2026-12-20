#include "ui/onboarding_dialog.h"

#include "ui/app_icon.h"
#include "ui/dialog_notify.h"
#include "ui/fluent_chrome.h"
#include "ui/fluent_controls.h"
#include "ui/fluent_dialog_surface.h"
#include "ui/fluent_theme.h"
#include "ui/font_sizes.h"

#include <windowsx.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

namespace {

constexpr wchar_t kWindowClassName[] = L"TaskbarLyricsOnboardingDialog";
constexpr DWORD kWindowStyle = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
constexpr DWORD kWindowExStyle = WS_EX_WINDOWEDGE;
constexpr float kClientWidthDip = 600.0f;
constexpr float kClientHeightDip = 560.0f;
constexpr float kPaddingDip = 28.0f;
constexpr float kStepLabelTopDip = 22.0f;
constexpr float kCardsTopDip = 150.0f;
constexpr float kCardHeightDip = 76.0f;
constexpr float kCardGapDip = 8.0f;
constexpr float kIndicatorWidthDip = 56.0f;
constexpr float kBottomPaddingDip = 24.0f;
constexpr float kButtonWidthDip = 96.0f;
constexpr float kWideButtonWidthDip = 112.0f;
constexpr int kStepCount = 4;

constexpr int kIdBack = 2001;
constexpr int kIdNext = 2002;
constexpr int kIdFinish = 2003;
constexpr int kIdSkip = 2004;
constexpr int kIdOpenSettings = 2005;

enum class CardKind { Status, Info, Link, Toggle, Choice };

constexpr int kCardPlayerStatus = 1;
constexpr int kCardBuiltinPlayers = 2;
constexpr int kCardNetease = 3;
constexpr int kCardGenericSmtc = 4;
constexpr int kCardModeFirst = 10;
constexpr int kCardPresetFirst = 20;
constexpr int kCardTipFirst = 30;

struct Card {
    int id = 0;
    CardKind kind = CardKind::Info;
    std::wstring title;
    std::wstring desc;
    bool checked = false;
    bool enabled = true;
    D2D1_RECT_F rect{};

    bool clickable() const {
        return enabled && (kind == CardKind::Link || kind == CardKind::Toggle ||
                           kind == CardKind::Choice);
    }
};

constexpr std::array<const wchar_t*, kStepCount> kStepTitles = {
    L"识别播放器", L"选择展示模式", L"选择一套预设", L"开始使用"};

constexpr std::array<const wchar_t*, 4> kModeNames = {L"内嵌", L"沉浸", L"Dock 模式", L"悬浮"};
constexpr std::array<const wchar_t*, 4> kModeDescs = {
    L"嵌入任务栏的空闲区域并自动避开任务栏图标，占用空间最少，适合大多数用户。",
    L"覆盖整条任务栏并居中显示歌词，鼠标移入时淡出，把任务栏让给你操作。",
    L"在屏幕顶部或底部预留一条独立的歌词栏，右侧显示频谱和资源监视。",
    L"以可拖动的透明歌词条、胶囊或多行歌词面板悬浮在桌面上，不依赖任务栏。"};

constexpr std::array<const wchar_t*, 4> kPresetNames = {L"简洁", L"标准（推荐）", L"丰富特效",
                                                        L"省资源"};
constexpr std::array<const wchar_t*, 4> kPresetDescs = {
    L"关闭频谱、歌词特效和切歌弹窗，只保留内嵌的播放控件。",
    L"开启频谱、跟唱流光、切歌弹窗，并用媒体卡片显示播放控件。",
    L"在标准基础上增加长音辉光、唱词聚光、逐字弹入和频谱柔光辉晕。",
    L"关闭频谱、歌词特效和切歌弹窗，动画帧率降为 30 Hz。"};

constexpr std::array<const wchar_t*, 4> kTipTitles = {
    L"右键任务栏歌词", L"托盘图标菜单", L"在设置中按 Ctrl+F", L"歌词不对或没有歌词"};
constexpr std::array<const wchar_t*, 4> kTipDescs = {
    L"打开快捷菜单，快速切换展示模式、性能模式和辅助歌词。",
    L"包含手动搜索歌词、运行日志、设置和开机自启动等全部功能。",
    L"按名称搜索设置项，选中后直接跳转到对应位置。",
    L"用托盘菜单中的「手动搜索歌词」选择正确版本；AI 翻译和识别需在设置的「AI 辅助服务」中配置。"};

bool contains(const D2D1_RECT_F& rect, float x, float y) {
    return x >= rect.left && x < rect.right && y >= rect.top && y < rect.bottom;
}

D2D1_COLOR_F withAlpha(const D2D1_COLOR_F& color, float alpha) {
    return D2D1::ColorF(color.r, color.g, color.b, alpha);
}

} // namespace

struct OnboardingDialog::Impl {
    HINSTANCE inst = nullptr;
    HWND parent = nullptr;
    HWND hwnd = nullptr;
    OnboardingState state;
    OnboardingActions actions;
    int step = 0;
    int selectedPreset = -1;
    std::vector<Card> cards;
    int hoverCard = 0;
    int pressedCard = 0;
    bool trackingMouse = false;

    fluent::FluentDialogSurface surface;
    fluent::CaptionBar caption;
    bool backdrop = false;
    // 关闭收尾期间忽略缩放/DPI 触发的重排，只让窗口先缩到 1×1 再销毁。
    bool closing = false;
    fluent::FluentButton backButton;
    fluent::FluentButton nextButton;
    fluent::FluentButton finishButton;
    fluent::FluentButton skipButton;
    fluent::FluentButton settingsButton;

    static LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        Impl* self = nullptr;
        if (msg == WM_NCCREATE) {
            self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            self->hwnd = h;
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<Impl*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        }
        if (self)
            return self->handle(h, msg, wp, lp);
        return DefWindowProcW(h, msg, wp, lp);
    }

    float scale() const {
        const UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 0;
        return fluent::dipScale(dpi ? dpi : 96);
    }

    // 启用自定义标题栏时，步骤信息、标题、说明和卡片整体下移到标题栏下方。
    float contentOffset() const {
        return caption.contentTop(kStepLabelTopDip) - kStepLabelTopDip;
    }

    bool create() {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = &Impl::wndProc;
        wc.hInstance = inst;
        wc.lpszClassName = kWindowClassName;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = app_icon::windowIcon();
        wc.hIconSm = wc.hIcon;
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            return false;

        const HMONITOR monitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
        const UINT systemDpi = GetDpiForSystem();
        const UINT dpi = systemDpi ? systemDpi : 96;
        const float s = fluent::dipScale(dpi);
        RECT rc{0, 0, static_cast<LONG>(std::lround(kClientWidthDip * s)),
                static_cast<LONG>(std::lround(kClientHeightDip * s))};
        if (!AdjustWindowRectExForDpi(&rc, kWindowStyle, FALSE, kWindowExStyle, dpi))
            return false;
        RECT work{};
        MONITORINFO info{sizeof(info)};
        if (monitor && GetMonitorInfoW(monitor, &info))
            work = info.rcWork;
        else
            SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        const int width = rc.right - rc.left;
        const int height = rc.bottom - rc.top;
        const int x = work.left + std::max(0, static_cast<int>((work.right - work.left) - width) / 2);
        const int y = work.top + std::max(0, static_cast<int>((work.bottom - work.top) - height) / 2);
        CreateWindowExW(kWindowExStyle, kWindowClassName, L"新手引导", kWindowStyle, x, y, width,
                        height, parent, nullptr, inst, this);
        if (!hwnd)
            return false;
        app_icon::applyWindowIcon(hwnd);
        return true;
    }

    void createControls() {
        backButton.create(hwnd, kIdBack, L"上一步", false);
        nextButton.create(hwnd, kIdNext, L"下一步", true);
        finishButton.create(hwnd, kIdFinish, L"完成", true);
        skipButton.create(hwnd, kIdSkip, L"跳过引导", false);
        settingsButton.create(hwnd, kIdOpenSettings, L"打开设置", false);
    }

    // 按钮只在步骤、窗口尺寸或 DPI 变化时排列；LayeredChild::move 会显示并重绘按钮，
    // 因此只移动当前步骤可见的按钮，隐藏的按钮不再触碰。
    void layoutButtons() {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const float s = scale();
        const auto px = [s](float dip) { return static_cast<int>(std::lround(dip * s)); };
        const int width = rc.right - rc.left;
        const int height = px(fluent::metrics::controlHeight);
        const int y = rc.bottom - px(kBottomPaddingDip) - height;
        const int padding = px(kPaddingDip);
        const int gap = px(fluent::metrics::compactGap);
        const int buttonW = px(kButtonWidthDip);
        const int wideW = px(kWideButtonWidthDip);
        const bool last = step == kStepCount - 1;
        auto place = [](fluent::FluentButton& button, bool visible, int x, int top, int w,
                        int h) {
            if (visible)
                button.move(x, top, w, h);
            else if (IsWindowVisible(button.hwnd()))
                ShowWindow(button.hwnd(), SW_HIDE);
        };
        place(nextButton, !last, width - padding - buttonW, y, buttonW, height);
        place(finishButton, last, width - padding - buttonW, y, buttonW, height);
        place(backButton, step > 0, width - padding - buttonW * 2 - gap, y, buttonW, height);
        place(skipButton, !last, padding, y, wideW, height);
        place(settingsButton, last, padding, y, wideW, height);
    }

    std::wstring stepDescription() const {
        switch (step) {
        case 0:
            return L"任务栏歌词通过 Windows 系统媒体信息识别播放器。打开支持的播放器并播放一首歌，下方状态会自动更新。";
        case 1: {
            std::wstring text =
                L"点击即可切换，任务栏会立即变化；之后也可以在设置的「展示模式」中修改。";
            if (!state.monitorLabel.empty())
                text += L"当前应用于显示器：" + state.monitorLabel + L"。";
            return text;
        }
        case 2:
            return L"选一套组合快速开始，之后可以在设置中逐项调整；不选择则保持当前配置。";
        default:
            return L"以下入口可以帮你继续调整。之后可随时从托盘菜单或设置窗口左下角重新打开新手引导。";
        }
    }

    void buildCards() {
        cards.clear();
        switch (step) {
        case 0: {
            const bool detected = !state.playerName.empty();
            Card status{kCardPlayerStatus, CardKind::Status};
            status.checked = detected;
            status.title = detected ? L"已识别：" + state.playerName : L"暂未检测到播放器";
            status.desc = !detected ? L"打开下面任一播放器并播放一首歌，这里会自动更新。"
                          : state.trackTitle.empty()
                              ? L"已连接播放器，开始播放后任务栏会显示歌词。"
                              : L"正在播放《" + state.trackTitle + L"》，任务栏会显示这首歌的歌词。";
            cards.push_back(std::move(status));
            cards.push_back({kCardBuiltinPlayers, CardKind::Info,
                             L"QQ 音乐、汽水音乐、Spotify、椒盐音乐、酷狗音乐",
                             L"打开并播放歌曲即可识别。酷狗音乐需在设置的「识别播放器」页安装进度插件，歌词才会随播放滚动。"});
            cards.push_back({kCardNetease, CardKind::Link, L"网易云音乐",
                             L"需要先安装 BetterNCM 和 InfLink-rs 插件，点击打开文档中心查看配置方法。"});
            Card generic{kCardGenericSmtc, CardKind::Toggle, L"浏览器和其他播放器",
                         L"开启「通用 SMTC 识别」后，可识别浏览器等上报系统媒体信息的应用。"};
            generic.checked = state.genericSmtcEnabled;
            cards.push_back(std::move(generic));
            break;
        }
        case 1:
            for (int i = 0; i < 4; ++i) {
                Card mode{kCardModeFirst + i, CardKind::Choice, kModeNames[i], kModeDescs[i]};
                mode.checked = state.taskbarViewMode == i;
                if (i <= 1 && !state.hasTaskbar) {
                    mode.enabled = false;
                    mode.desc = L"当前显示器未开启系统任务栏，无法使用此模式。";
                } else if (i == 1 && state.verticalTaskbar) {
                    mode.enabled = false;
                    mode.desc = L"沉浸模式只支持横向任务栏。";
                }
                cards.push_back(std::move(mode));
            }
            break;
        case 2:
            for (int i = 0; i < 4; ++i) {
                Card preset{kCardPresetFirst + i, CardKind::Choice, kPresetNames[i],
                            kPresetDescs[i]};
                preset.checked = selectedPreset == i;
                cards.push_back(std::move(preset));
            }
            break;
        default:
            for (int i = 0; i < 4; ++i)
                cards.push_back({kCardTipFirst + i, CardKind::Info, kTipTitles[i], kTipDescs[i]});
            break;
        }
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const float widthDip = static_cast<float>(rc.right - rc.left) / scale();
        float top = kCardsTopDip + contentOffset();
        for (auto& card : cards) {
            card.rect = D2D1::RectF(kPaddingDip, top, widthDip - kPaddingDip, top + kCardHeightDip);
            top += kCardHeightDip + kCardGapDip;
        }
    }

    // 只重建内容卡片并重绘，不触碰底部按钮。
    void refresh() {
        buildCards();
        surface.invalidate();
    }

    void goToStep(int value) {
        step = std::clamp(value, 0, kStepCount - 1);
        hoverCard = 0;
        pressedCard = 0;
        buildCards();
        layoutButtons();
        surface.invalidate();
        SetFocus(step == kStepCount - 1 ? finishButton.hwnd() : nextButton.hwnd());
    }

    const Card* cardAt(float x, float y) const {
        for (const auto& card : cards) {
            if (contains(card.rect, x, y))
                return &card;
        }
        return nullptr;
    }

    // 先复制卡片编号再回调：回调可能同步推送新状态并重建卡片列表。
    void activateCard(int id) {
        if (id == kCardNetease) {
            if (actions.onOpenDocs)
                actions.onOpenDocs();
        } else if (id == kCardGenericSmtc) {
            const bool next = !state.genericSmtcEnabled;
            state.genericSmtcEnabled = next;
            refresh();
            if (actions.onGenericSmtcEnabled)
                actions.onGenericSmtcEnabled(next);
        } else if (id >= kCardModeFirst && id < kCardModeFirst + 4) {
            const int mode = id - kCardModeFirst;
            if (mode == state.taskbarViewMode)
                return;
            state.taskbarViewMode = mode;
            refresh();
            if (actions.onTaskbarViewMode)
                actions.onTaskbarViewMode(mode);
        } else if (id >= kCardPresetFirst && id < kCardPresetFirst + 4) {
            selectedPreset = id - kCardPresetFirst;
            refresh();
            if (actions.onPreset)
                actions.onPreset(selectedPreset);
        }
    }

    void drawWrapped(fluent::FluentDialogSurface::Painter& painter, const std::wstring& text,
                     float size, int weight, const D2D1_RECT_F& rect, D2D1_COLOR_F color) {
        auto* format = painter.textFormat(size, weight);
        if (!format)
            return;
        auto* layout = painter.textLayout(text, format, std::max(1.0f, rect.right - rect.left),
                                          std::max(1.0f, rect.bottom - rect.top));
        if (!layout)
            return;
        layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        painter.drawTextLayout(layout, D2D1::Point2F(rect.left, rect.top), color,
                               static_cast<D2D1_DRAW_TEXT_OPTIONS>(
                                   D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT |
                                   D2D1_DRAW_TEXT_OPTIONS_CLIP));
    }

    void drawIndicator(fluent::FluentDialogSurface::Painter& painter, const Card& card) {
        const auto& p = painter.colors();
        const float cx = card.rect.right - kIndicatorWidthDip * 0.5f;
        const float cy = (card.rect.top + card.rect.bottom) * 0.5f;
        switch (card.kind) {
        case CardKind::Status:
            painter.fillRoundRect(card.checked ? p.accent : p.disabled,
                                  D2D1::RectF(cx - 5.0f, cy - 5.0f, cx + 5.0f, cy + 5.0f), 5.0f);
            break;
        case CardKind::Choice: {
            const D2D1_COLOR_F color =
                !card.enabled ? p.disabled : card.checked ? p.accent : p.textSecondary;
            painter.strokeRoundRect(color, D2D1::RectF(cx - 9.0f, cy - 9.0f, cx + 9.0f, cy + 9.0f),
                                    1.5f, 9.0f);
            if (card.checked && card.enabled)
                painter.fillRoundRect(p.accent,
                                      D2D1::RectF(cx - 4.5f, cy - 4.5f, cx + 4.5f, cy + 4.5f),
                                      4.5f);
            break;
        }
        case CardKind::Toggle: {
            const D2D1_RECT_F track = D2D1::RectF(cx - 20.0f, cy - 10.0f, cx + 20.0f, cy + 10.0f);
            if (card.checked) {
                painter.fillRoundRect(p.accent, track, 10.0f);
                painter.fillRoundRect(p.textOnAccent,
                                      D2D1::RectF(cx + 4.0f, cy - 6.0f, cx + 16.0f, cy + 6.0f),
                                      6.0f);
            } else {
                painter.strokeRoundRect(p.textSecondary, track, 1.0f, 10.0f);
                painter.fillRoundRect(p.textSecondary,
                                      D2D1::RectF(cx - 15.0f, cy - 5.0f, cx - 5.0f, cy + 5.0f),
                                      5.0f);
            }
            break;
        }
        case CardKind::Link:
            painter.drawText(L"›", painter.textFormat(fluent::font_sizes::heading, 400, true),
                             D2D1::RectF(cx - 12.0f, cy - 14.0f, cx + 12.0f, cy + 12.0f),
                             p.textSecondary);
            break;
        case CardKind::Info:
            break;
        }
    }

    void paint(fluent::FluentDialogSurface::Painter& painter, float widthDip) {
        const auto& p = painter.colors();
        const bool dark = fluent::isDarkMode();
        const float offset = contentOffset();
        painter.drawText(L"第 " + std::to_wstring(step + 1) + L" 步，共 " +
                             std::to_wstring(kStepCount) + L" 步",
                         painter.textFormat(fluent::font_sizes::caption, 400, false, true),
                         D2D1::RectF(kPaddingDip, kStepLabelTopDip + offset,
                                     widthDip - kPaddingDip, 40.0f + offset),
                         p.textSecondary);
        float dotRight = widthDip - kPaddingDip;
        for (int i = kStepCount - 1; i >= 0; --i) {
            const float dotW = i == step ? 20.0f : 8.0f;
            painter.fillRoundRect(i <= step ? p.accent : withAlpha(p.textSecondary, 0.35f),
                                  D2D1::RectF(dotRight - dotW, 27.0f + offset, dotRight,
                                              35.0f + offset),
                                  4.0f);
            dotRight -= dotW + 6.0f;
        }
        painter.drawText(kStepTitles[static_cast<size_t>(step)],
                         painter.textFormat(fluent::font_sizes::title, 600, false, true),
                         D2D1::RectF(kPaddingDip, 44.0f + offset, widthDip - kPaddingDip,
                                     80.0f + offset),
                         p.text);
        drawWrapped(painter, stepDescription(), fluent::font_sizes::label, 400,
                    D2D1::RectF(kPaddingDip, 86.0f + offset, widthDip - kPaddingDip,
                                kCardsTopDip - 8.0f + offset),
                    p.textSecondary);

        for (const auto& card : cards) {
            const bool hovered = card.clickable() && hoverCard == card.id;
            const bool selected = card.kind == CardKind::Choice && card.checked && card.enabled;
            painter.fillRoundRect(hovered ? p.listHover : p.cardFill, card.rect,
                                  fluent::metrics::cardRadius);
            if (selected) {
                painter.fillRoundRect(withAlpha(p.accent, dark ? 0.14f : 0.08f), card.rect,
                                      fluent::metrics::cardRadius);
                painter.strokeRoundRect(p.accent, card.rect, 1.5f, fluent::metrics::cardRadius);
            } else {
                painter.strokeRoundRect(p.cardStroke, card.rect, 1.0f,
                                        fluent::metrics::cardRadius);
            }
            const float textRight = card.kind == CardKind::Info
                                        ? card.rect.right - 16.0f
                                        : card.rect.right - kIndicatorWidthDip;
            painter.drawText(card.title,
                             painter.textFormat(fluent::font_sizes::body, 600, false, true),
                             D2D1::RectF(card.rect.left + 16.0f, card.rect.top + 10.0f, textRight,
                                         card.rect.top + 32.0f),
                             card.enabled ? p.text : p.disabled);
            drawWrapped(painter, card.desc, fluent::font_sizes::caption, 400,
                        D2D1::RectF(card.rect.left + 16.0f, card.rect.top + 34.0f, textRight,
                                    card.rect.bottom - 6.0f),
                        card.enabled ? p.textSecondary : p.disabled);
            drawIndicator(painter, card);
        }
        caption.paint(painter);
    }

    void refreshTheme() {
        for (auto* button : {&backButton, &nextButton, &finishButton, &skipButton, &settingsButton})
            button->refreshTheme();
        surface.invalidate();
    }

    LRESULT handle(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        if (LRESULT result = 0; caption.handle(msg, wp, lp, result))
            return result;
        switch (msg) {
        case WM_CREATE:
            backdrop = fluent::styleDialogWindow(hwnd);
            surface.initialize(hwnd, backdrop);
            caption.attach(hwnd, surface, kWindowStyle, kWindowExStyle, {});
            caption.setTitle(settings_icon::Kind::Guide, L"新手引导");
            createControls();
            buildCards();
            layoutButtons();
            caption.update(backdrop);
            return 0;
        case WM_SIZE:
            if (closing)
                return 0;
            buildCards();
            layoutButtons();
            surface.invalidate();
            return 0;
        case WM_DPICHANGED: {
            if (closing)
                return 0;
            const auto* suggested = reinterpret_cast<const RECT*>(lp);
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                         suggested->right - suggested->left, suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            buildCards();
            layoutButtons();
            surface.invalidate();
            return 0;
        }
        case WM_SETTINGCHANGE:
        case WM_THEMECHANGED:
            backdrop = fluent::restyleDialogWindow(hwnd, backdrop);
            surface.setBackdrop(backdrop);
            caption.update(backdrop);
            buildCards();
            layoutButtons();
            refreshTheme();
            return 0;
        case WM_GETMINMAXINFO:
            if (closing) {
                auto* info = reinterpret_cast<MINMAXINFO*>(lp);
                info->ptMinTrackSize.x = 1;
                info->ptMinTrackSize.y = 1;
                return 0;
            }
            break;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            if (closing) {
                EndPaint(hwnd, &ps);
                return 0;
            }
            surface.paint(hdc, backdrop,
                          [this](fluent::FluentDialogSurface::Painter& painter, float w, float) {
                              paint(painter, w);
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
            if (!trackingMouse) {
                TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
                trackingMouse = TrackMouseEvent(&track) != FALSE;
            }
            const float s = scale();
            const Card* card = cardAt(GET_X_LPARAM(lp) / s, GET_Y_LPARAM(lp) / s);
            const int hovered = card && card->clickable() ? card->id : 0;
            if (hovered != hoverCard) {
                hoverCard = hovered;
                surface.invalidate();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            trackingMouse = false;
            if (hoverCard != 0) {
                hoverCard = 0;
                surface.invalidate();
            }
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT && hoverCard != 0) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            break;
        case WM_LBUTTONDOWN: {
            const float s = scale();
            const Card* card = cardAt(GET_X_LPARAM(lp) / s, GET_Y_LPARAM(lp) / s);
            pressedCard = card && card->clickable() ? card->id : 0;
            if (pressedCard != 0)
                SetCapture(h);
            return 0;
        }
        case WM_LBUTTONUP: {
            const float s = scale();
            const Card* card = cardAt(GET_X_LPARAM(lp) / s, GET_Y_LPARAM(lp) / s);
            const int pressed = std::exchange(pressedCard, 0);
            if (GetCapture() == h)
                ReleaseCapture();
            if (card && card->clickable() && card->id == pressed)
                activateCard(pressed);
            return 0;
        }
        case WM_CAPTURECHANGED:
            pressedCard = 0;
            return 0;
        case WM_COMMAND:
            if (HIWORD(wp) != BN_CLICKED)
                return 0;
            switch (LOWORD(wp)) {
            case kIdBack:
                goToStep(step - 1);
                break;
            case kIdNext:
                goToStep(step + 1);
                break;
            case kIdOpenSettings:
                if (actions.onOpenSettings)
                    actions.onOpenSettings();
                break;
            case kIdFinish:
            case kIdSkip:
            case IDCANCEL:
                destroy();
                break;
            }
            return 0;
        case WM_CLOSE:
            destroy();
            return 0;
        case WM_DESTROY:
            surface.discard();
            hwnd = nullptr;
            if (parent)
                PostMessageW(parent, kMsgDialogClosed,
                             static_cast<WPARAM>(DialogKind::Onboarding), 0);
            return 0;
        case WM_NCDESTROY:
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            hwnd = nullptr;
            break;
        }
        return DefWindowProcW(h, msg, wp, lp);
    }

    void destroy() {
        if (!hwnd)
            return;
        // 先缩到 1×1 并移出屏幕，避免系统按窗口像素面积为关闭过渡临时分配合成快照。
        closing = true;
        SetWindowPos(hwnd, nullptr, -32000, -32000, 1, 1,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
        DestroyWindow(hwnd);
    }
};

OnboardingDialog::OnboardingDialog() : impl_(std::make_unique<Impl>()) {}

OnboardingDialog::~OnboardingDialog() {
    if (impl_ && impl_->hwnd) {
        impl_->parent = nullptr;
        impl_->destroy();
    }
}

bool OnboardingDialog::create(HINSTANCE inst, HWND parent, const OnboardingState& state,
                              OnboardingActions actions) {
    impl_->inst = inst;
    impl_->parent = parent;
    impl_->state = state;
    impl_->actions = std::move(actions);
    return impl_->create();
}

void OnboardingDialog::show() {
    if (!impl_->hwnd)
        return;
    ShowWindow(impl_->hwnd, SW_SHOW);
    SetForegroundWindow(impl_->hwnd);
    SetFocus(impl_->step + 1 >= kStepCount ? impl_->finishButton.hwnd()
                                         : impl_->nextButton.hwnd());
}

void OnboardingDialog::updateState(const OnboardingState& state) {
    // 播放进度等高频事件也会推送状态；内容不变时不重绘。
    if (!impl_->hwnd || impl_->state == state)
        return;
    impl_->state = state;
    impl_->refresh();
}

bool OnboardingDialog::isOpen() const {
    return impl_->hwnd != nullptr;
}

HWND OnboardingDialog::hwnd() const {
    return impl_->hwnd;
}
