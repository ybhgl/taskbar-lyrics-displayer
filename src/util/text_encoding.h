#pragma once

#include <string>

// UTF-8 与 UTF-16 互转；输入为空或转换失败时返回空字符串，无效码元按系统默认方式替换。
namespace text_encoding {

std::string toUtf8(const std::wstring& text);
std::wstring toWide(const std::string& text);

} // namespace text_encoding
