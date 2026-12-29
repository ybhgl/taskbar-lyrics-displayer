#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace diagnostics {

// 最小化 ZIP 归档写入器（基于已链接的 zlib）：
// 写入到同目录临时文件，finish() 成功后原子替换目标文件；失败或未完成析构时自动删除临时文件。
class ZipWriter {
public:
    ZipWriter() = default;
    ~ZipWriter();

    ZipWriter(const ZipWriter&) = delete;
    ZipWriter& operator=(const ZipWriter&) = delete;

    bool open(const std::filesystem::path& targetPath, std::string* errorOut = nullptr);
    bool addFile(const std::string& entryName, std::string_view content,
                 std::string* errorOut = nullptr);
    bool finish(uint64_t* totalBytesOut = nullptr, std::string* errorOut = nullptr);

private:
    struct CentralEntry {
        std::string name;
        uint16_t method = 0;
        uint16_t modTime = 0;
        uint16_t modDate = 0;
        uint32_t crc32 = 0;
        uint32_t compressedSize = 0;
        uint32_t uncompressedSize = 0;
        uint32_t localHeaderOffset = 0;
    };

    bool writeAll(const void* data, size_t size, std::string* errorOut);
    void cleanupIncomplete();

    std::filesystem::path targetPath_;
    std::filesystem::path tempPath_;
    void* fileHandle_ = nullptr; // HANDLE (INVALID_HANDLE_VALUE / nullptr 表示未打开)
    uint64_t bytesWritten_ = 0;
    bool finished_ = false;
    std::vector<CentralEntry> entries_;
};

} // namespace diagnostics
