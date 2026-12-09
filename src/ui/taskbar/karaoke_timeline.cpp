#include "ui/taskbar/karaoke_timeline.h"
#include <algorithm>
#include <iterator>

namespace karaoke_timeline {

std::vector<KaraokeSpan> buildSpans(const LyricLine& line, IDWriteTextLayout* layout) {
    std::vector<KaraokeSpan> spans;
    if (!layout || line.chars.empty())
        return spans;
    spans.reserve(line.chars.size());
    UINT32 textOffset = 0;
    for (const LyricChar& token : line.chars) {
        const UINT32 textLength = static_cast<UINT32>(token.text.size());
        if (textLength == 0)
            continue;
        DWRITE_HIT_TEST_METRICS metrics{};
        float startX = 0.0f;
        float y = 0.0f;
        if (FAILED(layout->HitTestTextPosition(textOffset, FALSE, &startX, &y, &metrics))) {
            textOffset += textLength;
            continue;
        }
        float endX = startX;
        const bool endValid = SUCCEEDED(
            layout->HitTestTextPosition(textOffset + textLength - 1, TRUE, &endX, &y, &metrics));
        if (!endValid)
            endX = startX;
        const bool visible =
            endValid && token.text.find_first_not_of(L" \t\r\n") != std::wstring::npos;
        spans.push_back({token.startMs, token.endMs, startX, endX, visible});
        textOffset += textLength;
    }
    return spans;
}

std::vector<KaraokeSpan>::const_iterator upperSpan(const std::vector<KaraokeSpan>& spans,
                                                   int64_t positionMs) {
    return std::upper_bound(
        spans.begin(), spans.end(), positionMs,
        [](int64_t position, const KaraokeSpan& span) { return position < span.startMs; });
}

const KaraokeSpan* activeSpan(const std::vector<KaraokeSpan>& spans, int64_t positionMs) {
    const auto upper = upperSpan(spans, positionMs);
    return upper == spans.begin() ? nullptr : &*std::prev(upper);
}

float spanFraction(const KaraokeSpan& span, int64_t positionMs) {
    const int64_t duration = std::max<int64_t>(span.endMs - span.startMs, 1);
    return static_cast<float>(std::clamp(
        static_cast<double>(positionMs - span.startMs) / static_cast<double>(duration), 0.0, 1.0));
}

float progressX(const std::vector<KaraokeSpan>& spans, int64_t positionMs) {
    const KaraokeSpan* active = activeSpan(spans, positionMs);
    if (!active)
        return 0.0f;
    return active->startX + (active->endX - active->startX) * spanFraction(*active, positionMs);
}

} // namespace karaoke_timeline
