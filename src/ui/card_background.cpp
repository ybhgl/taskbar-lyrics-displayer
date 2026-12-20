#include "ui/card_background.h"

#include "ui/card_material.h"
#include "ui/card_timing.h"
#include "ui/fluent_theme.h"
#include "util/dominant_color.h"

#include <dwmapi.h>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace card_ui {
namespace {

constexpr DWORD kWdaExcludeFromCapture = 0x00000011; // WDA_EXCLUDEFROMCAPTURE (Win10 2004+)
constexpr float kCardCornerDip = 10.0f;

uint64_t steadyMilliseconds() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

D2D1_COLOR_F colorFromRef(COLORREF color, float alpha) {
    return D2D1::ColorF(GetRValue(color) / 255.0f, GetGValue(color) / 255.0f,
                        GetBValue(color) / 255.0f, alpha);
}

} // namespace

CardBackground::CardBackground() = default;

void CardBackground::setTheme(const PopupCardTheme& theme) {
    if (theme_ == theme)
        return;
    theme_ = theme;
    backdropDirty_ = true;
    hasLastCaptureRect_ = false;
    lastMaterialCaptureMs_ = 0;
    materialCaptured_ = false;
    albumPaletteApplied_ = false;
    if (!card_style::isLiveBackdropMaterial(theme_.mode))
        backdrop_.releaseCaptureResources();
}

void CardBackground::setDpi(UINT dpi) {
    if (dpi_ == dpi)
        return;
    dpi_ = dpi;
    backdropDirty_ = true;
    hasLastCaptureRect_ = false;
}

void CardBackground::resetLayout() {
    backdropDirty_ = true;
    hasLastCaptureRect_ = false;
}

void CardBackground::releaseDeviceResources() {
    backdrop_.releaseAll();
    albumGlow_.discardDeviceResources();
    micaTexture_.releaseDeviceResources();
    backdropGeometryReady_ = false;
    backdropDirty_ = true;
    materialCaptured_ = false;
    hasLastCaptureRect_ = false;
    lastMaterialCaptureMs_ = 0;
    albumPaletteApplied_ = false;
    hasLastCaptureRect_ = false;
}

void CardBackground::releaseAll() { releaseDeviceResources(); }

bool CardBackground::syncCaptureExclusion(HWND hwnd) {
    if (!hwnd)
        return false;
    const bool want = theme_.enabled && card_style::isLiveBackdropMaterial(theme_.mode);
    if (want == excludeFromCaptureSet_)
        return excludeFromCaptureSet_;
    if (want) {
        excludeFromCaptureSet_ =
            SetWindowDisplayAffinity(hwnd, kWdaExcludeFromCapture) != FALSE;
        if (excludeFromCaptureSet_ && IsWindowVisible(hwnd))
            DwmFlush();
    } else {
        SetWindowDisplayAffinity(hwnd, 0);
        excludeFromCaptureSet_ = false;
    }
    return excludeFromCaptureSet_;
}

void CardBackground::clearCaptureExclusion(HWND hwnd) {
    if (excludeFromCaptureSet_ && hwnd) {
        SetWindowDisplayAffinity(hwnd, 0);
        excludeFromCaptureSet_ = false;
    }
    hasLastCaptureRect_ = false;
    lastMaterialCaptureMs_ = 0;
}

int CardBackground::animationIntervalMs(HWND hwnd) const {
    if (!theme_.enabled)
        return 0;
    if (card_style::isLiveBackdropMaterial(theme_.mode)) {
        if (!excludeFromCaptureSet_)
            return 0;
        return static_cast<int>(card_timing::frameIntervalMs(hwnd, theme_.renderMode));
    }
    if (theme_.mode == MediaPopupBackground::AlbumGlow && theme_.flowEnabled)
        return static_cast<int>(card_timing::frameIntervalMs(hwnd, theme_.renderMode));
    return 0;
}

void CardBackground::ensureAlbumPalette(bool dark) {
    const AlbumPalette palette = theme_.albumPaletteAvailable
                                     ? theme_.albumPalette
                                     : deriveAlbumPalette(fluent::accentColor());
    if (!albumPaletteApplied_ || appliedAlbumPalette_ != palette) {
        albumGlow_.setPalette(palette, false);
        appliedAlbumPalette_ = palette;
        albumPaletteApplied_ = true;
    }
    albumGlow_.advance(theme_.flowEnabled);
    (void)dark;
}

void CardBackground::prepare(HWND hwnd, ID2D1DeviceContext* rt, const RECT& cardRectPx,
                             float widthDip, float heightDip, float cornerDip) {
    if (!theme_.enabled || !rt)
        return;
    if (theme_.mode == MediaPopupBackground::AlbumGlow) {
        ensureAlbumPalette(fluent::isDarkMode(fluent::ThemeTarget::Window));
        return;
    }
    if (card_style::usesWallpaperMaterial(theme_.mode)) {
        if (theme_.focused && card_style::micaMaterialAvailable())
            micaTexture_.prepare(rt, cardRectPx, dpi_, theme_.mode,
                                 fluent::isDarkMode(fluent::ThemeTarget::Window));
        return;
    }
    if (!card_style::isLiveBackdropMaterial(theme_.mode))
        return;
    if (!backdropGeometryReady_ || backdropWidth_ != widthDip || backdropHeight_ != heightDip) {
        Microsoft::WRL::ComPtr<ID2D1Factory> factory;
        rt->GetFactory(&factory);
        backdrop_.createGeometryAndLayer(factory.Get(), rt, widthDip, heightDip,
                                         cornerDip > 0.0f ? cornerDip : kCardCornerDip);
        backdropWidth_ = widthDip;
        backdropHeight_ = heightDip;
        backdropGeometryReady_ = true;
        backdropDirty_ = true;
    }
    const int widthPx = cardRectPx.right - cardRectPx.left;
    const int heightPx = cardRectPx.bottom - cardRectPx.top;
    if (!hwnd || widthPx <= 0 || heightPx <= 0)
        return;
    const bool rectChanged =
        !hasLastCaptureRect_ || !EqualRect(&cardRectPx, &lastCaptureRect_);
    const uint64_t nowMs = steadyMilliseconds();
    const uint64_t recaptureInterval =
        excludeFromCaptureSet_
            ? static_cast<uint64_t>(card_timing::frameIntervalMs(hwnd, theme_.renderMode))
            : 500;
    // 以“已尝试过抓屏”为准而不是 materialCaptured_：首次抓屏失败后仍按帧间隔重试。
    const bool refreshDue = hasLastCaptureRect_ && excludeFromCaptureSet_ &&
                            (lastMaterialCaptureMs_ == 0 ||
                             nowMs - lastMaterialCaptureMs_ >= recaptureInterval);
    if (!backdropDirty_ && !rectChanged && !refreshDue)
        return;
    backdrop_.markDirty();
    const bool ok =
        backdrop_.capture(hwnd, nullptr, cardRectPx, dpi_, rt, false, true, false,
                          excludeFromCaptureSet_, card_style::blurSigmaDip(theme_.mode));
    lastCaptureRect_ = cardRectPx;
    hasLastCaptureRect_ = true;
    lastMaterialCaptureMs_ = nowMs;
    backdropDirty_ = false;
    if (ok)
        materialCaptured_ = backdrop_.hasBackdrop();
    else if (!backdrop_.hasBackdrop())
        materialCaptured_ = false;
    // 抓屏暂时失败（例如卡片完整拖出屏幕）时保留上一次有效材质，避免闪回纯色。
}

void CardBackground::draw(ID2D1DeviceContext* rt, float widthDip, float heightDip,
                          float cornerDip, ID2D1SolidColorBrush* scratchBrush) {
    if (!theme_.enabled || !rt)
        return;
    const bool dark = fluent::isDarkMode(fluent::ThemeTarget::Window);
    const auto& p = fluent::palette(fluent::ThemeTarget::Window);
    const auto card = D2D1::RoundedRect(
        D2D1::RectF(0.0f, 0.0f, widthDip, heightDip), cornerDip, cornerDip);
    auto fill = [&](const D2D1_COLOR_F& color) {
        if (!scratchBrush)
            return;
        const D2D1_COLOR_F previous = scratchBrush->GetColor();
        scratchBrush->SetColor(color);
        rt->FillRoundedRectangle(card, scratchBrush);
        scratchBrush->SetColor(previous);
    };
    const MediaPopupBackground mode = theme_.mode;
    if (card_style::usesWallpaperMaterial(mode)) {
        if (theme_.focused && card_style::micaMaterialAvailable() && micaTexture_.available())
            micaTexture_.draw(rt, card);
        else
            fill(card_style::micaFallbackFill(mode, dark));
    } else if (card_style::isLiveBackdropMaterial(mode) && materialCaptured_) {
        backdrop_.drawBackdrop(rt, widthDip, heightDip, true, false);
        fill(card_style::acrylicTint(mode, dark));
    } else if (mode == MediaPopupBackground::AlbumGlow) {
        fill(p.windowBg);
        const AlbumPalette palette = theme_.albumPaletteAvailable
                                         ? theme_.albumPalette
                                         : deriveAlbumPalette(fluent::accentColor());
        if (!albumGlow_.hasPalette())
            albumGlow_.setPalette(palette, false);
        albumGlow_.draw(rt, graphics::AlbumGlowShape{card},
                        graphics::AlbumGlowStyle{!dark, 1.0f, 1.0f});
    } else if (card_style::isLiveBackdropMaterial(mode)) {
        fill(p.cardFillSolid);
    } else {
        fill(solidFill(dark));
    }
}

D2D1_COLOR_F CardBackground::solidFill(bool dark) const {
    (void)dark;
    if (theme_.followAlbum && theme_.albumColorAvailable)
        return colorFromRef(theme_.albumColor, 1.0f);
    if (theme_.colorCustomized)
        return colorFromRef(theme_.color, 1.0f);
    return fluent::palette(fluent::ThemeTarget::Window).windowBg;
}

bool CardBackground::hasTextContrastLuminance() const {
    if (!theme_.enabled)
        return false;
    if (card_style::isLiveBackdropMaterial(theme_.mode))
        return materialCaptured_ && backdrop_.hasContrastReady();
    if (card_style::usesWallpaperMaterial(theme_.mode)) {
        if (!(theme_.focused && card_style::micaMaterialAvailable()))
            return true;
        return micaTexture_.available();
    }
    return true;
}

float CardBackground::textLuminance(bool dark) const {
    const MediaPopupBackground mode = theme_.mode;
    if (card_style::usesWallpaperMaterial(mode)) {
        if (theme_.focused && card_style::micaMaterialAvailable() && micaTexture_.available())
            return micaTexture_.luminance();
        return card_style::colorLuminance(card_style::micaFallbackFill(mode, dark));
    }
    if (card_style::isLiveBackdropMaterial(mode)) {
        if (materialCaptured_ && backdrop_.hasContrastReady())
            return card_style::materialLuminance(backdrop_.lastLuminance(), mode, dark);
        return card_style::colorLuminance(fluent::palette(fluent::ThemeTarget::Window).cardFillSolid);
    }
    if (mode == MediaPopupBackground::AlbumGlow) {
        const AlbumPalette palette = theme_.albumPaletteAvailable
                                         ? theme_.albumPalette
                                         : deriveAlbumPalette(fluent::accentColor());
        return card_style::albumGlowLuminance(palette, !dark);
    }
    return card_style::colorLuminance(solidFill(dark));
}

} // namespace card_ui
