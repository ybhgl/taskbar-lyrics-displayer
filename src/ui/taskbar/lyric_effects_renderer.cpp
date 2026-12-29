#include "ui/taskbar/lyric_effects_renderer.h"
#include "graphics/text_rendering.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <optional>
namespace {
constexpr float kPi = 3.14159265358979323846f;
constexpr float kGlowDirs[8][2] = {{1.0f, 0.0f},  {0.7071f, 0.7071f},   {0.0f, 1.0f},
                                   {-0.7071f, 0.7071f}, {-1.0f, 0.0f}, {-0.7071f, -0.7071f},
                                   {0.0f, -1.0f}, {0.7071f, -0.7071f}};
constexpr int64_t kLongNoteMinMs = 650;
constexpr int64_t kLongNoteFadeMs = 450;
constexpr int64_t kSpotlightFadeMs = 300;
constexpr int64_t kPopMaxMs = 240;
float smoothstep(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
} // namespace
float LyricEffectsRenderer::starRadius(float fontSize) {
    return std::clamp(fontSize * 0.40f, 5.5f, 8.5f);
}
void LyricEffectsRenderer::rebuildFollowBrush(ID2D1DeviceContext* rt, const D2D1_COLOR_F& base) {
    brushLyricFollow_.Reset();
    followBrushDirty_ = false;
    if (!rt)
        return;
    const auto dark = D2D1::ColorF(base.r * 0.30f, base.g * 0.30f, base.b * 0.30f, 0.85f);
    const auto bright = D2D1::ColorF(base.r + (1 - base.r) * 0.85f, base.g + (1 - base.g) * 0.85f,
                                     base.b + (1 - base.b) * 0.85f, 1.0f);
    const D2D1_GRADIENT_STOP followStops[] = {{0.0f, D2D1::ColorF(base.r, base.g, base.b, 0)},
                                              {0.25f, dark},
                                              {0.5f, bright},
                                              {0.75f, dark},
                                              {1.0f, D2D1::ColorF(base.r, base.g, base.b, 0)}};
    ID2D1GradientStopCollection* followCollection = nullptr;
    if (SUCCEEDED(rt->CreateGradientStopCollection(followStops, _countof(followStops),
                                                   &followCollection))) {
        rt->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(1, 0)),
            followCollection, brushLyricFollow_.ReleaseAndGetAddressOf());
        followCollection->Release();
    }
}

void LyricEffectsRenderer::rebuildSpotlightBrush(ID2D1DeviceContext* rt,
                                                 const D2D1_COLOR_F& base) {
    brushSpotlight_.Reset();
    spotlightBrushDirty_ = false;
    if (!rt)
        return;
    // 唱词聚光：中心为提亮的已播放色，向外柔和透明。
    const auto glow = D2D1::ColorF(base.r + (1 - base.r) * 0.5f, base.g + (1 - base.g) * 0.5f,
                                   base.b + (1 - base.b) * 0.5f, 1.0f);
    const D2D1_GRADIENT_STOP spotlightStops[] = {
        {0.0f, glow},
        {0.45f, D2D1::ColorF(glow.r, glow.g, glow.b, 0.55f)},
        {1.0f, D2D1::ColorF(glow.r, glow.g, glow.b, 0.0f)}};
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> spotlightCollection;
    if (SUCCEEDED(rt->CreateGradientStopCollection(spotlightStops, _countof(spotlightStops),
                                                   spotlightCollection.GetAddressOf()))) {
        rt->CreateRadialGradientBrush(
            D2D1::RadialGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, 0), 1, 1),
            spotlightCollection.Get(), brushSpotlight_.ReleaseAndGetAddressOf());
    }
}

void LyricEffectsRenderer::createBrushes() {
    auto* rt = drawTarget();
    if (!rt)
        return;
    brushLyricFx_.Reset();
    const auto base = D2D1::ColorF(context_.color.r, context_.color.g, context_.color.b, 1.0f);
    rt->CreateSolidColorBrush(base, brushLyricFx_.ReleaseAndGetAddressOf());
    rebuildFollowBrush(rt, base);
    rebuildSpotlightBrush(rt, base);
    const D2D1_GRADIENT_STOP glowFadeStops[] = {{0.0f, D2D1::ColorF(1, 1, 1, 0)},
                                                {1.0f, D2D1::ColorF(1, 1, 1, 1)}};
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> glowFadeCollection;
    brushGlowFadeIn_.Reset();
    brushGlowFadeOut_.Reset();
    if (SUCCEEDED(rt->CreateGradientStopCollection(glowFadeStops, _countof(glowFadeStops),
                                                   glowFadeCollection.GetAddressOf()))) {
        const auto fadeProperties =
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(1, 0));
        rt->CreateLinearGradientBrush(fadeProperties, glowFadeCollection.Get(),
                                      brushGlowFadeIn_.ReleaseAndGetAddressOf());
        rt->CreateLinearGradientBrush(fadeProperties, glowFadeCollection.Get(),
                                      brushGlowFadeOut_.ReleaseAndGetAddressOf());
    }
}

void LyricEffectsRenderer::updateColor(const D2D1_COLOR_F& color) {
    const auto base = D2D1::ColorF(color.r, color.g, color.b, 1.0f);
    context_.color = base;
    if (brushLyricFx_)
        brushLyricFx_->SetColor(base);
    followBrushDirty_ = true;
    spotlightBrushDirty_ = true;
}

void LyricEffectsRenderer::discardDeviceResources() {
    clearLyricEffectGeometry();
    brushLyricFx_.Reset();
    brushLyricFollow_.Reset();
    brushSpotlight_.Reset();
    followBrushDirty_ = false;
    spotlightBrushDirty_ = false;
    brushGlowFadeIn_.Reset();
    brushGlowFadeOut_.Reset();
    lyricStar_.reset();
    context_ = {};
}
bool LyricEffectsRenderer::lyricEffectEnabled(LyricEffect effect) const {
    return (context_.effects & lyricEffectBit(effect)) != 0;
}

bool LyricEffectsRenderer::timedEffectLine(int lineIndex) const {
    return context_.lines && context_.animations && !context_.minimal && !context_.stopped &&
           context_.scene == DisplayScene::Lyrics && lineIndex >= 0 &&
           static_cast<size_t>(lineIndex) < context_.lines->size() &&
           !(*context_.lines)[lineIndex].chars.empty();
}

std::optional<LyricEffectsRenderer::LyricPop> LyricEffectsRenderer::lyricPop(int lineIndex,
                                                                             float width) {
    if (!lyricEffectEnabled(LyricEffect::PopIn) || lineIndex != context_.currentLine ||
        context_.vertical || width <= 0.0f || !timedEffectLine(lineIndex) ||
        wordWaveEnabled(lineIndex))
        return std::nullopt;
    const auto& tokens = lyricEffectTokens(lineIndex);
    const KaraokeSpan* found = karaoke_timeline::activeSpan(tokens, context_.positionMs);
    if (!found)
        return std::nullopt;
    const auto& active = *found;
    // 弹入不超过字本身的时长，下一个字开始前已回到原尺寸，避免缩放跳变。
    const int64_t duration = std::clamp<int64_t>(active.endMs - active.startMs, 60, kPopMaxMs);
    const float t = static_cast<float>(context_.positionMs - active.startMs) /
                    static_cast<float>(duration);
    if (!active.visible || t < 0.0f || t >= 1.0f || active.endX <= active.startX)
        return std::nullopt;
    return LyricPop{active.startX * width, active.endX * width,
                    1.0f + 0.08f * std::sin(kPi * t)};
}

void LyricEffectsRenderer::syncLyricEffectClock(int64_t position, bool playing, bool reset) {
    const ULONGLONG now = monotonicNowMs();
    const int64_t elapsed =
        lyricFxLastClockMs_ == 0 ? 0 : static_cast<int64_t>(now - lyricFxLastClockMs_);
    const int64_t expected = lyricFxPlaying_ ? elapsed : 0;
    const bool discontinuity = reset || lyricFxLastPositionMs_ < 0 ||
        std::llabs(position - lyricFxLastPositionMs_ - expected) > 350 ||
        (!playing && !lyricFxPlaying_ && position != lyricFxLastPositionMs_);
    // 歌曲位置只控制触发；已触发彩蛋由自己的单调时钟推进。
    if (discontinuity) {
        lyricEggEmitFromMs_ = position;
        if (reset)
            easterEggs_.resetPlayback(position);
        else
            easterEggs_.resetTriggerPosition(position);
    }
    if (discontinuity || (playing && !lyricFxPlaying_)) {
        lyricFxEmitFromMs_ = position;
        if (context_.effects != 0 || context_.easterEggs)
            requestFrame();
    }
    if (!playing && (lyricFxPlaying_ || lyricFxPauseMs_ == 0))
        lyricFxPauseMs_ = now;
    if (playing)
        lyricFxPauseMs_ = 0;
    lyricFxPlaying_ = playing;
    lyricFxLastPositionMs_ = position;
    lyricFxLastClockMs_ = now;
}

bool LyricEffectsRenderer::lyricEffectsAnimating() const {
    if ((context_.effects == 0 && !context_.easterEggs) || !context_.lines ||
        !context_.animations || context_.minimal || context_.stopped ||
        context_.scene != DisplayScene::Lyrics || context_.currentLine < 0 ||
        static_cast<size_t>(context_.currentLine) >= context_.lines->size())
        return false;
    if (!context_.vertical && context_.compactHeight <= 0.0f && context_.easterEggs &&
        easterEggs_.active())
        return true;
    const auto otherEffects = context_.effects & ~lyricEffectBit(LyricEffect::WordWave);
    const bool wave = wordWaveEnabled(context_.currentLine);
    if (otherEffects == 0) {
        return context_.playing && wave &&
               WordWaveRenderer::animating((*context_.lines)[context_.currentLine], context_.positionMs);
    }
    if (context_.playing && wave &&
        WordWaveRenderer::animating((*context_.lines)[context_.currentLine], context_.positionMs))
        return true;
    // 暂停后继续画到所有短尾迹消散，末帧由 tick 主动失效刷新。
    if (!context_.playing)
        return lyricFxPauseMs_ != 0 && monotonicNowMs() - lyricFxPauseMs_ <= 700;
    if (static_cast<size_t>(context_.currentLine) >= (*context_.lines).size())
        return false;
    const auto& chars = (*context_.lines)[context_.currentLine].chars;
    if (lyricStarEnabled(context_.currentLine) && !chars.empty() &&
        context_.positionMs >= chars.front().startMs &&
        context_.positionMs < chars.back().endMs + 300)
        return true;
    for (const auto& token : (*context_.lines)[context_.currentLine].chars)
        if (context_.positionMs >= token.startMs && context_.positionMs - token.endMs < 700)
            return true;
    return false;
}

void LyricEffectsRenderer::clearLyricEffectGeometry() {
    wordWave_.clear();
    easterEggs_.clear();
    lyricFxGeometry_.clear();
    for (auto& source : lyricFxSources_)
        source = {};
}

bool LyricEffectsRenderer::wordWaveEnabled(int lineIndex) const {
    return lineIndex == context_.currentLine && lineIndex >= 0 && context_.lines &&
           static_cast<size_t>(lineIndex) < context_.lines->size() &&
           !(*context_.lines)[lineIndex].chars.empty() &&
           !context_.vertical && context_.compactHeight <= 0.0f &&
           context_.animations && !context_.minimal && !context_.stopped &&
           context_.scene == DisplayScene::Lyrics && lyricEffectEnabled(LyricEffect::WordWave) &&
           !lyricEffectEnabled(LyricEffect::Stardust);
}

bool LyricEffectsRenderer::prepareWordWave(IDWriteTextLayout* layout, int lineIndex) {
    return wordWaveEnabled(lineIndex) && layout == context_.currentLayout &&
           wordWave_.prepare(layout, lineIndex, (*context_.lines)[lineIndex],
                             context_.positionMs, context_.fontSize);
}

void LyricEffectsRenderer::drawWordWaveText(D2D1_POINT_2F origin, ID2D1Brush* brush) const {
    wordWave_.draw(drawTarget(), origin, brush);
}

bool LyricEffectsRenderer::lyricStarEnabled(int lineIndex) const {
    const bool singleLine = lineIndex == context_.outgoingLine ? !context_.outgoingDoubleLine
                                                               : !context_.currentDoubleLine;
    return lineIndex >= 0 && context_.lines &&
           static_cast<size_t>(lineIndex) < context_.lines->size() &&
           !(*context_.lines)[lineIndex].chars.empty() && singleLine &&
           context_.compactHeight <= 0.0f && (!context_.doubleLineEnabled || context_.vertical) &&
           !context_.songInfoAbove &&
           context_.animations && !context_.minimal && !context_.stopped &&
           context_.scene == DisplayScene::Lyrics && lyricEffectEnabled(LyricEffect::Stardust);
}

const std::vector<KaraokeSpan>& LyricEffectsRenderer::lyricEffectTokens(int lineIndex) {
    const bool current = lineIndex == context_.currentLine;
    auto& cache = lyricFxSources_[current ? 0 : 1];
    IDWriteTextLayout* layout = current                              ? context_.currentLayout
                                : lineIndex == context_.outgoingLine ? context_.outgoingLayout
                                                                     : nullptr;
    const float width = current ? context_.width : context_.outgoingWidth;
    if (cache.layout == layout && cache.line == lineIndex)
        return cache.tokens;
    cache = {};
    cache.layout = layout;
    cache.line = lineIndex;
    if (!layout || width <= 0 || lineIndex < 0 || !context_.lines ||
        static_cast<size_t>(lineIndex) >= context_.lines->size())
        return cache.tokens;
    cache.tokens = karaoke_timeline::buildSpans((*context_.lines)[lineIndex], layout);
    for (auto& token : cache.tokens) {
        token.startX = std::clamp(token.startX / width, 0.0f, 1.0f);
        token.endX = std::clamp(token.endX / width, 0.0f, 1.0f);
    }
    return cache.tokens;
}

float LyricEffectsRenderer::lyricEffectProgress(int lineIndex) {
    // 预览、翻译和歌曲信息没有演唱行，不得驱逐旧行的时间轴缓存。
    if (lineIndex < 0 || !context_.lines ||
        static_cast<size_t>(lineIndex) >= context_.lines->size())
        return 0.0f;
    return karaoke_timeline::progressX(lyricEffectTokens(lineIndex), context_.positionMs);
}

LyricEffectsRenderer::LyricFxGeometry&
LyricEffectsRenderer::lyricEffectGeometry(IDWriteTextLayout* layout, int lineIndex, float width,
                                          float height, bool vertical, float rangeStart,
                                          float rangeSize) {
    auto found = lyricFxGeometry_.find(layout);
    if (found != lyricFxGeometry_.end()) {
        const auto& value = *found->second;
        if (value.line == lineIndex && value.width == width && value.height == height &&
            value.vertical == vertical && value.rangeStart == rangeStart &&
            value.rangeSize == rangeSize)
            return *found->second;
        lyricFxGeometry_.erase(found);
    }
    auto geometry = std::make_unique<LyricFxGeometry>();
    geometry->line = lineIndex;
    geometry->width = width;
    geometry->height = height;
    geometry->vertical = vertical;
    geometry->rangeStart = rangeStart;
    geometry->rangeSize = rangeSize;
    auto locate = [&](float u) {
        LyricFxPoint point{};
        const float local = (u - rangeStart) / rangeSize;
        if (local < 0 || local > 1)
            return point;
        const float px = vertical ? width * 0.5f : local * width;
        const float py = vertical ? local * height : height * 0.5f;
        DWRITE_HIT_TEST_METRICS hit{};
        BOOL trailing = FALSE, inside = FALSE;
        if (FAILED(layout->HitTestPoint(px, py, &trailing, &inside, &hit)) || !hit.isText ||
            hit.isTrimmed || hit.width <= 0 || hit.height <= 0)
            return point;
        // 采用最近字框，不用整行高度猜测字心，也不因字体行间留白丢弃定位。
        point.center = D2D1::Point2F(hit.left + hit.width * 0.5f, hit.top + hit.height * 0.5f);
        point.edge =
            vertical ? D2D1::Point2F(hit.left + hit.width, py) : D2D1::Point2F(px, hit.top);
        point.box = D2D1::RectF(hit.left, hit.top, hit.left + hit.width, hit.top + hit.height);
        point.valid = true;
        return point;
    };
    const auto& tokens = lyricEffectTokens(lineIndex);
    geometry->tokens.reserve(tokens.size());
    for (const auto& token : tokens) {
        const float first = std::max(token.startX, rangeStart);
        const float last = std::min(token.endX, rangeStart + rangeSize);
        const auto point =
            token.visible && last > first ? locate((first + last) * 0.5f) : LyricFxPoint{};
        geometry->tokens.push_back(point);
        // 星星沿整行字形的外缘运动；空格有进度，但不应决定星星是否可见。
        if (point.valid && (!geometry->starAnchor.valid ||
                            (vertical ? point.edge.x > geometry->starAnchor.edge.x
                                      : point.edge.y < geometry->starAnchor.edge.y)))
            geometry->starAnchor = point;
    }
    auto* result = geometry.get();
    lyricFxGeometry_.emplace(layout, std::move(geometry));
    return *result;
}

void LyricEffectsRenderer::ensureLyricGlyphMask(IDWriteTextLayout* layout,
                                                LyricFxGeometry& geometry) {
    if (geometry.glyphMask.Get() || !brushLyricFx_.Get())
        return;
    ID2D1BitmapRenderTarget* target = nullptr;
    auto* rt = drawTarget();
    if (!rt || FAILED(rt->CreateCompatibleRenderTarget(D2D1::SizeF(geometry.width, geometry.height),
                                                       &target)))
        return;
    const auto oldColor = brushLyricFx_->GetColor();
    brushLyricFx_->SetColor(D2D1::ColorF(1, 1, 1, 1));
    graphics::inheritTextRendering(rt, target);
    target->BeginDraw();
    target->Clear(D2D1::ColorF(0, 0, 0, 0));
    target->DrawTextLayout(D2D1::Point2F(0, 0), layout, brushLyricFx_.Get());
    if (SUCCEEDED(target->EndDraw()))
        target->GetBitmap(geometry.glyphMask.ReleaseAndGetAddressOf());
    brushLyricFx_->SetColor(oldColor);
    if (geometry.glyphMask.Get())
        geometry.glyphTarget.Attach(target);
    else
        target->Release();
}

void LyricEffectsRenderer::drawEasterEggs(D2D1_RECT_F viewport) {
    auto* rt = drawTarget();
    if (!rt || !brushLyricFx_ || !context_.lines || !context_.animations ||
        context_.minimal || context_.stopped || context_.vertical || context_.compactHeight > 0 ||
        context_.scene != DisplayScene::Lyrics || !context_.easterEggs ||
        context_.currentLine < 0 || static_cast<size_t>(context_.currentLine) >= context_.lines->size() ||
        viewport.right <= viewport.left || viewport.bottom <= viewport.top)
        return;
    // 独立背景层每帧只画一次，不借用歌词行入场的透明度、位移或缩放。
    rt->PushAxisAlignedClip(viewport, D2D1_ANTIALIAS_MODE_ALIASED);
    easterEggs_.draw(rt, brushLyricFx_.Get(), (*context_.lines)[context_.currentLine],
                    context_.currentLine, viewport, context_.positionMs, lyricEggEmitFromMs_,
                    context_.playing, context_.festival);
    rt->PopAxisAlignedClip();
}

void LyricEffectsRenderer::drawGlyphs(IDWriteTextLayout* layout, LyricFxGeometry& geometry,
                                      bool wave, D2D1_POINT_2F origin, D2D1_RECT_F clip,
                                      ID2D1Brush* brush) {
    auto* rt = drawTarget();
    if (!rt || !brush || clip.right <= clip.left || clip.bottom <= clip.top)
        return;
    if (!wave) {
        ensureLyricGlyphMask(layout, geometry);
        if (!geometry.glyphMask.Get())
            return;
    }
    rt->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    if (wave) {
        drawWordWaveText(origin, brush);
    } else {
        const auto destination = D2D1::RectF(origin.x, origin.y, origin.x + geometry.width,
                                             origin.y + geometry.height);
        const auto source = D2D1::RectF(0, 0, geometry.width, geometry.height);
        const auto antialias = rt->GetAntialiasMode();
        rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
        rt->FillOpacityMask(geometry.glyphMask.Get(), brush, &destination, &source);
        rt->SetAntialiasMode(antialias);
    }
    rt->PopAxisAlignedClip();
}

void LyricEffectsRenderer::drawLyricOverlay(IDWriteTextLayout* layout, int lineIndex, float x,
                                            float y, float width, float height, bool vertical,
                                            float opacity, float progress, bool foreground,
                                            float rangeStart, float rangeSize) {
    auto* rt = drawTarget();
    if ((!foreground && !lyricEffectEnabled(LyricEffect::Spotlight)) || !rt || !layout ||
        !brushLyricFx_.Get() || !context_.lines ||
        (context_.effects & ~lyricEffectBit(LyricEffect::WordWave)) == 0 ||
        !context_.animations || context_.minimal || context_.stopped ||
        context_.scene != DisplayScene::Lyrics || lineIndex < 0 ||
        static_cast<size_t>(lineIndex) >= (*context_.lines).size() || width <= 0 || height <= 0 ||
        rangeSize <= 0 || opacity <= 0.0f)
        return;
    const auto& line = (*context_.lines)[lineIndex];
    auto& geometry =
        lyricEffectGeometry(layout, lineIndex, width, height, vertical, rangeStart, rangeSize);
    const auto& tokens = lyricEffectTokens(lineIndex);
    const bool stardust = lyricStarEnabled(lineIndex);
    const ULONGLONG now = monotonicNowMs();
    const float pauseAge = lyricFxPauseMs_ == 0 ? 0.0f : static_cast<float>(now - lyricFxPauseMs_);
    const float liveAlpha = context_.playing ? 1.0f : std::max(0.0f, 1.0f - pauseAge / 300.0f);
    const auto baseColor =
        D2D1::ColorF(context_.color.r, context_.color.g, context_.color.b, 1.0f);
    auto color = [&](float alpha, bool light = false) {
        auto value = baseColor;
        if (light) {
            value.r += (1.0f - value.r) * 0.60f;
            value.g += (1.0f - value.g) * 0.60f;
            value.b += (1.0f - value.b) * 0.60f;
        }
        value.a *= std::clamp(alpha * opacity, 0.0f, 1.0f);
        brushLyricFx_->SetColor(value);
    };
    const auto upper = karaoke_timeline::upperSpan(tokens, context_.positionMs);
    const float localProgress = std::clamp((progress - rangeStart) / rangeSize, 0.0f, 1.0f);
    if (!foreground) {
        // 背景层只画唱词聚光，位于文字下方，随逐字进度移动，换字后 180ms 内由拉长恢复。
        if (!lyricEffectEnabled(LyricEffect::Spotlight) || tokens.empty() ||
            upper == tokens.begin() || liveAlpha <= 0.0f || context_.positionMs < line.ms ||
            progress < rangeStart || progress > rangeStart + rangeSize)
            return;
        if (spotlightBrushDirty_)
            rebuildSpotlightBrush(rt, baseColor);
        if (!brushSpotlight_)
            return;
        const auto& active = *std::prev(upper);
        const int64_t lineEnd = tokens.back().endMs;
        const float endFade =
            context_.positionMs <= lineEnd
                ? 1.0f
                : 1.0f - static_cast<float>(context_.positionMs - lineEnd) / kSpotlightFadeMs;
        if (endFade <= 0.0f)
            return;
        const float stretch =
            1.0f - smoothstep(static_cast<float>(context_.positionMs - active.startMs) / 180.0f);
        const float along = localProgress * (vertical ? height : width);
        const float radiusAlong =
            std::clamp(context_.fontSize * 0.85f, 8.0f, 20.0f) * (1.0f + 0.35f * stretch);
        const float radiusCross = (vertical ? width : height) * 0.55f * (1.0f - 0.08f * stretch);
        const auto center = vertical ? D2D1::Point2F(x + width * 0.5f, y + along)
                                     : D2D1::Point2F(x + along, y + height * 0.5f);
        const float radiusX = vertical ? radiusCross : radiusAlong;
        const float radiusY = vertical ? radiusAlong : radiusCross;
        brushSpotlight_->SetCenter(center);
        brushSpotlight_->SetGradientOriginOffset(D2D1::Point2F(0, 0));
        brushSpotlight_->SetRadiusX(radiusX);
        brushSpotlight_->SetRadiusY(radiusY);
        brushSpotlight_->SetOpacity(0.32f * liveAlpha * endFade * opacity);
        rt->FillEllipse(D2D1::Ellipse(center, radiusX, radiusY), brushSpotlight_.Get());
        return;
    }
    if (stardust && upper != tokens.begin() && liveAlpha > 0.0f && progress >= rangeStart &&
        progress <= rangeStart + rangeSize) {
        const auto active = std::prev(upper);
        const size_t index = static_cast<size_t>(active - tokens.begin());
        const auto& origin = geometry.starAnchor;
        if (origin.valid) {
            const float t = karaoke_timeline::spanFraction(*active, context_.positionMs);
            constexpr float pi = 3.14159265358979323846f;
            const float hop = std::sin(pi * t) * 3.0f;
            const float radius = lyricStarRadius();
            const float gap = 1.25f + (context_.glow ? 1.0f : context_.outline ? 0.75f : 0.0f);
            const float extent = vertical ? height : width;
            const float inset = std::min(radius, extent * 0.5f);
            const float along = std::clamp(localProgress * extent, inset, extent - inset);
            const auto center =
                vertical ? D2D1::Point2F(x + origin.edge.x + gap + radius + hop, y + along)
                         : D2D1::Point2F(x + along, y + origin.edge.y - gap - radius - hop);
            // 角度只依赖播放时间：暂停冻结，seek 直接对齐，不积累动画状态。
            const float angle =
                static_cast<float>(context_.positionMs % 3000) / 3000.0f * 2.0f * pi;
            const float endAlpha =
                index + 1 == tokens.size()
                    ? std::clamp(1.0f - static_cast<float>(context_.positionMs - active->endMs) /
                                            300.0f,
                                 0.0f, 1.0f)
                    : 1.0f;
            // 每 24ms 沿缓存轨迹发射一粒，最多 18 粒；固定出生时间保证粒子连续漂移。
            const float rawProgress = active->startX + (active->endX - active->startX) * t;
            const float rawAlong =
                std::clamp((rawProgress - rangeStart) / rangeSize * extent, inset, extent - inset);
            const float smoothOffset = along - rawAlong;
            for (int i = 17; i >= 0; --i) {
                const int64_t sampleMs = (context_.positionMs / 24 - i) * 24;
                if (sampleMs < lyricFxEmitFromMs_)
                    continue;
                const KaraokeSpan* sample = karaoke_timeline::activeSpan(tokens, sampleMs);
                if (!sample)
                    continue;
                const float sampleT = karaoke_timeline::spanFraction(*sample, sampleMs);
                const float sampleProgress =
                    sample->startX + (sample->endX - sample->startX) * sampleT;
                if (sampleProgress < rangeStart || sampleProgress > rangeStart + rangeSize)
                    continue;
                const float sampleAlong =
                    std::clamp((sampleProgress - rangeStart) / rangeSize * extent, inset,
                               extent - inset) +
                    smoothOffset;
                const float sampleHop = std::sin(pi * sampleT) * 3.0f;
                uint32_t seed = static_cast<uint32_t>(sampleMs / 24) ^
                                (static_cast<uint32_t>(lineIndex) + 1u) * 0x9e3779b9u;
                seed ^= seed >> 16;
                seed *= 0x7feb352du;
                seed ^= seed >> 15;
                const float side = static_cast<float>(seed & 1023u) / 1023.0f;
                const float speed = static_cast<float>((seed >> 10) & 1023u) / 1023.0f;
                const float age = static_cast<float>(context_.positionMs - sampleMs) / 432.0f;
                // 越老越向后、向外散开；朝文字的一侧少扩散，保持字形周围留白。
                const float lag = age * (radius + 9.0f * speed);
                const float scatter = (side * 12.0f - 7.5f) * age;
                const auto dot =
                    vertical
                        ? D2D1::Point2F(x + origin.edge.x + gap + radius + sampleHop - scatter,
                                        y + sampleAlong - lag)
                        : D2D1::Point2F(x + sampleAlong - lag,
                                        y + origin.edge.y - gap - radius - sampleHop + scatter);
                const float dx = dot.x - center.x;
                const float dy = dot.y - center.y;
                if (dx * dx + dy * dy < radius * radius * 0.49f)
                    continue;
                const float fade = 1.0f - age;
                const float dotRadius = 0.55f + fade * (0.8f + speed * 0.6f);
                color(liveAlpha * endAlpha * fade * fade * 0.85f);
                rt->FillEllipse(D2D1::Ellipse(dot, dotRadius, dotRadius), brushLyricFx_.Get());
            }
            color(liveAlpha * endAlpha);
            const float previousOutline =
                context_.outlineBrush ? context_.outlineBrush->GetOpacity() : 1.0f;
            if (context_.outline && context_.outlineBrush)
                context_.outlineBrush->SetOpacity(opacity * liveAlpha * endAlpha);
            lyricStar_.draw(rt, center, radius, angle, brushLyricFx_.Get(),
                            context_.outline ? context_.outlineBrush : nullptr);
            if (context_.outlineBrush)
                context_.outlineBrush->SetOpacity(previousOutline);
        }
    }
    int checked = 0;
    for (auto it = upper;
         lyricEffectEnabled(LyricEffect::Ripple) && it != tokens.begin() && checked++ < 24;) {
        --it;
        const auto& token = *it;
        if (context_.positionMs - token.endMs > 700)
            break;
        const size_t tokenIndex = static_cast<size_t>(it - tokens.begin());
        const auto& origin = geometry.tokens[tokenIndex];
        if (!origin.valid || token.endMs <= token.startMs)
            continue;
        const float elapsed = static_cast<float>(context_.positionMs - token.startMs);
        if (lyricEffectEnabled(LyricEffect::Ripple) && token.startMs >= lyricFxEmitFromMs_ &&
            elapsed + pauseAge < 420) {
            const LyricChar timing{token.startMs, token.endMs, {}};
            const float waveY = !vertical && wordWaveEnabled(lineIndex)
                                    ? WordWaveRenderer::offset(timing, line.ms,
                                                              context_.positionMs, context_.fontSize) +
                                      WordWaveRenderer::lineOffset(line.ms,
                                          WordWaveRenderer::endTime(line), context_.positionMs,
                                          context_.fontSize, origin.center.x / width)
                                    : 0.0f;
            const auto center = D2D1::Point2F(x + origin.center.x, y + origin.center.y + waveY);
            const float t = (elapsed + pauseAge) / 420.0f;
            color((1.0f - t) * 0.78f);
            const float radius = 2.0f + t * std::min(8.0f, context_.fontSize * 0.36f);
            rt->DrawEllipse(D2D1::Ellipse(center, radius, radius), brushLyricFx_.Get(), 1.35f);
            color((1.0f - t) * 0.32f);
            rt->DrawEllipse(D2D1::Ellipse(center, radius * 0.64f, radius * 0.64f),
                            brushLyricFx_.Get(), 0.85f);
        }
    }
    const bool hasTiming = !line.chars.empty() && context_.positionMs >= line.ms;
    if (hasTiming && lyricEffectEnabled(LyricEffect::Underline) && liveAlpha > 0 &&
        localProgress > 0) {
        for (int i = 0; i < 12; ++i) {
            const float a = localProgress * i / 12.0f;
            const float b = localProgress * (i + 1) / 12.0f;
            color((0.15f + i * 0.055f) * liveAlpha);
            rt->DrawLine(vertical ? D2D1::Point2F(x + width - 1.2f, y + a * height)
                                  : D2D1::Point2F(x + a * width, y + height - 1.2f),
                         vertical ? D2D1::Point2F(x + width - 1.2f, y + b * height)
                                  : D2D1::Point2F(x + b * width, y + height - 1.2f),
                         brushLyricFx_.Get(), 0.9f);
        }
    }
    if (hasTiming && lyricEffectEnabled(LyricEffect::FollowLight) &&
        context_.positionMs < line.chars.back().endMs && progress > rangeStart &&
        progress <= rangeStart + rangeSize && liveAlpha > 0) {
        if (followBrushDirty_)
            rebuildFollowBrush(rt, baseColor);
        if (brushLyricFollow_.Get()) {
            const bool wave = !vertical && prepareWordWave(layout, lineIndex);
            if (!wave)
                ensureLyricGlyphMask(layout, geometry);
            const float axis = vertical ? y + localProgress * height : x + localProgress * width;
            const float halfWidth = std::clamp(context_.fontSize * 0.65f, 7.0f, 18.0f);
            brushLyricFollow_->SetStartPoint(vertical ? D2D1::Point2F(x, axis - halfWidth)
                                                      : D2D1::Point2F(axis - halfWidth, y));
            brushLyricFollow_->SetEndPoint(vertical ? D2D1::Point2F(x, axis + halfWidth)
                                                    : D2D1::Point2F(axis + halfWidth, y));
            const float previous = brushLyricFollow_->GetOpacity();
            brushLyricFollow_->SetOpacity(liveAlpha * opacity);
            if (wave) {
                drawWordWaveText(D2D1::Point2F(x, y), brushLyricFollow_.Get());
            } else if (geometry.glyphMask.Get()) {
                const auto destination = D2D1::RectF(x, y, x + width, y + height);
                const auto source = D2D1::RectF(0, 0, width, height);
                const auto antialias = rt->GetAntialiasMode();
                rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
                rt->FillOpacityMask(geometry.glyphMask.Get(), brushLyricFollow_.Get(), &destination,
                                    &source);
                rt->SetAntialiasMode(antialias);
            }
            brushLyricFollow_->SetOpacity(previous);
        }
    }
    const bool longNote =
        hasTiming && liveAlpha > 0.0f && lyricEffectEnabled(LyricEffect::LongNoteGlow);
    if (!longNote)
        return;
    const bool wave = !vertical && prepareWordWave(layout, lineIndex);
    // 字框沿演唱方向取实际字位，横向使用时间轴切分位置，竖排使用命中测试字框。
    auto tokenClip = [&](size_t index, float pad) -> std::optional<D2D1_RECT_F> {
        if (index >= geometry.tokens.size() || !geometry.tokens[index].valid)
            return std::nullopt;
        const auto& point = geometry.tokens[index];
        const float a = vertical ? point.box.top
                                 : std::clamp((tokens[index].startX - rangeStart) / rangeSize,
                                              0.0f, 1.0f) * width;
        const float b = vertical ? point.box.bottom
                                 : std::clamp((tokens[index].endX - rangeStart) / rangeSize,
                                              0.0f, 1.0f) * width;
        return vertical ? D2D1::RectF(x - pad, y + a - pad, x + width + pad, y + b + pad)
                        : D2D1::RectF(x + a - pad, y - pad, x + b + pad, y + height + pad);
    };
    int64_t total = 0;
    int count = 0;
    for (const auto& token : tokens) {
        if (!token.visible)
            continue;
        total += token.endMs - token.startMs;
        ++count;
    }
    int scanned = 0;
    for (auto it = upper; it != tokens.begin() && scanned++ < 24;) {
        --it;
        if (context_.positionMs - it->endMs > kLongNoteFadeMs)
            break;
        const int64_t duration = it->endMs - it->startMs;
        // 长音需同时满足绝对时长和明显长于同句其他字，均匀估算的模拟逐字不会整句发光。
        const float others =
            count > 1 ? static_cast<float>(total - duration) / (count - 1) : 0.0f;
        if (!it->visible || duration < kLongNoteMinMs ||
            static_cast<float>(duration) < others * 1.8f)
            continue;
        const float elapsed = static_cast<float>(context_.positionMs - it->startMs);
        const float grow =
            smoothstep(elapsed / static_cast<float>(std::min<int64_t>(duration, 900)));
        const float breathe = 0.86f + 0.14f * std::sin(elapsed / 900.0f * 2.0f * kPi);
        const float fade =
            context_.positionMs <= it->endMs
                ? 1.0f
                : 1.0f - static_cast<float>(context_.positionMs - it->endMs) / kLongNoteFadeMs;
        const float intensity = grow * breathe * std::clamp(fade, 0.0f, 1.0f) * liveAlpha;
        const auto clip = tokenClip(static_cast<size_t>(it - tokens.begin()), 4.0f);
        if (intensity <= 0.01f || !clip)
            continue;
        // 演唱方向两端从扩展区外缘透明渐变到字框内侧不透明，相邻字被照到的笔画尾部柔和淡出。
        const bool fadeEdges = brushGlowFadeIn_ && brushGlowFadeOut_;
        if (fadeEdges) {
            const float start = vertical ? clip->top : clip->left;
            const float end = vertical ? clip->bottom : clip->right;
            const float ramp = std::min(4.0f + std::clamp((end - start - 8.0f) * 0.25f, 2.0f, 5.0f),
                                        (end - start) * 0.5f);
            auto axisPoint = [&](float along) {
                return vertical ? D2D1::Point2F(x, along) : D2D1::Point2F(along, y);
            };
            brushGlowFadeIn_->SetStartPoint(axisPoint(start));
            brushGlowFadeIn_->SetEndPoint(axisPoint(start + ramp));
            brushGlowFadeOut_->SetStartPoint(axisPoint(end));
            brushGlowFadeOut_->SetEndPoint(axisPoint(end - ramp));
            for (auto* mask : {brushGlowFadeIn_.Get(), brushGlowFadeOut_.Get()})
                rt->PushLayer(D2D1::LayerParameters1(*clip, nullptr,
                                                     D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                     D2D1::Matrix3x2F::Identity(), 1.0f, mask),
                              nullptr);
        }
        color(0.16f * intensity, true);
        for (const auto& d : kGlowDirs)
            drawGlyphs(layout, geometry, wave, D2D1::Point2F(x + d[0] * 1.8f, y + d[1] * 1.8f),
                       *clip, brushLyricFx_.Get());
        color(0.5f * intensity, true);
        drawGlyphs(layout, geometry, wave, D2D1::Point2F(x, y), *clip, brushLyricFx_.Get());
        if (fadeEdges) {
            rt->PopLayer();
            rt->PopLayer();
        }
    }
}
