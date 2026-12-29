#include "ui/taskbar/pet_remarks.h"

#include "ui/taskbar/pet_choreography.h"

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <iterator>

namespace taskbar_detail {
namespace {

// 依次为少、适中、多：每首歌最多说几句、两句最小间隔、唱歌期间最多插几句。
constexpr int kMaxCount[] = {1, 2, 5};
constexpr int64_t kSpacingMs[] = {60000, 60000, 40000};
constexpr int kMaxAfterLine[] = {1, 1, 2};

constexpr int64_t kOpeningInPreludeMs = 2000;
constexpr int64_t kOpeningFallbackMs = 2500;
constexpr int64_t kGapLeadInMs = 1500;
constexpr int64_t kGapMinLengthMs = 6000;
constexpr int64_t kAfterLineDelayMs = 300;
constexpr int64_t kEarliestMs = 1000;
constexpr int64_t kLatestBeforeEndMs = 8000;
constexpr int64_t kInstrumentalEndingBeforeEndMs = 15000;
constexpr int64_t kInstrumentalMinDurationMs = 30000;

uint64_t mix(uint64_t value) {
    value += 0x9E3779B97F4A7C15ull;
    value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ull;
    value = (value ^ (value >> 27)) * 0x94D049BB133111EBull;
    return value ^ (value >> 31);
}

uint64_t hashOf(uint64_t seed, uint64_t index, uint64_t salt) {
    return mix(seed ^ mix(index * 8 + salt));
}

bool hasContent(const std::vector<LyricLine>& lines) {
    return std::any_of(lines.begin(), lines.end(), [](const LyricLine& line) {
        return std::any_of(line.text.begin(), line.text.end(),
                           [](wchar_t c) { return c != L' ' && c != L'\t' && c != L'\u3000'; });
    });
}

std::wstring fillCount(std::wstring text, int playCount) {
    const std::wstring placeholder = kPetRemarkCountPlaceholder;
    const std::wstring count = std::to_wstring(playCount);
    for (size_t at = text.find(placeholder); at != std::wstring::npos;
         at = text.find(placeholder, at + count.size()))
        text.replace(at, placeholder.size(), count);
    return text;
}

// 某条候选可以出现的时刻；没有合适位置时为空。
std::vector<int64_t> candidateTimes(const PetRemark& remark, const std::vector<LyricLine>& lines,
                                    const std::vector<PetGap>& gaps, bool lyrics,
                                    int64_t durationMs) {
    std::vector<int64_t> times;
    switch (remark.timing) {
    case PetRemarkTiming::Opening:
    case PetRemarkTiming::Replay: {
        const auto prelude = std::find_if(gaps.begin(), gaps.end(), [](const PetGap& gap) {
            return gap.kind == PetGapKind::Prelude;
        });
        times.push_back(prelude != gaps.end() ? prelude->startMs + kOpeningInPreludeMs
                                              : kOpeningFallbackMs);
        break;
    }
    case PetRemarkTiming::Interlude:
        for (const auto& gap : gaps)
            if (gap.kind == PetGapKind::Interlude && gap.endMs - gap.startMs >= kGapMinLengthMs)
                times.push_back(gap.startMs + kGapLeadInMs);
        if (!lyrics && durationMs >= kInstrumentalMinDurationMs) {
            times.push_back(durationMs * 30 / 100);
            times.push_back(durationMs * 50 / 100);
            times.push_back(durationMs * 70 / 100);
        }
        break;
    case PetRemarkTiming::Ending:
        for (const auto& gap : gaps)
            if (gap.kind == PetGapKind::Outro && gap.endMs - gap.startMs >= kGapMinLengthMs)
                times.push_back(gap.startMs + kGapLeadInMs);
        if (!lyrics && durationMs >= kInstrumentalMinDurationMs)
            times.push_back(durationMs - kInstrumentalEndingBeforeEndMs);
        break;
    case PetRemarkTiming::AfterLine:
        if (lyrics && remark.line < lines.size())
            times.push_back(petLineEndMs(lines, remark.line) + kAfterLineDelayMs);
        break;
    }
    times.erase(std::remove_if(times.begin(), times.end(),
                               [&](int64_t at) {
                                   return at < kEarliestMs ||
                                          (durationMs > 0 && at > durationMs - kLatestBeforeEndMs);
                               }),
                times.end());
    return times;
}

} // namespace

uint32_t petRemarkDurationMs(const std::wstring& text) {
    return static_cast<uint32_t>(std::clamp<size_t>(3000 + text.size() * 160, 5000, 9000));
}

int64_t petRemarkSpacingMs(int frequency) {
    return kSpacingMs[std::clamp(frequency, 0, 2)];
}

std::vector<PetRemarkCue> buildPetRemarkSchedule(const PetRemarks& remarks,
                                                 const std::vector<LyricLine>& lines,
                                                 int64_t durationMs, int frequency, int playCount,
                                                 uint64_t seed) {
    std::vector<PetRemarkCue> schedule;
    if (!remarks.valid || remarks.items.empty())
        return schedule;
    const int level = std::clamp(frequency, 0, 2);
    playCount = std::max(1, playCount);

    const bool lyrics = hasContent(lines);
    const std::vector<PetGap> gaps = lyrics ? findPetGaps(lines, durationMs) : std::vector<PetGap>{};
    const bool replay = playCount >= 2;
    const bool hasReplayRemark =
        std::any_of(remarks.items.begin(), remarks.items.end(),
                    [](const PetRemark& item) { return item.timing == PetRemarkTiming::Replay; });

    struct Candidate {
        size_t index;
        std::vector<int64_t> times; // 可选时刻，已按种子轮换起点
        uint64_t order;
    };
    std::vector<Candidate> candidates;
    for (size_t i = 0; i < remarks.items.size(); ++i) {
        const PetRemark& item = remarks.items[i];
        if (item.timing == PetRemarkTiming::Replay && !replay)
            continue;
        // 重播时开场改说重播评论，没有重播评论才说普通开场。
        if (item.timing == PetRemarkTiming::Opening && replay && hasReplayRemark)
            continue;
        std::vector<int64_t> times = candidateTimes(item, lines, gaps, lyrics, durationMs);
        if (times.empty())
            continue;
        std::rotate(times.begin(),
                    times.begin() + static_cast<std::ptrdiff_t>(hashOf(seed, i, 1) % times.size()),
                    times.end());
        // 重播评论最先，其次结合作品的评论，同一档内按种子打乱。
        const uint64_t shuffle = 1 + hashOf(seed, i, 2) % 1000000;
        const uint64_t order = item.timing == PetRemarkTiming::Replay ? 0
                               : item.aboutWork                    ? shuffle
                                                                   : 1000000 + shuffle;
        candidates.push_back({i, std::move(times), order});
    }
    std::sort(candidates.begin(), candidates.end(),
              [](const Candidate& a, const Candidate& b) { return a.order < b.order; });

    int afterLineUsed = 0;
    std::vector<bool> taken(candidates.size(), false);
    std::vector<PetRemarkTone> usedTones;
    // 混合语气时先挑本次还没出现过的语气，各语气都轮到后再允许重复；顺序随种子打乱。
    const int passes = remarks.mixed ? 2 : 1;
    for (int pass = 0; pass < passes; ++pass) {
        const bool freshToneOnly = remarks.mixed && pass == 0;
        for (size_t c = 0; c < candidates.size(); ++c) {
            if (static_cast<int>(schedule.size()) >= kMaxCount[level])
                break;
            if (taken[c])
                continue;
            const Candidate& candidate = candidates[c];
            const PetRemark& item = remarks.items[candidate.index];
            if (freshToneOnly &&
                std::find(usedTones.begin(), usedTones.end(), item.tone) != usedTones.end())
                continue;
            // 唱歌期间插话有上限，其余放在开场、间奏和结尾。
            if (item.timing == PetRemarkTiming::AfterLine && afterLineUsed >= kMaxAfterLine[level])
                continue;
            // 同一条候选有多个可选时刻时（如多段间奏），取第一个不与已选句子挤在一起的。
            const auto at =
                std::find_if(candidate.times.begin(), candidate.times.end(), [&](int64_t t) {
                    return std::none_of(schedule.begin(), schedule.end(),
                                        [&](const PetRemarkCue& cue) {
                                            return std::llabs(cue.atMs - t) < kSpacingMs[level];
                                        });
                });
            if (at == candidate.times.end())
                continue;
            PetRemarkCue cue;
            cue.atMs = *at;
            cue.text = item.timing == PetRemarkTiming::Replay ? fillCount(item.text, playCount)
                                                              : item.text;
            cue.face = item.face;
            cue.durationMs = petRemarkDurationMs(cue.text);
            schedule.push_back(std::move(cue));
            taken[c] = true;
            usedTones.push_back(item.tone);
            if (item.timing == PetRemarkTiming::AfterLine)
                ++afterLineUsed;
        }
    }
    std::sort(schedule.begin(), schedule.end(),
              [](const PetRemarkCue& a, const PetRemarkCue& b) { return a.atMs < b.atMs; });
    return schedule;
}

const PetRemarkCue* petRemarkBetween(const std::vector<PetRemarkCue>& schedule, int64_t fromMs,
                                     int64_t toMs) {
    for (const auto& cue : schedule)
        if (cue.atMs > fromMs && cue.atMs <= toMs)
            return &cue;
    return nullptr;
}

} // namespace taskbar_detail
