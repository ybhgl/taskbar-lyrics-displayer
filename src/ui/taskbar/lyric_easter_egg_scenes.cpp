#include "ui/taskbar/lyric_easter_eggs.h"
#include "ui/taskbar/lyric_easter_egg_math.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <iterator>
#include <utility>

namespace {
using lyric_egg_math::cubic;
using lyric_egg_math::kPi;
using lyric_egg_math::variation;
} // namespace

ID2D1StrokeStyle* LyricEasterEggs::roundStroke(ID2D1DeviceContext* target) {
    if (!roundStroke_) {
        Microsoft::WRL::ComPtr<ID2D1Factory> factory;
        target->GetFactory(factory.GetAddressOf());
        if (factory)
            factory->CreateStrokeStyle(
                D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                            D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND),
                nullptr, 0, roundStroke_.GetAddressOf());
    }
    return roundStroke_.Get();
}

bool LyricEasterEggs::ensureFlagBitmaps(ID2D1DeviceContext* target) {
    if (std::all_of(flagBitmaps_.begin(), flagBitmaps_.end(),
                    [](const auto& bitmap) { return bitmap.Get() != nullptr; }))
        return true;
    decltype(flagBitmaps_) bitmaps;
    const auto size = D2D1::SizeF(192.0f, 128.0f);
    const auto pixels = D2D1::SizeU(384, 256);
    for (size_t index = 0; index < bitmaps.size(); ++index) {
        const auto flag = static_cast<Flag>(index);
        Microsoft::WRL::ComPtr<ID2D1BitmapRenderTarget> canvas;
        if (FAILED(target->CreateCompatibleRenderTarget(
                &size, &pixels, nullptr, D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE,
                canvas.GetAddressOf())))
            return false;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> ink;
        const auto red = D2D1::ColorF(0xDE2910);
        const auto gold = D2D1::ColorF(0xFFDE00);
        const auto green = D2D1::ColorF(0x00785E);
        if (FAILED(canvas->CreateSolidColorBrush(red, ink.GetAddressOf())))
            return false;
        const float scale = canvas->GetSize().height;
        const auto base = D2D1::Matrix3x2F::Scale(scale, scale);
        canvas->BeginDraw();
        canvas->Clear(flag == Flag::Macau ? green : red);
        auto star = [&](D2D1_POINT_2F center, float radius, float degrees,
                         const D2D1_MATRIX_3X2_F& transform, D2D1_COLOR_F color) {
            canvas->SetTransform(D2D1::Matrix3x2F::Scale(radius, radius) *
                D2D1::Matrix3x2F::Rotation(degrees) *
                D2D1::Matrix3x2F::Translation(center.x, center.y) * transform);
            ink->SetColor(color);
            canvas->FillGeometry(flagStar_.Get(), ink.Get());
        };
        if (flag == Flag::China) {
            star({0.25f, 0.25f}, 0.15f, 0.0f, base, gold);
            constexpr D2D1_POINT_2F stars[] = {
                {0.50f, 0.10f}, {0.60f, 0.20f}, {0.60f, 0.35f}, {0.50f, 0.45f},
            };
            for (const auto center : stars) {
                const float angle = std::atan2(0.25f - center.y, 0.25f - center.x);
                star(center, 0.05f, angle * 180.0f / kPi + 90.0f, base, gold);
            }
        } else if (flag == Flag::HongKong) {
            const auto flower = D2D1::Matrix3x2F::Scale(0.30f, 0.30f) *
                D2D1::Matrix3x2F::Translation(0.75f, 0.50f) * base;
            for (int petalIndex = 0; petalIndex < 5; ++petalIndex) {
                const auto petal = D2D1::Matrix3x2F::Rotation(petalIndex * 72.0f) * flower;
                canvas->SetTransform(petal);
                ink->SetColor(D2D1::ColorF(D2D1::ColorF::White));
                canvas->FillGeometry(bauhiniaPetal_.Get(), ink.Get());
                ink->SetColor(red);
                canvas->DrawGeometry(bauhiniaVein_.Get(), ink.Get(), 0.035f);
                star({-0.17f, -0.64f}, 0.105f, -15.0f, petal, red);
            }
        } else if (flag == Flag::Macau) {
            // 三瓣白莲花、弧形五星、大桥与由近向远变细的海水。
            star({0.75f, 0.19f}, 0.075f, 0.0f, base, gold);
            constexpr D2D1_POINT_2F smallStars[] = {
                {0.51f, 0.32f}, {0.61f, 0.23f}, {0.89f, 0.23f}, {0.99f, 0.32f},
            };
            for (const auto center : smallStars)
                star(center, 0.042f, 0.0f, base, gold);
            const auto lotus = D2D1::Matrix3x2F::Translation(0.75f, 0.62f) * base;
            ink->SetColor(D2D1::ColorF(D2D1::ColorF::White));
            for (const float angle : {-57.0f, 57.0f, 0.0f}) {
                canvas->SetTransform(D2D1::Matrix3x2F::Rotation(angle) * lotus);
                canvas->FillGeometry(lotusPetal_.Get(), ink.Get());
                // 细绿边保留三瓣之间的分界，随旗面一起变形。
                ink->SetColor(green);
                canvas->DrawGeometry(lotusPetal_.Get(), ink.Get(), 0.009f);
                ink->SetColor(D2D1::ColorF(D2D1::ColorF::White));
            }
            canvas->SetTransform(base);
            canvas->FillRectangle(D2D1::RectF(0.43f, 0.65f, 1.07f, 0.671f), ink.Get());
            canvas->DrawGeometry(macauBridge_.Get(), ink.Get(), 0.016f);
            for (const float x : {0.61f, 0.89f})
                canvas->DrawLine({x, 0.66f}, {x, 0.75f}, ink.Get(), 0.018f);
            constexpr float waterY[] = {0.77f, 0.805f, 0.85f, 0.905f};
            constexpr float waterWidth[] = {0.29f, 0.26f, 0.21f, 0.13f};
            for (size_t row = 0; row < std::size(waterY); ++row) {
                const float thickness = 0.012f + static_cast<float>(row) * 0.006f;
                canvas->FillRectangle(D2D1::RectF(0.75f - waterWidth[row], waterY[row],
                    0.75f + waterWidth[row], waterY[row] + thickness), ink.Get());
            }
        }
        if (FAILED(canvas->EndDraw()) || FAILED(canvas->GetBitmap(bitmaps[index].GetAddressOf())))
            return false;
    }
    flagBitmaps_ = std::move(bitmaps);
    return true;
}

void LyricEasterEggs::drawChinaRegionalFlags(ID2D1DeviceContext* target,
                                           ID2D1SolidColorBrush* brush,
                                           D2D1_RECT_F viewport, float age, float opacity,
                                           Flag regional) {
    if (!ensureFlagBitmaps(target))
        return;
    D2D1_MATRIX_3X2_F previous;
    target->GetTransform(&previous);
    const float h = viewport.bottom - viewport.top;
    const float w = viewport.right - viewport.left;
    const float unit = std::min(h, 72.0f);
    const float alpha = fade(age) * opacity;
    const float nationalH = std::min(unit * 0.62f, w / 3.25f);
    const float regionalH = nationalH * 0.84f;
    const float gap = nationalH * 0.25f;
    const float totalW = (nationalH + regionalH) * 1.5f + gap;
    const float left = (viewport.left + viewport.right - totalW) * 0.5f;
    const float top = viewport.top + (h - nationalH) * 0.5f - unit * 0.04f;
    BOOL motionEnabled = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &motionEnabled, 0);
    const float time = motionEnabled ? age / 1100.0f * 2.0f * kPi : 0.0f;

    const std::array<Flag, 2> flags = {Flag::China, regional};
    for (size_t index = 0; index < flags.size(); ++index) {
        auto* bitmap = flagBitmaps_[static_cast<size_t>(flags[index])].Get();
        const float flagH = index == 0 ? nationalH : regionalH;
        const float x = index == 0 ? left : left + nationalH * 1.5f + gap;
        const float y = top + nationalH - flagH;
        const float flagW = flagH * 1.5f;
        const float phase = time + static_cast<float>(index) * 0.35f;
        auto wave = [&](float u) {
            if (!motionEnabled)
                return 0.0f;
            return flagH * 0.075f * u *
                (std::sin(u * 2.0f * kPi * 1.15f - phase) +
                 0.28f * std::sin(u * 4.0f * kPi - phase * 1.4f));
        };
        // 旗杆固定，波峰由杆侧向自由端传播；两面旗帜保持同一风向。
        target->SetTransform(previous);
        brush->SetColor(D2D1::ColorF(0.30f, 0.32f, 0.36f, alpha * 0.88f));
        target->DrawLine({x - 0.6f, y - flagH * 0.07f},
                          {x - 0.6f, top + nationalH * 1.18f}, brush, 1.1f);
        brush->SetColor(D2D1::ColorF(0.96f, 0.82f, 0.43f, alpha));
        target->FillEllipse(D2D1::Ellipse({x - 0.6f, y - flagH * 0.08f}, 1.3f, 1.3f), brush);
        const auto imageSize = bitmap->GetSize();
        const float scale = flagH / imageSize.height;
        constexpr int strips = 32;
        for (int strip = 0; strip < strips; ++strip) {
            const float u0 = static_cast<float>(strip) / strips;
            const float u1 = static_cast<float>(strip + 1) / strips;
            const float sx0 = imageSize.width * u0;
            const float sx1 = imageSize.width * u1;
            const float dy0 = wave(u0);
            const float dy1 = wave(u1);
            const float slope = (dy1 - dy0) / (sx1 - sx0);
            const auto deformation = D2D1::Matrix3x2F(
                scale, slope, 0.0f, scale, x, y + dy0 - slope * sx0);
            target->SetTransform(deformation * previous);
            const auto band = D2D1::RectF(sx0, 0.0f, sx1, imageSize.height);
            target->DrawBitmap(bitmap, band, alpha,
                                D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, band);
            // 褶皱的亮面与暗面沿同一波形移动，旗面图案随布料一起变形。
            const float fold = motionEnabled
                ? std::cos((u0 + u1) * kPi * 1.15f - phase) * u1 : 0.0f;
            brush->SetColor(D2D1::ColorF(fold > 0.0f ? D2D1::ColorF::White
                                                    : D2D1::ColorF::Black,
                                         std::fabs(fold) * 0.14f * alpha));
            target->FillRectangle(band, brush);
        }
        target->SetTransform(previous);
        brush->SetColor(D2D1::ColorF(1.0f, 0.88f, 0.73f, alpha * 0.36f));
        for (int strip = 0; strip < strips; ++strip) {
            const float u0 = static_cast<float>(strip) / strips;
            const float u1 = static_cast<float>(strip + 1) / strips;
            target->DrawLine({x + flagW * u0, y + wave(u0)},
                              {x + flagW * u1, y + wave(u1)}, brush, 0.5f);
        }
    }
    target->SetTransform(previous);
}

void LyricEasterEggs::drawRain(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                             D2D1_RECT_F viewport, float age, float opacity, uint32_t seed) {
    const float h = viewport.bottom - viewport.top;
    const float w = viewport.right - viewport.left;
    const float unit = std::min(h, 72.0f);
    const float alpha = fade(age) * opacity;
    for (uint32_t i = 0; i < 14; ++i) {
        const float elapsed = age - i * 85.0f;
        if (elapsed < 0)
            continue;
        const float fallMs = 560.0f + variation(seed, i + 20) * 180.0f;
        const float x = viewport.left + w * (0.08f + variation(seed, i) * 0.84f);
        const float drift = unit * 0.22f;
        if (elapsed < fallMs) {
            const float t = elapsed / fallMs;
            const auto tip = D2D1::Point2F(x - drift * t, viewport.top + h * t);
            brush->SetColor(D2D1::ColorF(0.35f, 0.56f, 0.72f, alpha * 0.85f));
            target->DrawLine({tip.x + unit * 0.035f, tip.y - unit * 0.16f}, tip, brush, 1.15f);
            brush->SetColor(D2D1::ColorF(0.85f, 0.94f, 1.0f, alpha * 0.65f));
            target->DrawLine({tip.x + unit * 0.02f, tip.y - unit * 0.09f}, tip, brush, 0.55f);
        } else {
            const float t = (elapsed - fallMs) / 420.0f;
            if (t >= 1)
                continue;
            brush->SetColor(D2D1::ColorF(0.37f, 0.62f, 0.77f, alpha * (1 - t) * 0.85f));
            const float radius = unit * (0.025f + t * 0.17f);
            const auto center = D2D1::Point2F(x - drift, viewport.bottom - 2.5f);
            target->DrawEllipse(D2D1::Ellipse(center, radius, radius * 0.24f), brush, 0.85f);
            if (t < 0.35f) {
                target->DrawLine(center, {center.x - unit * 0.05f, center.y - unit * 0.07f},
                                 brush, 0.8f);
                target->DrawLine(center, {center.x + unit * 0.05f, center.y - unit * 0.05f},
                                 brush, 0.8f);
            }
        }
    }
}

void LyricEasterEggs::drawSnow(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                             D2D1_RECT_F viewport, float age, float opacity, uint32_t seed) {
    D2D1_MATRIX_3X2_F previous;
    target->GetTransform(&previous);
    const float h = viewport.bottom - viewport.top;
    const float w = viewport.right - viewport.left;
    const float unit = std::min(h, 72.0f);
    for (uint32_t i = 0; i < 8; ++i) {
        const float elapsed = age - i * 60.0f;
        if (elapsed < 0)
            continue;
        const float t = elapsed / (1800.0f + variation(seed, i + 10) * 350.0f);
        if (t > 1)
            continue;
        const float x = viewport.left + w * (0.08f + variation(seed, i) * 0.84f) +
                        std::sin(t * kPi * 2 + i) * unit * 0.09f;
        const float y = viewport.top - unit * 0.12f + t * (h + unit * 0.24f);
        const float size = unit * (0.075f + variation(seed, i + 30) * 0.055f);
        const auto transform = D2D1::Matrix3x2F::Scale(size, size) *
            D2D1::Matrix3x2F::Rotation(elapsed * (i % 2 == 0 ? 0.025f : -0.018f) + i * 17) *
            D2D1::Matrix3x2F::Translation(x, y) * previous;
        target->SetTransform(transform);
        for (int layer = 0; layer < 2; ++layer) {
            brush->SetColor(layer == 0
                ? D2D1::ColorF(0.43f, 0.62f, 0.74f, fade(age) * opacity * 0.80f)
                : D2D1::ColorF(0.94f, 0.98f, 1.0f, fade(age) * opacity));
            const float stroke = (layer == 0 ? 1.6f : 0.75f) / size;
            for (int arm = 0; arm < 6; ++arm) {
                const float angle = arm * kPi / 3;
                const D2D1_POINT_2F tip{std::cos(angle), std::sin(angle)};
                target->DrawLine({0, 0}, tip, brush, stroke);
                if (i % 3 != 0) {
                    const float fork = i % 3 == 1 ? 0.55f : 0.72f;
                    const D2D1_POINT_2F root{tip.x * fork, tip.y * fork};
                    for (float side : {-1.0f, 1.0f}) {
                        const float branch = angle + side * kPi / 3;
                        target->DrawLine(root, {root.x - std::cos(branch) * 0.30f,
                                               root.y - std::sin(branch) * 0.30f}, brush, stroke);
                    }
                }
            }
        }
    }
    target->SetTransform(previous);
}

void LyricEasterEggs::drawWind(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                             D2D1_RECT_F viewport, float age, float opacity, uint32_t seed) {
    D2D1_MATRIX_3X2_F previous;
    target->GetTransform(&previous);
    const float h = viewport.bottom - viewport.top;
    const float w = viewport.right - viewport.left;
    const float unit = std::min(h, 72.0f);
    ID2D1StrokeStyle* const stroke = roundStroke(target);
    const float globalAlpha = fade(age) * opacity;
    if (globalAlpha <= 0.0f || w <= 0.0f)
        return;

    // 每条气流是一条缓慢起伏的正弦曲线；风线沿曲线移动，部分在末端卷成渐收的漩涡后消散。
    struct Stream {
        float baseY, amp, wavelength, phase;
        float length, width, delay, speed;
        bool curl;
        float curlX, curlR;
    };
    constexpr uint32_t kStreams = 5;
    constexpr float kRows[kStreams] = {0.30f, 0.62f, 0.46f, 0.78f, 0.20f};
    std::array<Stream, kStreams> streams{};
    for (uint32_t i = 0; i < kStreams; ++i) {
        auto& s = streams[i];
        s.baseY = viewport.top + h * (kRows[i] + (variation(seed, i) - 0.5f) * 0.08f);
        s.amp = unit * (0.045f + variation(seed, i + 10) * 0.045f);
        s.wavelength = std::clamp(w * 0.42f, unit * 1.8f, unit * 4.5f);
        s.phase = variation(seed, i + 20) * 2.0f * kPi;
        s.length = std::clamp(w * 0.30f, unit * 1.2f, unit * 3.2f) *
                   (0.75f + variation(seed, i + 30) * 0.40f);
        s.width = (i % 2 == 0 ? 2.1f : 1.5f) * std::clamp(unit / 48.0f, 0.8f, 1.3f);
        s.delay = i * 110.0f + variation(seed, i + 40) * 80.0f;
        s.speed = (w + s.length * 2.0f) / (1350.0f + variation(seed, i + 50) * 350.0f);
        s.curl = i == 1 || i == 2;
        s.curlX = viewport.left + w * (i == 1 ? 0.58f : 0.40f) +
                  (variation(seed, i + 60) - 0.5f) * w * 0.14f;
        s.curlR = unit * (0.10f + variation(seed, i + 70) * 0.04f);
    }
    const float drift = age / 1000.0f * 0.9f;
    auto streamY = [&](const Stream& s, float x) {
        return s.baseY +
               s.amp * std::sin(2.0f * kPi * (x - viewport.left) / s.wavelength + s.phase + drift);
    };

    target->SetTransform(previous);
    constexpr size_t kWaveSamples = 44;
    constexpr size_t kCurlSamples = 26;
    std::array<D2D1_POINT_2F, kWaveSamples + kCurlSamples + 1> points{};
    std::array<float, kWaveSamples + kCurlSamples + 1> arc{};
    for (const auto& s : streams) {
        const float elapsed = age - s.delay;
        if (elapsed <= 0.0f)
            continue;
        const float x0 = viewport.left - s.length;
        const float x1 = s.curl ? s.curlX : viewport.right + s.length;
        size_t count = 0;
        for (size_t k = 0; k <= kWaveSamples; ++k) {
            const float x = x0 + (x1 - x0) * static_cast<float>(k) / kWaveSamples;
            points[count++] = {x, streamY(s, x)};
        }
        if (s.curl) {
            // 漩涡沿曲线末端切线向上卷起，半径逐圈收紧。
            const D2D1_POINT_2F end = points[count - 1];
            const D2D1_POINT_2F before = points[count - 2];
            const float tangent = std::atan2(end.y - before.y, end.x - before.x);
            const float c = std::cos(tangent);
            const float sn = std::sin(tangent);
            constexpr float turns = 1.8f * kPi;
            for (size_t k = 1; k <= kCurlSamples; ++k) {
                const float theta = turns * static_cast<float>(k) / kCurlSamples;
                const float r = s.curlR * (1.0f - 0.6f * theta / turns);
                const float lx = r * std::sin(theta);
                const float ly = -s.curlR + r * std::cos(theta);
                points[count++] = {end.x + lx * c - ly * sn, end.y + lx * sn + ly * c};
            }
        }
        arc[0] = 0.0f;
        for (size_t k = 1; k < count; ++k)
            arc[k] = arc[k - 1] + std::hypot(points[k].x - points[k - 1].x,
                                             points[k].y - points[k - 1].y);
        const float total = arc[count - 1];
        const float headRaw = elapsed * s.speed;
        const float head = std::min(headRaw, total);
        const float tail = headRaw - s.length;
        if (tail >= total)
            continue;
        // 风线两端渐细，最粗处略偏向前端；外层暗色描边保证浅色任务栏上可见。
        for (int layer = 0; layer < 2; ++layer) {
            for (size_t k = 0; k + 1 < count; ++k) {
                const float a = std::max(arc[k], std::max(tail, 0.0f));
                const float b = std::min(arc[k + 1], head);
                if (b <= a)
                    continue;
                const float span = arc[k + 1] - arc[k];
                auto at = [&](float distance) {
                    const float t = span > 0.0f ? (distance - arc[k]) / span : 0.0f;
                    return D2D1::Point2F(points[k].x + (points[k + 1].x - points[k].x) * t,
                                         points[k].y + (points[k + 1].y - points[k].y) * t);
                };
                const float u = std::clamp(((a + b) * 0.5f - tail) / s.length, 0.0f, 1.0f);
                const float profile = std::sin(kPi * std::pow(u, 1.4f));
                if (profile <= 0.02f)
                    continue;
                const float width = s.width * profile;
                const float alpha = globalAlpha * (0.35f + 0.65f * profile);
                if (layer == 0)
                    brush->SetColor(D2D1::ColorF(0.30f, 0.50f, 0.54f, alpha * 0.50f));
                else
                    brush->SetColor(D2D1::ColorF(0.86f, 0.96f, 0.97f, alpha * 0.92f));
                target->DrawLine(at(a), at(b), brush, layer == 0 ? width + 1.3f : width,
                                 stroke);
            }
        }
    }

    // 细小尘点沿气流快速掠过，增加空气流动感。
    for (uint32_t i = 0; i < 8; ++i) {
        const auto& s = streams[i % kStreams];
        const float elapsed = age - (80.0f + i * 130.0f);
        if (elapsed <= 0.0f)
            continue;
        const float p = elapsed / (900.0f + variation(seed, i + 80) * 300.0f);
        if (p >= 1.0f)
            continue;
        const float x = viewport.left - unit * 0.2f + p * (w + unit * 0.4f);
        const float y = streamY(s, x) + (variation(seed, i + 90) - 0.5f) * unit * 0.16f;
        const float alpha = globalAlpha * std::sin(kPi * p) * 0.75f;
        brush->SetColor(D2D1::ColorF(0.30f, 0.50f, 0.54f, alpha * 0.55f));
        target->FillEllipse(D2D1::Ellipse({x, y}, 1.5f, 1.5f), brush);
        brush->SetColor(D2D1::ColorF(0.92f, 0.98f, 0.98f, alpha));
        target->FillEllipse(D2D1::Ellipse({x, y}, 0.9f, 0.9f), brush);
    }

    // 叶子和花瓣顺着气流翻滚飘过，横向缩放模拟翻面。
    for (uint32_t i = 0; i < 4; ++i) {
        const auto& s = streams[(i * 2) % kStreams];
        const float elapsed = age - (180.0f + i * 230.0f);
        if (elapsed <= 0.0f)
            continue;
        const float p = elapsed / (1500.0f + variation(seed, i + 100) * 300.0f);
        if (p >= 1.0f)
            continue;
        const float x = viewport.left - unit * 0.3f + p * (w + unit * 0.6f);
        const float y = streamY(s, x) + std::sin(elapsed / 230.0f + i) * unit * 0.05f;
        const float alpha = globalAlpha * std::clamp(std::min(p, 1.0f - p) * 6.0f, 0.0f, 1.0f);
        const float flip = std::cos(elapsed / 170.0f + i * 1.7f);
        const float flipX = std::fabs(flip) < 0.18f ? (flip < 0.0f ? -0.18f : 0.18f) : flip;
        const float spin = elapsed * (i % 2 == 0 ? 0.30f : -0.24f) + i * 50.0f;
        const bool petal = i % 2 == 1;
        const float size = petal ? unit * 0.075f : unit * 0.42f;
        target->SetTransform(D2D1::Matrix3x2F::Scale(size * flipX, size) *
                             D2D1::Matrix3x2F::Rotation(spin) *
                             D2D1::Matrix3x2F::Translation(x, y) * previous);
        if (petal) {
            brush->SetColor(D2D1::ColorF(0.95f, 0.74f, 0.79f, alpha * 0.95f));
            target->FillGeometry(petal_.Get(), brush);
            brush->SetColor(D2D1::ColorF(0.70f, 0.42f, 0.50f, alpha * 0.70f));
            target->DrawGeometry(petal_.Get(), brush, 0.6f / size);
        } else {
            brush->SetColor(D2D1::ColorF(0.50f, 0.66f, 0.38f, alpha * 0.95f));
            target->FillGeometry(leaf_.Get(), brush);
            brush->SetColor(D2D1::ColorF(0.27f, 0.42f, 0.27f, alpha * 0.80f));
            target->DrawGeometry(leaf_.Get(), brush, 0.6f / size);
            target->DrawLine({0, 0}, {0.27f, -0.27f}, brush, 0.6f / size);
        }
    }
    target->SetTransform(previous);
}

void LyricEasterEggs::drawStars(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                              D2D1_RECT_F viewport, float age, float opacity, uint32_t seed) {
    D2D1_MATRIX_3X2_F previous;
    target->GetTransform(&previous);
    const float h = viewport.bottom - viewport.top;
    const float w = viewport.right - viewport.left;
    const float unit = std::min(h, 72.0f);
    for (uint32_t i = 0; i < 10; ++i) {
        const float t = (age - i * 55.0f) / 1600.0f;
        if (t < 0 || t > 1)
            continue;
        const float x = viewport.left + w * (0.06f + variation(seed, i) * 0.88f);
        const float y = viewport.top + h * (i % 2 == 0 ? 0.17f : 0.80f) +
                        (variation(seed, i + 20) - 0.5f) * unit * 0.12f;
        const float twinkle = std::sin(t * kPi);
        const float alpha = twinkle * twinkle * fade(age) * opacity;
        const float size = unit * (0.075f + variation(seed, i + 40) * 0.065f);
        target->SetTransform(D2D1::Matrix3x2F::Scale(size, size) *
            D2D1::Matrix3x2F::Rotation(i % 3 == 0 ? 20.0f : 0.0f) *
            D2D1::Matrix3x2F::Translation(x, y) * previous);
        brush->SetColor(D2D1::ColorF(0.68f, 0.48f, 0.24f, alpha * 0.85f));
        target->DrawGeometry(sparkle_.Get(), brush, 1.3f / size);
        brush->SetColor(D2D1::ColorF(0.99f, 0.87f, 0.56f, alpha));
        target->FillGeometry(sparkle_.Get(), brush);
        brush->SetColor(D2D1::ColorF(1.0f, 0.98f, 0.89f, alpha));
        target->FillEllipse(D2D1::Ellipse({0, 0}, 0.14f, 0.14f), brush);
    }
    target->SetTransform(previous);
}

void LyricEasterEggs::drawSea(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                            D2D1_RECT_F viewport, float age, float opacity, uint32_t seed) {
    D2D1_MATRIX_3X2_F previous;
    target->GetTransform(&previous);
    const float h = viewport.bottom - viewport.top;
    const float unit = std::min(h, 72.0f);
    const float w = viewport.right - viewport.left;
    const float alpha = fade(age) * opacity;
    Microsoft::WRL::ComPtr<ID2D1Factory> factory;
    target->GetFactory(factory.GetAddressOf());
    if (!factory || alpha <= 0.0f || w <= 0.0f)
        return;
    ID2D1StrokeStyle* const stroke = roundStroke(target);
    target->SetTransform(previous);

    // 海面开场从底部涨起、结束前退下；后层浪更高更慢，形成前后视差。
    const float rise = std::clamp(age / 520.0f, 0.0f, 1.0f);
    const float ebb = std::clamp((static_cast<float>(kDurationMs) - age) / 480.0f, 0.0f, 1.0f);
    const float level = 1.0f - (1.0f - rise) * (1.0f - rise) * (1.0f - rise);
    const float sink = (1.0f - std::min(level, ebb * ebb * (3.0f - 2.0f * ebb))) * unit * 0.36f;
    struct Layer {
        float height, amp, wavelength, speed, phase;
        D2D1_COLOR_F body;
        float crestWidth;
    };
    const float seedPhase = variation(seed, 0) * 2.0f * kPi;
    const std::array<Layer, 3> layers = {{
        {0.30f, 0.030f, 1.70f, 0.0014f, seedPhase, {0.50f, 0.72f, 0.84f, 0.50f}, 0.9f},
        {0.22f, 0.040f, 1.30f, 0.0021f, seedPhase + 1.9f, {0.32f, 0.59f, 0.77f, 0.66f}, 1.1f},
        {0.13f, 0.050f, 1.00f, 0.0029f, seedPhase + 3.7f, {0.19f, 0.46f, 0.67f, 0.82f}, 1.5f},
    }};
    auto surface = [&](const Layer& layer, float x) {
        const float k = 2.0f * kPi / (unit * layer.wavelength);
        const float p = k * (x - viewport.left) - layer.speed * age + layer.phase;
        return viewport.bottom - unit * layer.height + sink -
               unit * layer.amp *
                   (0.72f * std::sin(p) + 0.28f * std::sin(2.07f * p + 1.3f + layer.speed * age * 0.6f));
    };
    // 主谐波波峰所在的横坐标，用于放置浪尖泡沫和溅起的水滴。
    auto forEachCrest = [&](const Layer& layer, auto&& visit) {
        const float lambda = unit * layer.wavelength;
        const float k = 2.0f * kPi / lambda;
        const float first = (kPi * 0.5f + layer.speed * age - layer.phase) / k + viewport.left;
        const float start = first - std::ceil((first - viewport.left + lambda) / lambda) * lambda;
        for (float x = start; x < viewport.right + lambda; x += lambda)
            visit(x);
    };

    constexpr int kSamples = 56;
    const float x0 = viewport.left - 4.0f;
    const float x1 = viewport.right + 4.0f;
    for (size_t index = 0; index < layers.size(); ++index) {
        const auto& layer = layers[index];
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> body;
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(factory->CreatePathGeometry(body.GetAddressOf())) ||
            FAILED(body->Open(sink.GetAddressOf())))
            break;
        sink->BeginFigure({x0, viewport.bottom + 2.0f}, D2D1_FIGURE_BEGIN_FILLED);
        std::array<D2D1_POINT_2F, kSamples + 1> crest{};
        for (int k = 0; k <= kSamples; ++k) {
            const float x = x0 + (x1 - x0) * static_cast<float>(k) / kSamples;
            crest[static_cast<size_t>(k)] = {x, surface(layer, x)};
            sink->AddLine(crest[static_cast<size_t>(k)]);
        }
        sink->AddLine({x1, viewport.bottom + 2.0f});
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        if (FAILED(sink->Close()))
            break;
        auto color = layer.body;
        color.a *= alpha;
        brush->SetColor(color);
        target->FillGeometry(body.Get(), brush);
        // 浪面上缘的亮线；外侧暗线让浅色任务栏上的轮廓也清楚。
        for (int pass = 0; pass < 2; ++pass) {
            brush->SetColor(pass == 0
                ? D2D1::ColorF(layer.body.r * 0.65f, layer.body.g * 0.65f, layer.body.b * 0.70f,
                               alpha * 0.45f)
                : D2D1::ColorF(0.88f, 0.97f, 1.0f, alpha * (0.45f + 0.15f * index)));
            const float width = pass == 0 ? layer.crestWidth + 1.0f : layer.crestWidth;
            for (int k = 0; k < kSamples; ++k)
                target->DrawLine(crest[static_cast<size_t>(k)], crest[static_cast<size_t>(k + 1)],
                                 brush, width, stroke);
        }
    }

    const auto& front = layers[2];
    const auto& middle = layers[1];
    // 浪尖泡沫：每个波峰前后各一簇白色泡沫，随波峰移动并轻微起伏。
    for (const auto* layer : {&middle, &front}) {
        const bool isFront = layer == &front;
        forEachCrest(*layer, [&](float x) {
            constexpr float offsets[] = {-0.11f, -0.04f, 0.03f, 0.10f};
            for (size_t k = 0; k < std::size(offsets); ++k) {
                const float fx = x + offsets[k] * unit * layer->wavelength;
                if (fx < viewport.left - 6.0f || fx > viewport.right + 6.0f)
                    continue;
                const float bob = std::sin(age / 160.0f + fx * 0.07f + k) * 0.5f + 0.5f;
                const float radius = unit * (isFront ? 0.022f : 0.015f) * (0.7f + 0.5f * bob);
                const D2D1_POINT_2F center{fx, surface(*layer, fx) - radius * 0.3f};
                brush->SetColor(D2D1::ColorF(0.96f, 0.99f, 1.0f, alpha * (isFront ? 0.90f : 0.60f)));
                target->FillEllipse(D2D1::Ellipse(center, radius * 1.3f, radius), brush);
            }
        });
    }

    // 前景浪尖不时溅起水滴，沿抛物线落回海面。
    for (uint32_t i = 0; i < 7; ++i) {
        constexpr float life = 620.0f;
        const float launch = 280.0f + i * 230.0f + variation(seed, i + 10) * 120.0f;
        const float t = (age - launch) / life;
        if (t < 0.0f || t > 1.0f)
            continue;
        const float startX = viewport.left + w * (0.06f + variation(seed, i + 20) * 0.88f);
        const float x = startX + (variation(seed, i + 30) - 0.5f) * unit * 0.35f * t;
        const float lift = unit * (0.16f + variation(seed, i + 40) * 0.10f);
        const float y = surface(front, startX) - lift * 4.0f * t * (1.0f - t);
        const float dropAlpha = alpha * std::clamp((1.0f - t) * 3.0f, 0.0f, 1.0f);
        brush->SetColor(D2D1::ColorF(0.30f, 0.55f, 0.72f, dropAlpha * 0.55f));
        target->FillEllipse(D2D1::Ellipse({x, y}, 1.7f, 1.7f), brush);
        brush->SetColor(D2D1::ColorF(0.94f, 0.99f, 1.0f, dropAlpha));
        target->FillEllipse(D2D1::Ellipse({x, y}, 1.1f, 1.1f), brush);
    }

    // 前景水面上的闪光和随波漂移的反光短线。
    for (uint32_t i = 0; i < 6; ++i) {
        const float x = viewport.left + w * (0.08f + variation(seed, i + 50) * 0.84f) +
                        std::sin(age / 900.0f + i) * unit * 0.10f;
        const float y = surface(front, x) + unit * (0.035f + variation(seed, i + 60) * 0.03f);
        if (y >= viewport.bottom - 1.0f)
            continue;
        const float twinkle = std::sin(age / (260.0f + variation(seed, i + 70) * 160.0f) + i * 1.7f);
        if (twinkle > 0.2f) {
            const float size = unit * 0.05f * twinkle;
            target->SetTransform(D2D1::Matrix3x2F::Scale(size, size) *
                                 D2D1::Matrix3x2F::Translation(x, y) * previous);
            brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 0.96f, alpha * twinkle));
            target->FillGeometry(sparkle_.Get(), brush);
            target->SetTransform(previous);
        }
        const float dashY = y + unit * 0.025f;
        if (dashY < viewport.bottom - 1.0f) {
            const float dash = unit * (0.06f + variation(seed, i + 80) * 0.06f);
            brush->SetColor(D2D1::ColorF(0.85f, 0.95f, 1.0f, alpha * 0.35f));
            target->DrawLine({x - dash, dashY}, {x + dash, dashY}, brush, 0.9f, stroke);
        }
    }
    target->SetTransform(previous);
}

void LyricEasterEggs::drawButterflies(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                                    D2D1_RECT_F viewport, float age, float opacity, uint32_t seed) {
    D2D1_MATRIX_3X2_F previous;
    target->GetTransform(&previous);
    const float h = viewport.bottom - viewport.top;
    const float w = viewport.right - viewport.left;
    const float unit = std::min(h, 72.0f);
    for (uint32_t i = 0; i < 2; ++i) {
        const float elapsed = age - i * 140.0f;
        if (elapsed < 0)
            continue;
        const float t = std::clamp(elapsed / 1500.0f, 0.0f, 1.0f);
        auto position = cubic(
            {viewport.left + unit * 0.20f, viewport.bottom - unit * 0.25f},
            {viewport.left + w * 0.28f, viewport.top - unit * 0.12f},
            {viewport.left + w * 0.64f, viewport.bottom - unit * 0.20f},
            {viewport.right - unit * (0.34f + i * 0.25f), viewport.top + unit * (0.30f + i * 0.20f)}, t);
        if (i == 1)
            position.x = viewport.left + viewport.right - position.x;
        const float exit = std::clamp((elapsed - 2050.0f) / 350.0f, 0.0f, 1.0f);
        position.x += (i == 0 ? 1 : -1) * exit * unit * 0.25f;
        position.y -= exit * unit * 0.18f;
        const float flap = 0.25f + 0.75f * std::abs(std::sin(elapsed / (t < 1 ? 65.0f : 120.0f)));
        const float size = unit * (i == 0 ? 0.145f : 0.12f);
        const float alpha = fade(elapsed) * opacity;
        const auto body = D2D1::Matrix3x2F::Rotation(i == 0 ? 16.0f : -20.0f) *
                          D2D1::Matrix3x2F::Translation(position.x, position.y);
        for (float side : {-1.0f, 1.0f}) {
            target->SetTransform(D2D1::Matrix3x2F::Scale(side * size * flap, size) * body * previous);
            const bool warm = (seed + i) % 2 == 0;
            brush->SetColor(warm ? D2D1::ColorF(0.81f, 0.50f, 0.27f, alpha * 0.96f)
                                 : D2D1::ColorF(0.45f, 0.56f, 0.77f, alpha * 0.96f));
            target->FillGeometry(butterflyWing_.Get(), brush);
            brush->SetColor(D2D1::ColorF(0.25f, 0.29f, 0.36f, alpha * 0.85f));
            target->DrawGeometry(butterflyWing_.Get(), brush, 0.65f / size);
            target->DrawLine({0, 0}, {0.88f, -0.52f}, brush, 0.5f / size);
            target->DrawLine({0, 0}, {0.48f, 0.56f}, brush, 0.5f / size);
        }
        target->SetTransform(body * previous);
        brush->SetColor(D2D1::ColorF(0.25f, 0.29f, 0.34f, alpha));
        target->FillEllipse(D2D1::Ellipse({0, 0}, 0.8f, size * 0.66f), brush);
        target->DrawLine({0, -size * 0.55f}, {-size * 0.24f, -size * 0.94f}, brush, 0.65f);
        target->DrawLine({0, -size * 0.55f}, {size * 0.24f, -size * 0.94f}, brush, 0.65f);
    }
    target->SetTransform(previous);
}
