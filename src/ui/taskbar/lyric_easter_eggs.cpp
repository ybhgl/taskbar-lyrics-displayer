#include "ui/taskbar/lyric_easter_eggs.h"
#include "ui/taskbar/animation_clock.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <initializer_list>
#include <utility>

namespace {
constexpr float kPi = 3.14159265358979323846f;

Microsoft::WRL::ComPtr<ID2D1PathGeometry>
makeShape(ID2D1Factory* factory, D2D1_POINT_2F start,
          std::initializer_list<D2D1_BEZIER_SEGMENT> curves, bool closed = true) {
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> shape;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(shape.GetAddressOf())) ||
        FAILED(shape->Open(sink.GetAddressOf())))
        return {};
    sink->BeginFigure(start, closed ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
    for (const auto& curve : curves)
        sink->AddBezier(curve);
    sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
    if (FAILED(sink->Close()))
        return {};
    return shape;
}
} // namespace

float LyricEasterEggs::fade(float age) {
    return std::clamp(age / 180.0f, 0.0f, 1.0f) *
           std::clamp((static_cast<float>(kDurationMs) - age) / 250.0f, 0.0f, 1.0f);
}

void LyricEasterEggs::clear() {
    cues_.clear();
    cities_.clear();
    cloud_.Reset();
    stem_.Reset();
    leaf_.Reset();
    petal_.Reset();
    tulip_.Reset();
    sparkle_.Reset();
    butterflyWing_.Reset();
    flagStar_.Reset();
    bauhiniaPetal_.Reset();
    bauhiniaVein_.Reset();
    lotusPetal_.Reset();
    macauBridge_.Reset();
    crescent_.Reset();
    maple_.Reset();
    heart_.Reset();
    boatHull_.Reset();
    beam_.Reset();
    arc_.Reset();
    roundStroke_.Reset();
    edgeFadeLayer_.Reset();
    edgeFadeBrush_.Reset();
    edgeFadeStop_ = -1.0f;
    flagBitmaps_ = {};
}

bool LyricEasterEggs::ensureEdgeFade(ID2D1DeviceContext* target, D2D1_RECT_F viewport) {
    const float width = viewport.right - viewport.left;
    if (!target || width <= 1.0f)
        return false;
    if (!edgeFadeLayer_ && FAILED(target->CreateLayer(edgeFadeLayer_.GetAddressOf())))
        return false;
    const float fadeWidth = std::min(22.0f, width * 0.12f);
    const float fadeStop = std::clamp(fadeWidth / width, 0.0f, 0.45f);
    if (fadeStop <= 0.0f)
        return false;
    if (!edgeFadeBrush_ || std::fabs(edgeFadeStop_ - fadeStop) > 0.002f) {
        const D2D1_GRADIENT_STOP stops[] = {
            {0.0f, D2D1::ColorF(D2D1::ColorF::White, 0.0f)},
            {fadeStop, D2D1::ColorF(D2D1::ColorF::White, 1.0f)},
            {1.0f - fadeStop, D2D1::ColorF(D2D1::ColorF::White, 1.0f)},
            {1.0f, D2D1::ColorF(D2D1::ColorF::White, 0.0f)},
        };
        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> collection;
        if (FAILED(target->CreateGradientStopCollection(
                stops, static_cast<UINT32>(std::size(stops)), collection.GetAddressOf())) ||
            !collection)
            return false;
        const auto properties = D2D1::LinearGradientBrushProperties(
            D2D1::Point2F(viewport.left, 0.0f), D2D1::Point2F(viewport.right, 0.0f));
        if (FAILED(target->CreateLinearGradientBrush(properties, collection.Get(),
                                                     edgeFadeBrush_.ReleaseAndGetAddressOf()))) {
            edgeFadeStop_ = -1.0f;
            return false;
        }
        edgeFadeStop_ = fadeStop;
    } else {
        edgeFadeBrush_->SetStartPoint(D2D1::Point2F(viewport.left, 0.0f));
        edgeFadeBrush_->SetEndPoint(D2D1::Point2F(viewport.right, 0.0f));
    }
    return edgeFadeLayer_ && edgeFadeBrush_;
}

bool LyricEasterEggs::ensureShapes(ID2D1DeviceContext* target) {
    if (cloud_ && stem_ && leaf_ && petal_ && tulip_ && sparkle_ && butterflyWing_ &&
        flagStar_ && bauhiniaPetal_ && bauhiniaVein_ && lotusPetal_ && macauBridge_)
        return true;
    Microsoft::WRL::ComPtr<ID2D1Factory> factory;
    target->GetFactory(factory.GetAddressOf());
    if (!factory)
        return false;
    auto cloud = makeShape(factory.Get(), {-1.8f, 0.55f}, {
        {{-2.55f, 0.55f}, {-2.65f, -0.40f}, {-1.85f, -0.48f}},
        {{-1.93f, -1.16f}, {-1.00f, -1.40f}, {-0.63f, -0.88f}},
        {{-0.18f, -1.90f}, {1.10f, -1.65f}, {1.27f, -0.73f}},
        {{1.95f, -0.95f}, {2.55f, -0.32f}, {2.20f, 0.22f}},
        {{2.03f, 0.62f}, {1.30f, 0.62f}, {0.74f, 0.62f}},
        {{-0.15f, 0.62f}, {-1.10f, 0.62f}, {-1.8f, 0.55f}},
    });
    auto stem = makeShape(factory.Get(), {0, 0}, {
        {{0.10f, -0.30f}, {-0.10f, -0.72f}, {0, -1}},
    }, false);
    auto leaf = makeShape(factory.Get(), {0, 0}, {
        {{0.02f, -0.17f}, {0.17f, -0.31f}, {0.31f, -0.32f}},
        {{0.33f, -0.13f}, {0.17f, -0.01f}, {0, 0}},
    });
    auto petal = makeShape(factory.Get(), {0, 0.10f}, {
        {{-0.48f, -0.05f}, {-0.66f, -0.88f}, {-0.12f, -1.22f}},
        {{0.26f, -1.48f}, {0.68f, -0.86f}, {0.44f, -0.42f}},
        {{0.33f, -0.10f}, {0.12f, 0.04f}, {0, 0.10f}},
    });
    auto tulip = makeShape(factory.Get(), {0, 0.72f}, {
        {{-0.85f, 0.50f}, {-1.02f, -0.46f}, {-0.85f, -1.08f}},
        {{-0.57f, -0.91f}, {-0.37f, -0.63f}, {-0.28f, -0.40f}},
        {{-0.15f, -0.74f}, {0.03f, -1.08f}, {0.13f, -1.24f}},
        {{0.28f, -0.98f}, {0.43f, -0.68f}, {0.43f, -0.40f}},
        {{0.56f, -0.66f}, {0.77f, -0.89f}, {0.94f, -1.00f}},
        {{1.02f, -0.10f}, {0.81f, 0.60f}, {0, 0.72f}},
    });
    auto sparkle = makeShape(factory.Get(), {0, -1}, {
        {{0.12f, -0.18f}, {0.18f, -0.12f}, {0.68f, 0}},
        {{0.18f, 0.12f}, {0.12f, 0.18f}, {0, 1}},
        {{-0.12f, 0.18f}, {-0.18f, 0.12f}, {-0.68f, 0}},
        {{-0.18f, -0.12f}, {-0.12f, -0.18f}, {0, -1}},
    });
    auto wing = makeShape(factory.Get(), {0, 0}, {
        {{0.18f, -0.72f}, {0.94f, -1.00f}, {1.13f, -0.58f}},
        {{1.32f, -0.18f}, {0.67f, 0.04f}, {0.37f, 0.08f}},
        {{0.95f, 0.13f}, {1.00f, 0.77f}, {0.49f, 0.75f}},
        {{0.13f, 0.76f}, {0.07f, 0.33f}, {0, 0}},
    });
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> flagStar;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> starSink;
    if (FAILED(factory->CreatePathGeometry(flagStar.GetAddressOf())) ||
        FAILED(flagStar->Open(starSink.GetAddressOf())))
        return false;
    starSink->BeginFigure({0.0f, -1.0f}, D2D1_FIGURE_BEGIN_FILLED);
    for (int i = 1; i < 10; ++i) {
        const float angle = -kPi * 0.5f + i * kPi / 5.0f;
        const float radius = i % 2 == 0 ? 1.0f : 0.381966f;
        starSink->AddLine({std::cos(angle) * radius, std::sin(angle) * radius});
    }
    starSink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (FAILED(starSink->Close()))
        return false;
    // 微型旗面使用五片向同一方向旋转的白色花瓣，花瓣内保留红星和花脉。
    auto bauhiniaPetal = makeShape(factory.Get(), {0.0f, 0.0f}, {
        {{-0.20f, -0.10f}, {-0.58f, -0.33f}, {-0.48f, -0.70f}},
        {{-0.42f, -0.94f}, {-0.12f, -1.02f}, {0.10f, -0.98f}},
        {{-0.04f, -0.85f}, {0.18f, -0.74f}, {0.20f, -0.57f}},
        {{0.23f, -0.31f}, {0.08f, -0.10f}, {0.0f, 0.0f}},
    });
    auto bauhiniaVein = makeShape(factory.Get(), {0.0f, 0.0f}, {
        {{-0.13f, -0.19f}, {-0.22f, -0.34f}, {-0.18f, -0.49f}},
    }, false);
    auto lotusPetal = makeShape(factory.Get(), {0.0f, 0.0f}, {
        {{-0.15f, -0.02f}, {-0.17f, -0.17f}, {0.0f, -0.31f}},
        {{0.17f, -0.17f}, {0.15f, -0.02f}, {0.0f, 0.0f}},
    });
    auto macauBridge = makeShape(factory.Get(), {0.43f, 0.72f}, {
        {{0.54f, 0.72f}, {0.57f, 0.68f}, {0.61f, 0.68f}},
        {{0.68f, 0.68f}, {0.70f, 0.73f}, {0.75f, 0.73f}},
        {{0.80f, 0.73f}, {0.82f, 0.68f}, {0.89f, 0.68f}},
        {{0.93f, 0.68f}, {0.96f, 0.72f}, {1.07f, 0.72f}},
    }, false);
    if (!cloud || !stem || !leaf || !petal || !tulip || !sparkle || !wing ||
        !bauhiniaPetal || !bauhiniaVein || !lotusPetal || !macauBridge)
        return false;
    cloud_ = std::move(cloud);
    stem_ = std::move(stem);
    leaf_ = std::move(leaf);
    petal_ = std::move(petal);
    tulip_ = std::move(tulip);
    sparkle_ = std::move(sparkle);
    butterflyWing_ = std::move(wing);
    flagStar_ = std::move(flagStar);
    bauhiniaPetal_ = std::move(bauhiniaPetal);
    bauhiniaVein_ = std::move(bauhiniaVein);
    lotusPetal_ = std::move(lotusPetal);
    macauBridge_ = std::move(macauBridge);
    return true;
}

void LyricEasterEggs::resetPlayback(int64_t positionMs) {
    animations_ = {};
    cityAnimations_ = {};
    cues_.clear();
    resetTriggerPosition(positionMs);
}

void LyricEasterEggs::resetTriggerPosition(int64_t positionMs) {
    emittedThroughMs_.fill(positionMs - 1);
    cityEmittedThroughMs_.fill(positionMs - 1);
}

bool LyricEasterEggs::active() const {
    const auto now = taskbar_detail::monotonicNowMs();
    const auto running = [&](const auto& animation) {
        return animation && now - animation->startedMs < static_cast<uint64_t>(kDurationMs);
    };
    return std::any_of(animations_.begin(), animations_.end(), running) ||
           std::any_of(cityAnimations_.begin(), cityAnimations_.end(), running);
}

const std::vector<LyricEasterEggs::Cue>& LyricEasterEggs::cues(const LyricLine& line,
                                                           int lineIndex) {
    const auto found = cues_.find(lineIndex);
    if (found != cues_.end())
        return found->second;
    std::vector<Cue> result;
    std::wstring text;
    for (const auto& token : line.chars)
        text += token.text;
    // 片段位置基于行原文，按 offset 升序映射到逐字单元；逐字文本与原文不一致的片段不触发。
    size_t tokenIndex = 0;
    size_t tokenEnd = line.chars.empty() ? 0 : line.chars.front().text.size();
    for (const auto& egg : line.easterEggs) {
        const size_t offset = egg.offset;
        const size_t end = offset + egg.length;
        if (egg.length == 0 || egg.kind >= Kind::Count ||
            (egg.kind == Kind::City && egg.city >= LyricEggCity::Count) || end > text.size() ||
            end > line.text.size() || text.compare(offset, egg.length, line.text, offset,
                                                   egg.length) != 0)
            continue;
        while (tokenIndex < line.chars.size() && offset >= tokenEnd) {
            ++tokenIndex;
            if (tokenIndex < line.chars.size())
                tokenEnd += line.chars[tokenIndex].text.size();
        }
        if (tokenIndex >= line.chars.size())
            break;
        const auto& token = line.chars[tokenIndex];
        if (token.endMs > token.startMs)
            result.push_back({egg.kind, token.startMs, offset, egg.city});
    }
    return cues_.emplace(lineIndex, std::move(result)).first->second;
}

void LyricEasterEggs::draw(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                         const LyricLine& line, int lineIndex, D2D1_RECT_F viewport,
                         int64_t positionMs, int64_t emitFromMs, bool playing,
                         LyricEggFestival festival) {
    if (!target || !brush || viewport.bottom <= viewport.top)
        return;
    const auto oldColor = brush->GetColor();
    const float unit = std::min(viewport.bottom - viewport.top, 72.0f);
    if (viewport.right - viewport.left < unit * 2.0f)
        return;
    const auto now = taskbar_detail::monotonicNowMs();
    for (auto& animation : animations_)
        if (animation && now - animation->startedMs >= static_cast<uint64_t>(kDurationMs))
            animation.reset();
    for (auto& animation : cityAnimations_)
        if (animation && now - animation->startedMs >= static_cast<uint64_t>(kDurationMs))
            animation.reset();
    // 旗帜位图约 1.2 MB，仅在旗帜彩蛋播放期间保留，结束后释放，下次触发时重新生成。
    if (!animations_[static_cast<size_t>(Kind::ChinaHongKongFlags)] &&
        !animations_[static_cast<size_t>(Kind::ChinaMacauFlags)] && flagBitmaps_[0])
        flagBitmaps_ = {};
    const auto& lineCues = cues(line, lineIndex);
    if (playing) {
        for (const auto& cue : lineCues) {
            const int64_t elapsed = positionMs - cue.startMs;
            const bool city = cue.kind == Kind::City;
            const size_t index = city ? static_cast<size_t>(cue.city)
                                      : static_cast<size_t>(cue.kind);
            auto& emitted = city ? cityEmittedThroughMs_[index] : emittedThroughMs_[index];
            auto& animation = city ? cityAnimations_[index] : animations_[index];
            if (cue.startMs < emitFromMs || elapsed < 0 || elapsed >= kDurationMs ||
                cue.startMs <= emitted)
                continue;
            emitted = cue.startMs;
            if (!animation)
                animation = Animation{
                    now, static_cast<uint32_t>(cue.textOffset * 31 + lineIndex * 17)};
        }
    }
    const auto running = [&](Kind kind) { return animations_[static_cast<size_t>(kind)].has_value(); };
    const auto ageOf = [&](Kind kind) {
        return static_cast<float>(now - animations_[static_cast<size_t>(kind)]->startedMs);
    };
    const bool festiveFireworks = festival == LyricEggFestival::NewYear ||
                                  festival == LyricEggFestival::SpringFestival ||
                                  festival == LyricEggFestival::NationalDay;
    auto drawAmbientKind = [&](Kind kind) {
        const auto& animation = animations_[static_cast<size_t>(kind)];
        if (!animation || !ensureShapes(target) || !ensureNatureShapes(target))
            return;
        const float age = static_cast<float>(now - animation->startedMs);
        switch (kind) {
        case Kind::Cloud:
            drawClouds(target, brush, viewport, age, 1.0f, animation->seed);
            break;
        case Kind::Flowers:
            drawFlowers(target, brush, viewport, age, 1.0f, animation->seed);
            break;
        case Kind::Rain:
            drawRain(target, brush, viewport, age, 1.0f, animation->seed);
            break;
        case Kind::Snow:
            drawSnow(target, brush, viewport, age, 1.0f, animation->seed);
            break;
        case Kind::Wind:
            drawWind(target, brush, viewport, age, 1.0f, animation->seed);
            break;
        case Kind::Stars:
            drawStars(target, brush, viewport, age, 1.0f, animation->seed);
            break;
        case Kind::Sea:
            drawSea(target, brush, viewport, age, 1.0f, animation->seed);
            if (festival == LyricEggFestival::DragonBoat && !running(Kind::DragonBoat))
                drawDragonBoat(target, brush, viewport, age, 1.0f, animation->seed, true);
            break;
        case Kind::Butterflies:
            drawButterflies(target, brush, viewport, age, 1.0f, animation->seed);
            break;
        case Kind::Moon:
            drawMoon(target, brush, viewport, age, 1.0f, animation->seed,
                     festival == LyricEggFestival::MidAutumn);
            break;
        case Kind::Sunshine:
            drawSunshine(target, brush, viewport, age, 1.0f, animation->seed);
            break;
        case Kind::Rainbow:
            drawRainbow(target, brush, viewport, age, 1.0f, animation->seed);
            break;
        case Kind::Leaves:
            drawLeaves(target, brush, viewport, age, 1.0f, animation->seed);
            break;
        case Kind::Fireflies:
            drawFireflies(target, brush, viewport, age, 1.0f, animation->seed);
            break;
        case Kind::Meteor:
            drawMeteors(target, brush, viewport, age, 1.0f, animation->seed);
            break;
        case Kind::Birds:
            drawBirds(target, brush, viewport, age, 1.0f, animation->seed);
            break;
        case Kind::Balloons:
            drawBalloons(target, brush, viewport, age, 1.0f, animation->seed);
            break;
        case Kind::Hearts:
            drawHearts(target, brush, viewport, age, 1.0f, animation->seed);
            break;
        case Kind::Fireworks:
            drawFireworks(target, brush, viewport, age, 1.0f, animation->seed, festiveFireworks);
            break;
        case Kind::Lanterns:
            drawLanterns(target, brush, viewport, age, 1.0f, animation->seed);
            break;
        case Kind::DragonBoat:
            drawDragonBoat(target, brush, viewport, age, 1.0f, animation->seed, false);
            break;
        case Kind::ChinaHongKongFlags:
        case Kind::ChinaMacauFlags:
        case Kind::City:
        case Kind::Count:
            break;
        }
    };
    // 阳光、彩虹和月亮位于最底层，其他彩蛋叠在其上。
    for (const Kind kind : {Kind::Sunshine, Kind::Rainbow, Kind::Moon})
        drawAmbientKind(kind);
    constexpr std::array<Kind, 12> edgeFadedKinds = {
        Kind::Cloud, Kind::Rain, Kind::Snow, Kind::Wind, Kind::Sea, Kind::Butterflies,
        Kind::Leaves, Kind::Fireflies, Kind::Meteor, Kind::Birds, Kind::Balloons, Kind::DragonBoat,
    };
    const bool hasEdgeFaded =
        std::any_of(edgeFadedKinds.begin(), edgeFadedKinds.end(), [&](Kind kind) {
            return animations_[static_cast<size_t>(kind)].has_value();
        });
    if (hasEdgeFaded) {
        // 横向穿越或可能擦边的氛围彩蛋通过左右透明渐隐遮罩柔和进出歌词区，
        // 避免在裁剪边界处被硬切；贴角花朵、星星及居中前景地标留在遮罩之外。
        const bool useEdgeFade = ensureEdgeFade(target, viewport);
        if (useEdgeFade) {
            target->PushLayer(
                D2D1::LayerParameters1(viewport, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                       D2D1::Matrix3x2F::Identity(), 1.0f, edgeFadeBrush_.Get()),
                edgeFadeLayer_.Get());
        }
        for (const Kind kind : edgeFadedKinds)
            drawAmbientKind(kind);
        if (useEdgeFade)
            target->PopLayer();
    }
    drawAmbientKind(Kind::Flowers);
    drawAmbientKind(Kind::Stars);
    drawAmbientKind(Kind::Hearts);
    drawAmbientKind(Kind::Fireworks);
    drawAmbientKind(Kind::Lanterns);
    // 节日点缀跟随已触发彩蛋的时间轴，不单独触发；贴角元素留在边缘遮罩之外。
    if (festival == LyricEggFestival::Qingming && running(Kind::Rain) && ensureNatureShapes(target))
        drawWillow(target, brush, viewport, ageOf(Kind::Rain), 1.0f);
    if (festival == LyricEggFestival::SpringFestival && !running(Kind::Lanterns) &&
        ensureNatureShapes(target)) {
        const Kind host = running(Kind::Fireworks) ? Kind::Fireworks : Kind::Snow;
        if (running(host))
            drawLanterns(target, brush, viewport, ageOf(host), 1.0f,
                         animations_[static_cast<size_t>(host)]->seed);
    }
    // 为本行所有地标预留位置，后唱到的城市不会让已显示的城市左右跳动。
    // 上一行尚未结束的动画也参与排布，不相互覆盖、不强行截断。
    using City = LyricCityLandmarks::City;
    struct Foreground { Kind kind; City city; };
    std::array<Foreground, LyricCityLandmarks::kCityCount + 2> foregrounds{};
    size_t count = 0;
    const auto reserve = [&](Kind kind, City city) {
        if (kind != Kind::City && kind != Kind::ChinaHongKongFlags && kind != Kind::ChinaMacauFlags)
            return;
        for (size_t i = 0; i < count; ++i)
            if (foregrounds[i].kind == kind && foregrounds[i].city == city)
                return;
        if (count < foregrounds.size())
            foregrounds[count++] = {kind, city};
    };
    for (const auto& cue : lineCues)
        reserve(cue.kind, cue.city);
    for (const auto kind : {Kind::ChinaHongKongFlags, Kind::ChinaMacauFlags})
        if (animations_[static_cast<size_t>(kind)])
            reserve(kind, City::Count);
    for (size_t city = 0; city < cityAnimations_.size(); ++city)
        if (cityAnimations_[city])
            reserve(Kind::City, static_cast<City>(city));
    if (count != 0) {
        const float width = std::min(viewport.right - viewport.left,
                                     unit * 1.65f * static_cast<float>(count));
        const float cell = width / static_cast<float>(count);
        const float left = (viewport.left + viewport.right - width) * 0.5f;
        const float gap = std::min(5.0f, cell * 0.08f);
        for (size_t i = 0; i < count; ++i) {
            const auto item = foregrounds[i];
            const auto& animation = item.kind == Kind::City
                ? cityAnimations_[static_cast<size_t>(item.city)]
                : animations_[static_cast<size_t>(item.kind)];
            if (!animation)
                continue;
            const float age = static_cast<float>(now - animation->startedMs);
            const float slotLeft = left + cell * static_cast<float>(i);
            const auto slot = D2D1::RectF(slotLeft + gap * 0.5f, viewport.top,
                                         slotLeft + cell - gap * 0.5f, viewport.bottom);
            if (item.kind == Kind::City)
                cities_.draw(target, brush, item.city, slot, fade(age));
            else if (ensureShapes(target))
                drawChinaRegionalFlags(target, brush, slot, age, 1.0f,
                    item.kind == Kind::ChinaHongKongFlags ? Flag::HongKong : Flag::Macau);
        }
    }
    brush->SetColor(oldColor);
}

void LyricEasterEggs::drawClouds(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                               D2D1_RECT_F viewport, float age, float opacity, uint32_t seed) {
    D2D1_MATRIX_3X2_F previous;
    target->GetTransform(&previous);
    const float unit = std::min(viewport.bottom - viewport.top, 72.0f);
    const float width = viewport.right - viewport.left;
    for (int i = 0; i < 3; ++i) {
        const float elapsed = age - i * 70.0f;
        if (elapsed < 0)
            continue;
        const float t = elapsed / static_cast<float>(kDurationMs);
        const float size = unit * (0.19f + i * 0.025f);
        const float cx = viewport.left + width * (0.16f + i * 0.31f) +
                         (t - 0.5f) * std::min(width * 0.25f, unit * 1.6f);
        const float cy = viewport.top + unit * (0.35f + (i % 2) * 0.23f) +
                         std::sin(t * kPi + i) * unit * 0.04f;
        const float alpha = fade(elapsed) * opacity;
        const auto transform = D2D1::Matrix3x2F::Scale(size, size * 0.76f) *
                               D2D1::Matrix3x2F::Translation(cx, cy);
        target->SetTransform(transform * previous);
        brush->SetColor(D2D1::ColorF(0.40f, 0.55f, 0.66f, alpha * 0.70f));
        target->FillGeometry(cloud_.Get(), brush);
        target->SetTransform(transform * D2D1::Matrix3x2F::Translation(0, -1.4f) * previous);
        const float tint = static_cast<float>((seed + i) % 3) * 0.02f;
        brush->SetColor(D2D1::ColorF(0.89f + tint, 0.94f, 0.98f, alpha * 0.92f));
        target->FillGeometry(cloud_.Get(), brush);
        brush->SetColor(D2D1::ColorF(0.55f, 0.67f, 0.77f, alpha * 0.65f));
        target->DrawGeometry(cloud_.Get(), brush, 0.65f / size);
    }
    target->SetTransform(previous);
}

void LyricEasterEggs::drawFlowers(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush,
                                D2D1_RECT_F viewport, float age, float opacity, uint32_t seed) {
    D2D1_MATRIX_3X2_F previous;
    target->GetTransform(&previous);
    const float unit = std::min(viewport.bottom - viewport.top, 72.0f);
    constexpr D2D1_COLOR_F palette[] = {
        {0.72f, 0.35f, 0.43f, 1}, {0.91f, 0.84f, 0.67f, 1},
        {0.61f, 0.48f, 0.64f, 1}, {0.85f, 0.60f, 0.51f, 1},
    };
    constexpr float angles[] = {24.0f, 47.0f, 67.0f};
    constexpr float lengths[] = {0.82f, 0.98f, 0.76f};
    for (int side = 0; side < 2; ++side) {
        const float direction = side == 0 ? 1.0f : -1.0f;
        const float baseX = side == 0 ? viewport.left + 2.0f : viewport.right - 2.0f;
        const float baseY = viewport.bottom + unit * 0.12f;
        for (int i = 0; i < 3; ++i) {
            const float elapsed = age - i * 60.0f - side * 35.0f;
            if (elapsed <= 0)
                continue;
            // mass=1、stiffness=100、damping=10；角度展开，花头保持完整尺寸。
            constexpr float frequency = 8.660254f;
            const float seconds = elapsed / 1000.0f;
            const float opening = 1.0f - std::exp(-5.0f * seconds) *
                (std::cos(frequency * seconds) + 5.0f / frequency * std::sin(frequency * seconds));
            const float sway = std::sin(age / 900.0f + i + side) * 1.5f;
            const float angle = direction * (88.0f + (angles[i] - 88.0f) * opening + sway);
            const float length = unit * lengths[i] * (side == 0 ? 1.0f : 0.92f);
            const float alpha = fade(elapsed) * opacity;
            const auto branch = D2D1::Matrix3x2F::Rotation(angle) *
                                D2D1::Matrix3x2F::Translation(baseX, baseY);
            target->SetTransform(D2D1::Matrix3x2F::Scale(length, length) * branch * previous);
            brush->SetColor(D2D1::ColorF(0.27f, 0.40f, 0.29f, alpha * 0.95f));
            target->DrawGeometry(stem_.Get(), brush, 1.25f / length);
            for (int j = 0; j < 2; ++j) {
                const auto leafTransform = D2D1::Matrix3x2F::Scale(
                    length * (j == 0 ? 0.65f : -0.55f), length * 0.65f) *
                    D2D1::Matrix3x2F::Translation(0, -length * (0.32f + j * 0.22f));
                target->SetTransform(leafTransform * branch * previous);
                brush->SetColor(D2D1::ColorF(0.39f, 0.51f, 0.37f, alpha * 0.92f));
                target->FillGeometry(leaf_.Get(), brush);
                brush->SetColor(D2D1::ColorF(0.24f, 0.36f, 0.26f, alpha * 0.65f));
                target->DrawGeometry(leaf_.Get(), brush, 0.7f / length);
            }
            const auto head = D2D1::Matrix3x2F::Translation(0, -length) * branch;
            const float radius = unit * (i == 1 ? 0.17f : 0.145f);
            const int style = static_cast<int>((seed + i + side) % 3);
            auto color = palette[(seed + i + side * 2) % 4];
            color.a = alpha * 0.97f;
            if (style == 1) {
                target->SetTransform(D2D1::Matrix3x2F::Scale(radius, radius) * head * previous);
                brush->SetColor(color);
                target->FillGeometry(tulip_.Get(), brush);
                brush->SetColor(D2D1::ColorF(color.r * 0.67f, color.g * 0.67f,
                                            color.b * 0.67f, alpha * 0.85f));
                target->DrawGeometry(tulip_.Get(), brush, 0.7f / radius);
                target->DrawLine({-0.28f, -0.40f}, {0, 0.55f}, brush, 0.65f / radius);
                target->DrawLine({0.43f, -0.40f}, {0, 0.55f}, brush, 0.65f / radius);
            } else {
                const int petals = style == 0 ? 7 : 9;
                for (int layer = 0; layer < 2; ++layer) {
                    const float scale = radius * (layer == 0 ? 1.0f : 0.64f);
                    for (int p = 0; p < petals; ++p) {
                        target->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale) *
                            D2D1::Matrix3x2F::Rotation(p * 360.0f / petals + layer * 23.0f + i * 11) *
                            head * previous);
                        auto petalColor = color;
                        const float light = layer == 0 ? 0.0f : 0.16f;
                        petalColor.r += (1 - petalColor.r) * light;
                        petalColor.g += (1 - petalColor.g) * light;
                        petalColor.b += (1 - petalColor.b) * light;
                        brush->SetColor(petalColor);
                        target->FillGeometry(petal_.Get(), brush);
                        brush->SetColor(D2D1::ColorF(color.r * 0.70f, color.g * 0.70f,
                                                    color.b * 0.70f, alpha * 0.55f));
                        target->DrawGeometry(petal_.Get(), brush, 0.45f / scale);
                    }
                }
                target->SetTransform(head * previous);
                brush->SetColor(D2D1::ColorF(0.62f, 0.43f, 0.20f, alpha));
                target->FillEllipse(D2D1::Ellipse({0, 0}, radius * 0.28f, radius * 0.25f), brush);
                brush->SetColor(D2D1::ColorF(0.94f, 0.77f, 0.39f, alpha * 0.95f));
                for (int p = 0; p < 6; ++p) {
                    const float angleRad = p * kPi / 3;
                    target->FillEllipse(D2D1::Ellipse(
                        {std::cos(angleRad) * radius * 0.17f, std::sin(angleRad) * radius * 0.14f},
                        0.65f, 0.65f), brush);
                }
            }
        }
    }
    target->SetTransform(previous);
}
