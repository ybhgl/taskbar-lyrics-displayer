#include "lyric/word_timing.h"

#include <algorithm>
#include <cwctype>

namespace lyric_timing {
namespace {

// 低于该时长的词视为缺少时间：酷狗 KRC 用 <0,0,0> 或 1~3 毫秒占位，任何来源都不会有这么短的发音。
constexpr int64_t kBrokenWordMs = 15;
// 缺少时间的词分到的最短时长；前后两个有时间的词之间空隙不足时，与后一个词平分其时长。
constexpr int64_t kMinSpreadMs = 120;
// 整行都没有可参考的词长时，行尾缺少时间的词使用的单词时长。
constexpr int64_t kDefaultWordMs = 300;
// 时间正常的词仍明显短于本行平均词长、且后面紧跟一段空闲时，延长到不超过平均词长。
constexpr int64_t kShortWordRatio = 4;

int64_t durationOf(const LyricChar& word) {
    return word.endMs - word.startMs;
}

// 纯空白（空格、制表符）的词只负责排版，不占用时间也不参与修复。
bool blankWord(const LyricChar& word) {
    return std::all_of(word.text.begin(), word.text.end(),
                       [](wchar_t ch) { return std::iswspace(ch) != 0; });
}

// 连续缺少时间的词：行中取前后有时间的词之间的空隙均分，空隙不足时与后一个词平分其时长；
// 行尾按本行平均词长向后延伸，不越过下一行开始。
void repairLine(LyricLine& line, int64_t nextLineStart) {
    auto& words = line.chars;
    const size_t count = words.size();
    // 只对非空白词做时间修复；空白词随后贴到前一个词的末尾。
    std::vector<size_t> voiced;
    voiced.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        if (!blankWord(words[i]))
            voiced.push_back(i);
    }
    const size_t voicedCount = voiced.size();
    std::vector<bool> missing(count);
    int64_t timedTotal = 0;
    int64_t timedCount = 0;
    for (size_t index : voiced) {
        missing[index] = durationOf(words[index]) < kBrokenWordMs;
        if (!missing[index]) {
            timedTotal += durationOf(words[index]);
            ++timedCount;
        }
    }
    const int64_t averageMs = timedCount > 0 ? timedTotal / timedCount : kDefaultWordMs;
    const auto wordAt = [&](size_t k) -> LyricChar& { return words[voiced[k]]; };
    const auto spreadVoiced = [&](size_t first, size_t slots, int64_t left, int64_t right) {
        right = std::max(right, left + static_cast<int64_t>(slots));
        const int64_t span = right - left;
        for (size_t k = 0; k < slots; ++k) {
            auto& word = wordAt(first + k);
            word.startMs = left + span * static_cast<int64_t>(k) / static_cast<int64_t>(slots);
            word.endMs = left + span * static_cast<int64_t>(k + 1) / static_cast<int64_t>(slots);
        }
    };
    for (size_t i = 0; i < voicedCount;) {
        if (!missing[voiced[i]]) {
            ++i;
            continue;
        }
        size_t j = i;
        while (j < voicedCount && missing[voiced[j]])
            ++j;
        const size_t run = j - i;
        const int64_t left = i > 0 ? wordAt(i - 1).endMs : line.ms;
        if (j == voicedCount) {
            int64_t right = left + averageMs * static_cast<int64_t>(run);
            if (nextLineStart > left)
                right = std::min(right, nextLineStart);
            spreadVoiced(i, run, left, right);
        } else if (wordAt(j).startMs - left >= kMinSpreadMs * static_cast<int64_t>(run)) {
            spreadVoiced(i, run, left, wordAt(j).startMs);
        } else {
            spreadVoiced(i, run + 1, left, std::max(wordAt(j).endMs, left));
        }
        i = j;
    }
    // 时间正常但远短于本行平均词长的词，若后面紧跟空闲（行尾或下一个词较晚才开始），
    // 延长到平均词长或空闲结束；后面紧接下一个词的短词保留快速唱段原样。
    for (size_t k = 0; k < voicedCount; ++k) {
        auto& word = wordAt(k);
        if (durationOf(word) * kShortWordRatio >= averageMs)
            continue;
        int64_t limit = word.startMs + averageMs;
        if (k + 1 < voicedCount)
            limit = std::min(limit, wordAt(k + 1).startMs);
        else if (nextLineStart > word.startMs)
            limit = std::min(limit, nextLineStart);
        if (limit - word.endMs >= kMinSpreadMs)
            word.endMs = limit;
    }
    // 空白词不参与高亮推进，贴到前一个词末尾，保持时间轴单调。
    for (size_t i = 0; i < count; ++i) {
        if (!blankWord(words[i]))
            continue;
        const int64_t anchor = i > 0 ? words[i - 1].endMs : line.ms;
        words[i].startMs = anchor;
        words[i].endMs = anchor + 1;
    }
}

} // namespace

void repairWordTimings(std::vector<LyricLine>& lines) {
    for (size_t i = 0; i < lines.size(); ++i) {
        if (lines[i].chars.empty())
            continue;
        const int64_t nextLineStart = i + 1 < lines.size() ? lines[i + 1].ms : -1;
        repairLine(lines[i], nextLineStart);
    }
}

} // namespace lyric_timing
