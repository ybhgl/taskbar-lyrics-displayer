#include "util/cache_cleanup.h"

#include <cstdio>
#include <cwchar>
#include <filesystem>
#include <iterator>
#include <system_error>

namespace cache_cleanup {
namespace {

struct MatchedFile {
    std::filesystem::path path;
    uint64_t bytes = 0;
};

bool nameMatches(const std::wstring& name, const FileRule& rule) {
    if (rule.extension.empty() || name.size() < rule.prefix.size() + rule.extension.size())
        return false;
    if (!rule.excludedName.empty() && _wcsicmp(name.c_str(), rule.excludedName.c_str()) == 0)
        return false;
    if (_wcsnicmp(name.c_str(), rule.prefix.c_str(), rule.prefix.size()) != 0)
        return false;
    return _wcsicmp(name.c_str() + name.size() - rule.extension.size(),
                    rule.extension.c_str()) == 0;
}

std::vector<MatchedFile> matchedFiles(const std::vector<FileRule>& rules) {
    std::vector<MatchedFile> files;
    for (const auto& rule : rules) {
        if (rule.directory.empty() || rule.extension.empty())
            continue;
        std::error_code ec;
        for (std::filesystem::directory_iterator it(std::filesystem::path(rule.directory), ec),
             end;
             it != end && !ec; it.increment(ec)) {
            std::error_code entryEc;
            const auto status = it->symlink_status(entryEc);
            if (entryEc || !std::filesystem::is_regular_file(status))
                continue;
            if (!nameMatches(it->path().filename().wstring(), rule))
                continue;
            const uintmax_t size = it->file_size(entryEc);
            files.push_back({it->path(), entryEc ? 0 : static_cast<uint64_t>(size)});
        }
    }
    return files;
}

} // namespace

Usage measureFiles(const std::vector<FileRule>& rules) {
    Usage usage;
    for (const auto& file : matchedFiles(rules)) {
        ++usage.files;
        usage.bytes += file.bytes;
    }
    return usage;
}

RemovalResult removeFiles(const std::vector<FileRule>& rules) {
    RemovalResult result;
    for (const auto& file : matchedFiles(rules)) {
        std::error_code ec;
        if (std::filesystem::remove(file.path, ec)) {
            ++result.removedFiles;
            result.removedBytes += file.bytes;
        } else if (ec) {
            ++result.skippedFiles;
        }
    }
    return result;
}

std::wstring formatBytes(uint64_t bytes) {
    if (bytes < 1024)
        return std::to_wstring(bytes) + L" B";
    static constexpr const wchar_t* kUnits[] = {L"KB", L"MB", L"GB", L"TB"};
    double value = static_cast<double>(bytes) / 1024.0;
    size_t unit = 0;
    while (value >= 1024.0 && unit + 1 < std::size(kUnits)) {
        value /= 1024.0;
        ++unit;
    }
    wchar_t buffer[32]{};
    std::swprintf(buffer, std::size(buffer), L"%.1f %ls", value, kUnits[unit]);
    return buffer;
}

} // namespace cache_cleanup
