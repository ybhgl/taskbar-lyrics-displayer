#include "test_support.h"

#include "util/cache_cleanup.h"

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace {

std::filesystem::path makeTestDirectory(const wchar_t* name) {
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() /
        (std::wstring(L"QQMusicLyricCacheCleanupTest-") + name + L"-" +
         std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    std::filesystem::create_directories(dir);
    return dir;
}

void writeFile(const std::filesystem::path& path, size_t bytes) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << std::string(bytes, 'x');
}

void setFileAgeSeconds(const std::filesystem::path& path, int64_t ageSeconds) {
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    const uint64_t nowTicks =
        (static_cast<uint64_t>(now.dwHighDateTime) << 32) | static_cast<uint64_t>(now.dwLowDateTime);
    const uint64_t targetTicks = nowTicks - static_cast<uint64_t>(ageSeconds) * 10000000ull;
    FILETIME target{};
    target.dwLowDateTime = static_cast<DWORD>(targetTicks & 0xFFFFFFFFull);
    target.dwHighDateTime = static_cast<DWORD>(targetTicks >> 32);
    HANDLE handle = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle != INVALID_HANDLE_VALUE) {
        SetFileTime(handle, nullptr, nullptr, &target);
        CloseHandle(handle);
    }
}

void removeTestDirectory(const std::filesystem::path& dir) {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

} // namespace

TEST_CASE("cache_cleanup.measures_and_removes_only_matching_top_level_files") {
    const auto dir = makeTestDirectory(L"json");
    writeFile(dir / L"a.json", 3);
    writeFile(dir / L"B.JSON", 2);
    writeFile(dir / L"keep.txt", 7);
    std::filesystem::create_directories(dir / L"folder.json");
    std::filesystem::create_directories(dir / L"sub");
    writeFile(dir / L"sub" / L"nested.json", 5);

    const std::vector<cache_cleanup::FileRule> rules{{dir.wstring(), L"", L".json", L""}};
    const cache_cleanup::Usage usage = cache_cleanup::measureFiles(rules);
    EXPECT_EQ(usage.files, 2u);
    EXPECT_EQ(usage.bytes, 5u);

    const cache_cleanup::RemovalResult result = cache_cleanup::removeFiles(rules);
    EXPECT_EQ(result.removedFiles, 2u);
    EXPECT_EQ(result.removedBytes, 5u);
    EXPECT_EQ(result.skippedFiles, 0u);
    EXPECT_FALSE(std::filesystem::exists(dir / L"a.json"));
    EXPECT_FALSE(std::filesystem::exists(dir / L"B.JSON"));
    EXPECT_TRUE(std::filesystem::exists(dir / L"keep.txt"));
    EXPECT_TRUE(std::filesystem::is_directory(dir / L"folder.json"));
    EXPECT_TRUE(std::filesystem::exists(dir / L"sub" / L"nested.json"));
    removeTestDirectory(dir);
}

TEST_CASE("cache_cleanup.prefix_and_excluded_name_protect_other_files") {
    const auto dir = makeTestDirectory(L"logs");
    writeFile(dir / L"QQMusicLyric-20260101-000000.log", 4);
    writeFile(dir / L"QQMusicLyric-current.log", 6);
    writeFile(dir / L"other.log", 8);
    writeFile(dir / L"QQMusicLyric-notes.txt", 1);

    const std::vector<cache_cleanup::FileRule> rules{
        {dir.wstring(), L"QQMusicLyric-", L".log", L"qqmusiclyric-current.log"}};
    const cache_cleanup::Usage usage = cache_cleanup::measureFiles(rules);
    EXPECT_EQ(usage.files, 1u);
    EXPECT_EQ(usage.bytes, 4u);

    const cache_cleanup::RemovalResult result = cache_cleanup::removeFiles(rules);
    EXPECT_EQ(result.removedFiles, 1u);
    EXPECT_FALSE(std::filesystem::exists(dir / L"QQMusicLyric-20260101-000000.log"));
    EXPECT_TRUE(std::filesystem::exists(dir / L"QQMusicLyric-current.log"));
    EXPECT_TRUE(std::filesystem::exists(dir / L"other.log"));
    EXPECT_TRUE(std::filesystem::exists(dir / L"QQMusicLyric-notes.txt"));
    removeTestDirectory(dir);
}

TEST_CASE("cache_cleanup.empty_rules_and_missing_directory_do_nothing") {
    const auto dir = makeTestDirectory(L"empty");
    writeFile(dir / L"a.json", 3);

    const std::vector<cache_cleanup::FileRule> rules{
        {dir.wstring(), L"", L"", L""},
        {L"", L"", L".json", L""},
        {(dir / L"missing").wstring(), L"", L".json", L""}};
    const cache_cleanup::Usage usage = cache_cleanup::measureFiles(rules);
    EXPECT_EQ(usage.files, 0u);
    const cache_cleanup::RemovalResult result = cache_cleanup::removeFiles(rules);
    EXPECT_EQ(result.removedFiles, 0u);
    EXPECT_EQ(result.skippedFiles, 0u);
    EXPECT_TRUE(std::filesystem::exists(dir / L"a.json"));
    removeTestDirectory(dir);
}

TEST_CASE("cache_cleanup.counts_locked_files_as_skipped") {
    const auto dir = makeTestDirectory(L"locked");
    const auto lockedPath = dir / L"locked.json";
    writeFile(lockedPath, 3);
    writeFile(dir / L"free.json", 2);
    HANDLE handle = CreateFileW(lockedPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    EXPECT_TRUE(handle != INVALID_HANDLE_VALUE);

    const std::vector<cache_cleanup::FileRule> rules{{dir.wstring(), L"", L".json", L""}};
    const cache_cleanup::RemovalResult result = cache_cleanup::removeFiles(rules);
    CloseHandle(handle);
    EXPECT_EQ(result.removedFiles, 1u);
    EXPECT_EQ(result.removedBytes, 2u);
    EXPECT_EQ(result.skippedFiles, 1u);
    EXPECT_TRUE(std::filesystem::exists(lockedPath));
    removeTestDirectory(dir);
}

TEST_CASE("cache_cleanup.formats_bytes") {
    EXPECT_EQ(cache_cleanup::formatBytes(0), std::wstring(L"0 B"));
    EXPECT_EQ(cache_cleanup::formatBytes(512), std::wstring(L"512 B"));
    EXPECT_EQ(cache_cleanup::formatBytes(1536), std::wstring(L"1.5 KB"));
    EXPECT_EQ(cache_cleanup::formatBytes(5ull * 1024 * 1024), std::wstring(L"5.0 MB"));
    EXPECT_EQ(cache_cleanup::formatBytes(3ull * 1024 * 1024 * 1024), std::wstring(L"3.0 GB"));
}

TEST_CASE("cache_cleanup.evicts_oldest_files_to_low_watermark_and_respects_touch") {
    const auto dir = makeTestDirectory(L"lru");
    const auto oldest = dir / L"oldest.json";
    const auto middle = dir / L"middle.json";
    const auto newest = dir / L"newest.json";
    const auto fresh = dir / L"fresh.json";
    const auto staleTmp = dir / L"orphan.json.tmp.1.2.3";
    writeFile(oldest, 100);
    writeFile(middle, 100);
    writeFile(newest, 100);
    writeFile(fresh, 100);
    writeFile(staleTmp, 50);

    setFileAgeSeconds(oldest, 30000);
    setFileAgeSeconds(middle, 20000);
    setFileAgeSeconds(newest, 10000);
    setFileAgeSeconds(staleTmp, 7200);

    // 刷新 oldest 的访问时间，使其成为最近使用文件，转而优先淘汰 middle。
    cache_cleanup::touchFileMtimeIfStale(oldest.wstring(), 6 * 3600);

    cache_cleanup::LruPolicy policy;
    policy.maxBytes = 350;
    policy.lowWatermark = 0.6; // 目标压回 210 B，保留最近使用的 2 个文件
    policy.graceSeconds = 60;
    policy.staleTempSeconds = 3600;

    const std::vector<cache_cleanup::FileRule> rules{{dir.wstring(), L"", L".json", L""}};
    const cache_cleanup::EvictionResult res = cache_cleanup::evictLru(rules, policy);
    EXPECT_EQ(res.removedTempFiles, 1u);
    EXPECT_EQ(res.removedFiles, 2u);
    EXPECT_EQ(res.removedBytes, 200u);
    EXPECT_EQ(res.remainingFiles, 2u);
    EXPECT_EQ(res.remainingBytes, 200u);
    EXPECT_TRUE(std::filesystem::exists(oldest));
    EXPECT_TRUE(std::filesystem::exists(fresh));
    EXPECT_FALSE(std::filesystem::exists(middle));
    EXPECT_FALSE(std::filesystem::exists(newest));
    EXPECT_FALSE(std::filesystem::exists(staleTmp));
    removeTestDirectory(dir);
}

TEST_CASE("cache_cleanup.evicts_by_file_count_and_priority_expiry") {
    const auto dir = makeTestDirectory(L"count-expiry");
    const auto f1 = dir / L"a.json";
    const auto f2 = dir / L"b.json";
    const auto f3 = dir / L"c.json";
    writeFile(f1, 10);
    writeFile(f2, 10);
    writeFile(f3, 10);
    setFileAgeSeconds(f1, 2000);
    setFileAgeSeconds(f2, 5000);
    setFileAgeSeconds(f3, 1000);

    cache_cleanup::LruPolicy policy;
    policy.maxFiles = 2;
    policy.lowWatermark = 0.5; // 压回 1 个文件
    policy.graceSeconds = 0;
    policy.priorityExpireSeconds = 4000;

    const std::vector<cache_cleanup::FileRule> rules{{dir.wstring(), L"", L".json", L""}};
    const cache_cleanup::EvictionResult res = cache_cleanup::evictLru(rules, policy);
    EXPECT_EQ(res.removedFiles, 2u);
    EXPECT_EQ(res.remainingFiles, 1u);
    EXPECT_TRUE(std::filesystem::exists(f3));
    EXPECT_FALSE(std::filesystem::exists(f1));
    EXPECT_FALSE(std::filesystem::exists(f2));
    removeTestDirectory(dir);
}

TEST_CASE("cache_cleanup.atomic_write_notifies_observer") {
    const auto dir = makeTestDirectory(L"observer");
    std::wstring observedDir;
    uint64_t observedBytes = 0;
    cache_cleanup::setWriteObserver([&](const std::wstring& d, uint64_t bytes) {
        observedDir = d;
        observedBytes = bytes;
    });
    const auto path = dir / L"entry.json";
    const bool ok = cache_cleanup::writeFileAtomic(path.wstring(), std::string_view("{\"ok\":true}"));
    cache_cleanup::setWriteObserver({});
    EXPECT_TRUE(ok);
    EXPECT_EQ(observedDir, dir.wstring());
    EXPECT_EQ(observedBytes, 11u);
    removeTestDirectory(dir);
}
