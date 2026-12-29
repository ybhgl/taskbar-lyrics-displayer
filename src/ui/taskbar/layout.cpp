#include "ui/taskbar/layout.h"
#include <algorithm>

namespace taskbar_detail {
namespace {
struct PinnedTierSpec {
    PinnedInlineTier tier;
    float radius = 0.0f;
    float spacing = 0.0f;
    float repeatGap = 0.0f;
    float progressGap = 0.0f;
    float volumeGap = 0.0f;
    float span = 0.0f;
    float slotWidth = 0.0f;
    bool includeRepeat = false;
    bool includeProgress = false;
    bool includeVolume = false;
};

PinnedTierSpec buildPinnedTierSpec(PinnedInlineTier tier, float heightDip, bool canRepeat,
                                   float lyricFontSize, bool canSwitchSource, bool canSeek) {
    PinnedTierSpec spec{};
    spec.tier = tier;
    if (heightDip <= 0.0f || tier == PinnedInlineTier::FallbackHover)
        return spec;

    const float maxFullR = std::min(14.0f, heightDip * 0.32f);
    const float minFullR = std::min(maxFullR, std::max(7.5f, heightDip * 0.23f));
    const float targetFullR =
        lyricFontSize > 0.0f ? lyricFontSize * 0.74f : heightDip * 0.29f;
    const float fullR = std::clamp(targetFullR, minFullR, maxFullR);
    const auto finish = [canSwitchSource](PinnedTierSpec& tierSpec, float sidePadding) {
        if (canSwitchSource)
            tierSpec.span += tierSpec.spacing + tierSpec.radius * 0.14f;
        tierSpec.slotWidth = tierSpec.span + tierSpec.radius * 2.0f + sidePadding * 2.0f;
    };

    if (tier == PinnedInlineTier::Full) {
        spec.radius = fullR;
        spec.spacing = spec.radius * 2.20f;
        constexpr float sidePad = 6.0f;
        spec.includeVolume = true;
        spec.includeRepeat = canRepeat;
        spec.includeProgress = canSeek;
        spec.span = 2.0f * spec.spacing;
        if (canRepeat) {
            spec.repeatGap = spec.spacing + spec.radius * 0.12f;
            spec.span += spec.repeatGap;
        }
        if (canSeek) {
            spec.progressGap = spec.spacing + spec.radius * 0.14f;
            spec.span += spec.progressGap;
        }
        spec.volumeGap = spec.spacing + spec.radius * ((canRepeat || canSeek) ? 0.22f : 0.26f);
        spec.span += spec.volumeGap;
        finish(spec, sidePad);
        return spec;
    }

    const float compactMaxR = std::min(11.2f, maxFullR);
    const float compactMinR = std::min(compactMaxR, 6.8f);
    spec.radius = std::clamp(fullR * 0.82f, compactMinR, compactMaxR);
    constexpr float sidePad = 5.0f;
    if (tier == PinnedInlineTier::CompactFull) {
        spec.spacing = spec.radius * 2.05f;
        spec.includeVolume = true;
        spec.includeRepeat = canRepeat;
        spec.includeProgress = canSeek;
        spec.span = 2.0f * spec.spacing;
        if (canRepeat) {
            spec.repeatGap = spec.spacing + spec.radius * 0.10f;
            spec.span += spec.repeatGap;
        }
        if (canSeek) {
            spec.progressGap = spec.spacing + spec.radius * 0.12f;
            spec.span += spec.progressGap;
        }
        spec.volumeGap = spec.spacing + spec.radius * ((canRepeat || canSeek) ? 0.20f : 0.24f);
        spec.span += spec.volumeGap;
        finish(spec, sidePad);
        return spec;
    }

    spec.spacing = spec.radius * 2.15f;
    spec.span = 2.0f * spec.spacing;
    finish(spec, sidePad);
    return spec;
}
} // namespace
DynamicBackgroundRegions dynamicBackgroundRegions(
    float width, float height, IdleQuoteBackgroundScope scope,
    std::span<const D2D1_RECT_F> playback, std::span<const D2D1_RECT_F> idle) {
    DynamicBackgroundRegions result;
    if (width <= 0.0f || height <= 0.0f || scope == IdleQuoteBackgroundScope::None)
        return result;
    if (scope == IdleQuoteBackgroundScope::All) {
        result.rects[result.count++] = D2D1::RectF(0.0f, 0.0f, width, height);
        return result;
    }
    const auto selected = scope == IdleQuoteBackgroundScope::Lyrics ? playback : idle;
    for (const auto& rect : selected) {
        const auto clipped = D2D1::RectF(std::clamp(rect.left, 0.0f, width),
                                        std::clamp(rect.top, 0.0f, height),
                                        std::clamp(rect.right, 0.0f, width),
                                        std::clamp(rect.bottom, 0.0f, height));
        if (clipped.right > clipped.left && clipped.bottom > clipped.top &&
            result.count < result.rects.size())
            result.rects[result.count++] = clipped;
    }
    // 重叠的背景波浪和歌词区合并为一次绘制；竖向任务栏沿 Y 轴合并。
    for (size_t i = 0; i < result.count; ++i) {
        for (size_t j = i + 1; j < result.count;) {
            auto& a = result.rects[i];
            const auto& b = result.rects[j];
            const bool horizontal = a.top == b.top && a.bottom == b.bottom &&
                                    a.left <= b.right && b.left <= a.right;
            const bool vertical = a.left == b.left && a.right == b.right &&
                                  a.top <= b.bottom && b.top <= a.bottom;
            if (horizontal || vertical) {
                a = D2D1::RectF(std::min(a.left, b.left), std::min(a.top, b.top),
                                std::max(a.right, b.right), std::max(a.bottom, b.bottom));
                result.rects[j] = result.rects[--result.count];
                // 合并后可能再次碰到已检查的区间。
                j = i + 1;
            } else {
                ++j;
            }
        }
    }
    return result;
}

LayoutMetrics horizontalLayout(const HorizontalLayoutInput& input) {

    LayoutMetrics m;
    m.w = input.width;
    m.h = input.height;
    const bool immersiveControls = input.immersiveControls;
    m.immersiveControlsW = input.controlsWidth;
    if (input.scene == DisplayScene::Idle) {
        m.leftW = input.leadingOffset;
        m.rightW = std::max(1.0f, m.w - m.immersiveControlsW - input.spectrumWidth);
        return m;
    }
    float effW = m.w - input.spectrumWidth;
    const float immersiveStart = input.songInfoVisible ? kSongInfoLyricGap : kTextPadding;
    const float contentW =
        std::max(1.0f, effW - m.immersiveControlsW - (immersiveControls ? immersiveStart : 0.0f));
    if (input.expanded && input.songInfoVisible) {
        // 沉浸模式的宽度来自整个任务栏，歌曲信息只保留稳定的左侧栏，
        // 把主要空间留给歌词和右侧频谱，避免 1920px 任务栏出现过宽信息区。
        const float available = contentW;
        const float minimum = input.albumCoverVisible
                                  ? kCoverPadding + input.coverSize + kTextPadding + 80.0f
                                  : 140.0f;
        const float preferred = std::clamp(available * 0.24f, 180.0f, 280.0f);
        m.leftW = std::min(available, std::max(minimum, preferred));
    } else if (input.expanded) {
        // 没有歌曲信息时，只有实际显示的封面需要占用左侧安全区。
        // 这样切换封面不会改变歌词的中心锚点，也不会给控件留下无意义的空洞。
        m.leftW = input.albumCoverVisible ? input.coverSlotWidth : 0.0f;
    } else {
        // 压缩宽度下按比例分到的左侧栏可能比封面窄，至少保留封面槽，避免封面压进歌词区。
        const float settledContentW =
            input.settledWidth > 0.0f ? contentW + input.settledWidth - input.width : contentW;
        const float songInfoW = input.leadingWidth > 0.0f ? input.leadingWidth
                                                          : settledContentW * kLeftRatio;
        m.leftW = input.leadingOffset +
                  (input.songInfoVisible
                       ? std::max(std::min(contentW, songInfoW), input.coverSlotWidth)
                       : input.coverSlotWidth);
    }
    m.rightW = std::max(1.0f, m.w - m.leftW - m.immersiveControlsW);
    return m;
}

namespace {
// 竖向播放控件块的尺寸，布局与窗口长度计算共用。
struct VerticalControlsMetrics {
    float radius;
    float transportPitch;
    float volumeGap;
    float auxPitch;
    float baseHeight; // 不含进度按钮
};

VerticalControlsMetrics verticalControlsMetrics(float width, bool canSwitchSource) {
    VerticalControlsMetrics m{};
    m.radius = std::clamp(width * 0.23f, 6.0f, 9.0f);
    const float diameter = m.radius * 2.0f;
    // 与横向内嵌控件复用同一套视觉节奏：按钮中心间距约为 2.8r。
    m.transportPitch = m.radius * 2.8f;
    const float transportGap = std::max(kVerticalControlsGap, m.transportPitch - diameter);
    // 音量与进度是独立的辅助操作，与上一首/播放/下一首之间留出更明显的层级间距。
    m.volumeGap = transportGap + m.radius * 0.9f;
    m.auxPitch = diameter + transportGap;
    m.baseHeight = diameter * 4.0f + transportGap * 2.0f + m.volumeGap +
                   (canSwitchSource ? m.auxPitch : 0.0f);
    return m;
}
} // namespace

float verticalPausedLength(float width, bool albumCoverVisible, bool showControls,
                           bool canSwitchSource, float resourceHeight, bool canSeek) {
    // 布局按严格大于判断可用空间，额外留出像素取整的余量。
    constexpr float slack = 2.0f;
    if (!showControls && resourceHeight <= 0.0f)
        return albumCoverVisible ? width + 1.0f : 0.0f;
    float length = (albumCoverVisible ? width - kCoverPadding : 0.0f) + kSongInfoLyricGap +
                   kTextPadding + slack;
    if (showControls) {
        const auto controls = verticalControlsMetrics(width, canSwitchSource);
        length += controls.baseHeight + (canSeek ? controls.auxPitch : 0.0f) +
                  2.0f * kVerticalLyricGap;
    }
    if (resourceHeight > 0.0f)
        length += resourceHeight + kVerticalLyricGap;
    return length;
}

VerticalLayout verticalLayout(float width, float height, DisplayScene scene, bool albumCoverVisible,
                              bool showControls, bool canSwitchSource, float resourceHeight,
                              bool songInfoVisible, ResourcePlacement resourcePlacement,
                              bool resourceOnly, bool canSeek, float baseLength,
                              bool lyricVisible) {

    VerticalLayout layout;
    layout.w = width;
    layout.h = height;
    if (layout.w <= 0.0f || layout.h <= 0.0f)
        return layout;

    const bool playbackScene = scene != DisplayScene::Idle && scene != DisplayScene::NoPlayback;
    if (resourceOnly && (!playbackScene || !lyricVisible) && resourceHeight > 0.0f) {
        layout.lyricY = kTextPadding;
        layout.lyricBottom = layout.lyricY;
        const float contentBottom = height - kTextPadding;
        if (height >= resourceHeight + 2.0f * kTextPadding) {
            if (resourcePlacement == ResourcePlacement::Start) {
                layout.resources =
                    D2D1::RectF(0.0f, kTextPadding, layout.w, kTextPadding + resourceHeight);
            } else {
                layout.resources =
                    D2D1::RectF(0.0f, contentBottom - resourceHeight, layout.w, contentBottom);
            }
        } else {
            const float top = std::max(0.0f, (height - resourceHeight) * 0.5f);
            layout.resources =
                D2D1::RectF(0.0f, top, layout.w, std::min(height, top + resourceHeight));
        }
        return layout;
    }
    if (albumCoverVisible && playbackScene) {
        layout.coverSize = std::max(0.0f, width - 2.0f * kCoverPadding);
        layout.coverX = (layout.w - layout.coverSize) * 0.5f;
        layout.coverY = kCoverPadding;
    }

    const bool hasInfo = playbackScene && songInfoVisible;
    const float coverEnd = layout.coverY + layout.coverSize;
    // 放置器先保留原有封面和歌词长度，歌曲信息只消费实际取得的额外空间。
    float leadingEnd = coverEnd;
    if (hasInfo) {
        const float extra = std::clamp(height - baseLength, 0.0f,
                                       kVerticalSongInfoLengthDip);
        const float start = songInfoStart(layout.coverSize > 0.0f, layout.coverSize);
        const float end = coverEnd + extra - kTextPadding;
        if (end > start) {
            layout.songInfo = D2D1::RectF(0.0f, start, width, end);
            leadingEnd += extra;
        }
    }
    layout.lyricY = leadingEnd + (hasInfo ? kSongInfoLyricGap : kTextPadding);
    const float contentBottom = height - kTextPadding;
    layout.lyricBottom = contentBottom;
    const float resourceTop = contentBottom - resourceHeight;
    const float resourceContentBottom = resourceTop - kVerticalLyricGap;
    const auto reserveResourceArea = [&] {
        if (resourcePlacement == ResourcePlacement::Start) {
            const float topInset = layout.coverSize > 0.0f ? kCoverPadding : kTextPadding;
            const float shift = resourceHeight + kVerticalLyricGap;
            layout.resources = D2D1::RectF(0.0f, topInset, layout.w, topInset + resourceHeight);
            if (layout.coverSize > 0.0f)
                layout.coverY += shift;
            if (layout.songInfo.bottom > layout.songInfo.top) {
                layout.songInfo.top += shift;
                layout.songInfo.bottom += shift;
            }
            layout.lyricY += shift;
        } else {
            layout.resources = D2D1::RectF(0.0f, resourceTop, layout.w, contentBottom);
            layout.lyricBottom = resourceContentBottom;
        }
    };
    layout.showControls = showControls && playbackScene;
    if (layout.showControls) {
        const auto controls = verticalControlsMetrics(layout.w, canSwitchSource);
        layout.controlRadius = controls.radius;
        const float diameter = controls.radius * 2.0f;
        const float transportPitch = controls.transportPitch;
        const float volumeGap = controls.volumeGap;
        const float auxPitch = controls.auxPitch;
        const float baseBlockH = controls.baseHeight;
        bool includeProgress = canSeek;
        float blockH = baseBlockH + (includeProgress ? auxPitch : 0.0f);
        if (resourceHeight > 0.0f &&
            resourceContentBottom - layout.lyricY > blockH + 2.0f * kVerticalLyricGap)
            reserveResourceArea();
        else if (includeProgress && resourceHeight > 0.0f &&
                 resourceContentBottom - layout.lyricY > baseBlockH + 2.0f * kVerticalLyricGap) {
            includeProgress = false;
            blockH = baseBlockH;
            reserveResourceArea();
        }
        const float controlsTop = layout.lyricY;
        const float controlsBottom = layout.lyricBottom;
        float freeSpace = controlsBottom - controlsTop - blockH;
        if (includeProgress &&
            (freeSpace < 0.0f || controlsTop + std::max(0.0f, freeSpace) * 0.5f - kVerticalLyricGap <= layout.lyricY)) {
            includeProgress = false;
            blockH = baseBlockH;
            freeSpace = controlsBottom - controlsTop - blockH;
        }
        const float groupTop = controlsTop + std::max(0.0f, freeSpace) * 0.5f;
        const float firstY = groupTop + layout.controlRadius;
        if (freeSpace >= 0.0f && groupTop - kVerticalLyricGap > layout.lyricY) {
            for (int i = 0; i < 3; ++i)
                layout.controlCenters[i] =
                    D2D1::Point2F(layout.w * 0.5f, firstY + i * transportPitch);
            float auxY = firstY + transportPitch * 2.0f + diameter + volumeGap;
            if (includeProgress) {
                layout.showProgressControl = true;
                layout.controlCenters[5] = D2D1::Point2F(layout.w * 0.5f, auxY);
                auxY += auxPitch;
            }
            layout.controlCenters[3] = D2D1::Point2F(layout.w * 0.5f, auxY);
            if (canSwitchSource)
                layout.controlCenters[4] =
                    D2D1::Point2F(layout.w * 0.5f, layout.controlCenters[3].y + auxPitch);
            layout.lyricBottom = groupTop - kVerticalLyricGap;
        } else {
            layout.showControls = false;
        }
    }
    // 歌词显示时先保证歌词区长度，歌词隐藏后资源区只需放得下。
    const float minLyricLength = lyricVisible ? 48.0f : 0.0f;
    if (!layout.showControls && layout.resources.bottom <= layout.resources.top &&
        resourceHeight > 0.0f && resourceContentBottom - layout.lyricY >= minLyricLength)
        reserveResourceArea();
    return layout;
}

VerticalSongInfoColumns verticalSongInfoColumns(float width, float lyricFontSize,
                                                float lyricEffectPadding, float infoFontSize) {
    // 列内边距、列间距与翻译列一致，主歌词保持在原来的右侧位置。
    constexpr float inset = 1.0f;
    constexpr float columnGap = 3.0f;
    VerticalSongInfoColumns result;
    const float available = width - 2.0f * inset - columnGap;
    const float minimumLyric = lyricFontSize + lyricEffectPadding;
    const float minimumInfo = infoFontSize + 1.0f;
    if (lyricFontSize <= 0.0f || infoFontSize <= 0.0f ||
        available < minimumLyric + minimumInfo)
        return result;
    result.infoWidth = std::clamp(available * 0.46f, minimumInfo, available - minimumLyric);
    result.infoX = inset;
    result.lyricX = inset + result.infoWidth + columnGap;
    result.lyricWidth = available - result.infoWidth;
    return result;
}

float expandedSpectrumWidth(float hostWidth) {
    return hostWidth <= 0.0f ? 0.0f : std::clamp(hostWidth * 0.22f, 220.0f, 440.0f);
}

float expandedClockWidth(float hostWidth) {
    return hostWidth <= 0.0f ? 0.0f : std::clamp(hostWidth * 0.045f, 80.0f, 96.0f);
}

ExpandedSideLayout expandedSideLayout(float w, bool dock, float resourceWidth) {
    ExpandedSideLayout result;
    const bool dockHasResource = dock && resourceWidth > 0.0f;
    result.zoneWidth = expandedSpectrumWidth(w);
    result.resourceWidth = dockHasResource ? resourceWidth : 0.0f;
    result.resourceX = w - result.resourceWidth - (dockHasResource ? 3.0f : kTextPadding);
    result.zoneX = dockHasResource ? result.resourceX - 10.0f - result.zoneWidth
                                   : w - result.zoneWidth - kTextPadding;
    result.clockWidth = dock ? 0.0f : std::min(result.zoneWidth, expandedClockWidth(w));
    result.clockX = w - result.clockWidth - kTextPadding;
    result.spectrumRight = dockHasResource ? result.resourceX - 10.0f
                         : dock            ? w - kTextPadding
                                           : result.clockX - 10.0f;
    result.spectrumWidth = std::max(0.0f, result.spectrumRight - result.zoneX);
    return result;
}

float pinnedInlineControlsIdealWidth(float heightDip, bool canRepeat, float lyricFontSize,
                                     bool canSwitchSource, bool canSeek) {
    if (heightDip <= 0.0f)
        return 0.0f;
    return buildPinnedTierSpec(PinnedInlineTier::Full, heightDip, canRepeat, lyricFontSize,
                               canSwitchSource, canSeek)
        .slotWidth;
}

PinnedInlineControlsLayout planPinnedInlineControls(const PinnedInlineControlsInput& input) {
    PinnedInlineControlsLayout result;
    if (input.width <= 0.0f || input.height <= 0.0f || input.scene == DisplayScene::Idle ||
        input.scene == DisplayScene::NoPlayback)
        return result;

    // 尺寸动画期间按终点宽度选择控件档位，避免按钮随窗口宽度逐级变化。
    const float effW =
        (input.settledWidth > 0.0f ? input.settledWidth : input.width) - input.spectrumWidth;
    const float start = input.songInfoVisible ? kSongInfoLyricGap : kTextPadding;
    float minKeepFull = input.songInfoVisible ? 152.0f : input.coverSlotWidth + 91.2f;
    float minKeepCompactFull = input.songInfoVisible ? 136.0f : input.coverSlotWidth + 78.0f;
    float minKeepCore3 = input.songInfoVisible ? 120.0f : input.coverSlotWidth + 68.0f;
    if (!input.lyricVisible) {
        minKeepFull = input.coverSlotWidth + (input.songInfoVisible ? kMinSongInfoWidth : 0.0f);
        minKeepCompactFull = minKeepFull;
        minKeepCore3 = minKeepFull;
    }

    struct TierCandidate {
        PinnedInlineTier tier;
        float minKeep;
    };
    const TierCandidate candidates[] = {
        {PinnedInlineTier::Full, minKeepFull},
        {PinnedInlineTier::CompactFull, minKeepCompactFull},
        {PinnedInlineTier::CompactCore3, minKeepCore3},
    };

    PinnedTierSpec chosen{};
    for (const auto& candidate : candidates) {
        const PinnedTierSpec spec = buildPinnedTierSpec(
            candidate.tier, input.height, input.canRepeat, input.lyricFontSize,
            input.canSwitchSource, input.canSeek);
        // 预留 1 DIP 浮点与像素取整容差，避免最小安全宽度下误降级。
        if (effW - start - spec.slotWidth + 1.0f >= candidate.minKeep) {
            chosen = spec;
            break;
        }
    }
    if (chosen.tier == PinnedInlineTier::FallbackHover || chosen.slotWidth <= 0.0f)
        return result;

    const LayoutMetrics metrics = horizontalLayout(
        {input.width, input.height, input.scene, false, true, input.songInfoVisible,
         input.albumCoverVisible, chosen.slotWidth, input.spectrumWidth, 0.0f,
         input.coverSlotWidth, input.leadingOffset, input.leadingWidth, input.settledWidth});
    result.tier = chosen.tier;
    result.slotWidth = chosen.slotWidth;
    result.radius = chosen.radius;
    result.centerY = input.height * 0.5f;
    result.boundsLeft = metrics.leftW;
    result.boundsRight = result.boundsLeft + chosen.slotWidth;

    const float firstX = result.boundsLeft + (chosen.slotWidth - chosen.span) * 0.5f;
    for (int i = 0; i < 3; ++i) {
        result.visible[i] = true;
        result.centerX[i] = firstX + static_cast<float>(i) * chosen.spacing;
    }
    int previous = 2;
    if (chosen.includeVolume) {
        if (chosen.includeRepeat) {
            result.visible[3] = true;
            result.centerX[3] = result.centerX[previous] + chosen.repeatGap;
            previous = 3;
        }
        if (chosen.includeProgress) {
            result.visible[kInlineProgressControl] = true;
            result.centerX[kInlineProgressControl] =
                result.centerX[previous] + chosen.progressGap;
            previous = kInlineProgressControl;
        }
        result.visible[4] = true;
        result.centerX[4] = result.centerX[previous] + chosen.volumeGap;
        previous = 4;
    }
    if (input.canSwitchSource) {
        result.visible[kInlineSourceControl] = true;
        result.centerX[kInlineSourceControl] =
            result.centerX[previous] + chosen.spacing + chosen.radius * 0.14f;
    }
    return result;
}

float inlineHoverControlsIdealWidth(float height, bool canRepeat, bool canSwitchSource,
                                    bool canSeek) {
    // 探测宽度足够大时半径只受高度限制，按钮组跨度加两侧半径与边距即所需宽度。
    float centers[kInlineControlCount]{};
    float cy = 0.0f;
    float radius = 0.0f;
    constexpr float probeWidth = 1000.0f;
    layoutInlineHoverControls(0.0f, probeWidth, height, canRepeat, canSwitchSource, centers, cy,
                              radius, canSeek);
    const float last = canSwitchSource ? centers[kInlineSourceControl] : centers[4];
    return last - centers[0] + 2.0f * radius + 2.0f * kInlineHoverMargin;
}

void layoutInlineHoverControls(float left, float width, float height, bool canRepeat,
                               bool canSwitchSource, float (&centers)[kInlineControlCount],
                               float& cy, float& radius, bool canSeek) {
    constexpr float pitch = 2.8f;
    constexpr float margin = kInlineHoverMargin;
    const float repeatExtra = canRepeat ? 0.3f : 0.0f;
    const float progressExtra = canSeek ? 0.3f : 0.0f;
    const float volumeExtra = (canRepeat || canSeek) ? 0.4f : 0.9f;
    const float sourceExtra = canSwitchSource ? 0.3f : 0.0f;
    const int gaps = 3 + static_cast<int>(canRepeat) + static_cast<int>(canSeek) +
                     static_cast<int>(canSwitchSource);
    const float span = pitch * gaps + repeatExtra + progressExtra + volumeExtra + sourceExtra;
    cy = height * 0.5f;
    radius = std::min(height * 0.26f, std::max(0.0f, width - margin * 2.0f) / (span + 2.0f));

    const float start = left + (width - span * radius) * 0.5f;
    for (int i = 0; i < 3; ++i)
        centers[i] = start + i * pitch * radius;
    int previous = 2;
    if (canRepeat) {
        centers[3] = centers[previous] + (pitch + repeatExtra) * radius;
        previous = 3;
    }
    if (canSeek) {
        centers[kInlineProgressControl] = centers[previous] + (pitch + progressExtra) * radius;
        previous = kInlineProgressControl;
    }
    centers[4] = centers[previous] + (pitch + volumeExtra) * radius;
    if (canSwitchSource)
        centers[kInlineSourceControl] = centers[4] + (pitch + sourceExtra) * radius;
}
} // namespace taskbar_detail
