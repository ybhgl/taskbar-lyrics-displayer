#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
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

// 双水位双维度 LRU 淘汰策略；maxBytes / maxFiles 为 0 表示对应维度不限。
struct LruPolicy {
    uint64_t maxBytes = 0;
    uint64_t maxFiles = 0;
    double lowWatermark = 0.8;
    int64_t graceSeconds = 60;
    int64_t staleTempSeconds = 3600;
    // 大于 0 时，修改时间早于 now - priorityExpireSeconds 的文件优先于常规 LRU 淘汰。
    int64_t priorityExpireSeconds = 0;
};

struct EvictionResult {
    uint64_t removedFiles = 0;
    uint64_t removedBytes = 0;
    uint64_t skippedFiles = 0;
    uint64_t removedTempFiles = 0;
    uint64_t remainingFiles = 0;
    uint64_t remainingBytes = 0;
};

using WriteObserver = std::function<void(const std::wstring& directory, uint64_t bytes)>;

// 注册全局写盘观察者，供应用层按桶节流调度后台淘汰；退出前传空函数注销。
void setWriteObserver(WriteObserver observer);
void notifyCacheWrite(const std::wstring& directory, uint64_t bytes);

// 原子写入文件并通知写盘观察者；失败时自动清理临时文件，不破坏已有目标文件。
bool writeFileAtomic(const std::wstring& path, const void* data, size_t size);
bool writeFileAtomic(const std::wstring& path, std::string_view data);

// 命中缓存时按节流间隔刷新文件修改时间（仅更新元数据，不重写内容），作为 LRU 访问时间戳。
void touchFileMtimeIfStale(const std::wstring& path, int64_t minIntervalSeconds = 6 * 3600);

Usage measureFiles(const std::vector<FileRule>& rules);
RemovalResult removeFiles(const std::vector<FileRule>& rules);
EvictionResult evictLru(const std::vector<FileRule>& rules, const LruPolicy& policy,
                        const std::atomic<bool>* stopping = nullptr);
// 1024 进制，如 "512 B"、"1.5 KB"、"5.0 MB"。
std::wstring formatBytes(uint64_t bytes);

} // namespace cache_cleanup
