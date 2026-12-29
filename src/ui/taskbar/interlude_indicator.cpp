#include "ui/taskbar/interlude_indicator.h"

#include "ui/taskbar/word_wave_renderer.h"

#include <algorithm>
#include <cmath>
#include <cwctype>

namespace taskbar_detail {
namespace {

constexpr int64_t kPreludeHoldMs = 3000;
constexpr int64_t kPreludeMinRemainingMs = 3000;
constexpr int64_t kPreludeNoTrackMinMs = 5000;
constexpr int64_t kInterludeKaraokeMinGapMs = 5000;
constexpr int64_t kInterludeEmptyLineMinGapMs = 4000;
constexpr int64_t kInterludeLeadInDelayMs = 800;
constexpr int64_t kInterludeLeadOutGapMs = 150;
constexpr float kCrossfadeMs = 300.0f;
constexpr float kFadeOutMs = 400.0f;
constexpr float kTwoPi = 6.28318530718f;

float smoothStep(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

bool isBlankText(const std::wstring& text) {
    return std::all_of(text.begin(), text.end(), [](wchar_t ch) { return std::iswspace(ch) != 0; });
}

InterludeState makeActiveState(int64_t positionMs, int64_t startMs, int64_t nextLineMs,
                               bool isPrelude, int nextLine, bool hadVisibleText) {
    InterludeState state;
    const int64_t visibleEndMs = nextLineMs - kInterludeLeadOutGapMs;
    if (visibleEndMs <= startMs || positionMs < startMs)
        return state;
    const float elapsed = static_cast<float>(positionMs - startMs);
    const float duration = static_cast<float>(visibleEndMs - startMs);
    const float fadeIn = smoothStep(elapsed / kCrossfadeMs);
    // 临近下一句前 kFadeOutMs 开始收束淡出，最后 kInterludeLeadOutGapMs 以及
    // 切行前可能出现的时间差内持续保持 active=true、opacity=0、textOpacity=0，
    // 避免旧歌词或前奏歌名在切换前短暂闪回；真正切到下一行后 evaluateInterlude 会自然退出。
    const int64_t remainingMs = std::max<int64_t>(0, visibleEndMs - positionMs);
    const float remaining = static_cast<float>(remainingMs);
    const float fadeOut = remaining <= 0.0f ? 0.0f : smoothStep(remaining / kFadeOutMs);
    state.active = true;
    state.isPrelude = isPrelude;
    state.nextLine = nextLine;
    state.progress = std::clamp(elapsed / duration, 0.0f, 1.0f);
    state.opacity = fadeIn * fadeOut;
    state.textOpacity = hadVisibleText ? (1.0f - fadeIn) : 0.0f;
    state.breathPhase = elapsed * 0.001f;
    state.remainingMs = remainingMs;
    return state;
}

float horizontalAnchorCenter(const D2D1_RECT_F& area, LyricAlignment alignment, float totalSpan) {
    const float center = (area.left + area.right) * 0.5f;
    const float areaW = area.right - area.left;
    if (totalSpan >= areaW - 4.0f)
        return center;
    if (alignment == LyricAlignment::Left)
        return area.left + totalSpan * 0.5f + 2.0f;
    if (alignment == LyricAlignment::Right)
        return area.right - totalSpan * 0.5f - 2.0f;
    return center;
}

float bandGroupEnergy(std::span<const float> rawBands, size_t begin, size_t end) {
    if (rawBands.empty() || begin >= rawBands.size())
        return 0.0f;
    const size_t clampedEnd = std::min(end, rawBands.size());
    if (clampedEnd <= begin)
        return 0.0f;
    float sum = 0.0f;
    float peak = 0.0f;
    for (size_t i = begin; i < clampedEnd; ++i) {
        const float v = std::clamp(rawBands[i], 0.0f, 1.0f);
        sum += v;
        peak = std::max(peak, v);
    }
    const float avg = sum / static_cast<float>(clampedEnd - begin);
    const float blended = peak * 0.6f + avg * 0.4f;
    if (blended <= 0.001f)
        return 0.0f;
    return std::pow(std::clamp(blended * 1.15f, 0.0f, 1.0f), 0.72f);
}

void drawDotsStyle(ID2D1DeviceContext* rt, const InterludeDrawInput& input, ID2D1Brush* activeBrush,
                   ID2D1Brush* dimBrush, float prevActiveOpacity, float prevDimOpacity) {
    const float baseRadius = std::clamp(input.fontSize * 0.17f, 2.4f, 4.2f);
    // 临近结束淡出时三点轻微向中心收束，衔接下一句歌词入场。
    const float gather = 0.85f + 0.15f * input.state.opacity;
    const float step = baseRadius * 3.6f * gather;
    const float totalSpan = step * 2.0f + baseRadius * 2.0f;

    const float centerX = input.vertical
                              ? (input.area.left + input.area.right) * 0.5f
                              : horizontalAnchorCenter(input.area, input.alignment, totalSpan);
    const float centerY = (input.area.top + input.area.bottom) * 0.5f;
    const float stage = input.state.progress * 3.0f;

    for (int i = 0; i < 3; ++i) {
        const float offset = (static_cast<float>(i) - 1.0f) * step;
        const D2D1_POINT_2F pt = input.vertical ? D2D1::Point2F(centerX, centerY + offset)
                                                : D2D1::Point2F(centerX + offset, centerY);
        const float fill = std::clamp(stage - static_cast<float>(i), 0.0f, 1.0f);
        const bool isCurrent = fill > 0.0f && fill < 1.0f;
        const float breath =
            input.animate
                ? 0.5f + 0.5f * std::sin(input.state.breathPhase * 3.6f - static_cast<float>(i) * 0.9f)
                : 0.5f;
        const float pulseScale =
            !input.animate ? 1.0f
            : isCurrent    ? (0.90f + 0.28f * breath)
            : fill >= 1.0f ? (0.98f + 0.06f * breath)
                           : (0.86f + 0.10f * breath);
        const float radius = baseRadius * pulseScale * (0.88f + 0.12f * input.state.opacity);

        // 底层柔和呼吸圆点
        const float baseAlpha = (0.30f + 0.14f * breath) * input.state.opacity;
        dimBrush->SetOpacity(prevDimOpacity * baseAlpha);
        rt->FillEllipse(D2D1::Ellipse(pt, radius, radius), dimBrush);

        // 点亮充能层：随间奏推进依次亮起，当前段叠加呼吸起伏。
        if (fill > 0.005f) {
            const float litAlpha =
                (isCurrent ? (0.45f + 0.55f * fill) * (0.78f + 0.22f * breath)
                           : (0.88f + 0.12f * breath)) *
                input.state.opacity;
            activeBrush->SetOpacity(prevActiveOpacity * litAlpha);
            rt->FillEllipse(D2D1::Ellipse(pt, radius, radius), activeBrush);
        }
    }
}

void drawCountdownBarStyle(ID2D1DeviceContext* rt, const InterludeDrawInput& input,
                           ID2D1Brush* activeBrush, ID2D1Brush* dimBrush, float prevActiveOpacity,
                           float prevDimOpacity) {
    const float areaW = input.area.right - input.area.left;
    const float areaH = input.area.bottom - input.area.top;
    const float thickness = std::clamp(input.fontSize * 0.16f, 2.4f, 3.6f);
    const float radius = thickness * 0.5f;
    const float remainFrac = std::clamp(1.0f - input.state.progress, 0.0f, 1.0f);

    const float breath =
        input.animate ? 0.5f + 0.5f * std::sin(input.state.breathPhase * 3.2f) : 0.5f;
    // 临近进唱最后 1.5 秒轻轻提亮并加快微光呼吸，提示用户准备开口。
    const float cueWeight =
        input.state.remainingMs > 0 && input.state.remainingMs <= 1500
            ? 1.0f - std::clamp(static_cast<float>(input.state.remainingMs) / 1500.0f, 0.0f, 1.0f)
            : 0.0f;
    const float cuePulse =
        input.animate ? 0.5f + 0.5f * std::sin(input.state.breathPhase * 9.5f) : 0.5f;
    const float glowBoost = 1.0f + cueWeight * (0.28f + 0.35f * cuePulse);

    const float centerX = (input.area.left + input.area.right) * 0.5f;
    const float centerY = (input.area.top + input.area.bottom) * 0.5f;

    D2D1_RECT_F trackRect{};
    D2D1_RECT_F activeRect{};
    D2D1_POINT_2F tipPoint{};
    bool hasTip = false;

    if (input.vertical) {
        const float maxLen = std::max(14.0f, areaH - 8.0f);
        const float trackLen = std::min(maxLen, std::clamp(areaH * 0.36f, 40.0f, 112.0f));
        const float trackTop = centerY - trackLen * 0.5f;
        const float halfW = thickness * 0.5f;
        trackRect = D2D1::RectF(centerX - halfW, trackTop, centerX + halfW, trackTop + trackLen);

        // 竖排统一从下往上收束，剩余量锚定在顶端。
        const float activeLen = trackLen * remainFrac;
        activeRect = D2D1::RectF(centerX - halfW, trackTop, centerX + halfW, trackTop + activeLen);
        if (activeLen > 0.4f) {
            tipPoint = D2D1::Point2F(centerX, activeRect.bottom);
            hasTip = true;
        }
    } else {
        const float maxLen = std::max(16.0f, areaW - 8.0f);
        const float trackLen = std::min(maxLen, std::clamp(areaW * 0.42f, 48.0f, 128.0f));
        const float anchorCenterX = horizontalAnchorCenter(input.area, input.alignment, trackLen);
        const float trackLeft = anchorCenterX - trackLen * 0.5f;
        const float trackRight = trackLeft + trackLen;
        const float halfH = thickness * 0.5f;
        trackRect = D2D1::RectF(trackLeft, centerY - halfH, trackRight, centerY + halfH);

        // 横排轨道位置跟随对齐方式，收束方向统一从右往左，与示意图及阅读直觉保持一致。
        const float activeLen = trackLen * remainFrac;
        activeRect = D2D1::RectF(trackLeft, centerY - halfH, trackLeft + activeLen,
                                 centerY + halfH);
        if (activeLen > 0.4f) {
            tipPoint = D2D1::Point2F(activeRect.right, centerY);
            hasTip = true;
        }
    }

    // 底层柔和轨道，随剩余进度临近归零略微淡隐。
    const float trackAlpha =
        (0.20f + 0.08f * breath) * (0.45f + 0.55f * remainFrac) * input.state.opacity;
    dimBrush->SetOpacity(prevDimOpacity * trackAlpha);
    rt->FillRoundedRectangle(D2D1::RoundedRect(trackRect, radius, radius), dimBrush);

    if (remainFrac <= 0.002f)
        return;

    // 外层微光晕：仅用现有 activeBrush 分层叠绘，兼容纯色与线性渐变画刷。
    const float outerPad = thickness * 0.85f;
    const D2D1_RECT_F outerGlow =
        D2D1::RectF(activeRect.left - outerPad, activeRect.top - outerPad,
                    activeRect.right + outerPad, activeRect.bottom + outerPad);
    activeBrush->SetOpacity(prevActiveOpacity *
                            std::clamp(0.13f * glowBoost * input.state.opacity, 0.0f, 1.0f));
    rt->FillRoundedRectangle(
        D2D1::RoundedRect(outerGlow, radius + outerPad, radius + outerPad), activeBrush);

    const float innerPad = thickness * 0.38f;
    const D2D1_RECT_F innerGlow =
        D2D1::RectF(activeRect.left - innerPad, activeRect.top - innerPad,
                    activeRect.right + innerPad, activeRect.bottom + innerPad);
    activeBrush->SetOpacity(prevActiveOpacity *
                            std::clamp(0.24f * glowBoost * input.state.opacity, 0.0f, 1.0f));
    rt->FillRoundedRectangle(
        D2D1::RoundedRect(innerGlow, radius + innerPad, radius + innerPad), activeBrush);

    // 主倒计时亮条
    const float coreAlpha =
        std::clamp((0.84f + 0.14f * breath + 0.12f * cueWeight * cuePulse) * input.state.opacity,
                   0.0f, 1.0f);
    activeBrush->SetOpacity(prevActiveOpacity * coreAlpha);
    rt->FillRoundedRectangle(D2D1::RoundedRect(activeRect, radius, radius), activeBrush);

    // 收束前沿微光焦点，方便余光定位当前倒计时位置。
    if (hasTip) {
        const float haloRadius = thickness * (1.15f + 0.25f * cueWeight * cuePulse);
        activeBrush->SetOpacity(prevActiveOpacity *
                                std::clamp(0.28f * glowBoost * input.state.opacity, 0.0f, 1.0f));
        rt->FillEllipse(D2D1::Ellipse(tipPoint, haloRadius, haloRadius), activeBrush);

        const float dotRadius = thickness * 0.58f;
        activeBrush->SetOpacity(prevActiveOpacity *
                                std::clamp((0.92f + 0.08f * cuePulse) * input.state.opacity, 0.0f, 1.0f));
        rt->FillEllipse(D2D1::Ellipse(tipPoint, dotRadius, dotRadius), activeBrush);
    }
}

void drawVectorEighthNote(ID2D1DeviceContext* rt, D2D1_POINT_2F center, float noteHeight,
                          float tiltDeg, bool beamed, ID2D1Brush* brush) {
    D2D1_MATRIX_3X2_F prevTransform{};
    rt->GetTransform(&prevTransform);
    const D2D1_MATRIX_3X2_F noteTransform =
        D2D1::Matrix3x2F::Rotation(tiltDeg, center) * prevTransform;
    rt->SetTransform(noteTransform);

    const float stroke = std::clamp(noteHeight * 0.13f, 1.05f, 1.65f);
    const float headRx = noteHeight * 0.22f;
    const float headRy = noteHeight * 0.155f;

    auto drawHead = [&](D2D1_POINT_2F headCenter) {
        const D2D1_MATRIX_3X2_F headTransform =
            D2D1::Matrix3x2F::Rotation(-22.0f, headCenter) * noteTransform;
        rt->SetTransform(headTransform);
        rt->FillEllipse(D2D1::Ellipse(headCenter, headRx, headRy), brush);
        rt->SetTransform(noteTransform);
    };

    if (!beamed) {
        const D2D1_POINT_2F headCenter =
            D2D1::Point2F(center.x - noteHeight * 0.10f, center.y + noteHeight * 0.30f);
        drawHead(headCenter);

        const float stemX = headCenter.x + headRx * 0.80f;
        const float stemBottom = headCenter.y - headRy * 0.15f;
        const float stemTop = center.y - noteHeight * 0.44f;
        rt->DrawLine(D2D1::Point2F(stemX, stemBottom), D2D1::Point2F(stemX, stemTop), brush,
                     stroke);

        // 柔和短弧符尾：使用连续短线段模拟自然弯折，零堆分配且兼容任意画刷。
        const D2D1_POINT_2F f0 = D2D1::Point2F(stemX, stemTop + stroke * 0.25f);
        const D2D1_POINT_2F f1 =
            D2D1::Point2F(stemX + noteHeight * 0.22f, stemTop + noteHeight * 0.12f);
        const D2D1_POINT_2F f2 =
            D2D1::Point2F(stemX + noteHeight * 0.32f, stemTop + noteHeight * 0.30f);
        const D2D1_POINT_2F f3 =
            D2D1::Point2F(stemX + noteHeight * 0.24f, stemTop + noteHeight * 0.47f);
        rt->DrawLine(f0, f1, brush, stroke * 1.10f);
        rt->DrawLine(f1, f2, brush, stroke * 0.95f);
        rt->DrawLine(f2, f3, brush, stroke * 0.78f);
    } else {
        const float halfGap = noteHeight * 0.25f;
        const D2D1_POINT_2F leftHead =
            D2D1::Point2F(center.x - halfGap, center.y + noteHeight * 0.32f);
        const D2D1_POINT_2F rightHead =
            D2D1::Point2F(center.x + halfGap * 0.92f, center.y + noteHeight * 0.22f);
        drawHead(leftHead);
        drawHead(rightHead);

        const float leftStemX = leftHead.x + headRx * 0.78f;
        const float rightStemX = rightHead.x + headRx * 0.78f;
        const float leftTop = center.y - noteHeight * 0.34f;
        const float rightTop = center.y - noteHeight * 0.44f;
        rt->DrawLine(D2D1::Point2F(leftStemX, leftHead.y - headRy * 0.15f),
                     D2D1::Point2F(leftStemX, leftTop), brush, stroke);
        rt->DrawLine(D2D1::Point2F(rightStemX, rightHead.y - headRy * 0.15f),
                     D2D1::Point2F(rightStemX, rightTop), brush, stroke);
        rt->DrawLine(D2D1::Point2F(leftStemX - stroke * 0.25f, leftTop),
                     D2D1::Point2F(rightStemX + stroke * 0.25f, rightTop), brush, stroke * 1.35f);
    }

    rt->SetTransform(prevTransform);
}

void drawFloatingNotesStyle(ID2D1DeviceContext* rt, const InterludeDrawInput& input,
                            ID2D1Brush* activeBrush, ID2D1Brush* dimBrush, float prevActiveOpacity,
                            float prevDimOpacity) {
    const float areaW = input.area.right - input.area.left;
    const float areaH = input.area.bottom - input.area.top;
    const float noteHeight =
        std::min(std::clamp(input.fontSize * 0.68f, 8.5f, 14.0f),
                 std::max(7.5f, (input.vertical ? areaW : areaH) * 0.74f));

    const float gather = 0.88f + 0.12f * input.state.opacity;
    const float maxSpan = std::max(noteHeight * 2.2f, (input.vertical ? areaH : areaW) - 8.0f);
    const float totalSpan = std::min(maxSpan, std::clamp(noteHeight * 4.1f, 34.0f, 64.0f) * gather);
    const float step = totalSpan * 0.34f;

    const float centerX = input.vertical
                              ? (input.area.left + input.area.right) * 0.5f
                              : horizontalAnchorCenter(input.area, input.alignment, totalSpan);
    const float centerY = (input.area.top + input.area.bottom) * 0.5f;

    // 严格限制上浮与摆动幅度在 area 内部，避免小任务栏或胶囊边缘裁切。
    const float maxRise =
        std::max(1.2f, std::min(areaH * 0.24f, noteHeight * 0.48f) - noteHeight * 0.08f);
    const float maxSway = std::max(0.8f, std::min(areaW * 0.12f, noteHeight * 0.18f));
    const float stage = input.state.progress * 3.0f;

    constexpr float kPeriodSec = 2.4f;
    constexpr std::array<float, 3> kStaticPhases = {0.26f, 0.54f, 0.76f};
    constexpr std::array<float, 3> kScaleFactors = {0.92f, 1.04f, 0.88f};

    for (int i = 0; i < 3; ++i) {
        const float phaseOffset = static_cast<float>(i) / 3.0f;
        const float u =
            input.animate
                ? std::fmod(input.state.breathPhase / kPeriodSec + phaseOffset, 1.0f)
                : kStaticPhases[static_cast<size_t>(i)];
        const float lifeAlpha =
            input.animate ? smoothStep(u / 0.22f) * (1.0f - smoothStep((u - 0.68f) / 0.32f))
                          : 0.92f;
        if (lifeAlpha <= 0.005f)
            continue;

        const float slot = (static_cast<float>(i) - 1.0f) * step;
        const float rise = (0.5f - u) * maxRise * 1.45f;
        const float sway = std::sin(u * kTwoPi + static_cast<float>(i) * 1.4f) * maxSway;
        const float tiltDeg = std::sin(u * kTwoPi + static_cast<float>(i) * 1.1f) * 7.5f;

        const D2D1_POINT_2F pos = input.vertical
                                      ? D2D1::Point2F(centerX + sway * 0.75f,
                                                      centerY + slot + rise * 0.65f)
                                      : D2D1::Point2F(centerX + slot + sway, centerY + rise);

        const float scale =
            noteHeight * kScaleFactors[static_cast<size_t>(i)] * (0.90f + 0.14f * lifeAlpha);
        const bool beamed = (i == 1);
        const float fill = std::clamp(stage - static_cast<float>(i), 0.0f, 1.0f);
        const float combinedOpacity = lifeAlpha * input.state.opacity;

        // 柔和底色音符
        dimBrush->SetOpacity(prevDimOpacity * (0.34f + 0.14f * (1.0f - fill)) * combinedOpacity);
        drawVectorEighthNote(rt, pos, scale, tiltDeg, beamed, dimBrush);

        // 随间奏进度依次点亮的亮色音符
        const float litStrength = 0.24f + 0.76f * fill;
        activeBrush->SetOpacity(prevActiveOpacity * litStrength * combinedOpacity);
        drawVectorEighthNote(rt, pos, scale, tiltDeg, beamed, activeBrush);
    }
}

void drawAudioPulseStyle(ID2D1DeviceContext* rt, const InterludeDrawInput& input,
                         ID2D1Brush* activeBrush, ID2D1Brush* dimBrush, float prevActiveOpacity,
                         float prevDimOpacity) {
    const float areaW = input.area.right - input.area.left;
    const float areaH = input.area.bottom - input.area.top;
    const float baseRadius = std::clamp(input.fontSize * 0.145f, 2.0f, 3.4f);
    const float gather = 0.86f + 0.14f * input.state.opacity;
    const float step = baseRadius * 3.25f * gather;

    const float availablePrimary = input.vertical ? areaH : areaW;
    const float availableCross = input.vertical ? areaW : areaH;
    const int count = (availablePrimary >= step * 4.0f + baseRadius * 2.0f + 6.0f) ? 5 : 3;
    const float totalSpan = step * static_cast<float>(count - 1) + baseRadius * 2.0f;

    const float centerX = input.vertical
                              ? (input.area.left + input.area.right) * 0.5f
                              : horizontalAnchorCenter(input.area, input.alignment, totalSpan);
    const float centerY = (input.area.top + input.area.bottom) * 0.5f;

    const float maxStretch =
        std::max(baseRadius * 1.4f,
                 std::min(availableCross * 0.64f - baseRadius * 2.0f, baseRadius * 4.6f));
    const float presence = std::clamp(input.audioPresence, 0.0f, 1.0f);
    const float stage = input.state.progress * static_cast<float>(count);
    constexpr std::array<size_t, 3> kCompactBandMap = {0, 2, 4};

    for (int i = 0; i < count; ++i) {
        const size_t bandIdx =
            count == 5 ? static_cast<size_t>(i) : kCompactBandMap[static_cast<size_t>(i)];
        const float audioLevel = std::clamp(input.audioLevels[bandIdx], 0.0f, 1.0f);

        // 无实时音频或静音时平滑回退到绑定播放时间的轻柔波浪律动，避免僵死。
        const float phase = input.state.breathPhase;
        const float fi = static_cast<float>(i);
        const float fallbackWave =
            0.5f + 0.34f * std::sin(phase * 4.4f - fi * 0.85f) +
            0.16f * std::sin(phase * 2.7f + fi * 1.3f);
        const float fallbackLevel = std::clamp(fallbackWave * 0.68f, 0.08f, 0.72f);
        const float energy =
            input.animate ? (fallbackLevel * (1.0f - presence) + audioLevel * presence) : 0.24f;

        const float offset = (fi - static_cast<float>(count - 1) * 0.5f) * step;
        const float pillRadius = baseRadius * (0.90f + 0.14f * energy) *
                                 (0.88f + 0.12f * input.state.opacity);
        const float halfExtent = pillRadius + energy * maxStretch * 0.5f;

        D2D1_RECT_F pillRect{};
        if (input.vertical) {
            const float cy = centerY + offset;
            pillRect = D2D1::RectF(centerX - halfExtent, cy - pillRadius, centerX + halfExtent,
                                   cy + pillRadius);
        } else {
            const float cx = centerX + offset;
            pillRect = D2D1::RectF(cx - pillRadius, centerY - halfExtent, cx + pillRadius,
                                   centerY + halfExtent);
        }
        const D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(pillRect, pillRadius, pillRadius);

        const float fill = std::clamp(stage - fi, 0.0f, 1.0f);
        const float baseAlpha = (0.28f + 0.18f * energy) * input.state.opacity;
        dimBrush->SetOpacity(prevDimOpacity * baseAlpha);
        rt->FillRoundedRectangle(pill, dimBrush);

        if (fill > 0.005f || energy > 0.02f) {
            const float litBase = fill > 0.005f ? (0.42f + 0.58f * fill) : (0.16f * energy);
            const float litAlpha =
                std::clamp(litBase * (0.76f + 0.24f * energy) * input.state.opacity, 0.0f, 1.0f);
            activeBrush->SetOpacity(prevActiveOpacity * litAlpha);
            rt->FillRoundedRectangle(pill, activeBrush);
        }
    }
}

} // namespace

InterludeState evaluateInterlude(const InterludeInput& input) {
    if (!input.enabled || input.minimal || input.scene != DisplayScene::Lyrics ||
        input.lines.empty())
        return {};

    // 长前奏：首句尚未开始（currentLine < 0）
    if (input.currentLine < 0) {
        const int64_t firstMs = input.lines[0].ms;
        if (input.showsTrackInfoBeforeLyrics) {
            // 前 3 秒保留歌名文案，剩余前奏 >= 3 秒（总前奏 >= 6 秒）再接力指示器。
            if (firstMs < kPreludeHoldMs + kPreludeMinRemainingMs)
                return {};
            return makeActiveState(input.positionMs, kPreludeHoldMs, firstMs, true, 0, true);
        }
        if (firstMs < kPreludeNoTrackMinMs)
            return {};
        return makeActiveState(input.positionMs, 0, firstMs, true, 0, false);
    }

    const size_t current = static_cast<size_t>(input.currentLine);
    if (current + 1 >= input.lines.size())
        return {};

    const LyricLine& line = input.lines[current];
    const int64_t nextStartMs = input.lines[current + 1].ms;
    const int nextLine = input.currentLine + 1;

    // 显式空行：行级与逐字歌词均适用。
    if (isBlankText(line.text)) {
        if (nextStartMs - line.ms < kInterludeEmptyLineMinGapMs)
            return {};
        return makeActiveState(input.positionMs, line.ms, nextStartMs, false, nextLine, false);
    }

    // 有逐字时间轴时，按最后一个有效词结束到下一句起始的真实空闲时长判定。
    if (!line.chars.empty()) {
        const int64_t endTime = std::max(line.ms, WordWaveRenderer::endTime(line));
        if (nextStartMs - endTime < kInterludeKaraokeMinGapMs)
            return {};
        const int64_t startMs = endTime + kInterludeLeadInDelayMs;
        return makeActiveState(input.positionMs, startMs, nextStartMs, false, nextLine, true);
    }

    return {};
}

void InterludeAudioEnvelope::reset() {
    levels_.fill(0.0f);
    signalPresence_ = 0.0f;
    lastUpdateMs_ = 0;
}

void InterludeAudioEnvelope::update(std::span<const float> rawBands, uint64_t nowMs, bool playing,
                                    bool allowAudio) {
    if (!playing) {
        lastUpdateMs_ = nowMs;
        return;
    }

    float dtSec = 1.0f / 60.0f;
    if (lastUpdateMs_ != 0 && nowMs >= lastUpdateMs_)
        dtSec = std::clamp(static_cast<float>(nowMs - lastUpdateMs_) * 0.001f, 0.0f, 0.1f);
    lastUpdateMs_ = nowMs;

    std::array<float, kInterludeAudioBandCount> targets{};
    float maxTarget = 0.0f;
    if (allowAudio && !rawBands.empty()) {
        targets[0] = bandGroupEnergy(rawBands, 0, 2);
        targets[1] = bandGroupEnergy(rawBands, 2, 4);
        targets[2] = bandGroupEnergy(rawBands, 4, 7);
        targets[3] = bandGroupEnergy(rawBands, 7, 10);
        targets[4] = bandGroupEnergy(rawBands, 10, 12);
        for (float v : targets)
            maxTarget = std::max(maxTarget, v);
    }

    const float attackAlpha = 1.0f - std::exp(-dtSec / 0.045f);
    const float releaseAlpha = 1.0f - std::exp(-dtSec / 0.16f);
    for (size_t i = 0; i < kInterludeAudioBandCount; ++i) {
        const float alpha = targets[i] > levels_[i] ? attackAlpha : releaseAlpha;
        levels_[i] += (targets[i] - levels_[i]) * alpha;
        if (levels_[i] < 0.001f)
            levels_[i] = 0.0f;
    }

    const float targetPresence = (allowAudio && maxTarget > 0.015f) ? 1.0f : 0.0f;
    const float presenceTau = targetPresence > signalPresence_ ? 0.12f : 0.60f;
    const float presenceAlpha = 1.0f - std::exp(-dtSec / presenceTau);
    signalPresence_ += (targetPresence - signalPresence_) * presenceAlpha;
    if (signalPresence_ < 0.001f)
        signalPresence_ = 0.0f;
}

void drawInterludeIndicator(const InterludeDrawInput& input) {
    auto* rt = input.rt;
    if (!rt || !input.state.active || input.state.opacity <= 0.005f)
        return;
    ID2D1Brush* activeBrush = input.activeBrush ? input.activeBrush : input.dimBrush;
    ID2D1Brush* dimBrush = input.dimBrush ? input.dimBrush : activeBrush;
    if (!activeBrush || !dimBrush)
        return;

    const float areaW = input.area.right - input.area.left;
    const float areaH = input.area.bottom - input.area.top;
    if (areaW <= 0.0f || areaH <= 0.0f)
        return;

    const float prevActiveOpacity = activeBrush->GetOpacity();
    const float prevDimOpacity = dimBrush->GetOpacity();

    switch (input.style) {
    case InterludeIndicatorStyle::CountdownBar:
        drawCountdownBarStyle(rt, input, activeBrush, dimBrush, prevActiveOpacity, prevDimOpacity);
        break;
    case InterludeIndicatorStyle::FloatingNotes:
        drawFloatingNotesStyle(rt, input, activeBrush, dimBrush, prevActiveOpacity, prevDimOpacity);
        break;
    case InterludeIndicatorStyle::AudioPulse:
        drawAudioPulseStyle(rt, input, activeBrush, dimBrush, prevActiveOpacity, prevDimOpacity);
        break;
    case InterludeIndicatorStyle::Dots:
    default:
        drawDotsStyle(rt, input, activeBrush, dimBrush, prevActiveOpacity, prevDimOpacity);
        break;
    }

    dimBrush->SetOpacity(prevDimOpacity);
    activeBrush->SetOpacity(prevActiveOpacity);
}

} // namespace taskbar_detail
