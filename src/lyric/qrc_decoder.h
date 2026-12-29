#pragma once

#include "lyric_provider.h"

#include <filesystem>
#include <string>
#include <vector>

// 判断 QQ 音乐歌词字段是否为十六进制加密载荷（3DES 8 字节块的偶数 hex）。
bool isQqHexLyricPayload(const std::string& raw);

// 解包 QQ 音乐 QrcInfos XML 的 LyricContent 属性（兼容属性内裸双引号与裸 &，拒绝 DTD）。
std::string unwrapQrcXmlContent(std::string text);

// 解码 QQ 音乐歌词载荷：十六进制密文走 3DES + inflate + XML 解包，明文则仅在包含 XML 包装时解包。
bool decodeQqLyricPayload(const std::string& raw, std::string& out);

// 解密 QQ 音乐 lyric_download.fcg 返回的十六进制 QRC，并解析为现有逐字时间轴。
bool decodeQrcLyrics(const std::string& encryptedHex, std::vector<LyricLine>& out);

// 解密 QQ 音乐客户端本地缓存的二进制 QRC，返回 UTF-8 歌词文本（可能是 QRC 或 LRC）。
bool decodeLocalQrcText(const std::filesystem::path& path, std::string& out);

// 解析已经解包的 UTF-8 QRC 文本。
bool parseQrcLyricsText(const std::string& content, std::vector<LyricLine>& out);

