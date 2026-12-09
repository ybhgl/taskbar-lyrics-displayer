#pragma once

#include <string>

// Windows 凭据管理器中的通用凭据；blob 原样保存，调用方负责编码。
namespace credential_store {

bool read(const std::wstring& target, std::string& blob);
bool write(const std::wstring& target, const std::string& blob);
void remove(const std::wstring& target);

} // namespace credential_store
