#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace diagnostics::crash_dump {

inline constexpr size_t kMaxRetainedDumps = 3;
inline constexpr uint64_t kMaxSingleDumpExportBytes = 16ull * 1024ull * 1024ull;

struct DumpFileInfo {
    std::filesystem::path path;
    std::wstring fileName;
    uint64_t sizeBytes = 0;
};

struct DumpInventory {
    size_t count = 0;
    uint64_t totalBytes = 0;
    std::vector<DumpFileInfo> files; // 按时间倒序，最新在前
};

struct HangDumpResult {
    bool ok = false;
    std::string fileName;
};

std::filesystem::path crashesDirectory(const std::filesystem::path& configDir);
std::filesystem::path mainCrashRecordPath(const std::filesystem::path& configDir);
std::filesystem::path smtcCrashRecordPath(const std::filesystem::path& configDir);

// 在进程启动早期注册未处理异常与 CRT 终止捕获器，预先缓存输出路径与 dbghelp 入口，
// 确保崩溃现场零堆分配、不动态加载 DLL、不访问运行日志锁。
// processRole 仅使用简短标识符（如 "main" / "smtc-host"）。
void install(const std::filesystem::path& configDir, const char* processRole,
             const char* appVersion);
void uninstall();
std::filesystem::path installedConfigDir();

// 看门狗判定 UI 线程卡死、准备终止进程前主动抓取一份精简 MiniDumpNormal。
HangDumpResult writeHangDump(const std::filesystem::path& crashesDir, unsigned long hungThreadId);

// 枚举 crashesDir 下一层的普通 .dmp 文件（不递归、不跟随符号链接），按时间倒序排列。
// maxCount 为 0 时不限制返回数量。
DumpInventory listDumps(const std::filesystem::path& crashesDir,
                        size_t maxCount = kMaxRetainedDumps);

// 清理残余 .tmp 文件并只保留最近 maxKeep 份 .dmp 文件，返回删除的文件数。
size_t pruneDumps(const std::filesystem::path& crashesDir, size_t maxKeep = kMaxRetainedDumps);

} // namespace diagnostics::crash_dump
