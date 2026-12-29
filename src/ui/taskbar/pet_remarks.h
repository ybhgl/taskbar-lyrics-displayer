#pragma once

#include "lyric/lyric_types.h"
#include "lyric/pet_remark_types.h"

#include <cstdint>
#include <string>
#include <vector>

namespace taskbar_detail {

struct PetRemarkCue {
    int64_t atMs = 0;
    std::wstring text; // 已替换 {n}
    PetRemarkFace face = PetRemarkFace::None;
    uint32_t durationMs = 0;
};

// 两次查询间隔超过该值视为跳转，不补说。
inline constexpr int64_t kPetRemarkMaxStepMs = 1500;

// 气泡停留时长随字数增加，5~9 秒（20 字约 6 秒，30 字约 8 秒）。
uint32_t petRemarkDurationMs(const std::wstring& text);
// 两句之间的最小间隔：少与适中 60 秒，多 40 秒。
int64_t petRemarkSpacingMs(int frequency);

// 从候选中挑出本次播放要说的话：frequency 为 0 少（1 句）、1 适中（2 句）、2 多（3~5 句），
// 实际句数还受候选数量、歌曲长度与最小间隔限制；
// playCount 为本次运行中这首歌连续播放的次数（首次为 1），2 起优先说重播评论并替换 {n}。
// 重播评论之后优先挑选结合影视作品的评论，混合语气时在此基础上先排本次未出现的语气。
// lines 使用未经模拟逐字处理的原始歌词。seed 相同则结果相同；结果按时间升序。
std::vector<PetRemarkCue> buildPetRemarkSchedule(const PetRemarks& remarks,
                                                 const std::vector<LyricLine>& lines,
                                                 int64_t durationMs, int frequency, int playCount,
                                                 uint64_t seed);

// (fromMs, toMs] 内最早的一句；没有时返回 nullptr。
const PetRemarkCue* petRemarkBetween(const std::vector<PetRemarkCue>& schedule, int64_t fromMs,
                                     int64_t toMs);

} // namespace taskbar_detail
