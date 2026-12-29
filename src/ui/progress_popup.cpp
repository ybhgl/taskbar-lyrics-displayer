#include "progress_popup.h"

#include "logging/runtime_logger.h"
#include "ui/anchored_popup.h"
#include "ui/fluent_theme.h"
#include "util/com_release.h"

#include <d2d1_1.h>
#include <dwrite.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cwchar>
#include <string>

namespace {

constexpr wchar_t kWndClassName[] = L"QQMusicLyricProgressPopup";
constexpr UINT_PTR kHideTimer = 1;
constexpr UINT_PTR kIdleReleaseTimer = 2;
constexpr UINT kHideDelayMs = 260;
constexpr UINT kIdleReleaseMs = 15000;

constexpr float kWidthDip = 256.0f;
constexpr float kHeightDip = 44.0f;
constexpr float kCurrentLeftDip = 8.0f;
constexpr float kCurrentRightDip = 56.0f;
constexpr float kTrackLeftDip = 64.0f;
constexpr float kTrackRightDip = 192.0f;
constexpr float kDurationLeftDip = 200.0f;
constexpr float kDurationRightDip = 248.0f;
constexpr float kKnobRadiusDip = 6.5f;
constexpr float kTrackHitPaddingDip = 8.0f;
constexpr float kTrackHalfHitDip = 16.0f;
constexpr anchored_popup::SliderTrack kTrack{kTrackLeftDip, kTrackRightDip, kKnobRadiusDip};
constexpr int64_t kWheelStepMs = 5000;
constexpr ULONGLONG kPendingSeekHoldMs = 1500;
constexpr int64_t kPendingSeekConfirmToleranceMs = 2000;
constexpr ULONGLONG kDragRenderMinIntervalMs = 12;

std::wstring formatTime(int64_t ms) {
    const int64_t totalSec = std::max<int64_t>(0, ms) / 1000;
    const int64_t hours = totalSec / 3600;
    const int64_t minutes = (totalSec % 3600) / 60;
    const int64_t seconds = totalSec % 60;
    wchar_t buf[32]{};
    if (hours > 0)
        swprintf_s(buf, L"%lld:%02lld:%02lld", static_cast<long long>(hours),
                   static_cast<long long>(minutes), static_cast<long long>(seconds));
    else
        swprintf_s(buf, L"%lld:%02lld", static_cast<long long>(minutes),
                   static_cast<long long>(seconds));
    return buf;
}

} // namespace

struct ProgressPopup::Impl {
    HWND hwnd = nullptr;
    bool visible = false;
    bool anchorHover = false;
    bool popupHover = false;
    bool hoverSlider = false;
    bool dragging = false;

    uint64_t sessionGeneration = 0;
    int64_t positionMs = 0;
    int64_t previewPositionMs = 0;
    int64_t durationMs = 0;
    bool available = false;
    bool pendingSeek = false;
    int64_t pendingSeekTargetMs = 0;
    ULONGLONG pendingSeekUntilMs = 0;
    ULONGLONG lastDragRenderMs = 0;
    float lastRenderedFillRight = -1.0f;
    int64_t lastRenderedSecond = -1;
    std::function<void(uint64_t, int64_t)> onSeek;

    anchored_popup::Surface surface;
    IDWriteTextFormat* fmtCurrent = nullptr;
    IDWriteTextFormat* fmtDuration = nullptr;
    uint64_t fontRevision = 0;
    ULONGLONG resourceReleaseAt = 0;

    float dip(int px) const { return surface.dip(px); }

    void cancelIdleRelease() {
        if (hwnd)
            KillTimer(hwnd, kIdleReleaseTimer);
        resourceReleaseAt = 0;
    }

    void scheduleIdleRelease() {
        if (!hwnd || visible || !surface.hasResources() || resourceReleaseAt != 0)
            return;
        resourceReleaseAt = GetTickCount64() + kIdleReleaseMs;
        if (!SetTimer(hwnd, kIdleReleaseTimer, kIdleReleaseMs, nullptr)) {
            resourceReleaseAt = 0;
            releaseResources();
        }
    }

    void releaseResources() {
        cancelIdleRelease();
        surface.releaseResources();
    }

    void resetRenderDevice() {
        releaseResources();
        if (visible)
            render();
    }

    void releaseFormats() {
        releaseCom(fmtCurrent);
        releaseCom(fmtDuration);
    }

    bool ensureFormats() {
        const auto revision = fluent::uiFontRevision();
        if (fmtCurrent && fmtDuration && fontRevision == revision)
            return true;
        releaseFormats();
        IDWriteFactory* dwrite = surface.dwrite();
        if (!dwrite ||
            FAILED(fluent::createUiTextFormat(dwrite, fluent::font_sizes::caption,
                                              DWRITE_FONT_WEIGHT_NORMAL, &fmtCurrent)) ||
            FAILED(fluent::createUiTextFormat(dwrite, fluent::font_sizes::caption,
                                              DWRITE_FONT_WEIGHT_NORMAL, &fmtDuration))) {
            releaseFormats();
            return false;
        }
        fmtCurrent->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
        fmtCurrent->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fluent::applyUiFontFallback(fmtCurrent);
        fmtDuration->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        fmtDuration->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fluent::applyUiFontFallback(fmtDuration);
        fontRevision = revision;
        return true;
    }

    int64_t displayPositionMs() const {
        const int64_t raw = dragging      ? previewPositionMs
                            : pendingSeek ? pendingSeekTargetMs
                                          : positionMs;
        return durationMs > 0 ? std::clamp<int64_t>(raw, 0, durationMs) : 0;
    }

    float valueFraction() const {
        if (!available || durationMs <= 0)
            return 0.0f;
        return std::clamp(
            static_cast<float>(displayPositionMs()) / static_cast<float>(durationMs), 0.0f, 1.0f);
    }

    int64_t positionAt(float xDip) const {
        if (durationMs <= 0)
            return 0;
        const double fraction = std::clamp(
            static_cast<double>(xDip - kTrackLeftDip) / (kTrackRightDip - kTrackLeftDip), 0.0, 1.0);
        return std::clamp<int64_t>(static_cast<int64_t>(std::llround(fraction * durationMs)), 0,
                                   durationMs);
    }

    bool hitSlider(float xDip, float yDip) const {
        const float cy = kHeightDip * 0.5f;
        return xDip >= kTrackLeftDip - kTrackHitPaddingDip &&
               xDip <= kTrackRightDip + kTrackHitPaddingDip &&
               std::fabs(yDip - cy) <= kTrackHalfHitDip;
    }

    void clearPendingSeek() {
        pendingSeek = false;
        pendingSeekTargetMs = 0;
        pendingSeekUntilMs = 0;
    }

    void commitSeek(int64_t targetMs) {
        if (!available || durationMs <= 0)
            return;
        targetMs = std::clamp<int64_t>(targetMs, 0, durationMs);
        positionMs = targetMs;
        previewPositionMs = targetMs;
        pendingSeek = true;
        pendingSeekTargetMs = targetMs;
        pendingSeekUntilMs = GetTickCount64() + kPendingSeekHoldMs;
        if (visible)
            render();
        if (onSeek)
            onSeek(sessionGeneration, targetMs);
    }

    bool render() {
        if (!hwnd || !ensureFormats())
            return false;
        D2D1_SIZE_F size{};
        ID2D1RenderTarget* rt = surface.beginDraw(hwnd, size);
        if (!rt)
            return false;
        const auto& brushes = surface.brushes();
        const float h = size.height;
        const std::wstring currentText = available ? formatTime(displayPositionMs()) : L"--:--";
        const std::wstring totalText = available && durationMs > 0 ? formatTime(durationMs) : L"--:--";

        rt->DrawTextW(currentText.c_str(), static_cast<UINT32>(currentText.size()), fmtCurrent,
                      D2D1::RectF(kCurrentLeftDip, 0.0f, kCurrentRightDip, h),
                      available ? brushes.text : brushes.secondary, D2D1_DRAW_TEXT_OPTIONS_CLIP);

        const float fraction = valueFraction();
        lastRenderedFillRight = kTrackLeftDip + (kTrackRightDip - kTrackLeftDip) * fraction;
        lastRenderedSecond = displayPositionMs() / 1000;
        surface.drawSlider(rt, kTrack, h * 0.5f, fraction, available, true, hoverSlider,
                           dragging);

        rt->DrawTextW(totalText.c_str(), static_cast<UINT32>(totalText.size()), fmtDuration,
                      D2D1::RectF(kDurationLeftDip, 0.0f, kDurationRightDip, h),
                      brushes.secondary, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        return surface.endDraw();
    }

    void scheduleHide() {
        if (!hwnd || !visible || anchorHover || popupHover || dragging)
            return;
        SetTimer(hwnd, kHideTimer, kHideDelayMs, nullptr);
    }

    void showNear(const RECT& anchorRect, bool verticalTaskbar, bool popupOnRight) {
        if (!hwnd || !available || durationMs <= 0)
            return;
        cancelIdleRelease();
        if (!visible)
            surface.syncBackdrop(hwnd);
        KillTimer(hwnd, kHideTimer);
        const float s = surface.scale();
        const SIZE popup{static_cast<LONG>(std::lround(kWidthDip * s)),
                         static_cast<LONG>(std::lround(kHeightDip * s))};
        const POINT origin = anchored_popup::placeNear(
            anchorRect, verticalTaskbar, popupOnRight, popup,
            static_cast<int>(std::lround(6.0f * s)));
        SetWindowPos(hwnd, HWND_TOPMOST, origin.x, origin.y, popup.cx, popup.cy,
                     SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        if (!visible) {
            if (!render())
                return;
            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            visible = true;
        }
    }

    void hide() {
        if (!hwnd)
            return;
        KillTimer(hwnd, kHideTimer);
        dragging = false;
        hoverSlider = false;
        if (visible) {
            visible = false;
            ShowWindow(hwnd, SW_HIDE);
        }
        if (GetCapture() == hwnd)
            ReleaseCapture();
        scheduleIdleRelease();
    }

    void trackMouseLeave() {
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
    }

    LRESULT handle(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        if (LRESULT result = 0; anchored_popup::handleFrameMessage(msg, wp, result))
            return result;
        switch (msg) {
        case WM_CREATE:
            return 0;
        case WM_MOUSEMOVE: {
            const POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            RECT client{};
            GetClientRect(hwnd, &client);
            popupHover = PtInRect(&client, point) != FALSE;
            if (popupHover || dragging)
                KillTimer(hwnd, kHideTimer);
            if (popupHover)
                trackMouseLeave();
            const float x = dip(GET_X_LPARAM(lp));
            const float y = dip(GET_Y_LPARAM(lp));
            if (dragging) {
                const int64_t next = positionAt(x);
                if (next != previewPositionMs) {
                    previewPositionMs = next;
                    const float nextFillRight =
                        kTrackLeftDip + (kTrackRightDip - kTrackLeftDip) * valueFraction();
                    const int64_t nextSecond = next / 1000;
                    const ULONGLONG now = GetTickCount64();
                    if (nextSecond != lastRenderedSecond ||
                        (std::fabs(nextFillRight - lastRenderedFillRight) >= 0.5f &&
                         now - lastDragRenderMs >= kDragRenderMinIntervalMs)) {
                        lastDragRenderMs = now;
                        render();
                    }
                }
            } else {
                const bool hover = available && hitSlider(x, y);
                if (hover != hoverSlider) {
                    hoverSlider = hover;
                    render();
                }
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            popupHover = false;
            hoverSlider = false;
            if (visible)
                render();
            scheduleHide();
            return 0;
        case WM_LBUTTONDOWN: {
            if (!available || durationMs <= 0)
                return 0;
            const float x = dip(GET_X_LPARAM(lp));
            const float y = dip(GET_Y_LPARAM(lp));
            if (hitSlider(x, y)) {
                KillTimer(hwnd, kHideTimer);
                dragging = true;
                previewPositionMs = positionAt(x);
                lastDragRenderMs = GetTickCount64();
                SetCapture(hwnd);
                render();
            }
            return 0;
        }
        case WM_LBUTTONUP:
            if (dragging) {
                dragging = false;
                if (GetCapture() == hwnd)
                    ReleaseCapture();
                commitSeek(positionAt(dip(GET_X_LPARAM(lp))));
                scheduleHide();
            }
            return 0;
        case WM_CAPTURECHANGED:
            if (dragging) {
                dragging = false;
                if (visible)
                    render();
                scheduleHide();
            }
            return 0;
        case WM_MOUSEWHEEL: {
            if (!available || durationMs <= 0)
                return 0;
            const int steps = GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA;
            if (steps != 0)
                commitSeek(displayPositionMs() + static_cast<int64_t>(steps) * kWheelStepMs);
            return 0;
        }
        case WM_TIMER:
            if (wp == kHideTimer) {
                KillTimer(hwnd, kHideTimer);
                if (!anchorHover && !popupHover && !dragging)
                    hide();
            } else if (wp == kIdleReleaseTimer) {
                if (!visible && resourceReleaseAt != 0 && GetTickCount64() >= resourceReleaseAt) {
                    releaseResources();
                    runtime_log::writef(L"[ui][progress-popup] idle resources released");
                }
            }
            return 0;
        case WM_DPICHANGED: {
            surface.setDpi(GetDpiForWindow(hwnd));
            releaseResources();
            const auto* suggested = reinterpret_cast<const RECT*>(lp);
            const float s = surface.scale();
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                         static_cast<int>(std::lround(kWidthDip * s)),
                         static_cast<int>(std::lround(kHeightDip * s)),
                         SWP_NOACTIVATE | SWP_NOZORDER);
            if (visible)
                render();
            return 0;
        }
        case WM_SETTINGCHANGE:
        case WM_THEMECHANGED:
        case WM_DWMCOMPOSITIONCHANGED: {
            const bool prevAcrylic = surface.nativeAcrylic();
            if (surface.syncBackdrop(hwnd) != prevAcrylic) {
                runtime_log::writef(L"[progress-popup] backdrop mode changed acrylic=%d",
                                    surface.nativeAcrylic() ? 1 : 0);
            }
            if (visible)
                render();
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            render();
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_CLOSE:
            hide();
            return 0;
        case WM_DESTROY:
            KillTimer(h, kHideTimer);
            KillTimer(h, kIdleReleaseTimer);
            resourceReleaseAt = 0;
            releaseFormats();
            surface.releaseAll();
            hwnd = nullptr;
            return 0;
        case WM_NCDESTROY:
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            hwnd = nullptr;
            break;
        }
        return DefWindowProcW(h, msg, wp, lp);
    }
};

ProgressPopup::ProgressPopup() : impl_(std::make_unique<Impl>()) {}

ProgressPopup::~ProgressPopup() {
    destroy();
}

bool ProgressPopup::create(HINSTANCE inst) {
    if (impl_->hwnd)
        return true;
    impl_->hwnd = anchored_popup::createWindow(inst, kWndClassName,
                                               anchored_popup::windowProc<Impl>, impl_.get());
    if (!impl_->hwnd)
        return false;
    const UINT dpi = GetDpiForWindow(impl_->hwnd);
    impl_->surface.setDpi(dpi != 0 ? dpi : GetDpiForSystem());
    if (!impl_->surface.syncBackdrop(impl_->hwnd))
        runtime_log::writef(L"[progress-popup] native Acrylic unavailable, using fallback surface");
    if (!impl_->surface.initialize()) {
        runtime_log::writef(L"[progress-popup] renderer initialization failed");
        destroy();
        return false;
    }
    return true;
}

void ProgressPopup::destroy() {
    if (!impl_)
        return;
    impl_->hide();
    if (impl_->hwnd) {
        DestroyWindow(impl_->hwnd);
        impl_->hwnd = nullptr;
    }
    impl_->surface.releaseAll();
}

void ProgressPopup::setProgress(uint64_t sessionGeneration, int64_t positionMs, int64_t durationMs,
                                bool available) {
    if (!impl_)
        return;
    const bool nextAvailable = available && durationMs > 0;
    const int64_t nextDuration = nextAvailable ? durationMs : 0;
    const int64_t nextPosition = nextAvailable ? std::clamp<int64_t>(positionMs, 0, nextDuration) : 0;
    const bool sessionChanged = impl_->sessionGeneration != sessionGeneration;
    if (sessionChanged || !nextAvailable) {
        impl_->clearPendingSeek();
        if (impl_->dragging) {
            impl_->dragging = false;
            if (impl_->hwnd && GetCapture() == impl_->hwnd)
                ReleaseCapture();
        }
    } else if (impl_->pendingSeek) {
        const ULONGLONG now = GetTickCount64();
        const bool confirmed =
            std::llabs(nextPosition - impl_->pendingSeekTargetMs) <= kPendingSeekConfirmToleranceMs;
        if (confirmed || now >= impl_->pendingSeekUntilMs) {
            impl_->clearPendingSeek();
        } else {
            // SMTC 异步跳转尚未回读到新位置，忽略旧锚点推算帧以防滑块回弹抽搐。
            impl_->durationMs = nextDuration;
            return;
        }
    }
    const bool changed = sessionChanged || impl_->available != nextAvailable ||
                         impl_->durationMs != nextDuration ||
                         (!impl_->dragging && impl_->positionMs / 200 != nextPosition / 200);
    impl_->sessionGeneration = sessionGeneration;
    impl_->available = nextAvailable;
    impl_->durationMs = nextDuration;
    impl_->positionMs = nextPosition;
    if (!nextAvailable) {
        impl_->hide();
        return;
    }
    if (changed && impl_->visible && !impl_->dragging)
        impl_->render();
}

void ProgressPopup::seekBy(int64_t deltaMs) {
    if (!impl_ || !impl_->available || impl_->durationMs <= 0 || deltaMs == 0)
        return;
    impl_->commitSeek(impl_->displayPositionMs() + deltaMs);
}

void ProgressPopup::setCallback(std::function<void(uint64_t, int64_t)> cb) {
    if (impl_)
        impl_->onSeek = std::move(cb);
}

void ProgressPopup::showNear(const RECT& anchorRect, bool verticalTaskbar, bool popupOnRight) {
    if (impl_)
        impl_->showNear(anchorRect, verticalTaskbar, popupOnRight);
}

void ProgressPopup::hide() {
    if (impl_)
        impl_->hide();
}

bool ProgressPopup::isVisible() const {
    return impl_ && impl_->visible;
}

bool ProgressPopup::holdsPointer(POINT screenPoint) const {
    return impl_ && impl_->visible && anchored_popup::holdsPointer(impl_->hwnd, screenPoint);
}

void ProgressPopup::onAnchorEnter() {
    if (!impl_)
        return;
    impl_->anchorHover = true;
    if (impl_->hwnd)
        KillTimer(impl_->hwnd, kHideTimer);
}

void ProgressPopup::onAnchorLeave() {
    if (!impl_)
        return;
    impl_->anchorHover = false;
    impl_->scheduleHide();
}

void ProgressPopup::resetRenderDevice() {
    if (impl_)
        impl_->resetRenderDevice();
}
