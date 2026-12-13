#include "lyric/chinese_simplify.h"
#include "logging/runtime_logger.h"
#include "util/text_encoding.h"
#include <opencc/SimpleConverter.hpp>
#include <windows.h>
#include <algorithm>
#include <exception>
#include <memory>

namespace chinese_simplify {
namespace {

std::wstring executableDirectory() {
    std::wstring path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size())
        return {};
    path.resize(length);
    const size_t slash = path.find_last_of(L'\\');
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash);
}

std::unique_ptr<opencc::SimpleConverter> loadConverter() {
    const std::wstring directory = executableDirectory();
    if (directory.empty())
        return nullptr;
    try {
        return std::make_unique<opencc::SimpleConverter>(
            text_encoding::toUtf8(directory + L"\\opencc\\t2s.json"));
    } catch (const std::exception& error) {
        runtime_log::writef(L"[chinese] opencc t2s load failed: %s",
                            text_encoding::toWide(error.what()).c_str());
        return nullptr;
    }
}

const opencc::SimpleConverter* converter() {
    static const std::unique_ptr<opencc::SimpleConverter> instance = loadConverter();
    return instance.get();
}

bool containsHan(const std::wstring& text) {
    return std::any_of(text.begin(), text.end(), [](wchar_t ch) {
        return (ch >= 0x3400 && ch <= 0x9FFF) || (ch >= 0xF900 && ch <= 0xFAFF) ||
               (ch >= 0xD800 && ch <= 0xDBFF);
    });
}

void convertMainText(LyricLine& line) {
    std::wstring text = convert(line.text);
    if (text == line.text)
        return;
    std::wstring joined;
    for (const auto& token : line.chars)
        joined += token.text;
    if (joined == line.text) {
        // 按整行转换以保留词组语境，再按原词元长度切回逐字时间轴。
        size_t offset = 0;
        for (auto& token : line.chars) {
            const size_t length = token.text.size();
            token.text = text.substr(offset, length);
            offset += length;
        }
    } else {
        for (auto& token : line.chars)
            token.text = convert(token.text);
    }
    line.text = std::move(text);
}

} // namespace

bool containsKana(const std::wstring& text) {
    return std::any_of(text.begin(), text.end(), [](wchar_t ch) {
        return (ch >= 0x3041 && ch <= 0x3096) || (ch >= 0x30A1 && ch <= 0x30FA) ||
               (ch >= 0x31F0 && ch <= 0x31FF) || (ch >= 0xFF66 && ch <= 0xFF9D);
    });
}

std::wstring convert(const std::wstring& text) {
    if (!containsHan(text))
        return text;
    const opencc::SimpleConverter* active = converter();
    if (!active)
        return text;
    std::wstring result;
    try {
        result = text_encoding::toWide(active->Convert(text_encoding::toUtf8(text)));
    } catch (const std::exception&) {
        return text;
    }
    return result.size() == text.size() ? result : text;
}

void convertLines(std::vector<LyricLine>& lines) {
    const bool japanese = std::any_of(lines.begin(), lines.end(), [](const LyricLine& line) {
        return containsKana(line.text);
    });
    for (auto& line : lines) {
        if (!japanese)
            convertMainText(line);
        line.translation = convert(line.translation);
    }
}

} // namespace chinese_simplify
