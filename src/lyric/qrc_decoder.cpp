#include "qrc_decoder.h"
#include "qrc_des.h"
#include "util/text_encoding.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <sstream>

#include <windows.h>
#include <zlib.h>

namespace {

using text_encoding::toWide;

int hexValue(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

bool hexDecode(const std::string& text, std::vector<unsigned char>& out) {
    std::string hex;
    hex.reserve(text.size());
    for (char ch : text)
        if (!std::isspace(static_cast<unsigned char>(ch))) hex.push_back(ch);
    if (hex.empty() || hex.size() % 16 != 0) {
        return false; // 3DES ECB 密文必须是 8 字节块
    }
    out.resize(hex.size() / 2);
    for (size_t i = 0; i < hex.size(); i += 2) {
        int hi = hexValue(hex[i]);
        int lo = hexValue(hex[i + 1]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        out[i / 2] = static_cast<unsigned char>((hi << 4) | lo);
    }
    return true;
}

bool tripleDesDecrypt(const std::vector<unsigned char>& encrypted,
                      std::vector<unsigned char>& decrypted) {
    return decryptQrcDes(encrypted, decrypted);
}

bool inflateQrc(const std::vector<unsigned char>& compressed, std::string& out) {
    z_stream stream{};
    int initResult = inflateInit(&stream);
    if (initResult != Z_OK) {
        return false;
    }
    stream.next_in = const_cast<Bytef*>(compressed.data());
    stream.avail_in = static_cast<uInt>(compressed.size());
    char buffer[16384];
    out.clear();
    int result = Z_OK;
    while (result == Z_OK) {
        stream.next_out = reinterpret_cast<Bytef*>(buffer);
        stream.avail_out = sizeof(buffer);
        result = inflate(&stream, Z_NO_FLUSH);
        if (result != Z_OK && result != Z_STREAM_END) {
            inflateEnd(&stream);
            return false;
        }
        out.append(buffer, sizeof(buffer) - stream.avail_out);
    }
    inflateEnd(&stream);
    return result == Z_STREAM_END && !out.empty();
}

// QQ 客户端本地 QRC 外层使用固定 8x7 掩码表，并在每个 0x8000 字节边界
// 跳过一个掩码位置；解掩码后首行通常为 [offset:0]。
std::vector<unsigned char> unmaskLocalQmc(const std::vector<unsigned char>& input) {
    constexpr unsigned char kMaskSeed[8][7] = {
        {0x4a, 0xd6, 0xca, 0x90, 0x67, 0xf7, 0x52},
        {0x5e, 0x95, 0x23, 0x9f, 0x13, 0x11, 0x7e},
        {0x47, 0x74, 0x3d, 0x90, 0xaa, 0x3f, 0x51},
        {0xc6, 0x09, 0xd5, 0x9f, 0xfa, 0x66, 0xf9},
        {0xf3, 0xd6, 0xa1, 0x90, 0xa0, 0xf7, 0xf0},
        {0x1d, 0x95, 0xde, 0x9f, 0x84, 0x11, 0xf4},
        {0x0e, 0x74, 0xbb, 0x90, 0xbc, 0x3f, 0x92},
        {0x00, 0x09, 0x5b, 0x9f, 0x62, 0x66, 0xa1},
    };

    int x = -1;
    int y = 8;
    int dx = 1;
    int64_t index = -1;
    auto nextMask = [&]() -> unsigned char {
        unsigned char mask = 0;
        if (x < 0) {
            dx = 1;
            y = (8 - y) % 8;
            mask = 0xc3;
        } else if (x > 6) {
            dx = -1;
            y = 7 - y;
            mask = 0xd8;
        } else {
            mask = kMaskSeed[y][x];
        }
        x += dx;
        return mask;
    };

    std::vector<unsigned char> output;
    output.reserve(input.size());
    for (unsigned char value : input) {
        ++index;
        unsigned char mask = nextMask();
        if (index == 0x8000 || (index > 0x8000 && (index + 1) % 0x8000 == 0)) {
            ++index;
            mask = nextMask();
        }
        output.push_back(static_cast<unsigned char>(value ^ mask));
    }
    return output;
}

void appendUtf8CodePoint(std::string& out, uint32_t cp) {
    if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
        return;
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

std::string decodeXmlEntities(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();) {
        if (text[i] != '&') {
            out.push_back(text[i++]);
            continue;
        }
        const size_t semi = text.find(';', i + 1);
        if (semi == std::string::npos || semi - i > 10) {
            out.push_back(text[i++]); // 保留裸 &
            continue;
        }
        const std::string entity = text.substr(i + 1, semi - i - 1);
        if (entity == "quot") {
            out.push_back('"');
            i = semi + 1;
        } else if (entity == "apos") {
            out.push_back('\'');
            i = semi + 1;
        } else if (entity == "lt") {
            out.push_back('<');
            i = semi + 1;
        } else if (entity == "gt") {
            out.push_back('>');
            i = semi + 1;
        } else if (entity == "amp") {
            out.push_back('&');
            i = semi + 1;
        } else if (entity.size() >= 2 && entity[0] == '#') {
            uint32_t cp = 0;
            bool ok = false;
            if (entity.size() >= 3 && (entity[1] == 'x' || entity[1] == 'X')) {
                ok = true;
                for (size_t k = 2; k < entity.size(); ++k) {
                    const int v = hexValue(entity[k]);
                    if (v < 0) {
                        ok = false;
                        break;
                    }
                    cp = (cp << 4) | static_cast<uint32_t>(v);
                }
            } else {
                ok = true;
                for (size_t k = 1; k < entity.size(); ++k) {
                    if (!std::isdigit(static_cast<unsigned char>(entity[k]))) {
                        ok = false;
                        break;
                    }
                    cp = cp * 10 + static_cast<uint32_t>(entity[k] - '0');
                }
            }
            if (ok && cp > 0 && cp <= 0x10FFFF && !(cp >= 0xD800 && cp <= 0xDFFF)) {
                appendUtf8CodePoint(out, cp);
                i = semi + 1;
            } else {
                out.push_back(text[i++]);
            }
        } else {
            out.push_back(text[i++]); // 未知实体按裸 & 保留
        }
    }
    return out;
}

bool containsAsciiCaseInsensitive(const std::string& haystack, const char* needle) {
    const size_t nlen = std::strlen(needle);
    if (nlen == 0 || haystack.size() < nlen)
        return false;
    for (size_t i = 0; i + nlen <= haystack.size(); ++i) {
        size_t j = 0;
        while (j < nlen &&
               std::tolower(static_cast<unsigned char>(haystack[i + j])) ==
                   std::tolower(static_cast<unsigned char>(needle[j]))) {
            ++j;
        }
        if (j == nlen)
            return true;
    }
    return false;
}

// 检查 quotePos 处的引号后是否紧跟标签闭合（/> 或 >）或下一个 XML 属性（Name="），
// 用来区分真正的属性结束引号与歌词正文内未转义的裸引号。
bool isAttributeTerminatorAfterQuote(const std::string& text, size_t quotePos, size_t limit) {
    size_t pos = quotePos + 1;
    while (pos < limit && std::isspace(static_cast<unsigned char>(text[pos])))
        ++pos;
    if (pos >= limit)
        return false;
    if (text[pos] == '>')
        return true;
    if (text[pos] == '/' && pos + 1 < limit && text[pos + 1] == '>')
        return true;

    // 检查是否接另一个属性名：至少 1 个空白 + 合法 XML 属性名 + 可选空白 + '=' + 可选空白 + 引号
    if (pos == quotePos + 1)
        return false;
    const unsigned char first = static_cast<unsigned char>(text[pos]);
    if (!(std::isalpha(first) || first == '_'))
        return false;
    size_t nameEnd = pos + 1;
    while (nameEnd < limit) {
        const unsigned char ch = static_cast<unsigned char>(text[nameEnd]);
        if (std::isalnum(ch) || ch == '_' || ch == '-' || ch == ':' || ch == '.')
            ++nameEnd;
        else
            break;
    }
    size_t eqPos = nameEnd;
    while (eqPos < limit && std::isspace(static_cast<unsigned char>(text[eqPos])))
        ++eqPos;
    if (eqPos >= limit || text[eqPos] != '=')
        return false;
    size_t valPos = eqPos + 1;
    while (valPos < limit && std::isspace(static_cast<unsigned char>(text[valPos])))
        ++valPos;
    return valPos < limit && (text[valPos] == '"' || text[valPos] == '\'');
}

std::string unwrapLyricContent(std::string text) {
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0)
        text.erase(0, 3);
    const size_t firstNonSpace = text.find_first_not_of(" \t\r\n");
    if (firstNonSpace == std::string::npos)
        return {};
    if (text[firstNonSpace] != '<')
        return text;
    if (containsAsciiCaseInsensitive(text, "<!doctype"))
        return {};

    // 优先在 <Lyric_1 内定位 LyricContent，找不到则兼容其他包含 LyricContent 的节点。
    size_t searchStart = text.find("<Lyric_1", firstNonSpace);
    if (searchStart == std::string::npos)
        searchStart = firstNonSpace;

    const std::string attrName = "LyricContent";
    size_t attrPos = searchStart;
    size_t valueBegin = std::string::npos;
    char quote = '\0';
    while ((attrPos = text.find(attrName, attrPos)) != std::string::npos) {
        if (attrPos > 0) {
            const unsigned char prev = static_cast<unsigned char>(text[attrPos - 1]);
            if (std::isalnum(prev) || prev == '_' || prev == '-') {
                attrPos += attrName.size();
                continue;
            }
        }
        size_t pos = attrPos + attrName.size();
        while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos])))
            ++pos;
        if (pos >= text.size() || text[pos] != '=') {
            attrPos = pos;
            continue;
        }
        ++pos;
        while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos])))
            ++pos;
        if (pos < text.size() && (text[pos] == '"' || text[pos] == '\'')) {
            quote = text[pos];
            valueBegin = pos + 1;
            break;
        }
        attrPos = pos;
    }
    if (valueBegin == std::string::npos)
        return {};

    // 限制上界到外层闭合标签前，防止跨越多个元素。
    size_t limit = text.size();
    for (const char* closing : {"</Lyric_1>", "</LyricInfo>", "</QrcInfos>"}) {
        const size_t pos = text.find(closing, valueBegin);
        if (pos != std::string::npos && pos < limit)
            limit = pos;
    }

    size_t valueEnd = std::string::npos;
    for (size_t pos = text.find(quote, valueBegin);
         pos != std::string::npos && pos < limit;
         pos = text.find(quote, pos + 1)) {
        if (isAttributeTerminatorAfterQuote(text, pos, limit)) {
            valueEnd = pos;
            break;
        }
    }
    if (valueEnd == std::string::npos)
        valueEnd = text.find(quote, valueBegin);
    if (valueEnd == std::string::npos || valueEnd > limit)
        return {};
    return decodeXmlEntities(text.substr(valueBegin, valueEnd - valueBegin));
}

bool parseNumber(const std::string& text, size_t begin, size_t end, int64_t& value) {
    if (begin >= end)
        return false;
    value = 0;
    for (size_t i = begin; i < end; ++i) {
        if (!std::isdigit(static_cast<unsigned char>(text[i])))
            return false;
        value = value * 10 + (text[i] - '0');
    }
    return true;
}

bool parseQrc(const std::string& content, std::vector<LyricLine>& out) {
    std::vector<LyricLine> lines;
    std::istringstream input(content);
    std::string raw;
    while (std::getline(input, raw)) {
        if (!raw.empty() && raw.back() == '\r') raw.pop_back();
        if (raw.empty() || raw[0] != '[')
            continue;
        size_t close = raw.find(']');
        size_t comma = raw.find(',', 1);
        if (close == std::string::npos || comma == std::string::npos || comma > close)
            continue;
        int64_t lineStart = 0;
        int64_t lineDuration = 0;
        if (!parseNumber(raw, 1, comma, lineStart) ||
            !parseNumber(raw, comma + 1, close, lineDuration))
            continue;

        std::vector<LyricChar> chars;
        std::wstring lineText;
        // pos 是当前逐字文本的起点；search 用于跳过正文里不是时间戳的半角括号。
        size_t pos = close + 1;
        size_t search = pos;
        while (search < raw.size()) {
            size_t open = raw.find('(', search);
            if (open == std::string::npos)
                break;
            size_t tokenComma = raw.find(',', open + 1);
            size_t end = raw.find(')', tokenComma == std::string::npos ? open + 1 : tokenComma + 1);
            if (tokenComma == std::string::npos || end == std::string::npos)
                break;
            int64_t start = 0;
            int64_t duration = 0;
            if (!parseNumber(raw, open + 1, tokenComma, start) ||
                !parseNumber(raw, tokenComma + 1, end, duration)) {
                search = open + 1;
                continue;
            }
            std::wstring token = toWide(raw.substr(pos, open - pos));
            if (!token.empty()) {
                lineText += token;
                chars.push_back({start, start + std::max<int64_t>(duration, 1), token});
            }
            pos = end + 1;
            search = pos;
        }
        if (chars.empty() || lineText.empty())
            continue;
        lines.push_back({lineStart, std::move(lineText), std::move(chars)});
    }
    if (lines.empty()) {
        return false;
    }
    std::stable_sort(lines.begin(), lines.end(),
                     [](const LyricLine& a, const LyricLine& b) { return a.ms < b.ms; });
    out = std::move(lines);
    return true;
}

} // namespace

bool isQqHexLyricPayload(const std::string& raw) {
    size_t hexCount = 0;
    for (char ch : raw) {
        if (std::isspace(static_cast<unsigned char>(ch)))
            continue;
        if (hexValue(ch) < 0)
            return false;
        ++hexCount;
    }
    return hexCount > 0 && hexCount % 16 == 0;
}

std::string unwrapQrcXmlContent(std::string text) {
    return unwrapLyricContent(std::move(text));
}

bool decodeQqLyricPayload(const std::string& raw, std::string& out) {
    out.clear();
    const size_t first = raw.find_first_not_of(" \t\r\n");
    if (first == std::string::npos)
        return false;
    const size_t last = raw.find_last_not_of(" \t\r\n");
    const std::string trimmed = raw.substr(first, last - first + 1);
    if (isQqHexLyricPayload(trimmed)) {
        std::vector<unsigned char> encrypted;
        std::vector<unsigned char> decrypted;
        std::string inflated;
        if (!hexDecode(trimmed, encrypted) || !tripleDesDecrypt(encrypted, decrypted) ||
            !inflateQrc(decrypted, inflated)) {
            return false;
        }
        out = unwrapLyricContent(std::move(inflated));
        return !out.empty();
    }
    out = unwrapLyricContent(trimmed);
    return !out.empty();
}

bool decodeQrcLyrics(const std::string& encryptedHex, std::vector<LyricLine>& out) {
    std::vector<unsigned char> encrypted;
    std::vector<unsigned char> decrypted;
    std::string content;
    if (!hexDecode(encryptedHex, encrypted) || !tripleDesDecrypt(encrypted, decrypted) ||
        !inflateQrc(decrypted, content)) {
        return false;
    }
    std::string unwrapped = unwrapLyricContent(std::move(content));
    return parseQrc(unwrapped, out);
}

bool decodeLocalQrcText(const std::filesystem::path& path, std::string& out) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return false;

    const std::vector<char> bytes((std::istreambuf_iterator<char>(file)),
                                  std::istreambuf_iterator<char>());
    if (bytes.empty())
        return false;
    std::vector<unsigned char> raw(bytes.begin(), bytes.end());

    const std::vector<unsigned char> unmasked = unmaskLocalQmc(raw);
    const std::string unmaskedText(unmasked.begin(), unmasked.end());
    size_t bodyOffset = 0;
    if (unmaskedText.rfind("[offset:", 0) == 0) {
        const size_t newline = unmaskedText.find('\n');
        if (newline == std::string::npos)
            return false;
        bodyOffset = newline + 1;
    }
    if (bodyOffset >= unmasked.size())
        return false;

    std::vector<unsigned char> encrypted(unmasked.begin() + bodyOffset, unmasked.end());
    std::vector<unsigned char> decrypted;
    std::string content;
    if (!decryptQrcDes(encrypted, decrypted) || !inflateQrc(decrypted, content))
        return false;

    out = unwrapLyricContent(std::move(content));
    return !out.empty();
}

bool parseQrcLyricsText(const std::string& content, std::vector<LyricLine>& out) {
    return parseQrc(content, out);
}
