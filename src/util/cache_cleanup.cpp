#include "util/cache_cleanup.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <mutex>
#include <system_error>
#include <unordered_set>

namespace cache_cleanup {
namespace {

constexpr uint64_t kTicksPerSecond = 10000000ull;
constexpr uint64_t kUnixEpochOffsetTicks = 116444736000000000ull;

std::mutex g_observerMutex;
WriteObserver g_writeObserver;

struct MatchedFile {
    std::filesystem::path path;
    uint64_t bytes = 0;
    int64_t mtimeSeconds = 0;
};

uint64_t fileTimeToTicks(const FILETIME& ft) {
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) |
           static_cast<uint64_t>(ft.dwLowDateTime);
}

int64_t fileTimeToUnixSeconds(const FILETIME& ft) {
    const uint64_t ticks = fileTimeToTicks(ft);
    if (ticks <= kUnixEpochOffsetTicks)
        return 0;
    return static_cast<int64_t>((ticks - kUnixEpochOffsetTicks) / kTicksPerSecond);
}

int64_t currentUnixSeconds() {
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    return fileTimeToUnixSeconds(now);
}

int64_t readFileMtimeSeconds(const std::filesystem::path& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data))
        return 0;
    return fileTimeToUnixSeconds(data.ftLastWriteTime);
}

std::wstring lowerWide(std::wstring text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(::towlower(c)); });
    return text;
}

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

bool looksLikeAtomicTempName(const std::wstring& name) {
    return lowerWide(name).find(L".tmp.") != std::wstring::npos;
}

std::vector<MatchedFile> matchedFiles(const std::vector<FileRule>& rules, bool withMtime) {
    std::vector<MatchedFile> files;
    std::unordered_set<std::wstring> seenPaths;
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
            const std::wstring fileName = it->path().filename().wstring();
            if (!nameMatches(fileName, rule))
                continue;
            const std::wstring normalizedKey = lowerWide(it->path().wstring());
            if (!seenPaths.insert(normalizedKey).second)
                continue;
            const uintmax_t size = it->file_size(entryEc);
            const int64_t mtime = withMtime ? readFileMtimeSeconds(it->path()) : 0;
            files.push_back({it->path(), entryEc ? 0 : static_cast<uint64_t>(size), mtime});
        }
    }
    return files;
}

uint64_t cleanupStaleTempFiles(const std::vector<FileRule>& rules, int64_t nowSeconds,
                               int64_t staleTempSeconds, const std::atomic<bool>* stopping) {
    if (staleTempSeconds <= 0)
        return 0;
    uint64_t removed = 0;
    std::unordered_set<std::wstring> visitedDirs;
    for (const auto& rule : rules) {
        if (stopping && stopping->load())
            break;
        if (rule.directory.empty())
            continue;
        if (!visitedDirs.insert(lowerWide(rule.directory)).second)
            continue;
        std::error_code ec;
        for (std::filesystem::directory_iterator it(std::filesystem::path(rule.directory), ec),
             end;
             it != end && !ec; it.increment(ec)) {
            if (stopping && stopping->load())
                break;
            std::error_code entryEc;
            const auto status = it->symlink_status(entryEc);
            if (entryEc || !std::filesystem::is_regular_file(status))
                continue;
            if (!looksLikeAtomicTempName(it->path().filename().wstring()))
                continue;
            const int64_t mtime = readFileMtimeSeconds(it->path());
            if (mtime > 0 && nowSeconds >= mtime && nowSeconds - mtime >= staleTempSeconds) {
                if (std::filesystem::remove(it->path(), entryEc) && !entryEc)
                    ++removed;
            }
        }
    }
    return removed;
}

} // namespace

void setWriteObserver(WriteObserver observer) {
    std::lock_guard<std::mutex> lock(g_observerMutex);
    g_writeObserver = std::move(observer);
}

void notifyCacheWrite(const std::wstring& directory, uint64_t bytes) {
    if (directory.empty())
        return;
    WriteObserver observer;
    {
        std::lock_guard<std::mutex> lock(g_observerMutex);
        observer = g_writeObserver;
    }
    if (observer)
        observer(directory, bytes);
}

bool writeFileAtomic(const std::wstring& path, const void* data, size_t size) {
    if (path.empty() || (size > 0 && !data))
        return false;
    try {
        const std::filesystem::path target(path);
        const std::filesystem::path parent = target.parent_path();
        if (!parent.empty())
            std::filesystem::create_directories(parent);
        static std::atomic<uint64_t> seq{0};
        const uint64_t id = ++seq;
        const std::wstring tempPath = path + L".tmp." + std::to_wstring(GetCurrentProcessId()) +
                                      L"." + std::to_wstring(GetCurrentThreadId()) + L"." +
                                      std::to_wstring(id);
        {
            std::ofstream file(std::filesystem::path(tempPath), std::ios::binary | std::ios::trunc);
            if (!file)
                return false;
            if (size > 0)
                file.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
            file.flush();
            if (!file) {
                file.close();
                DeleteFileW(tempPath.c_str());
                return false;
            }
        }
        if (!MoveFileExW(tempPath.c_str(), path.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            DeleteFileW(tempPath.c_str());
            return false;
        }
        if (!parent.empty())
            notifyCacheWrite(parent.wstring(), static_cast<uint64_t>(size));
        return true;
    } catch (...) {
        return false;
    }
}

bool writeFileAtomic(const std::wstring& path, std::string_view data) {
    return writeFileAtomic(path, data.data(), data.size());
}

void touchFileMtimeIfStale(const std::wstring& path, int64_t minIntervalSeconds) {
    if (path.empty())
        return;
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data))
        return;
    FILETIME nowFt{};
    GetSystemTimeAsFileTime(&nowFt);
    const uint64_t nowTicks = fileTimeToTicks(nowFt);
    const uint64_t mtimeTicks = fileTimeToTicks(data.ftLastWriteTime);
    const uint64_t intervalTicks =
        minIntervalSeconds > 0 ? static_cast<uint64_t>(minIntervalSeconds) * kTicksPerSecond : 0;
    if (intervalTicks > 0 && nowTicks >= mtimeTicks && nowTicks - mtimeTicks < intervalTicks)
        return;
    HANDLE handle = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return;
    SetFileTime(handle, nullptr, nullptr, &nowFt);
    CloseHandle(handle);
}

Usage measureFiles(const std::vector<FileRule>& rules) {
    Usage usage;
    for (const auto& file : matchedFiles(rules, false)) {
        ++usage.files;
        usage.bytes += file.bytes;
    }
    return usage;
}

RemovalResult removeFiles(const std::vector<FileRule>& rules) {
    RemovalResult result;
    for (const auto& file : matchedFiles(rules, false)) {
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

EvictionResult evictLru(const std::vector<FileRule>& rules, const LruPolicy& policy,
                        const std::atomic<bool>* stopping) {
    EvictionResult result;
    const int64_t nowSeconds = currentUnixSeconds();
    result.removedTempFiles =
        cleanupStaleTempFiles(rules, nowSeconds, policy.staleTempSeconds, stopping);
    if (stopping && stopping->load())
        return result;

    auto files = matchedFiles(rules, true);
    uint64_t totalFiles = files.size();
    uint64_t totalBytes = 0;
    for (const auto& file : files)
        totalBytes += file.bytes;
    result.remainingFiles = totalFiles;
    result.remainingBytes = totalBytes;

    const bool overBytes = policy.maxBytes > 0 && totalBytes > policy.maxBytes;
    const bool overFiles = policy.maxFiles > 0 && totalFiles > policy.maxFiles;
    if (!overBytes && !overFiles)
        return result;

    const double ratio = std::clamp(policy.lowWatermark, 0.1, 1.0);
    const uint64_t targetBytes =
        policy.maxBytes > 0
            ? static_cast<uint64_t>(static_cast<double>(policy.maxBytes) * ratio)
            : std::numeric_limits<uint64_t>::max();
    const uint64_t targetFiles =
        policy.maxFiles > 0
            ? static_cast<uint64_t>(static_cast<double>(policy.maxFiles) * ratio)
            : std::numeric_limits<uint64_t>::max();

    auto isPriorityExpired = [&](const MatchedFile& file) {
        return policy.priorityExpireSeconds > 0 && file.mtimeSeconds > 0 &&
               nowSeconds >= file.mtimeSeconds &&
               nowSeconds - file.mtimeSeconds >= policy.priorityExpireSeconds;
    };

    std::vector<MatchedFile> candidates;
    candidates.reserve(files.size());
    for (auto& file : files) {
        const bool inGrace = policy.graceSeconds > 0 && file.mtimeSeconds > 0 &&
                             nowSeconds >= file.mtimeSeconds &&
                             nowSeconds - file.mtimeSeconds < policy.graceSeconds;
        if (!inGrace)
            candidates.push_back(std::move(file));
    }

    std::sort(candidates.begin(), candidates.end(),
              [&](const MatchedFile& a, const MatchedFile& b) {
                  const bool aExp = isPriorityExpired(a);
                  const bool bExp = isPriorityExpired(b);
                  if (aExp != bExp)
                      return aExp;
                  if (a.mtimeSeconds != b.mtimeSeconds)
                      return a.mtimeSeconds < b.mtimeSeconds;
                  return a.path < b.path;
              });

    for (const auto& file : candidates) {
        if (stopping && stopping->load())
            break;
        if (totalBytes <= targetBytes && totalFiles <= targetFiles)
            break;
        std::error_code ec;
        if (std::filesystem::remove(file.path, ec) && !ec) {
            ++result.removedFiles;
            result.removedBytes += file.bytes;
            totalFiles = totalFiles > 0 ? totalFiles - 1 : 0;
            totalBytes = totalBytes >= file.bytes ? totalBytes - file.bytes : 0;
        } else {
            ++result.skippedFiles;
        }
    }

    result.remainingFiles = totalFiles;
    result.remainingBytes = totalBytes;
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
