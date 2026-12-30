#include "ui/taskbar/lyric_text_renderer.h"
#include "ui/taskbar/layout.h"
#include "ui/taskbar/marquee.h"
#include <algorithm>
#include <cmath>
#include <array>

using taskbar_detail::kTextPadding;
using taskbar_detail::kVerticalLyricGap;
namespace {
constexpr float kLyricEdgeFadeDip = 14.0f;
constexpr float kPlayedGradientVerticalInset = 0.15f; // 收紧渐变起止点至字形墨水区，避开行盒上下留白
bool sameColorF(const D2D1_COLOR_F& a, const D2D1_COLOR_F& b) {
    return std::fabs(a.r - b.r) < 1e-4f && std::fabs(a.g - b.g) < 1e-4f &&
           std::fabs(a.b - b.b) < 1e-4f && std::fabs(a.a - b.a) < 1e-4f;
}
}
ID2D1Brush* LyricTextRenderer::playedBrush(const LyricTextDrawContext& context,
                                         ID2D1Brush* solid, D2D1_POINT_2F bottom,
                                         D2D1_POINT_2F top) {
    if (!context.playedGradient || !solid)
        return solid;
    const bool backdropChanged =
        std::fabs(playedGradientBgLuminance_ - context.backdropContrast.luminance) > 0.01f ||
        std::fabs(playedGradientBgSpread_ - context.backdropContrast.spread) > 0.02f ||
        playedGradientOutline_ != context.backdropContrast.hasTextOutline ||
        playedGradientPreferDark_ != context.backdropContrast.preferDarkText ||
        playedGradientLockPolarity_ != context.backdropContrast.lockPolarity;
    if (!playedGradientBrush_ || !playedGradientColorValid_ ||
        !sameColorF(playedGradientColor_, context.playedColor) || backdropChanged) {
        playedGradientBrush_.Reset();
        const auto base = D2D1::ColorF(context.playedColor.r, context.playedColor.g,
                                       context.playedColor.b, 1.0f);
        const auto [bottomColor, topColor] = graphics::adaptGradientEndpoints(
            base, context.backdropContrast, graphics::ColorContrastRole::LyricPrimary);
        const D2D1_GRADIENT_STOP stops[] = {
            {0.0f, bottomColor},
            {1.0f, topColor},
        };
        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> collection;
        if (SUCCEEDED(context.target->CreateGradientStopCollection(
                stops, _countof(stops), collection.GetAddressOf()))) {
            context.target->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(bottom, top), collection.Get(),
                playedGradientBrush_.ReleaseAndGetAddressOf());
        }
        if (!playedGradientBrush_)
            return solid;
        playedGradientColor_ = context.playedColor;
        playedGradientBgLuminance_ = context.backdropContrast.luminance;
        playedGradientBgSpread_ = context.backdropContrast.spread;
        playedGradientOutline_ = context.backdropContrast.hasTextOutline;
        playedGradientPreferDark_ = context.backdropContrast.preferDarkText;
        playedGradientLockPolarity_ = context.backdropContrast.lockPolarity;
        playedGradientColorValid_ = true;
    }
    playedGradientBrush_->SetStartPoint(bottom);
    playedGradientBrush_->SetEndPoint(top);
    playedGradientBrush_->SetOpacity(solid->GetOpacity());
    return playedGradientBrush_.Get();
}

ID2D1Bitmap* LyricTextRenderer::textFxBitmap(const LyricTextDrawContext& context,
                                             IDWriteTextLayout* layout, float textW, float textH,
                                             ID2D1Brush* brush, ID2D1Brush* outline,
                                             ID2D1Brush* glow) {
    return textEffectsCache_.bitmap(context.target, context.dpi, layout, textW, textH, brush,
                                    outline, glow);
}

ID2D1LinearGradientBrush*
LyricTextRenderer::ensureLyricEdgeFadeBrush(const LyricTextDrawContext& context) {
    if (lyricEdgeFadeBrush_.Get())
        return lyricEdgeFadeBrush_.Get();
    auto* rt = context.target;
    if (!rt)
        return nullptr;
    D2D1_GRADIENT_STOP stops[taskbar_detail::kEdgeFadeStopsStart.size()];
    for (size_t i = 0; i < taskbar_detail::kEdgeFadeStopsStart.size(); ++i) {
        stops[i] = {taskbar_detail::kEdgeFadeStopsStart[i].position,
                    D2D1::ColorF(1.0f, 1.0f, 1.0f, taskbar_detail::kEdgeFadeStopsStart[i].alpha)};
    }
    ID2D1GradientStopCollection* stopCollection = nullptr;
    if (FAILED(rt->CreateGradientStopCollection(stops, static_cast<UINT32>(_countof(stops)),
                                                &stopCollection)))
        return nullptr;
    const HRESULT hr = rt->CreateLinearGradientBrush(
        D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(1.0f, 0.0f)),
        D2D1::BrushProperties(), stopCollection, lyricEdgeFadeBrush_.ReleaseAndGetAddressOf());
    stopCollection->Release();
    return FAILED(hr) ? nullptr : lyricEdgeFadeBrush_.Get();
}

ID2D1LinearGradientBrush* LyricTextRenderer::lyricEdgeFadeBrush(const LyricTextDrawContext& context,
                                                                float x, float band) {
    ID2D1LinearGradientBrush* brush = ensureLyricEdgeFadeBrush(context);
    if (!brush || band <= 0.0f)
        return nullptr;
    brush->SetStartPoint(D2D1::Point2F(x, 0.0f));
    brush->SetEndPoint(D2D1::Point2F(x + band, 0.0f));
    return brush;
}

ID2D1LinearGradientBrush*
LyricTextRenderer::ensureLyricRightFadeBrush(const LyricTextDrawContext& context) {
    if (lyricRightFadeBrush_.Get())
        return lyricRightFadeBrush_.Get();
    auto* rt = context.target;
    if (!rt)
        return nullptr;
    D2D1_GRADIENT_STOP stops[taskbar_detail::kEdgeFadeStopsEnd.size()];
    for (size_t i = 0; i < taskbar_detail::kEdgeFadeStopsEnd.size(); ++i) {
        stops[i] = {taskbar_detail::kEdgeFadeStopsEnd[i].position,
                    D2D1::ColorF(1.0f, 1.0f, 1.0f, taskbar_detail::kEdgeFadeStopsEnd[i].alpha)};
    }
    ID2D1GradientStopCollection* stopCollection = nullptr;
    if (FAILED(rt->CreateGradientStopCollection(stops, static_cast<UINT32>(_countof(stops)),
                                                &stopCollection)))
        return nullptr;
    const HRESULT hr = rt->CreateLinearGradientBrush(
        D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(1.0f, 0.0f)),
        D2D1::BrushProperties(), stopCollection, lyricRightFadeBrush_.ReleaseAndGetAddressOf());
    stopCollection->Release();
    return FAILED(hr) ? nullptr : lyricRightFadeBrush_.Get();
}

ID2D1LinearGradientBrush*
LyricTextRenderer::lyricRightFadeBrush(const LyricTextDrawContext& context, float startX,
                                       float endX) {
    ID2D1LinearGradientBrush* brush = ensureLyricRightFadeBrush(context);
    if (!brush || endX <= startX)
        return nullptr;
    brush->SetStartPoint(D2D1::Point2F(startX, 0.0f));
    brush->SetEndPoint(D2D1::Point2F(endX, 0.0f));
    return brush;
}

LyricTextRenderer::VerticalEdgeFades
LyricTextRenderer::verticalEdgeFades(bool outAtTop, float outOffset, float contentH, float areaH,
                                     bool dualCopy, float topExtend, float bottomExtend) const {
    VerticalEdgeFades fades;
    if (contentH <= areaH || areaH <= 0.0f)
        return fades;
    fades.outAtTop = outAtTop;
    fades.inAtTop = !outAtTop;
    const float maxBorrow = fades.inAtTop ? topExtend : bottomExtend;
    const auto edge = taskbar_detail::computeMarqueeEdgeFade(
        contentH, areaH, outOffset, dualCopy, kLyricEdgeFadeDip, kLyricEdgeFadeDip, maxBorrow);
    fades.outBand = edge.startBand;
    fades.inBand = edge.endBand;
    fades.borrowExtend = edge.endExtend;
    return fades;
}

ID2D1LinearGradientBrush*
LyricTextRenderer::verticalOutFadeBrush(const LyricTextDrawContext& context, float edgeY,
                                        float band, bool atTop) {
    ID2D1LinearGradientBrush* brush = ensureLyricEdgeFadeBrush(context);
    if (!brush || band <= 0.0f)
        return nullptr;
    brush->SetStartPoint(D2D1::Point2F(0.0f, edgeY));
    brush->SetEndPoint(D2D1::Point2F(0.0f, atTop ? edgeY + band : edgeY - band));
    return brush;
}

ID2D1LinearGradientBrush*
LyricTextRenderer::verticalInFadeBrush(const LyricTextDrawContext& context, float startY,
                                       float endY) {
    ID2D1LinearGradientBrush* brush = ensureLyricRightFadeBrush(context);
    if (!brush || std::fabs(endY - startY) <= 0.0f)
        return nullptr;
    brush->SetStartPoint(D2D1::Point2F(0.0f, startY));
    brush->SetEndPoint(D2D1::Point2F(0.0f, endY));
    return brush;
}

ID2D1LinearGradientBrush*
LyricTextRenderer::ensureLiquidMaskBrush(const LyricTextDrawContext& context) {
    if (liquidMaskBrush_.Get())
        return liquidMaskBrush_.Get();
    auto* rt = context.target;
    if (!rt)
        return nullptr;
    // S 曲线五停靠点不透明度渐变，使已唱与未唱前沿呈柔和液态漫延过渡。
    const D2D1_GRADIENT_STOP stops[5] = {
        {0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f)},
        {0.25f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.84f)},
        {0.50f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.50f)},
        {0.75f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f)},
        {1.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f)},
    };
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> collection;
    if (FAILED(rt->CreateGradientStopCollection(stops, _countof(stops),
                                                collection.GetAddressOf())) ||
        !collection)
        return nullptr;
    const HRESULT hr = rt->CreateLinearGradientBrush(
        D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(1.0f, 0.0f)),
        D2D1::BrushProperties(), collection.Get(), liquidMaskBrush_.ReleaseAndGetAddressOf());
    return FAILED(hr) ? nullptr : liquidMaskBrush_.Get();
}

void LyricTextRenderer::drawScrollingText(const LyricTextDrawContext& context,
                                          IDWriteTextLayout* layout, float textW, float textH,
                                          float areaW, float x, float y, float offset,
                                          ID2D1Brush* brush, ID2D1Brush* outline, ID2D1Brush* glow,
                                          ID2D1Brush* karaokeBrush, float karaokeX, float opacity,
                                          LyricAlignment alignment, bool singleCopy,
                                          float rightExtend, float leftFadeDip,
                                          float centerAnchor) {
    auto* rt = context.target;
    if (!rt || !layout || areaW <= 0.0f)
        return;
    const int effectLine = layout == (*context.resources).lyricLayout_.Get() ? context.currentLine
                           : layout == (*context.resources).outgoingLyricLayout_.Get()
                               ? context.outgoingLine : -1;
    const bool wave = context.effects.prepareWordWave(layout, effectLine);
    y += context.starTextShift;
    opacity = std::clamp(opacity, 0.0f, 1.0f);
    if (opacity >= 0.999f)
        opacity = 1.0f;
    // 光晕/描边走离屏缓存；整行渐变或主色平滑过渡期间只缓存效果、填充单独绘制，
    // 避免重复叠色或在颜色动画期间每帧重建离屏缓存。失败时 fxBmp 为空，回落到逐层直接绘制。
    const bool fullGradient = context.playedGradient && !karaokeBrush &&
                              brush == context.playedTextBrush;
    const bool separateSolidFill = !fullGradient && context.playedColorAnimating &&
                                   brush == context.playedTextBrush;
    ID2D1Bitmap* fxBmp = nullptr;
    if ((glow || outline) && !wave)
        fxBmp = textFxBitmap(context, layout, textW, textH,
                             (fullGradient || separateSolidFill) ? nullptr : brush, outline, glow);
    ID2D1Brush* brushes[4] = {(fxBmp && !separateSolidFill) ? nullptr : brush,
                              fxBmp ? nullptr : outline, fxBmp ? nullptr : glow, karaokeBrush};
    ID2D1Brush* changed[4] = {};
    float previousOpacity[4] = {};
    int changedCount = 0;
    for (ID2D1Brush* candidate : brushes) {
        if (!candidate || opacity >= 0.999f)
            continue;
        bool alreadyChanged = false;
        for (int i = 0; i < changedCount; ++i)
            alreadyChanged = alreadyChanged || changed[i] == candidate;
        if (alreadyChanged)
            continue;
        previousOpacity[changedCount] = candidate->GetOpacity();
        candidate->SetOpacity(previousOpacity[changedCount] * opacity);
        changed[changedCount++] = candidate;
    }
    const bool drawDualCopy = !singleCopy && !karaokeBrush && textW > areaW;
    // 左右边缘羽化由当前实际溢出量动态驱动：停在起点时左缘归零保证首字锐利，
    // 到达终点时右缘归零保证末字清晰；有外借留白时右缘向外借位，否则在容器内侧羽化。
    const float maxStartFade = leftFadeDip > 0.0f ? leftFadeDip : kLyricEdgeFadeDip;
    const auto edgeFade = taskbar_detail::computeMarqueeEdgeFade(
        textW, areaW, offset, drawDualCopy, maxStartFade, kLyricEdgeFadeDip, rightExtend);
    ID2D1LinearGradientBrush* rightFade = nullptr;
    float rightClipExtend = 0.0f;
    if (lyricRightFadeLayer_.Get()) {
        if (edgeFade.endExtend > 0.0f) {
            rightFade = lyricRightFadeBrush(context, x + areaW, x + areaW + edgeFade.endExtend);
            if (rightFade)
                rightClipExtend = edgeFade.endExtend;
        } else if (edgeFade.endBand > 0.0f) {
            rightFade = lyricRightFadeBrush(context, x + areaW - edgeFade.endBand, x + areaW);
        }
    }
    ID2D1LinearGradientBrush* fadeBrush =
        (edgeFade.startBand > 0.0f && lyricEdgeFadeLayer_.Get())
            ? lyricEdgeFadeBrush(context, x, edgeFade.startBand)
            : nullptr;
    const float effectTopPad =
        context.effects.lyricStarEnabled(effectLine)
            ? LyricEffectsRenderer::starRadius(context.fontSize) * 2.0f + 10.0f
            : 0.0f;
    const float wavePad = wave ? 2.0f : 0.0f;
    // 逐字弹入只作用于单份绘制的演唱行，放大的字上下需要额外留白。
    const auto pop = karaokeBrush ? context.effects.lyricPop(effectLine, textW)
                                  : std::optional<LyricEffectsRenderer::LyricPop>{};
    const float popPad = pop ? textH * 0.06f : 0.0f;
    D2D1_RECT_F clip{x, y - effectTopPad - wavePad - popPad, x + areaW + rightClipExtend,
                     y + textH + wavePad + popPad};
    static constexpr float kDirs[8][2] = {
        {1.0f, 0.0f},  {0.7071f, 0.7071f},   {0.0f, 1.0f},  {-0.7071f, 0.7071f},
        {-1.0f, 0.0f}, {-0.7071f, -0.7071f}, {0.0f, -1.0f}, {0.7071f, -0.7071f}};
    // 绘制起点：未溢出按对齐放置；超宽单份（往返/单程/逐字）绘一份；单向循环首尾绘两份。
    float bases[2];
    int n = 0;
    auto alignedBase = [&]() {
        float freeW = std::max(0.0f, areaW - textW);
        switch (alignment) {
        case LyricAlignment::Left:
            return x;
        case LyricAlignment::Right:
            return x + freeW;
        case LyricAlignment::Center:
        default:
            if (centerAnchor >= 0.0f)
                return std::clamp(centerAnchor - textW * 0.5f, x, x + freeW);
            return x + freeW * 0.5f;
        }
    };
    if (!drawDualCopy) {
        bases[n++] = (textW <= areaW) ? alignedBase() : x - offset;
    } else {
        const float loopW = textW + kTextPadding * 2.0f;
        bases[n++] = x - offset;
        bases[n++] = x - offset + loopW;
    }
    const float effectProgress = context.effectsMask == 0 ? 0.0f
                                 : karaokeBrush && textW > 0
                                     ? std::clamp(karaokeX / textW, 0.0f, 1.0f)
                                     : context.effects.lyricEffectProgress(effectLine);
    auto drawOverlay = [&](bool foreground) {
        if (effectLine < 0 || context.effectsMask == 0)
            return;
        for (int i = 0; i < n; ++i)
            context.effects.drawLyricOverlay(layout, effectLine, bases[i], y, textW, textH, false,
                                             opacity, effectProgress, foreground);
    };
    if (rightFade) {
        rt->PushLayer(D2D1::LayerParameters1(clip, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                             D2D1::Matrix3x2F::Identity(), 1.0f, rightFade),
                      lyricRightFadeLayer_.Get());
    }
    if (fadeBrush) {
        rt->PushLayer(D2D1::LayerParameters1(clip, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                             D2D1::Matrix3x2F::Identity(), 1.0f, fadeBrush),
                      lyricEdgeFadeLayer_.Get());
    } else {
        rt->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_ALIASED);
    }
    auto drawText = [&](D2D1_POINT_2F origin, ID2D1Brush* drawBrush) {
        if (wave)
            context.effects.drawWordWaveText(origin, drawBrush);
        else
            rt->DrawTextLayout(origin, layout, drawBrush, D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
    };
    drawOverlay(false);
    auto drawLayers = [&]() {
        if (fxBmp) {
            constexpr float textFxPad = 3.0f;
            const float textFxW = textW + textFxPad * 2.0f;
            const float textFxH = textH + textFxPad * 2.0f;
            for (int i = 0; i < n; ++i)
                rt->DrawBitmap(fxBmp,
                               D2D1::RectF(bases[i] - textFxPad, y - textFxPad,
                                           bases[i] - textFxPad + textFxW,
                                           y - textFxPad + textFxH),
                               opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            if (separateSolidFill)
                for (int i = 0; i < n; ++i)
                    drawText(D2D1::Point2F(bases[i], y), brush);
        } else {
            if (glow || outline) {
                for (int i = 0; i < n; ++i) {
                    if (glow) {
                        for (auto& d : kDirs)
                            drawText(D2D1::Point2F(bases[i] + d[0] * 2.4f, y + d[1] * 2.4f),
                                     glow);
                    }
                    if (outline) {
                        for (auto& d : kDirs)
                            drawText(D2D1::Point2F(bases[i] + d[0] * 1.2f, y + d[1] * 1.2f),
                                     outline);
                    }
                }
            }
            if (!fullGradient)
                for (int i = 0; i < n; ++i)
                    drawText(D2D1::Point2F(bases[i], y), brush);
        }
        // 无逐字时间轴的演唱行及退场行也使用已播放色，预览与辅助歌词保持原色。
        if (fullGradient) {
            auto* gradient = playedBrush(
                context, brush, D2D1::Point2F(0.0f, y + textH * (1.0f - kPlayedGradientVerticalInset)),
                D2D1::Point2F(0.0f, y + textH * kPlayedGradientVerticalInset));
            const float previous = gradient->GetOpacity();
            if (fxBmp)
                gradient->SetOpacity(previous * opacity);
            for (int i = 0; i < n; ++i)
                drawText(D2D1::Point2F(bases[i], y), gradient);
            gradient->SetOpacity(previous);
        }
        // 逐字高亮层：液态填充使用带微倾角与柔波的 S 曲线羽化遮罩，其余走硬边界裁剪。
        if (karaokeBrush && karaokeX > 0.0f) {
            auto* fillBrush = playedBrush(
                context, karaokeBrush,
                D2D1::Point2F(0.0f, y + textH * (1.0f - kPlayedGradientVerticalInset)),
                D2D1::Point2F(0.0f, y + textH * kPlayedGradientVerticalInset));
            ID2D1LinearGradientBrush* liquidMask =
                context.liquidFill && liquidLayer_.Get() && textW > 0.0f
                    ? ensureLiquidMaskBrush(context)
                    : nullptr;
            if (liquidMask) {
                const float progress = std::clamp(karaokeX / textW, 0.0f, 1.0f);
                if (progress >= 0.999f) {
                    drawText(D2D1::Point2F(bases[0], y), fillBrush);
                } else {
                    const float feather = std::clamp(context.fontSize * 0.55f, 7.0f, 16.0f);
                    // 进度 0 时羽化带完全位于首字左侧，进度 1 时完全越过末字，起止边界精准对齐。
                    const float center =
                        bases[0] - feather * 0.5f + progress * (textW + feather);
                    const float cy = y + textH * 0.5f;
                    // 负纵向差使等值线左下向右上倾斜，视觉上底部略领先顶部浸润推进。
                    const float tilt = std::clamp(textH * 0.22f, 2.5f, 6.0f) +
                                       std::sin(context.liquidPhase * 3.2f) * 1.2f;
                    liquidMask->SetStartPoint(D2D1::Point2F(center - feather * 0.5f, cy + tilt));
                    liquidMask->SetEndPoint(D2D1::Point2F(center + feather * 0.5f, cy - tilt));
                    const float maxRight =
                        std::min(bases[0] + textW + 2.0f, center + feather * 0.5f + std::abs(tilt) + 4.0f);
                    const D2D1_RECT_F liquidBounds = D2D1::RectF(
                        bases[0] - 1.0f, y - wavePad, std::max(bases[0], maxRight),
                        y + textH + wavePad);
                    rt->PushLayer(D2D1::LayerParameters1(liquidBounds, nullptr,
                                                         D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                         D2D1::Matrix3x2F::Identity(), 1.0f,
                                                         liquidMask),
                                  liquidLayer_.Get());
                    drawText(D2D1::Point2F(bases[0], y), fillBrush);
                    rt->PopLayer();
                }
            } else {
                rt->PushAxisAlignedClip(D2D1::RectF(bases[0], y - wavePad, bases[0] + karaokeX,
                                                    y + textH + wavePad),
                                        D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                drawText(D2D1::Point2F(bases[0], y), fillBrush);
                rt->PopAxisAlignedClip();
            }
        }
    };
    if (!pop) {
        drawLayers();
    } else {
        // 当前字以外的部分照常绘制，当前字在自身字框内绕中心缩放后单独补画，避免叠出两份字形。
        const float popLeft = bases[0] + pop->left;
        const float popRight = bases[0] + pop->right;
        rt->PushAxisAlignedClip(D2D1::RectF(clip.left, clip.top, popLeft, clip.bottom),
                                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        drawLayers();
        rt->PopAxisAlignedClip();
        rt->PushAxisAlignedClip(D2D1::RectF(popRight, clip.top, clip.right, clip.bottom),
                                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        drawLayers();
        rt->PopAxisAlignedClip();
        D2D1_MATRIX_3X2_F previousTransform{};
        rt->GetTransform(&previousTransform);
        rt->SetTransform(D2D1::Matrix3x2F::Scale(
                             pop->scale, pop->scale,
                             D2D1::Point2F((popLeft + popRight) * 0.5f, y + textH * 0.5f)) *
                         previousTransform);
        rt->PushAxisAlignedClip(D2D1::RectF(popLeft, y - wavePad, popRight, y + textH + wavePad),
                                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        drawLayers();
        rt->PopAxisAlignedClip();
        rt->SetTransform(previousTransform);
    }
    drawOverlay(true);
    if (fadeBrush)
        rt->PopLayer();
    else
        rt->PopAxisAlignedClip();
    if (rightFade)
        rt->PopLayer();
    for (int i = 0; i < changedCount; ++i)
        changed[i]->SetOpacity(previousOpacity[i]);
    if (fxBmp)
        fxBmp->Release();
}

void LyricTextRenderer::drawVerticalScrollingText(
    const LyricTextDrawContext& context, IDWriteTextLayout* layout, float textW, float textH,
    float areaH, float x, float y, float offset, ID2D1Brush* brush, ID2D1Brush* outline,
    ID2D1Brush* glow, ID2D1Brush* karaokeBrush, float karaokeX, float opacity,
    LyricAlignment alignment, bool singleCopy, bool rotated, float topExtend, float bottomExtend,
    bool skipSlotClip, float slotY, int effectLine, float effectRangeStart, float effectRangeSize,
    float effectProgress, bool scrollUp) {
    auto* rt = context.target;
    if (!rt || !layout || textW <= 0.0f || textH <= 0.0f || areaH <= 0.0f)
        return;
    if (effectLine < 0)
        effectLine = layout == (*context.resources).verticalLyricLayout_.Get() ? context.currentLine
                     : layout == (*context.resources).outgoingVerticalLyricLayout_.Get()
                         ? context.outgoingLine
                         : -1;
    const bool star = context.effects.lyricStarEnabled(effectLine);
    // 竖排沿字列右侧预留星星通道，旋转英文与中文保持同一侧。
    const float starPad =
        star ? LyricEffectsRenderer::starRadius(context.fontSize) * 2.0f + 10.0f : 0.0f;
    if (star)
        x -= std::min(8.0f, std::max(0.0f, (context.width - context.fontSize) * 0.5f - 2.0f));
    (void)alignment;
    opacity = std::clamp(opacity, 0.0f, 1.0f);
    if (opacity >= 0.999f)
        opacity = 1.0f;

    // rotated 布局保存的是整句横向文字：左右侧共用截图中的固定角度，
    // 再映射到同一个竖向滚动槽；中文逐字布局则保持字形正向。
    const bool fullGradient = context.playedGradient && !karaokeBrush &&
                              brush == context.playedTextBrush;
    const bool separateSolidFill = !fullGradient && context.playedColorAnimating &&
                                   brush == context.playedTextBrush;
    ID2D1Bitmap* fxBmp = nullptr;
    // 离屏缓存按横向布局的原始尺寸创建；旋转文字直接绘制，避免把
    // “横向宽高”交换后再交给未旋转的缓存目标而截断英文句子。
    if (!rotated && (glow || outline))
        fxBmp = textFxBitmap(context, layout, textW, textH,
                             (fullGradient || separateSolidFill) ? nullptr : brush, outline, glow);
    ID2D1Brush* brushes[4] = {(fxBmp && !separateSolidFill) ? nullptr : brush,
                              fxBmp ? nullptr : outline, fxBmp ? nullptr : glow, karaokeBrush};
    ID2D1Brush* changed[4] = {};
    float previousOpacity[4] = {};
    int changedCount = 0;
    for (ID2D1Brush* candidate : brushes) {
        if (!candidate || opacity >= 0.999f)
            continue;
        bool alreadyChanged = false;
        for (int i = 0; i < changedCount; ++i)
            alreadyChanged = alreadyChanged || changed[i] == candidate;
        if (alreadyChanged)
            continue;
        previousOpacity[changedCount] = candidate->GetOpacity();
        candidate->SetOpacity(previousOpacity[changedCount] * opacity);
        changed[changedCount++] = candidate;
    }

    // 两侧渐隐按当前实际溢出量动态驱动：滚出侧在区域内平滑建立，滚入侧优先借位、
    // 无借位时在容器内侧羽化。skipSlotClip 时由调用方（多段竖排歌词）统一处理。
    const float slotTop = slotY >= 0.0f ? slotY : y;
    const bool drawDualCopy = !singleCopy && !karaokeBrush && textH > areaH;
    const bool outAtTop = scrollUp || karaokeBrush != nullptr || offset < 0.0f;
    const float outOffset = outAtTop ? std::max(0.0f, -offset) : std::max(0.0f, offset);
    const VerticalEdgeFades fades =
        skipSlotClip ? VerticalEdgeFades{}
                     : verticalEdgeFades(outAtTop, outOffset, textH, areaH, drawDualCopy,
                                         topExtend, bottomExtend);
    const float topExt = fades.inAtTop ? fades.borrowExtend : 0.0f;
    const float bottomExt = !fades.inAtTop ? fades.borrowExtend : 0.0f;
    ID2D1LinearGradientBrush* inFade = nullptr;
    if (lyricRightFadeLayer_.Get()) {
        if (fades.borrowExtend > 0.0f) {
            const float edgeY = fades.inAtTop ? slotTop : slotTop + areaH;
            const float endY = fades.inAtTop ? slotTop - topExt : slotTop + areaH + bottomExt;
            inFade = verticalInFadeBrush(context, edgeY, endY);
        } else if (fades.inBand > 0.0f) {
            const float startY =
                fades.inAtTop ? slotTop + fades.inBand : slotTop + areaH - fades.inBand;
            const float endY = fades.inAtTop ? slotTop : slotTop + areaH;
            inFade = verticalInFadeBrush(context, startY, endY);
        }
    }
    ID2D1LinearGradientBrush* outFade =
        fades.outBand > 0.0f && lyricEdgeFadeLayer_.Get()
            ? verticalOutFadeBrush(context, fades.outAtTop ? slotTop : slotTop + areaH,
                                   fades.outBand, fades.outAtTop)
            : nullptr;
    const D2D1_RECT_F clip{x, slotTop - topExt, x + textW + starPad, slotTop + areaH + bottomExt};
    enum class ClipMode { kNone, kClip, kOutLayer, kBorrowLayer, kBothLayers };
    ClipMode clipMode = ClipMode::kNone;
    if (!skipSlotClip) {
        if (inFade) {
            rt->PushLayer(D2D1::LayerParameters1(clip, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                 D2D1::Matrix3x2F::Identity(), 1.0f, inFade),
                          lyricRightFadeLayer_.Get());
            clipMode = ClipMode::kBorrowLayer;
        }
        if (outFade) {
            rt->PushLayer(D2D1::LayerParameters1(clip, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                 D2D1::Matrix3x2F::Identity(), 1.0f, outFade),
                          lyricEdgeFadeLayer_.Get());
            clipMode =
                clipMode == ClipMode::kBorrowLayer ? ClipMode::kBothLayers : ClipMode::kOutLayer;
        }
        if (clipMode == ClipMode::kNone) {
            rt->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_ALIASED);
            clipMode = ClipMode::kClip;
        }
    }
    // 单段路径只承载逐字回收（offset ≤ 0）与不循环的单份文字；整行跑马灯改走分段
    // 绘制器向上滚动。第二份副本仍放在前一份上方，保持原有循环语义。
    const float base = y + offset;
    float bases[2]{};
    int count = 0;
    if (!drawDualCopy) {
        bases[count++] = base;
    } else {
        const float loopH = textH + kVerticalLyricGap;
        bases[count++] = base;
        bases[count++] = base - loopH;
    }

    auto rotatedTransform = [&](float drawX, float top) {
        // D2D 坐标系的 Y 轴向下，统一使用顺时针 90°，匹配截图中的固定角度。
        return D2D1::Matrix3x2F(0.0f, 1.0f, -1.0f, 0.0f, drawX + textW, top);
    };

    // 竖排文字沿 Y 轴移动，默认的纵向像素对齐会让慢速滚动按整像素跳动。
    constexpr auto kTextOptions = D2D1_DRAW_TEXT_OPTIONS_NO_SNAP;

    auto drawRotatedLayout = [&](float drawX, float top, ID2D1Brush* drawBrush) {
        if (!drawBrush)
            return;
        D2D1_MATRIX_3X2_F previous{};
        rt->GetTransform(&previous);
        rt->SetTransform(rotatedTransform(drawX, top) * previous);
        rt->DrawTextLayout(D2D1::Point2F(0.0f, 0.0f), layout, drawBrush, kTextOptions);
        rt->SetTransform(previous);
    };

    if (effectLine < 0)
        effectLine = layout == (*context.resources).verticalLyricLayout_.Get() ? context.currentLine
                     : layout == (*context.resources).outgoingVerticalLyricLayout_.Get()
                         ? context.outgoingLine
                         : -1;
    if (effectProgress < 0)
        effectProgress = context.effectsMask == 0 ? 0.0f
                         : karaokeBrush           ? karaokeX
                                                  : context.effects.lyricEffectProgress(effectLine);
    auto drawOverlay = [&](bool foreground) {
        if (effectLine < 0 || context.effectsMask == 0)
            return;
        for (int i = 0; i < count; ++i) {
            if (rotated) {
                D2D1_MATRIX_3X2_F previous{};
                rt->GetTransform(&previous);
                rt->SetTransform(rotatedTransform(x, bases[i]) * previous);
                context.effects.drawLyricOverlay(layout, effectLine, 0, 0, textH, textW, false,
                                                 opacity, effectProgress, foreground,
                                                 effectRangeStart, effectRangeSize);
                rt->SetTransform(previous);
            } else {
                context.effects.drawLyricOverlay(layout, effectLine, x, bases[i], textW, textH,
                                                 true, opacity, effectProgress, foreground,
                                                 effectRangeStart, effectRangeSize);
            }
        }
    };
    drawOverlay(false);
    if (fxBmp) {
        constexpr float textFxPad = 3.0f;
        const float textFxW = textW + textFxPad * 2.0f;
        const float textFxH = textH + textFxPad * 2.0f;
        for (int i = 0; i < count; ++i)
            rt->DrawBitmap(fxBmp,
                           D2D1::RectF(x - textFxPad, bases[i] - textFxPad, x - textFxPad + textFxW,
                                       bases[i] - textFxPad + textFxH),
                           opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        if (separateSolidFill)
            for (int i = 0; i < count; ++i)
                rt->DrawTextLayout(D2D1::Point2F(x, bases[i]), layout, brush, kTextOptions);
    } else {
        static constexpr float kDirs[8][2] = {
            {1.0f, 0.0f},  {0.7071f, 0.7071f},   {0.0f, 1.0f},  {-0.7071f, 0.7071f},
            {-1.0f, 0.0f}, {-0.7071f, -0.7071f}, {0.0f, -1.0f}, {0.7071f, -0.7071f}};
        if (glow || outline) {
            for (int i = 0; i < count; ++i) {
                if (glow) {
                    for (auto& d : kDirs)
                        if (rotated)
                            drawRotatedLayout(x + d[0] * 2.4f, bases[i] + d[1] * 2.4f, glow);
                        else
                            rt->DrawTextLayout(
                                D2D1::Point2F(x + d[0] * 2.4f, bases[i] + d[1] * 2.4f), layout,
                                glow, kTextOptions);
                }
                if (outline) {
                    for (auto& d : kDirs)
                        if (rotated)
                            drawRotatedLayout(x + d[0] * 1.2f, bases[i] + d[1] * 1.2f, outline);
                        else
                            rt->DrawTextLayout(
                                D2D1::Point2F(x + d[0] * 1.2f, bases[i] + d[1] * 1.2f), layout,
                                outline, kTextOptions);
                }
            }
        }
        for (int i = 0; !fullGradient && i < count; ++i) {
            if (rotated)
                drawRotatedLayout(x, bases[i], brush);
            else
                rt->DrawTextLayout(D2D1::Point2F(x, bases[i]), layout, brush, kTextOptions);
        }
    }

    auto drawPlayed = [&](float top, ID2D1Brush* solid) {
        // 旋转英文在原始横排坐标中设置画刷，随文字一起旋转。
        auto* gradient = rotated
            ? playedBrush(context, solid,
                          D2D1::Point2F(0.0f, textW * (1.0f - kPlayedGradientVerticalInset)),
                          D2D1::Point2F(0.0f, textW * kPlayedGradientVerticalInset))
            : playedBrush(context, solid,
                          D2D1::Point2F(x + textW * kPlayedGradientVerticalInset, 0.0f),
                          D2D1::Point2F(x + textW * (1.0f - kPlayedGradientVerticalInset), 0.0f));
        const float previous = gradient->GetOpacity();
        if (fxBmp && fullGradient)
            gradient->SetOpacity(previous * opacity);
        if (rotated)
            drawRotatedLayout(x, top, gradient);
        else
            rt->DrawTextLayout(D2D1::Point2F(x, top), layout, gradient, kTextOptions);
        gradient->SetOpacity(previous);
    };
    if (fullGradient)
        for (int i = 0; i < count; ++i)
            drawPlayed(bases[i], brush);

    // karaokeX 在竖排路径中统一从上向下填充；旋转英文也按最终可见的
    // 竖向顺序裁剪，避免左右任务栏出现相反的高亮方向。
    if (karaokeBrush && karaokeX > 0.0f) {
        const float progress = std::clamp(karaokeX, 0.0f, 1.0f);
        const float top = bases[0];
        const float bottom = bases[0] + textH * progress;
        if (bottom > top) {
            ID2D1LinearGradientBrush* liquidMask =
                context.liquidFill && liquidLayer_.Get() && textH > 0.0f
                    ? ensureLiquidMaskBrush(context)
                    : nullptr;
            if (liquidMask) {
                if (progress >= 0.999f) {
                    drawPlayed(bases[0], karaokeBrush);
                } else {
                    const float feather = std::clamp(context.fontSize * 0.55f, 7.0f, 16.0f);
                    const float centerY =
                        bases[0] - feather * 0.5f + progress * (textH + feather);
                    const float cx = x + textW * 0.5f;
                    const float tilt = std::clamp(textW * 0.18f, 1.8f, 4.5f) +
                                       std::sin(context.liquidPhase * 3.2f) * 0.9f;
                    liquidMask->SetStartPoint(D2D1::Point2F(cx - tilt, centerY - feather * 0.5f));
                    liquidMask->SetEndPoint(D2D1::Point2F(cx + tilt, centerY + feather * 0.5f));
                    const float maxBottom =
                        std::min(bases[0] + textH + 2.0f, centerY + feather * 0.5f + std::abs(tilt) + 4.0f);
                    const D2D1_RECT_F liquidBounds =
                        D2D1::RectF(x - 1.0f, top - 1.0f, x + textW + 1.0f,
                                    std::max(top, maxBottom));
                    rt->PushLayer(D2D1::LayerParameters1(liquidBounds, nullptr,
                                                         D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                         D2D1::Matrix3x2F::Identity(), 1.0f,
                                                         liquidMask),
                                  liquidLayer_.Get());
                    drawPlayed(bases[0], karaokeBrush);
                    rt->PopLayer();
                }
            } else {
                rt->PushAxisAlignedClip(D2D1::RectF(x, top, x + textW, bottom),
                                        D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                drawPlayed(bases[0], karaokeBrush);
                rt->PopAxisAlignedClip();
            }
        }
    }
    drawOverlay(true);
    if (clipMode == ClipMode::kOutLayer || clipMode == ClipMode::kBothLayers)
        rt->PopLayer();
    if (clipMode == ClipMode::kBorrowLayer || clipMode == ClipMode::kBothLayers)
        rt->PopLayer();
    if (clipMode == ClipMode::kClip)
        rt->PopAxisAlignedClip();
    for (int i = 0; i < changedCount; ++i)
        changed[i]->SetOpacity(previousOpacity[i]);
    if (fxBmp)
        fxBmp->Release();
}

void LyricTextRenderer::drawVerticalLyricParts(
    const LyricTextDrawContext& context, const std::vector<VerticalLyricPart>& parts, float blockH,
    float areaH, float railW, float y, float offset, ID2D1Brush* brush, ID2D1Brush* outline,
    ID2D1Brush* glow, ID2D1Brush* karaokeBrush, float karaokeProgress, float opacity,
    bool singleCopy, float topExtend, float bottomExtend, float slotY, float railX, bool scrollUp) {
    auto* rt = context.target;
    if (!rt || parts.empty() || blockH <= 0.0f || areaH <= 0.0f)
        return;

    // 多段布局的两侧渐隐在整组内容上统一施加，按实际溢出量动态展开；
    // 分段内部不再单独裁剪，裁剪由此处的图层/裁剪范围承担。
    const float slotTop = slotY >= 0.0f ? slotY : y;
    const float direction = scrollUp ? -1.0f : 1.0f;
    const float signedOffset = offset * direction;
    const bool drawDualCopy = !singleCopy && !karaokeBrush && blockH > areaH;
    const bool outAtTop = scrollUp || karaokeBrush != nullptr || signedOffset < 0.0f;
    const float outOffset =
        outAtTop ? std::max(0.0f, -signedOffset) : std::max(0.0f, signedOffset);
    const VerticalEdgeFades fades = verticalEdgeFades(outAtTop, outOffset, blockH, areaH,
                                                      drawDualCopy, topExtend, bottomExtend);
    const float topExt = fades.inAtTop ? fades.borrowExtend : 0.0f;
    const float bottomExt = !fades.inAtTop ? fades.borrowExtend : 0.0f;
    ID2D1LinearGradientBrush* inFade = nullptr;
    if (lyricRightFadeLayer_.Get()) {
        if (fades.borrowExtend > 0.0f) {
            const float edgeY = fades.inAtTop ? slotTop : slotTop + areaH;
            const float endY = fades.inAtTop ? slotTop - topExt : slotTop + areaH + bottomExt;
            inFade = verticalInFadeBrush(context, edgeY, endY);
        } else if (fades.inBand > 0.0f) {
            const float startY =
                fades.inAtTop ? slotTop + fades.inBand : slotTop + areaH - fades.inBand;
            const float endY = fades.inAtTop ? slotTop : slotTop + areaH;
            inFade = verticalInFadeBrush(context, startY, endY);
        }
    }
    ID2D1LinearGradientBrush* outFade =
        fades.outBand > 0.0f && lyricEdgeFadeLayer_.Get()
            ? verticalOutFadeBrush(context, fades.outAtTop ? slotTop : slotTop + areaH,
                                   fades.outBand, fades.outAtTop)
            : nullptr;
    const D2D1_RECT_F clip{railX, slotTop - topExt, railX + railW, slotTop + areaH + bottomExt};
    bool pushedBorrow = false;
    bool pushedOut = false;
    bool pushedClip = false;
    if (inFade) {
        rt->PushLayer(D2D1::LayerParameters1(clip, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                             D2D1::Matrix3x2F::Identity(), 1.0f, inFade),
                      lyricRightFadeLayer_.Get());
        pushedBorrow = true;
    }
    if (outFade) {
        rt->PushLayer(D2D1::LayerParameters1(clip, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                             D2D1::Matrix3x2F::Identity(), 1.0f, outFade),
                      lyricEdgeFadeLayer_.Get());
        pushedOut = true;
    }
    if (!pushedBorrow && !pushedOut) {
        rt->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_ALIASED);
        pushedClip = true;
    }

    const float progress = std::clamp(karaokeProgress, 0.0f, 1.0f);
    const float sungExtent = blockH * progress;
    const float loopH = blockH + kVerticalLyricGap;
    const int copyCount = drawDualCopy ? 2 : 1;
    const float base = y + signedOffset;
    const int effectLine = &parts == &(*context.resources).verticalLyricParts_ ? context.currentLine
                           : &parts == &(*context.resources).outgoingVerticalLyricParts_
                               ? context.outgoingLine
                               : -1;
    for (int copy = 0; copy < copyCount; ++copy) {
        float partTop = base - direction * copy * loopH;
        float partOffset = 0.0f;
        for (const auto& part : parts) {
            if (!part.layout.Get() || part.width <= 0.0f || part.height <= 0.0f)
                continue;

            float partProgress = 0.0f;
            if (karaokeBrush) {
                partProgress = std::clamp((sungExtent - partOffset) / part.height, 0.0f, 1.0f);
            }
            ID2D1Brush* partKaraoke = karaokeBrush && partProgress > 0.0f ? karaokeBrush : nullptr;
            const float partX = railX + (railW - part.width) * 0.5f;
            drawVerticalScrollingText(
                context, part.layout.Get(), part.width, part.height, areaH, partX, partTop, 0.0f,
                brush, outline, glow, partKaraoke, partProgress, opacity, LyricAlignment::Center,
                true, part.rotated, 0.0f, 0.0f, true, -1.0f, effectLine, partOffset / blockH,
                part.height / blockH,
                context.effectsMask == 0 ? 0.0f
                : karaokeBrush           ? karaokeProgress
                                         : context.effects.lyricEffectProgress(effectLine));
            partTop += part.height;
            partOffset += part.height;
        }
    }

    if (pushedOut)
        rt->PopLayer();
    if (pushedBorrow)
        rt->PopLayer();
    if (pushedClip)
        rt->PopAxisAlignedClip();
}

void LyricTextRenderer::createDeviceResources(ID2D1DeviceContext* target) {
    target->CreateLayer(lyricEdgeFadeLayer_.ReleaseAndGetAddressOf());
    target->CreateLayer(lyricRightFadeLayer_.ReleaseAndGetAddressOf());
    target->CreateLayer(liquidLayer_.ReleaseAndGetAddressOf());
}
void LyricTextRenderer::discardDeviceResources() {
    textEffectsCache_.clear();
    playedGradientBrush_.Reset();
    playedGradientPreferDark_.reset();
    playedGradientLockPolarity_ = false;
    playedGradientColorValid_ = false;
    lyricEdgeFadeBrush_.Reset();
    lyricRightFadeBrush_.Reset();
    lyricEdgeFadeLayer_.Reset();
    lyricRightFadeLayer_.Reset();
    liquidMaskBrush_.Reset();
    liquidLayer_.Reset();
}
