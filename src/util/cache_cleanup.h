#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace cache_cleanup {

// 只匹配 directory 下一层的普通文件：文件名以 prefix 开头、以 extension 结尾，且不等于
// excludedName（均不区分大小写）。不进入子目录，不处理链接；extension 为空时不匹配任何文件。
struct FileRule {
    std::wstring directory;
    std::wstring prefix;
    std::wstring extension;
    std::wstring excludedName;
};

struct Usage {
    uint64_t files = 0;
    uint64_t bytes = 0;
};

struct RemovalResult {
    uint64_t removedFiles = 0;
    uint64_t removedBytes = 0;
    // 被占用或无权限而未能删除的文件数。
    uint64_t skippedFiles = 0;

    RemovalResult& operator+=(const RemovalResult& other) {
        removedFiles += other.removedFiles;
        removedBytes += other.removedBytes;
        skippedFiles += other.skippedFiles;
        return *this;
    }
};

Usage measureFiles(const std::vector<FileRule>& rules);
RemovalResult removeFiles(const std::vector<FileRule>& rules);
// 1024 进制，如 "512 B"、"1.5 KB"、"5.0 MB"。
std::wstring formatBytes(uint64_t bytes);

} // namespace cache_cleanup
