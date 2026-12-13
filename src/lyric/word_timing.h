#pragma once

#include "lyric/lyric_types.h"

#include <vector>

namespace lyric_timing {

// 修复各歌词来源逐字时间轴中缺失或明显过短的词，避免该词瞬间填满。只调整这些词的时间段，
// 时间正常的词保持原样；没有逐字时间轴的行不处理。lines 需按行开始时间升序。
void repairWordTimings(std::vector<LyricLine>& lines);

} // namespace lyric_timing
