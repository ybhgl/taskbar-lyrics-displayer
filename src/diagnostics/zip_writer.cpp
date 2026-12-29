#include "diagnostics/zip_writer.h"

#include <windows.h>
#include <objbase.h>
#include <zlib.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace diagnostics {
namespace {

constexpr uint16_t kZipVersion = 20;
constexpr uint16_t kZipFlagUtf8 = 0x0800;
constexpr uint16_t kZipMethodStore = 0;
constexpr uint16_t kZipMethodDeflate = 8;

void appendLe16(std::vector<uint8_t>& buf, uint16_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void appendLe32(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

void currentDosDateTime(uint16_t& dosTime, uint16_t& dosDate) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    const uint16_t year = static_cast<uint16_t>(std::clamp<int>(st.wYear - 1980, 0, 127));
    dosDate = static_cast<uint16_t>((year << 9) | (st.wMonth << 5) | st.wDay);
    dosTime = static_cast<uint16_t>((st.wHour << 11) | (st.wMinute << 5) | (st.wSecond / 2));
}

std::string formatWinError(const char* op, DWORD code) {
    return std::string(op) + " failed (error=" + std::to_string(code) + ")";
}

bool deflateRaw(std::string_view input, std::vector<uint8_t>& output) {
    if (input.empty() || input.size() > static_cast<size_t>(std::numeric_limits<uInt>::max()))
        return false;
    z_stream stream{};
    if (deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8,
                     Z_DEFAULT_STRATEGY) != Z_OK)
        return false;

    const uLong bound = deflateBound(&stream, static_cast<uLong>(input.size()));
    output.resize(bound);
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(input.data()));
    stream.avail_in = static_cast<uInt>(input.size());
    stream.next_out = output.data();
    stream.avail_out = static_cast<uInt>(std::min<uLong>(bound, std::numeric_limits<uInt>::max()));

    const int rc = deflate(&stream, Z_FINISH);
    const size_t totalOut = stream.total_out;
    deflateEnd(&stream);
    if (rc != Z_STREAM_END) {
        output.clear();
        return false;
    }
    output.resize(totalOut);
    return true;
}

std::string normalizeEntryName(const std::string& raw) {
    std::string out = raw;
    std::replace(out.begin(), out.end(), '\\', '/');
    while (!out.empty() && out.front() == '/')
        out.erase(out.begin());
    return out;
}

} // namespace

ZipWriter::~ZipWriter() {
    cleanupIncomplete();
}

void ZipWriter::cleanupIncomplete() {
    if (fileHandle_) {
        CloseHandle(static_cast<HANDLE>(fileHandle_));
        fileHandle_ = nullptr;
    }
    if (!finished_ && !tempPath_.empty()) {
        DeleteFileW(tempPath_.c_str());
        tempPath_.clear();
    }
}

bool ZipWriter::open(const std::filesystem::path& targetPath, std::string* errorOut) {
    cleanupIncomplete();
    entries_.clear();
    bytesWritten_ = 0;
    finished_ = false;
    targetPath_ = targetPath;

    if (targetPath_.empty()) {
        if (errorOut)
            *errorOut = "Empty output path";
        return false;
    }

    std::error_code ec;
    if (targetPath_.has_parent_path())
        std::filesystem::create_directories(targetPath_.parent_path(), ec);

    GUID id{};
    if (FAILED(CoCreateGuid(&id))) {
        if (errorOut)
            *errorOut = "CoCreateGuid failed";
        return false;
    }
    wchar_t guidText[40]{};
    StringFromGUID2(id, guidText, static_cast<int>(std::size(guidText)));
    tempPath_ = targetPath_;
    tempPath_ += std::wstring(L".") + guidText + L".tmp";

    HANDLE handle = CreateFileW(tempPath_.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        tempPath_.clear();
        if (errorOut)
            *errorOut = formatWinError("CreateFileW", err);
        return false;
    }
    fileHandle_ = handle;
    return true;
}

bool ZipWriter::writeAll(const void* data, size_t size, std::string* errorOut) {
    if (!fileHandle_) {
        if (errorOut)
            *errorOut = "ZipWriter is not open";
        return false;
    }
    const auto* bytes = static_cast<const uint8_t*>(data);
    size_t offset = 0;
    while (offset < size) {
        const DWORD chunk = static_cast<DWORD>(
            std::min<size_t>(size - offset, std::numeric_limits<DWORD>::max()));
        DWORD written = 0;
        if (!WriteFile(static_cast<HANDLE>(fileHandle_), bytes + offset, chunk, &written,
                       nullptr)) {
            if (errorOut)
                *errorOut = formatWinError("WriteFile", GetLastError());
            return false;
        }
        if (written == 0) {
            if (errorOut)
                *errorOut = "WriteFile wrote 0 bytes";
            return false;
        }
        offset += written;
        bytesWritten_ += written;
    }
    return true;
}

bool ZipWriter::addFile(const std::string& entryName, std::string_view content,
                        std::string* errorOut) {
    if (!fileHandle_ || finished_) {
        if (errorOut)
            *errorOut = "ZipWriter is not writable";
        return false;
    }
    const std::string name = normalizeEntryName(entryName);
    if (name.empty() || name.size() > std::numeric_limits<uint16_t>::max()) {
        if (errorOut)
            *errorOut = "Invalid ZIP entry name";
        return false;
    }
    if (content.size() > std::numeric_limits<uint32_t>::max() ||
        bytesWritten_ > std::numeric_limits<uint32_t>::max()) {
        if (errorOut)
            *errorOut = "ZIP32 size limit exceeded";
        return false;
    }

    const uint32_t crc = static_cast<uint32_t>(::crc32(
        0L, content.empty() ? Z_NULL : reinterpret_cast<const Bytef*>(content.data()),
        static_cast<uInt>(content.size())));

    std::vector<uint8_t> compressed;
    uint16_t method = kZipMethodStore;
    const void* payloadPtr = content.data();
    size_t payloadSize = content.size();
    if (!content.empty() && deflateRaw(content, compressed) && compressed.size() < content.size()) {
        method = kZipMethodDeflate;
        payloadPtr = compressed.data();
        payloadSize = compressed.size();
    }

    uint16_t modTime = 0;
    uint16_t modDate = 0;
    currentDosDateTime(modTime, modDate);

    CentralEntry entry;
    entry.name = name;
    entry.method = method;
    entry.modTime = modTime;
    entry.modDate = modDate;
    entry.crc32 = crc;
    entry.compressedSize = static_cast<uint32_t>(payloadSize);
    entry.uncompressedSize = static_cast<uint32_t>(content.size());
    entry.localHeaderOffset = static_cast<uint32_t>(bytesWritten_);

    std::vector<uint8_t> header;
    header.reserve(30 + name.size());
    appendLe32(header, 0x04034b50u);
    appendLe16(header, kZipVersion);
    appendLe16(header, kZipFlagUtf8);
    appendLe16(header, entry.method);
    appendLe16(header, entry.modTime);
    appendLe16(header, entry.modDate);
    appendLe32(header, entry.crc32);
    appendLe32(header, entry.compressedSize);
    appendLe32(header, entry.uncompressedSize);
    appendLe16(header, static_cast<uint16_t>(name.size()));
    appendLe16(header, 0);
    header.insert(header.end(), name.begin(), name.end());

    if (!writeAll(header.data(), header.size(), errorOut))
        return false;
    if (payloadSize > 0 && !writeAll(payloadPtr, payloadSize, errorOut))
        return false;

    entries_.push_back(std::move(entry));
    return true;
}

bool ZipWriter::finish(uint64_t* totalBytesOut, std::string* errorOut) {
    if (!fileHandle_ || finished_) {
        if (errorOut)
            *errorOut = "ZipWriter already finished or not open";
        return false;
    }
    if (entries_.size() > std::numeric_limits<uint16_t>::max() ||
        bytesWritten_ > std::numeric_limits<uint32_t>::max()) {
        if (errorOut)
            *errorOut = "ZIP32 central directory limit exceeded";
        cleanupIncomplete();
        return false;
    }

    const uint32_t centralDirOffset = static_cast<uint32_t>(bytesWritten_);
    std::vector<uint8_t> centralDir;
    for (const auto& entry : entries_) {
        appendLe32(centralDir, 0x02014b50u);
        appendLe16(centralDir, kZipVersion);
        appendLe16(centralDir, kZipVersion);
        appendLe16(centralDir, kZipFlagUtf8);
        appendLe16(centralDir, entry.method);
        appendLe16(centralDir, entry.modTime);
        appendLe16(centralDir, entry.modDate);
        appendLe32(centralDir, entry.crc32);
        appendLe32(centralDir, entry.compressedSize);
        appendLe32(centralDir, entry.uncompressedSize);
        appendLe16(centralDir, static_cast<uint16_t>(entry.name.size()));
        appendLe16(centralDir, 0); // extra length
        appendLe16(centralDir, 0); // comment length
        appendLe16(centralDir, 0); // disk number start
        appendLe16(centralDir, 0); // internal attributes
        appendLe32(centralDir, 0); // external attributes
        appendLe32(centralDir, entry.localHeaderOffset);
        centralDir.insert(centralDir.end(), entry.name.begin(), entry.name.end());
    }

    if (!centralDir.empty() && !writeAll(centralDir.data(), centralDir.size(), errorOut)) {
        cleanupIncomplete();
        return false;
    }

    std::vector<uint8_t> eocd;
    eocd.reserve(22);
    appendLe32(eocd, 0x06054b50u);
    appendLe16(eocd, 0);
    appendLe16(eocd, 0);
    appendLe16(eocd, static_cast<uint16_t>(entries_.size()));
    appendLe16(eocd, static_cast<uint16_t>(entries_.size()));
    appendLe32(eocd, static_cast<uint32_t>(centralDir.size()));
    appendLe32(eocd, centralDirOffset);
    appendLe16(eocd, 0);

    if (!writeAll(eocd.data(), eocd.size(), errorOut)) {
        cleanupIncomplete();
        return false;
    }

    HANDLE handle = static_cast<HANDLE>(fileHandle_);
    fileHandle_ = nullptr;
    if (!FlushFileBuffers(handle)) {
        const DWORD err = GetLastError();
        CloseHandle(handle);
        cleanupIncomplete();
        if (errorOut)
            *errorOut = formatWinError("FlushFileBuffers", err);
        return false;
    }
    if (!CloseHandle(handle)) {
        const DWORD err = GetLastError();
        cleanupIncomplete();
        if (errorOut)
            *errorOut = formatWinError("CloseHandle", err);
        return false;
    }

    if (!MoveFileExW(tempPath_.c_str(), targetPath_.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD err = GetLastError();
        cleanupIncomplete();
        if (errorOut)
            *errorOut = formatWinError("MoveFileExW", err);
        return false;
    }

    finished_ = true;
    tempPath_.clear();
    if (totalBytesOut)
        *totalBytesOut = bytesWritten_;
    return true;
}

} // namespace diagnostics
