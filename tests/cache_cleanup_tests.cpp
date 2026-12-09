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
