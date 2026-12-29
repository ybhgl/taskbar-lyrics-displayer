#include "ui/fluent_chrome.h"

#include "ui/fluent_theme.h"

#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>

namespace fluent {
namespace {

constexpr float kSegmentTrackRadius = 6.0f;
constexpr float kSegmentRadius = 4.0f;
constexpr float kSegmentIndicatorW = 16.0f;
constexpr float kSegmentIndicatorH = 3.0f;
constexpr float kCaptionGlyphSize = 10.0f;

float motionProgress(ULONGLONG startMs, UINT durationMs) {
    if (startMs == 0 || durationMs == 0)
        return 1.0f;
    const ULONGLONG elapsed = GetTickCount64() - startMs;
    return elapsed >= durationMs ? 1.0f
                                 : static_cast<float>(elapsed) / static_cast<float>(durationMs);
}

bool motionRunning(ULONGLONG startMs, UINT durationMs) {
    return startMs != 0 && GetTickCount64() - startMs < durationMs;
}

D2D1_COLOR_F mixWhite(D2D1_COLOR_F color, float amount) {
    return D2D1::ColorF(color.r + (1.0f - color.r) * amount, color.g + (1.0f - color.g) * amount,
                        color.b + (1.0f - color.b) * amount, color.a);
}

bool contains(const D2D1_RECT_F& rect, float x, float y) {
    return x >= rect.left && x < rect.right && y >= rect.top && y < rect.bottom;
}

UINT windowDpi(HWND hwnd) {
    UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 0;
    return dpi ? dpi : GetDpiForSystem();
}

} // namespace

D2D1_COLOR_F mixColor(D2D1_COLOR_F from, D2D1_COLOR_F to, float amount) {
    const float t = std::clamp(amount, 0.0f, 1.0f);
    return D2D1::ColorF(from.r + (to.r - from.r) * t, from.g + (to.g - from.g) * t,
                        from.b + (to.b - from.b) * t, from.a + (to.a - from.a) * t);
}

bool clientAnimationsEnabled() {
    BOOL animations = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0);
    return animations != FALSE;
}

float easeOutCubic(float progress) {
    const float remaining = 1.0f - std::clamp(progress, 0.0f, 1.0f);
    return 1.0f - remaining * remaining * remaining;
}

// ---- 控件绘制 ----

void drawToggleSwitch(FluentDialogSurface::Painter& painter, const D2D1_RECT_F& rect, float on,
                      bool enabled, float hover, bool focused) {
    const auto& p = painter.colors();
    const float position = std::clamp(on, 0.0f, 1.0f);
    const float hoverAmount = enabled ? std::clamp(hover, 0.0f, 1.0f) : 0.0f;
    const float trackH = std::min(20.0f, rect.bottom - rect.top);
    const float centerY = (rect.top + rect.bottom) * 0.5f;
    const D2D1_RECT_F track = D2D1::RectF(rect.left + 0.5f, centerY - trackH * 0.5f,
                                          rect.right - 0.5f, centerY + trackH * 0.5f);
    const float radius = trackH * 0.5f;
    // 悬停时滑块略微放大，与 Windows 11 开关一致。
    const float knobR = trackH * 0.5f - 3.5f + 0.8f * hoverAmount;
    const float knobLeft = track.left + trackH * 0.5f;
    const float knobX = knobLeft + (track.right - trackH * 0.5f - knobLeft) * position;
    if (!enabled) {
        painter.fillRoundRect(p.listHover, track, radius);
        painter.strokeRoundRect(p.controlStroke, track, 1.0f, radius);
    } else {
        // 关闭态底层随开启进度淡出，强调色层随之淡入，切换过程不出现硬切。
        if (position < 1.0f) {
            D2D1_COLOR_F offFill = mixColor(p.controlFill, p.controlHover, hoverAmount);
            D2D1_COLOR_F offStroke = p.textSecondary;
            offFill.a *= 1.0f - position;
            offStroke.a *= 1.0f - position;
            painter.fillRoundRect(offFill, track, radius);
            painter.strokeRoundRect(offStroke, track, 1.0f, radius);
        }
        if (position > 0.0f) {
            D2D1_COLOR_F onFill = mixColor(p.accent, p.accentHover, hoverAmount);
            onFill.a *= position;
            painter.fillRoundRect(onFill, track, radius);
        }
    }
    if (auto* brush = painter.brush(
            !enabled ? p.disabled : mixColor(p.textSecondary, p.textOnAccent, position))) {
        painter.target()->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(knobX, centerY), knobR, knobR), brush);
    }
    if (focused && enabled) {
        painter.strokeRoundRect(p.accent,
                                D2D1::RectF(track.left + 1.5f, track.top + 1.5f,
                                            track.right - 1.5f, track.bottom - 1.5f),
                                1.5f, std::max(1.0f, radius - 1.5f));
    }
}

void drawCheckBox(FluentDialogSurface::Painter& painter, const D2D1_RECT_F& boxRect, bool checked,
                  bool enabled, float hover, bool pressed, bool focused) {
    const auto& p = painter.colors();
    const float hoverAmount = enabled ? std::clamp(hover, 0.0f, 1.0f) : 0.0f;
    const float w = std::max(1.0f, boxRect.right - boxRect.left);
    const float h = std::max(1.0f, boxRect.bottom - boxRect.top);
    const float radius = std::min(3.5f, std::min(w, h) * 0.25f);

    if (!enabled) {
        painter.fillRoundRect(checked ? p.disabled : p.listHover, boxRect, radius);
        if (!checked)
            painter.strokeRoundRect(p.controlStroke, boxRect, 1.0f, radius);
    } else if (checked) {
        const D2D1_COLOR_F fill =
            pressed ? p.accentPressed : mixColor(p.accent, p.accentHover, hoverAmount);
        painter.fillRoundRect(fill, boxRect, radius);
    } else {
        const D2D1_COLOR_F fill =
            pressed ? p.controlPressed : mixColor(p.controlFill, p.controlHover, hoverAmount);
        painter.fillRoundRect(fill, boxRect, radius);
        painter.strokeRoundRect(p.textSecondary, boxRect, 1.0f, radius);
    }

    if (checked) {
        if (auto* target = painter.target()) {
            const D2D1_COLOR_F checkColor = enabled ? p.textOnAccent : p.cardFill;
            if (auto* brush = painter.brush(checkColor)) {
                Microsoft::WRL::ComPtr<ID2D1Factory> factory;
                target->GetFactory(&factory);
                Microsoft::WRL::ComPtr<ID2D1StrokeStyle> strokeStyle;
                if (factory) {
                    const D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
                        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_FLAT,
                        D2D1_LINE_JOIN_ROUND);
                    factory->CreateStrokeStyle(props, nullptr, 0, &strokeStyle);
                }
                const D2D1_POINT_2F p0{boxRect.left + w * 0.22f, boxRect.top + h * 0.52f};
                const D2D1_POINT_2F p1{boxRect.left + w * 0.43f, boxRect.top + h * 0.72f};
                const D2D1_POINT_2F p2{boxRect.left + w * 0.79f, boxRect.top + h * 0.29f};
                target->DrawLine(p0, p1, brush, 1.7f, strokeStyle.Get());
                target->DrawLine(p1, p2, brush, 1.7f, strokeStyle.Get());
            }
        }
    }

    if (focused && enabled) {
        painter.strokeRoundRect(p.accent,
                                D2D1::RectF(boxRect.left - 2.0f, boxRect.top - 2.0f,
                                            boxRect.right + 2.0f, boxRect.bottom + 2.0f),
                                1.5f, radius + 1.5f);
    }
}

D2D1_RECT_F segmentedOptionRect(const D2D1_RECT_F& track, size_t count, size_t index) {
    const float width =
        (track.right - track.left) / static_cast<float>(std::max<size_t>(1, count));
    const float left = track.left + static_cast<float>(index) * width;
    return D2D1::RectF(left, track.top, left + width, track.bottom);
}

void drawSegmented(FluentDialogSurface::Painter& painter, const D2D1_RECT_F& track,
                   std::span<const std::wstring> options, const SegmentedState& state,
                   const std::function<float(int)>& hover,
                   const std::function<bool(int)>& optionEnabled) {
    const auto& p = painter.colors();
    auto* format = painter.textFormat(font_sizes::label, 400, true, true);
    auto* selectedFormat = painter.textFormat(font_sizes::label, 600, true, true);
    const int count = static_cast<int>(options.size());
    if (!format || !selectedFormat || count == 0)
        return;
    const float optionWidth = (track.right - track.left) / static_cast<float>(count);
    const auto faceAt = [&](float position) {
        const float left = track.left + position * optionWidth;
        return D2D1::RectF(left + 2.0f, track.top + 2.0f, left + optionWidth - 2.0f,
                           track.bottom - 2.0f);
    };
    const auto enabledAt = [&](int index) {
        return state.enabled && (!optionEnabled || optionEnabled(index));
    };
    painter.fillRoundRect(p.listHover, track, kSegmentTrackRadius);
    for (int index = 0; index < count; ++index) {
        if (index == state.selected || !enabledAt(index))
            continue;
        if (state.pressed == index) {
            painter.fillRoundRect(p.listSelected, faceAt(static_cast<float>(index)),
                                  kSegmentRadius);
        } else if (const float amount = hover ? hover(index) : 0.0f; amount > 0.0f) {
            D2D1_COLOR_F hoverFill = p.listHover;
            hoverFill.a *= amount;
            painter.fillRoundRect(hoverFill, faceAt(static_cast<float>(index)), kSegmentRadius);
        }
    }
    if (state.selected >= 0 && state.selected < count) {
        const bool selectedEnabled = enabledAt(state.selected);
        const D2D1_RECT_F pill = faceAt(state.position >= 0.0f
                                            ? state.position
                                            : static_cast<float>(state.selected));
        painter.fillRoundRect(selectedEnabled ? (isDarkMode() ? p.controlHover : p.controlFill)
                                              : p.listSelected,
                              pill, kSegmentRadius);
        if (selectedEnabled)
            painter.strokeRoundRect(p.cardStroke, pill, 1.0f, kSegmentRadius);
        const float indicatorCenter = (pill.left + pill.right) * 0.5f;
        painter.fillRoundRect(
            selectedEnabled ? (state.pressed == state.selected ? p.accentPressed : p.accent)
                            : p.disabled,
            D2D1::RectF(indicatorCenter - kSegmentIndicatorW * 0.5f,
                        pill.bottom - 2.0f - kSegmentIndicatorH,
                        indicatorCenter + kSegmentIndicatorW * 0.5f, pill.bottom - 2.0f),
            kSegmentIndicatorH * 0.5f);
        if (selectedEnabled && state.focused)
            painter.strokeRoundRect(p.accent, pill, 1.5f, kSegmentRadius);
    }
    for (int index = 0; index < count; ++index) {
        const D2D1_RECT_F face = faceAt(static_cast<float>(index));
        painter.drawText(options[static_cast<size_t>(index)],
                         index == state.selected ? selectedFormat : format,
                         D2D1::RectF(face.left + 4.0f, face.top, face.right - 4.0f,
                                     face.bottom - 2.0f),
                         enabledAt(index) ? p.text : p.disabled);
    }
}

D2D1_COLOR_F drawButtonFace(FluentDialogSurface::Painter& painter, const D2D1_RECT_F& rect,
                            bool accent, bool enabled, float hover, bool pressed, bool focused) {
    const auto& p = painter.colors();
    D2D1_COLOR_F fill{};
    D2D1_COLOR_F textColor{};
    if (!enabled) {
        fill = p.listHover;
        textColor = p.disabled;
    } else if (accent) {
        fill = pressed ? p.accentPressed : mixColor(p.accent, p.accentHover, hover);
        textColor = p.textOnAccent;
    } else {
        fill = pressed ? p.controlPressed : mixColor(p.controlFill, p.controlHover, hover);
        textColor = p.text;
    }
    painter.fillRoundRect(fill, rect);
    if (!accent || !enabled)
        painter.strokeRoundRect(p.controlStroke, rect);
    if (focused && enabled) {
        painter.strokeRoundRect(accent ? p.textOnAccent : p.accent,
                                D2D1::RectF(rect.left + 1.5f, rect.top + 1.5f, rect.right - 1.5f,
                                            rect.bottom - 1.5f),
                                1.5f, std::max(1.0f, metrics::controlRadius - 1.0f));
    }
    return textColor;
}

void drawIconTile(FluentDialogSurface::Painter& painter, settings_icon::Kind icon,
                  const D2D1_RECT_F& rect, float radius, float iconSize, float strokeWidth) {
    auto* target = painter.target();
    if (!target)
        return;
    const D2D1_COLOR_F base = painter.colors().accent;
    const D2D1_GRADIENT_STOP stops[] = {{0.0f, mixWhite(base, 0.14f)}, {1.0f, base}};
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> stopCollection;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> gradient;
    if (SUCCEEDED(target->CreateGradientStopCollection(stops, 2, &stopCollection)) &&
        SUCCEEDED(target->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(rect.left, rect.top),
                                                D2D1::Point2F(rect.left, rect.bottom)),
            stopCollection.Get(), &gradient))) {
        target->FillRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), gradient.Get());
    } else {
        painter.fillRoundRect(base, rect, radius);
    }
    const float centerX = (rect.left + rect.right) * 0.5f;
    const float centerY = (rect.top + rect.bottom) * 0.5f;
    if (auto* brush = painter.brush(painter.colors().textOnAccent))
        settings_icon::draw(target, icon,
                            D2D1::RectF(centerX - iconSize * 0.5f, centerY - iconSize * 0.5f,
                                        centerX + iconSize * 0.5f, centerY + iconSize * 0.5f),
                            brush, strokeWidth);
}

// ---- 控件动效 ----

void ControlMotion::attach(HWND hwnd, std::function<void()> invalidate) {
    hwnd_ = hwnd;
    invalidate_ = std::move(invalidate);
}

float ControlMotion::hoverAmount() const { return motionProgress(hoverStartMs_, kHoverFadeMs); }

float ControlMotion::leaveAmount() const {
    return leaveId_ == 0 ? 0.0f
                         : leaveFrom_ * (1.0f - motionProgress(leaveStartMs_, kHoverFadeMs));
}

void ControlMotion::setHover(int id, int option) {
    if (id == hoverId_ && option == hoverOption_)
        return;
    const bool animate = hwnd_ && clientAnimationsEnabled();
    const float resumed = id == leaveId_ && option == leaveOption_ ? leaveAmount() : 0.0f;
    const ULONGLONG now = GetTickCount64();
    if (animate && hoverId_ != 0) {
        leaveId_ = hoverId_;
        leaveOption_ = hoverOption_;
        leaveFrom_ = hoverAmount();
        leaveStartMs_ = now;
    } else {
        leaveId_ = 0;
        leaveOption_ = -1;
        leaveFrom_ = 0.0f;
        leaveStartMs_ = 0;
    }
    hoverId_ = id;
    hoverOption_ = option;
    hoverStartMs_ =
        animate && id != 0
            ? now - static_cast<ULONGLONG>(resumed * static_cast<float>(kHoverFadeMs))
            : 0;
    if (animate)
        startTimer();
    if (invalidate_)
        invalidate_();
}

float ControlMotion::hover(int id, int option) const {
    if (id == 0)
        return 0.0f;
    if (hoverId_ == id && hoverOption_ == option)
        return hoverAmount();
    return leaveId_ == id && leaveOption_ == option ? leaveAmount() : 0.0f;
}

void ControlMotion::beginToggle(int id, float from) {
    if (!hwnd_ || !clientAnimationsEnabled()) {
        toggleId_ = 0;
        return;
    }
    toggleId_ = id;
    toggleFrom_ = std::clamp(from, 0.0f, 1.0f);
    toggleStartMs_ = GetTickCount64();
    startTimer();
}

float ControlMotion::togglePosition(int id, bool checked) const {
    const float target = checked ? 1.0f : 0.0f;
    if (toggleId_ == 0 || id != toggleId_)
        return target;
    return toggleFrom_ +
           (target - toggleFrom_) * easeOutCubic(motionProgress(toggleStartMs_, kToggleMotionMs));
}

void ControlMotion::beginSegment(int id, float from, int to) {
    if (!hwnd_ || !clientAnimationsEnabled()) {
        segmentId_ = 0;
        return;
    }
    segmentId_ = id;
    segmentFrom_ = from;
    segmentTo_ = to;
    segmentStartMs_ = GetTickCount64();
    startTimer();
}

float ControlMotion::segmentPosition(int id, int selected) const {
    const float target = static_cast<float>(selected);
    if (segmentId_ == 0 || id != segmentId_ || segmentTo_ != selected)
        return target;
    return segmentFrom_ + (target - segmentFrom_) *
                              easeOutCubic(motionProgress(segmentStartMs_, kSegmentMotionMs));
}

bool ControlMotion::running() const {
    return motionRunning(hoverStartMs_, kHoverFadeMs) ||
           (leaveId_ != 0 && motionRunning(leaveStartMs_, kHoverFadeMs)) ||
           (toggleId_ != 0 && motionRunning(toggleStartMs_, kToggleMotionMs)) ||
           (segmentId_ != 0 && motionRunning(segmentStartMs_, kSegmentMotionMs));
}

void ControlMotion::startTimer() {
    if (!hwnd_ || timerRunning_)
        return;
    timerRunning_ = SetTimer(hwnd_, timerId_, USER_TIMER_MINIMUM, nullptr) != 0;
    if (!timerRunning_)
        stop();
}

bool ControlMotion::onTimer(WPARAM timer) {
    if (timer != timerId_)
        return false;
    if (!running())
        stop();
    if (invalidate_)
        invalidate_();
    return true;
}

void ControlMotion::stop() {
    if (hwnd_ && timerRunning_ && IsWindow(hwnd_))
        KillTimer(hwnd_, timerId_);
    timerRunning_ = false;
    hoverStartMs_ = 0;
    leaveId_ = 0;
    leaveOption_ = -1;
    leaveFrom_ = 0.0f;
    leaveStartMs_ = 0;
    toggleId_ = 0;
    segmentId_ = 0;
    segmentTo_ = -1;
}

// ---- 自绘标题栏 ----

void CaptionBar::attach(HWND hwnd, FluentDialogSurface& surface, DWORD style, DWORD exStyle,
                        InteractiveFn interactive) {
    hwnd_ = hwnd;
    surface_ = &surface;
    style_ = style;
    exStyle_ = exStyle;
    hasMinimize_ = (style & WS_MINIMIZEBOX) != 0;
    hasMaximize_ = (style & WS_MAXIMIZEBOX) != 0;
    interactive_ = std::move(interactive);
    motion_.attach(hwnd, [this] { invalidateButtons(); });
}

void CaptionBar::setTitle(settings_icon::Kind icon, std::wstring text) {
    titleIcon_ = icon;
    titleText_ = std::move(text);
}

void CaptionBar::update(bool backdrop) {
    if (!hwnd_ || active_ == backdrop)
        return;
    active_ = backdrop;
    if (!active_) {
        motion_.stop();
        pressed_ = -1;
    }
    const LONG_PTR style = GetWindowLongPtrW(hwnd_, GWL_STYLE);
    SetWindowLongPtrW(hwnd_, GWL_STYLE,
                      active_ ? (style & ~static_cast<LONG_PTR>(WS_SYSMENU))
                              : (style | WS_SYSMENU));
    SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

float CaptionBar::clientWidthDip() const {
    RECT client{};
    if (!hwnd_ || !surface_ || !GetClientRect(hwnd_, &client))
        return 0.0f;
    return static_cast<float>(client.right - client.left) / surface_->dipScale();
}

int CaptionBar::buttonCount() const {
    return 1 + (hasMinimize_ ? 1 : 0) + (hasMaximize_ ? 1 : 0);
}

CaptionBar::Button CaptionBar::buttonAt(int index) const {
    if (index == buttonCount() - 1)
        return Button::Close;
    if (hasMinimize_ && index == 0)
        return Button::Minimize;
    return Button::Maximize;
}

D2D1_RECT_F CaptionBar::buttonRect(int index) const {
    if (!active_)
        return D2D1::RectF(0, 0, 0, 0);
    const float left = buttonsLeft() + kButtonWidth * static_cast<float>(index);
    return D2D1::RectF(left, 0.0f, left + kButtonWidth, kHeight);
}

float CaptionBar::buttonsLeft() const {
    const float width = clientWidthDip();
    return active_ ? width - kButtonWidth * static_cast<float>(buttonCount()) : width;
}

float CaptionBar::minClientAspectRatio(float minClientWidthDip, float minClientHeightDip) const {
    if (!active_ || !hwnd_ || minClientHeightDip <= 0.0f)
        return minClientHeightDip > 0.0f ? minClientWidthDip / minClientHeightDip : 1.0f;
    const UINT dpi = windowDpi(hwnd_);
    RECT frame{};
    if (!AdjustWindowRectExForDpi(&frame, style_, FALSE, exStyle_, dpi))
        return minClientWidthDip / minClientHeightDip;
    return minClientWidthDip /
           (minClientHeightDip + static_cast<float>(-frame.top) / dipScale(dpi));
}

int CaptionBar::buttonForHit(WPARAM hit) const {
    switch (hit) {
    case HTMINBUTTON:
        return hasMinimize_ ? 0 : -1;
    case HTMAXBUTTON:
        return hasMaximize_ ? (hasMinimize_ ? 1 : 0) : -1;
    case HTCLOSE:
        return buttonCount() - 1;
    default:
        return -1;
    }
}

LRESULT CaptionBar::hitTest(WPARAM wp, LPARAM lp) const {
    const LRESULT hit = DefWindowProcW(hwnd_, WM_NCHITTEST, wp, lp);
    if (hit != HTCLIENT)
        return hit;
    POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    ScreenToClient(hwnd_, &point);
    const UINT dpi = windowDpi(hwnd_);
    const int border =
        GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
    if ((style_ & WS_THICKFRAME) && !IsZoomed(hwnd_) && point.y < border)
        return HTTOP;
    const float scale = surface_->dipScale();
    const float x = static_cast<float>(point.x) / scale;
    const float y = static_cast<float>(point.y) / scale;
    // 按钮返回系统命中码：最大化按钮的 HTMAXBUTTON 用于触发 Win11 贴靠布局。
    for (int index = 0; index < buttonCount(); ++index) {
        if (!contains(buttonRect(index), x, y))
            continue;
        switch (buttonAt(index)) {
        case Button::Minimize:
            return HTMINBUTTON;
        case Button::Maximize:
            return HTMAXBUTTON;
        case Button::Close:
            return HTCLOSE;
        }
    }
    if (y < kHeight && !(interactive_ && interactive_(x, y)))
        return HTCAPTION;
    return HTCLIENT;
}

void CaptionBar::invalidateButtons() const {
    if (!active_ || !surface_)
        return;
    const float scale = surface_->dipScale();
    RECT dirty{};
    GetClientRect(hwnd_, &dirty);
    dirty.left = static_cast<LONG>(std::floor(buttonsLeft() * scale));
    dirty.bottom = static_cast<LONG>(std::ceil(kHeight * scale));
    surface_->invalidate(&dirty);
}

void CaptionBar::run(Button button) const {
    const WPARAM command = button == Button::Minimize ? SC_MINIMIZE
                           : button == Button::Close  ? SC_CLOSE
                           : IsZoomed(hwnd_)          ? SC_RESTORE
                                                      : SC_MAXIMIZE;
    // 投递执行：关闭会销毁窗口，不在当前非客户区消息内重入。
    PostMessageW(hwnd_, WM_SYSCOMMAND, command, 0);
}

// 去掉 WS_SYSMENU 后系统不再弹出窗口菜单，标题栏右键与 Alt+空格由这里补齐。
void CaptionBar::showSystemMenu(POINT screenPoint) const {
    HMENU menu = GetSystemMenu(hwnd_, FALSE);
    if (!menu)
        return;
    const bool zoomed = IsZoomed(hwnd_) != FALSE;
    const bool sizable = (style_ & WS_THICKFRAME) != 0;
    const auto enable = [menu](UINT command, bool enabled) {
        EnableMenuItem(menu, command, MF_BYCOMMAND | (enabled ? MF_ENABLED : MF_GRAYED));
    };
    enable(SC_RESTORE, zoomed);
    enable(SC_MOVE, !zoomed);
    enable(SC_SIZE, sizable && !zoomed);
    enable(SC_MINIMIZE, hasMinimize_);
    enable(SC_MAXIMIZE, hasMaximize_ && !zoomed);
    enable(SC_CLOSE, true);
    SetMenuDefaultItem(menu, SC_CLOSE, FALSE);
    const UINT align = GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : TPM_LEFTALIGN;
    const UINT command = static_cast<UINT>(TrackPopupMenu(
        menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | align, screenPoint.x, screenPoint.y, 0, hwnd_,
        nullptr));
    // 菜单的模态循环可能已关闭窗口；命令同样投递执行。
    if (command != 0 && IsWindow(hwnd_))
        PostMessageW(hwnd_, WM_SYSCOMMAND, command, 0);
}

void CaptionBar::clearPointer() {
    pressed_ = -1;
    motion_.setHover(0);
}

bool CaptionBar::handle(UINT msg, WPARAM wp, LPARAM lp, LRESULT& result) {
    if (!hwnd_)
        return false;
    switch (msg) {
    case WM_NCCALCSIZE:
        if (active_ && wp == TRUE) {
            // 保留左右和底部边框，只把原标题栏并入客户区；最大化时补回被屏幕裁掉的边框。
            auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp);
            const LONG top = params->rgrc[0].top;
            result = DefWindowProcW(hwnd_, msg, wp, lp);
            params->rgrc[0].top = top;
            if (IsZoomed(hwnd_)) {
                const UINT dpi = windowDpi(hwnd_);
                params->rgrc[0].top += GetSystemMetricsForDpi(SM_CYFRAME, dpi) +
                                       GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
            }
            return true;
        }
        return false;
    case WM_NCHITTEST:
        if (!active_)
            return false;
        result = hitTest(wp, lp);
        return true;
    case WM_NCMOUSEMOVE:
        if (active_) {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE | TME_NONCLIENT, hwnd_, 0};
            TrackMouseEvent(&track);
            motion_.setHover(buttonForHit(wp) + 1);
        }
        return false;
    case WM_NCMOUSELEAVE:
        if (active_ && (motion_.hoverId() != 0 || pressed_ >= 0)) {
            clearPointer();
            invalidateButtons();
        }
        return false;
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
        // 标题栏按钮不交给默认处理，否则系统会进入经典按钮的跟踪循环。
        if (const int index = active_ ? buttonForHit(wp) : -1; index >= 0) {
            pressed_ = index;
            invalidateButtons();
            result = 0;
            return true;
        }
        return false;
    case WM_NCLBUTTONUP:
        if (const int index = active_ ? buttonForHit(wp) : -1; index >= 0) {
            const bool clicked = pressed_ == index;
            pressed_ = -1;
            invalidateButtons();
            if (clicked)
                run(buttonAt(index));
            result = 0;
            return true;
        }
        if (active_ && pressed_ >= 0) {
            pressed_ = -1;
            invalidateButtons();
        }
        return false;
    case WM_NCRBUTTONUP:
        if (active_ && wp == HTCAPTION) {
            showSystemMenu(POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
            result = 0;
            return true;
        }
        return false;
    case WM_SYSCOMMAND:
        if (active_ && (wp & 0xFFF0) == SC_KEYMENU && lp == VK_SPACE) {
            const float scale = surface_->dipScale();
            POINT anchor{static_cast<LONG>(std::lround(20.0f * scale)),
                         static_cast<LONG>(std::lround(kHeight * scale))};
            ClientToScreen(hwnd_, &anchor);
            showSystemMenu(anchor);
            result = 0;
            return true;
        }
        return false;
    case WM_ACTIVATE:
        windowActive_ = LOWORD(wp) != WA_INACTIVE;
        if (active_ && surface_) {
            RECT dirty{};
            GetClientRect(hwnd_, &dirty);
            dirty.bottom = static_cast<LONG>(std::ceil(kHeight * surface_->dipScale()));
            surface_->invalidate(&dirty);
        }
        return false;
    case WM_TIMER:
        if (motion_.onTimer(wp)) {
            result = 0;
            return true;
        }
        return false;
    case WM_SIZE:
        // 最小化后不会再收到非客户区离开消息，恢复时按钮不能停留在悬停或按下状态。
        if (wp == SIZE_MINIMIZED)
            clearPointer();
        return false;
    case WM_DESTROY:
        motion_.stop();
        pressed_ = -1;
        active_ = false;
        return false;
    default:
        return false;
    }
}

// 窗口名称使用 14px 常规字重，失去焦点时图标与文字变灰；
// 按钮按 Windows 11 标题栏按钮的尺寸、配色与 Segoe Fluent Icons 字形绘制。
void CaptionBar::paint(FluentDialogSurface::Painter& painter, float titleRight) {
    if (!active_)
        return;
    const auto& p = painter.colors();
    const float centerY = kHeight * 0.5f;
    float textLeft = 20.0f;
    if (titleIcon_ != settings_icon::Kind::None) {
        const D2D1_RECT_F iconRect = D2D1::RectF(20.0f, centerY - 9.0f, 38.0f, centerY + 9.0f);
        if (auto* brush = painter.brush(windowActive_ ? p.accent : p.textSecondary))
            settings_icon::draw(painter.target(), titleIcon_, iconRect, brush, 1.3f);
        textLeft = iconRect.right + 10.0f;
    }
    if (!titleText_.empty()) {
        const float right = titleRight > 0.0f ? titleRight : buttonsLeft() - 12.0f;
        if (right > textLeft) {
            if (auto* format =
                    painter.textFormat(font_sizes::settings::windowTitle, 400, false, true))
                painter.drawTrimmedText(titleText_, format,
                                        D2D1::RectF(textLeft, 0.0f, right, kHeight),
                                        windowActive_ ? p.text : p.textSecondary);
        }
    }
    const bool dark = isDarkMode();
    auto* glyphFormat =
        painter.textFormat(kCaptionGlyphSize, 400, true, true, L"Segoe Fluent Icons");
    if (!glyphFormat)
        return;
    const D2D1_COLOR_F subtleHover = dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0605f)
                                          : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0373f);
    const D2D1_COLOR_F subtlePressed = dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0419f)
                                            : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0241f);
    const D2D1_COLOR_F closeRed = D2D1::ColorF(0xC4 / 255.0f, 0x2B / 255.0f, 0x1C / 255.0f);
    const D2D1_COLOR_F white = D2D1::ColorF(1.0f, 1.0f, 1.0f);
    const D2D1_COLOR_F idleGlyph = windowActive_ ? p.text : p.disabled;
    const bool zoomed = IsZoomed(hwnd_) != FALSE;
    for (int index = 0; index < buttonCount(); ++index) {
        const Button button = buttonAt(index);
        const D2D1_RECT_F rect = buttonRect(index);
        const bool pressed = pressed_ == index && motion_.hoverId() == index + 1;
        const float hover = motion_.hover(index + 1);
        D2D1_COLOR_F glyphColor = idleGlyph;
        if (button == Button::Close) {
            D2D1_COLOR_F fill = closeRed;
            fill.a = pressed ? 0.9f : hover;
            if (fill.a > 0.0f) {
                if (auto* brush = painter.brush(fill))
                    painter.target()->FillRectangle(rect, brush);
            }
            glyphColor = pressed ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.7f)
                                 : mixColor(idleGlyph, white, hover);
        } else if (pressed) {
            if (auto* brush = painter.brush(subtlePressed))
                painter.target()->FillRectangle(rect, brush);
            glyphColor = p.textSecondary;
        } else if (hover > 0.0f) {
            D2D1_COLOR_F fill = subtleHover;
            fill.a *= hover;
            if (auto* brush = painter.brush(fill))
                painter.target()->FillRectangle(rect, brush);
            glyphColor = mixColor(idleGlyph, p.text, hover);
        }
        const wchar_t* glyph = button == Button::Minimize ? L"\uE921"
                               : button == Button::Close  ? L"\uE8BB"
                               : zoomed                   ? L"\uE923"
                                                          : L"\uE922";
        painter.drawText(glyph, glyphFormat, rect, glyphColor);
    }
}

} // namespace fluent
