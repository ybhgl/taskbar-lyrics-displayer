#pragma once
#include "lyric/lyric_types.h"
#include <dwrite.h>
#include <cstdint>
#include <vector>

// 逐字 token 的时间段与横向位置；坐标单位由持有者决定（布局像素或按行宽归一化）。
struct KaraokeSpan {
    int64_t startMs = 0;
    int64_t endMs = 0;
    float startX = 0.0f;
    float endX = 0.0f;
    bool visible = false; // 首尾命中测试均成功且文本不全为空白
};

namespace karaoke_timeline {
// 按 token 顺序对布局命中测试，坐标为布局像素；空 token 与起点命中失败的 token 跳过。
std::vector<KaraokeSpan> buildSpans(const LyricLine& line, IDWriteTextLayout* layout);
// 第一个尚未开始的 token；它的前一个即当前 token。
std::vector<KaraokeSpan>::const_iterator upperSpan(const std::vector<KaraokeSpan>& spans,
                                                   int64_t positionMs);
// 当前 token（最近一个已开始的 token），首个 token 开始前返回 nullptr。
const KaraokeSpan* activeSpan(const std::vector<KaraokeSpan>& spans, int64_t positionMs);
// token 内按时长计算的进度，范围 [0, 1]。
float spanFraction(const KaraokeSpan& span, int64_t positionMs);
// 已唱边界：当前 token 起点按时长比例推进到终点。
float progressX(const std::vector<KaraokeSpan>& spans, int64_t positionMs);
} // namespace karaoke_timeline
