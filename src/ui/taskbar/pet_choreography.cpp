#include "ui/taskbar/pet_choreography.h"

#include <algorithm>
#include <cstdlib>
#include <optional>
#include <utility>

namespace taskbar_detail {
namespace {

constexpr int64_t kPreludeMinMs = 6000;
constexpr int64_t kOutroMinMs = 6000;
// 有逐字时间轴时按最后一个字结束到下一行开始的空隙判断；只有空行标记时按空行到下一行开始判断。
constexpr int64_t kTimedGapMinMs = 10000;
constexpr int64_t kMarkedGapMinMs = 6000;
// 间奏姿态在空隙开始后稍等再切入、在下一句前提前收回，避免唱完最后一个字立刻换动作。
constexpr int64_t kInterludeLeadInMs = 1000;
constexpr int64_t kInterludeLeadOutMs = 500;
constexpr int64_t kInterludeMinLengthMs = 3000;
constexpr int64_t kLastLineFallbackMs = 5000;
constexpr int64_t kMomentLastBeforeEndMs = 6000;
constexpr int64_t kBowMinDurationMs = 30000;

constexpr int64_t kInstrumentalSlotMinMs = 20000;
constexpr int64_t kInstrumentalSlotJitterMs = 20000;
constexpr int64_t kInstrumentalUnknownLengthMs = 60 * 60 * 1000;
constexpr int64_t kInstrumentalAccentSpacingMs = 40000;
constexpr int64_t kInstrumentalAccentMarginMs = 8000;

uint32_t frameMsForTempo(PetSongTempo tempo) {
    switch (tempo) {
    case PetSongTempo::Slow:
        return 820;
    case PetSongTempo::Fast:
        return 380;
    case PetSongTempo::Mid:
    default:
        return 600;
    }
}

PetPoseState moodPose(PetMood mood, uint8_t energy, uint32_t frameMs) {
    PetPoseState state;
    state.frameMs = frameMs;
    switch (mood) {
    case PetMood::Tender:
        state.pose = PetPose::Dreamy;
        break;
    case PetMood::Groove:
        state.pose = PetPose::Nod;
        state.ambient = PetParticle::Note;
        break;
    case PetMood::Nostalgic:
        state.pose = PetPose::Chin;
        break;
    case PetMood::Lonely:
        state.pose = PetPose::Curl;
        state.ambient = energy >= 2 ? PetParticle::Rain : PetParticle::None;
        break;
    case PetMood::Sad:
        state.pose = PetPose::FrontSway;
        state.eyes = PetEyes::Teary;
        break;
    case PetMood::Sweet:
        state.pose = PetPose::FrontSway;
        state.eyes = PetEyes::Crescent;
        state.ambient = energy >= 2 ? PetParticle::Heart : PetParticle::None;
        break;
    case PetMood::Hopeful:
        state.pose = PetPose::FrontSway;
        state.eyes = PetEyes::Determined;
        break;
    case PetMood::Excited:
        if (energy >= 2) {
            state.pose = PetPose::Dance;
        } else {
            state.pose = PetPose::FrontSway;
            state.eyes = PetEyes::Star;
        }
        break;
    case PetMood::Anthem:
        state.pose = PetPose::HandsUp;
        break;
    case PetMood::Rock:
        state.pose = PetPose::Headbang;
        break;
    case PetMood::Playful:
        state.pose = PetPose::FrontSway;
        state.eyes = PetEyes::Cross;
        break;
    case PetMood::Neutral:
    default:
        break;
    }
    return state;
}

PetPoseState interludePose(PetSongStyle style, uint32_t frameMs) {
    PetPoseState state;
    state.frameMs = frameMs;
    switch (style) {
    case PetSongStyle::Rock:
        state.pose = PetPose::Guitar;
        break;
    case PetSongStyle::Classical:
        state.pose = PetPose::Conduct;
        break;
    case PetSongStyle::Electronic:
    case PetSongStyle::Rap:
        state.pose = PetPose::Nod;
        state.ambient = PetParticle::Note;
        break;
    default:
        state.pose = PetPose::Hum;
        state.ambient = PetParticle::Note;
        break;
    }
    return state;
}

PetPoseState loopPose(PetLoop loop, uint32_t frameMs) {
    PetPoseState state;
    state.frameMs = frameMs;
    switch (loop) {
    case PetLoop::Dreamy:
        state.pose = PetPose::Dreamy;
        break;
    case PetLoop::Nod:
        state.pose = PetPose::Nod;
        break;
    case PetLoop::Chin:
        state.pose = PetPose::Chin;
        break;
    case PetLoop::Curl:
        state.pose = PetPose::Curl;
        break;
    case PetLoop::Cheer:
        state.pose = PetPose::HandsUp;
        break;
    case PetLoop::Headbang:
        state.pose = PetPose::Headbang;
        break;
    case PetLoop::Guitar:
        state.pose = PetPose::Guitar;
        break;
    case PetLoop::Hum:
        state.pose = PetPose::Hum;
        state.ambient = PetParticle::Note;
        break;
    case PetLoop::Conduct:
        state.pose = PetPose::Conduct;
        break;
    case PetLoop::Sing:
        state.pose = PetPose::Sing;
        break;
    case PetLoop::Dance:
        state.pose = PetPose::Dance;
        break;
    case PetLoop::Sway:
    default:
        break;
    }
    return state;
}

PetCue momentCue(PetMoment moment, int64_t atMs) {
    PetCue cue;
    cue.atMs = atMs;
    switch (moment) {
    case PetMoment::Confession:
        cue.action = PetAction::Heart;
        cue.particle = PetParticle::Heart;
        break;
    case PetMoment::Shy:
        cue.action = PetAction::Shy;
        break;
    case PetMoment::Tears:
        cue.action = PetAction::WipeTear;
        break;
    case PetMoment::Sigh:
        cue.action = PetAction::Sigh;
        cue.particle = PetParticle::Steam;
        break;
    case PetMoment::Cheer:
        cue.action = PetAction::FistCheer;
        cue.particle = PetParticle::Star;
        break;
    case PetMoment::Twist:
        cue.action = PetAction::Surprised;
        cue.particle = PetParticle::Exclaim;
        break;
    case PetMoment::Climax:
        cue.action = PetAction::ChargeJump;
        break;
    case PetMoment::Joy:
        cue.action = PetAction::Spin;
        cue.particle = PetParticle::Star;
        break;
    case PetMoment::Anger:
        cue.action = PetAction::Stomp;
        cue.particle = PetParticle::Anger;
        break;
    case PetMoment::Funny:
        cue.action = PetAction::Laugh;
        cue.particle = PetParticle::Sweat;
        break;
    }
    return cue;
}

uint64_t mix(uint64_t value) {
    value += 0x9E3779B97F4A7C15ull;
    value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ull;
    value = (value ^ (value >> 27)) * 0x94D049BB133111EBull;
    return value ^ (value >> 31);
}

uint64_t slotHash(uint64_t seed, uint64_t slot, uint64_t salt) {
    return mix(seed ^ mix(slot * 4 + salt));
}

bool hasText(const LyricLine& line) {
    return std::any_of(line.text.begin(), line.text.end(),
                       [](wchar_t c) { return c != L' ' && c != L'\t' && c != L'\u3000'; });
}

// 一行唱完的时刻：有逐字时间轴取最后一个字的结束（second 为 true），否则取之后第一个空行标记。
std::optional<std::pair<int64_t, bool>> singingEnd(const std::vector<LyricLine>& lines,
                                                    size_t index, size_t nextIndex) {
    if (!lines[index].chars.empty())
        return std::make_pair(lines[index].chars.back().endMs, true);
    for (size_t k = index + 1; k < nextIndex && k < lines.size(); ++k)
        if (!hasText(lines[k]))
            return std::make_pair(lines[k].ms, false);
    return std::nullopt;
}

void addBow(PetTimeline& timeline, int64_t durationMs) {
    if (durationMs < kBowMinDurationMs)
        return;
    timeline.cues.push_back({durationMs - kPetBowBeforeEndMs, PetAction::Bow, PetParticle::None});
}

void addInterlude(PetTimeline& timeline, int64_t gapStart, int64_t gapEnd,
                  const PetPoseState& state) {
    const int64_t start = gapStart + kInterludeLeadInMs;
    const int64_t end = gapEnd - kInterludeLeadOutMs;
    if (end - start >= kInterludeMinLengthMs)
        timeline.segments.push_back({start, end, state});
}

void buildLyricTimeline(PetTimeline& timeline, const PetChoreography& choreography,
                        const std::vector<LyricLine>& lines, int64_t durationMs) {
    const uint32_t frameMs = frameMsForTempo(choreography.tempo);
    const PetPoseState gapState = interludePose(choreography.style, frameMs);

    std::vector<size_t> content;
    for (size_t i = 0; i < lines.size(); ++i)
        if (hasText(lines[i]))
            content.push_back(i);
    if (content.empty())
        return;

    for (const auto& gap : findPetGaps(lines, durationMs)) {
        // 前奏从播放开始就切入，不留切入延迟。
        const int64_t start =
            gap.kind == PetGapKind::Prelude ? gap.startMs - kInterludeLeadInMs : gap.startMs;
        addInterlude(timeline, start, gap.endMs, gapState);
    }

    const size_t last = content.back();
    const int64_t lastLineEnd = [&] {
        const auto end = singingEnd(lines, last, lines.size());
        if (end)
            return end->first;
        return lines[last].ms + kLastLineFallbackMs;
    }();
    for (const auto& section : choreography.sections) {
        if (section.fromLine >= lines.size() || section.toLine >= lines.size())
            continue;
        const PetPoseState state = moodPose(section.mood, section.energy, frameMs);
        if (state.pose == PetPose::Default)
            continue;
        const int64_t start = lines[section.fromLine].ms;
        int64_t end = section.toLine + 1 < lines.size() ? lines[section.toLine + 1].ms
                      : durationMs > 0                  ? durationMs
                                                        : lastLineEnd;
        if (end > start)
            timeline.segments.push_back({start, end, state});
    }

    // 表现力高的关键行优先入选，再按时间间隔与数量上限筛掉过密的部分。
    std::vector<PetMomentCue> candidates;
    for (const auto& moment : choreography.moments) {
        if (moment.line >= lines.size())
            continue;
        const int64_t at = lines[moment.line].ms;
        if (at < kPetMomentEarliestMs)
            continue;
        if (durationMs > 0 && at > durationMs - kMomentLastBeforeEndMs)
            continue;
        candidates.push_back(moment);
    }
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const PetMomentCue& a, const PetMomentCue& b) {
                         return a.strength > b.strength;
                     });
    for (const auto& moment : candidates) {
        if (timeline.cues.size() >= kPetMaxMoments)
            break;
        const int64_t at = lines[moment.line].ms;
        const bool crowded =
            std::any_of(timeline.cues.begin(), timeline.cues.end(), [&](const PetCue& cue) {
                return std::llabs(cue.atMs - at) < kPetMomentSpacingMs;
            });
        if (!crowded)
            timeline.cues.push_back(momentCue(moment.kind, at));
    }
}

void buildInstrumentalTimeline(PetTimeline& timeline, const PetChoreography& choreography,
                               int64_t durationMs, uint64_t seed) {
    if (choreography.loops.empty())
        return;
    const uint32_t frameMs = frameMsForTempo(choreography.tempo);
    uint32_t totalWeight = 0;
    for (const auto& entry : choreography.loops)
        totalWeight += std::max<uint32_t>(1, entry.weight);

    const int64_t limit = durationMs > 0 ? durationMs : kInstrumentalUnknownLengthMs;
    size_t previous = choreography.loops.size();
    int64_t lastAccent = -kInstrumentalAccentSpacingMs;
    for (uint64_t slot = 0, start = 0; static_cast<int64_t>(start) < limit; ++slot) {
        const int64_t length = kInstrumentalSlotMinMs +
                               static_cast<int64_t>(slotHash(seed, slot, 0) %
                                                    (kInstrumentalSlotJitterMs + 1));
        uint32_t pick = static_cast<uint32_t>(slotHash(seed, slot, 1) % totalWeight);
        size_t chosen = 0;
        for (; chosen + 1 < choreography.loops.size(); ++chosen) {
            const uint32_t weight = std::max<uint32_t>(1, choreography.loops[chosen].weight);
            if (pick < weight)
                break;
            pick -= weight;
        }
        // 相邻时段不重复同一动作。
        if (chosen == previous && choreography.loops.size() > 1)
            chosen = (chosen + 1) % choreography.loops.size();
        previous = chosen;
        const int64_t begin = static_cast<int64_t>(start);
        const int64_t end = std::min(limit, begin + length);
        timeline.segments.push_back({begin, end, loopPose(choreography.loops[chosen].loop, frameMs)});

        if (slot > 0 && !choreography.accents.empty() &&
            end - begin > 2 * kInstrumentalAccentMarginMs && slotHash(seed, slot, 2) % 2 == 0) {
            const int64_t span = end - begin - 2 * kInstrumentalAccentMarginMs;
            const int64_t at = begin + kInstrumentalAccentMarginMs +
                               static_cast<int64_t>(slotHash(seed, slot, 3) %
                                                    static_cast<uint64_t>(span + 1));
            const bool beforeEnd = durationMs <= 0 || at <= durationMs - kMomentLastBeforeEndMs;
            if (at - lastAccent >= kInstrumentalAccentSpacingMs && beforeEnd) {
                const PetMoment accent = choreography.accents[slotHash(seed, slot, 4) %
                                                              choreography.accents.size()];
                timeline.cues.push_back(momentCue(accent, at));
                lastAccent = at;
            }
        }
        start = static_cast<uint64_t>(end);
    }
}

} // namespace

std::vector<PetGap> findPetGaps(const std::vector<LyricLine>& lines, int64_t durationMs) {
    std::vector<PetGap> gaps;
    std::vector<size_t> content;
    for (size_t i = 0; i < lines.size(); ++i)
        if (hasText(lines[i]))
            content.push_back(i);
    if (content.empty())
        return gaps;
    if (lines[content.front()].ms >= kPreludeMinMs)
        gaps.push_back({0, lines[content.front()].ms, PetGapKind::Prelude});
    for (size_t c = 0; c + 1 < content.size(); ++c) {
        const size_t index = content[c];
        const size_t next = content[c + 1];
        const auto end = singingEnd(lines, index, next);
        if (!end)
            continue;
        const int64_t gap = lines[next].ms - end->first;
        if (gap >= (end->second ? kTimedGapMinMs : kMarkedGapMinMs))
            gaps.push_back({end->first, lines[next].ms, PetGapKind::Interlude});
    }
    if (durationMs > 0) {
        const auto end = singingEnd(lines, content.back(), lines.size());
        if (end && durationMs - end->first >= kOutroMinMs)
            gaps.push_back({end->first, durationMs, PetGapKind::Outro});
    }
    return gaps;
}

int64_t petLineEndMs(const std::vector<LyricLine>& lines, size_t index) {
    if (index >= lines.size())
        return 0;
    size_t next = index + 1;
    while (next < lines.size() && !hasText(lines[next]))
        ++next;
    if (const auto end = singingEnd(lines, index, next))
        return end->first;
    return next < lines.size() ? lines[next].ms : lines[index].ms + kLastLineFallbackMs;
}

PetPoseState PetTimeline::poseAt(int64_t ms) const {
    for (const auto& segment : segments)
        if (ms >= segment.startMs && ms < segment.endMs)
            return segment.state;
    return {};
}

const PetCue* PetTimeline::cueBetween(int64_t fromMs, int64_t toMs) const {
    const auto it = std::upper_bound(cues.begin(), cues.end(), fromMs,
                                     [](int64_t value, const PetCue& cue) { return value < cue.atMs; });
    if (it == cues.end() || it->atMs > toMs)
        return nullptr;
    return &*it;
}

PetTimeline buildPetTimeline(const PetChoreography& choreography,
                             const std::vector<LyricLine>& lines, int64_t durationMs,
                             uint64_t seed) {
    PetTimeline timeline;
    if (!choreography.valid)
        return timeline;
    if (choreography.instrumental)
        buildInstrumentalTimeline(timeline, choreography, durationMs, seed);
    else
        buildLyricTimeline(timeline, choreography, lines, durationMs);
    addBow(timeline, durationMs);
    std::stable_sort(timeline.cues.begin(), timeline.cues.end(),
                     [](const PetCue& a, const PetCue& b) { return a.atMs < b.atMs; });
    return timeline;
}

uint64_t petTimelineSeed(const std::wstring& trackKey) {
    uint64_t hash = 14695981039346656037ull;
    for (const wchar_t c : trackKey) {
        hash ^= static_cast<uint64_t>(c);
        hash *= 1099511628211ull;
    }
    return hash;
}

} // namespace taskbar_detail
