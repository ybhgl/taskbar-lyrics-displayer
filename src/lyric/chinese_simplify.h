#pragma once
#include "lyric/lyric_types.h"
#include <string>
#include <vector>

// 繁体转简体显示（OpenCC t2s），只作用于展示副本；歌词缓存、AI 输入与曲目标识保持原文。
// 不使用 tw2s：其台湾写法还原会把简体「么」「抬」改为「幺」「擡」；代价是台湾写法的助词「著」保留原字。
namespace chinese_simplify {

bool containsKana(const std::wstring& text);
// 转换失败或 UTF-16 长度改变时返回原文，保证逐字时间轴、彩蛋偏移与音节估算继续对齐。
std::wstring convert(const std::wstring& text);
// 主歌词含假名时视为日文歌词，只转换翻译。
void convertLines(std::vector<LyricLine>& lines);

} // namespace chinese_simplify
