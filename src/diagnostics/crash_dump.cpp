#include "diagnostics/crash_dump.h"

#include <windows.h>
#include <dbghelp.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <exception>
#include <string>
#include <vector>

namespace diagnostics::crash_dump {
namespace {

using MiniDumpWriteDumpFn = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE,
                                          PMINIDUMP_EXCEPTION_INFORMATION,
                                          PMINIDUMP_USER_STREAM_INFORMATION,
                                          PMINIDUMP_CALLBACK_INFORMATION);

constexpr size_t kPathBufLen = 1024;
constexpr size_t kRoleBufLen = 32;
constexpr size_t kVersionBufLen = 32;
constexpr DWORD kDumpWorkerTimeoutMs = 15000;
constexpr DWORD kTerminateExceptionCode = 0xE06D7363u;
constexpr DWORD kPureCallExceptionCode = 0xC0000025u;
constexpr DWORD kInvalidParamExceptionCode = 0xC000000Du;

struct CrashHandlerState {
    std::atomic<bool> installed{false};
    std::atomic_flag dumpGuard = ATOMIC_FLAG_INIT;
    wchar_t configDir[kPathBufLen]{};
    wchar_t crashesDir[kPathBufLen]{};
    wchar_t recordPath[kPathBufLen]{};
    char processRole[kRoleBufLen]{};
    char appVersion[kVersionBufLen]{};
    HMODULE dbghelpModule = nullptr;
    MiniDumpWriteDumpFn writeDumpFn = nullptr;
    LPTOP_LEVEL_EXCEPTION_FILTER previousFilter = nullptr;
    std::terminate_handler previousTerminate = nullptr;
    _purecall_handler previousPurecall = nullptr;
    _invalid_parameter_handler previousInvalidParam = nullptr;
};

CrashHandlerState& state() {
    static CrashHandlerState instance;
    return instance;
}

void copyWideBounded(wchar_t* dst, size_t dstLen, const wchar_t* src) noexcept {
    if (!dst || dstLen == 0)
        return;
    dst[0] = L'\0';
    if (!src)
        return;
    size_t i = 0;
    for (; i + 1 < dstLen && src[i] != L'\0'; ++i)
        dst[i] = src[i];
    dst[i] = L'\0';
    while (i > 0 && (dst[i - 1] == L'\\' || dst[i - 1] == L'/')) {
        dst[i - 1] = L'\0';
        --i;
    }
}

void copyAsciiBounded(char* dst, size_t dstLen, const char* src, const char* fallback) noexcept {
    if (!dst || dstLen == 0)
        return;
    const char* source = (src && *src) ? src : fallback;
    dst[0] = '\0';
    if (!source)
        return;
    size_t i = 0;
    for (; i + 1 < dstLen && source[i] != '\0'; ++i)
        dst[i] = source[i];
    dst[i] = '\0';
}

void sanitizeRoleToken(char* dst, size_t dstLen, const char* src) noexcept {
    if (!dst || dstLen == 0)
        return;
    const char* source = (src && *src) ? src : "main";
    size_t out = 0;
    for (size_t i = 0; source[i] != '\0' && out + 1 < dstLen; ++i) {
        const char ch = source[i];
        const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                        (ch >= '0' && ch <= '9') || ch == '-' || ch == '_';
        dst[out++] = ok ? ch : '-';
    }
    if (out == 0 && dstLen >= 5) {
        std::memcpy(dst, "main", 5);
        return;
    }
    dst[out] = '\0';
}

void appendJsonEscaped(char* dst, size_t dstLen, size_t& pos, const char* text) noexcept {
    if (!dst || dstLen == 0 || !text)
        return;
    for (size_t i = 0; text[i] != '\0'; ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (c == '"' || c == '\\') {
            if (pos + 2 >= dstLen)
                break;
            dst[pos++] = '\\';
            dst[pos++] = static_cast<char>(c);
        } else if (c >= 0x20 && c < 0x7F) {
            if (pos + 1 >= dstLen)
                break;
            dst[pos++] = static_cast<char>(c);
        } else {
            if (pos + 1 >= dstLen)
                break;
            dst[pos++] = '_';
        }
    }
    if (pos < dstLen)
        dst[pos] = '\0';
}

void appendRaw(char* dst, size_t dstLen, size_t& pos, const char* text) noexcept {
    if (!dst || dstLen == 0 || !text)
        return;
    for (size_t i = 0; text[i] != '\0' && pos + 1 < dstLen; ++i)
        dst[pos++] = text[i];
    if (pos < dstLen)
        dst[pos] = '\0';
}

void resolveFaultModuleLeaf(void* address, char* moduleOut, size_t moduleOutLen,
                            uint64_t& offsetOut) noexcept {
    if (moduleOut && moduleOutLen > 0)
        moduleOut[0] = '\0';
    offsetOut = 0;
    if (!address || !moduleOut || moduleOutLen == 0)
        return;

    HMODULE mod = nullptr;
    if (!GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(address), &mod) ||
        !mod) {
        return;
    }
    const auto addrVal = reinterpret_cast<uintptr_t>(address);
    const auto baseVal = reinterpret_cast<uintptr_t>(mod);
    if (addrVal >= baseVal)
        offsetOut = static_cast<uint64_t>(addrVal - baseVal);

    wchar_t fullPath[MAX_PATH * 2]{};
    const DWORD len = GetModuleFileNameW(mod, fullPath, static_cast<DWORD>(std::size(fullPath)));
    if (len == 0 || len >= std::size(fullPath))
        return;

    const wchar_t* leaf = fullPath;
    for (DWORD i = 0; i < len; ++i) {
        if (fullPath[i] == L'\\' || fullPath[i] == L'/')
            leaf = fullPath + i + 1;
    }
    const int converted = WideCharToMultiByte(CP_UTF8, 0, leaf, -1, moduleOut,
                                              static_cast<int>(moduleOutLen), nullptr, nullptr);
    if (converted <= 0)
        moduleOut[0] = '\0';
}

struct DumpWorkerContext {
    MiniDumpWriteDumpFn writeDumpFn = nullptr;
    const wchar_t* crashesDir = nullptr;
    const wchar_t* recordPath = nullptr;
    const char* processRole = "main";
    const char* kind = "seh";
    const char* filePrefix = "crash";
    EXCEPTION_POINTERS* exceptionPointers = nullptr;
    DWORD threadId = 0;
    DWORD fallbackExceptionCode = 0;
    bool writeRecord = false;
    char outFileName[128]{};
    bool outOk = false;
};

void writeCrashRecordNoAlloc(const DumpWorkerContext& ctx, const SYSTEMTIME& st) noexcept {
    if (!ctx.recordPath || ctx.recordPath[0] == L'\0')
        return;

    DWORD excCode = ctx.fallbackExceptionCode;
    uint64_t excAddr = 0;
    void* addrPtr = nullptr;
    if (ctx.exceptionPointers && ctx.exceptionPointers->ExceptionRecord) {
        excCode = ctx.exceptionPointers->ExceptionRecord->ExceptionCode;
        addrPtr = ctx.exceptionPointers->ExceptionRecord->ExceptionAddress;
        excAddr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(addrPtr));
    }

    char faultModule[128]{};
    uint64_t faultOffset = 0;
    resolveFaultModuleLeaf(addrPtr, faultModule, sizeof(faultModule), faultOffset);

    char tsBuf[40]{};
    std::snprintf(tsBuf, sizeof(tsBuf), "%04u-%02u-%02u %02u:%02u:%02u.%03u", st.wYear, st.wMonth,
                  st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);

    char numBuf[64]{};
    char json[1024]{};
    size_t pos = 0;
    appendRaw(json, sizeof(json), pos, "{\"timestamp\":\"");
    appendJsonEscaped(json, sizeof(json), pos, tsBuf);
    appendRaw(json, sizeof(json), pos, "\",\"processRole\":\"");
    appendJsonEscaped(json, sizeof(json), pos, ctx.processRole);
    appendRaw(json, sizeof(json), pos, "\",\"kind\":\"");
    appendJsonEscaped(json, sizeof(json), pos, ctx.kind);
    appendRaw(json, sizeof(json), pos, "\",\"exceptionCode\":");
    std::snprintf(numBuf, sizeof(numBuf), "%lu", static_cast<unsigned long>(excCode));
    appendRaw(json, sizeof(json), pos, numBuf);
    appendRaw(json, sizeof(json), pos, ",\"exceptionAddress\":");
    std::snprintf(numBuf, sizeof(numBuf), "%llu", static_cast<unsigned long long>(excAddr));
    appendRaw(json, sizeof(json), pos, numBuf);
    appendRaw(json, sizeof(json), pos, ",\"faultModule\":\"");
    appendJsonEscaped(json, sizeof(json), pos, faultModule);
    appendRaw(json, sizeof(json), pos, "\",\"faultOffset\":");
    std::snprintf(numBuf, sizeof(numBuf), "%llu", static_cast<unsigned long long>(faultOffset));
    appendRaw(json, sizeof(json), pos, numBuf);
    appendRaw(json, sizeof(json), pos, ",\"threadId\":");
    std::snprintf(numBuf, sizeof(numBuf), "%lu", static_cast<unsigned long>(ctx.threadId));
    appendRaw(json, sizeof(json), pos, numBuf);
    appendRaw(json, sizeof(json), pos, ",\"dumpFileName\":\"");
    appendJsonEscaped(json, sizeof(json), pos, ctx.outOk ? ctx.outFileName : "");
    appendRaw(json, sizeof(json), pos, "\",\"dumpWritten\":");
    appendRaw(json, sizeof(json), pos, ctx.outOk ? "true}" : "false}");

    wchar_t tmpPath[kPathBufLen + 8]{};
    const int n = std::swprintf(tmpPath, std::size(tmpPath), L"%s.tmp", ctx.recordPath);
    if (n <= 0 || static_cast<size_t>(n) >= std::size(tmpPath))
        return;

    HANDLE handle = CreateFileW(tmpPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return;
    DWORD written = 0;
    const BOOL ok = WriteFile(handle, json, static_cast<DWORD>(pos), &written, nullptr);
    const bool complete = ok != FALSE && written == pos;
    if (complete)
        FlushFileBuffers(handle);
    CloseHandle(handle);
    if (!complete || !MoveFileExW(tmpPath, ctx.recordPath,
                                  MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmpPath);
    }
}

void executeDumpCapture(DumpWorkerContext& ctx) noexcept {
    SYSTEMTIME st{};
    GetLocalTime(&st);

    if (ctx.writeDumpFn && ctx.crashesDir && ctx.crashesDir[0] != L'\0') {
        const DWORD pid = GetCurrentProcessId();
        char roleToken[kRoleBufLen]{};
        sanitizeRoleToken(roleToken, sizeof(roleToken), ctx.processRole);

        std::snprintf(ctx.outFileName, sizeof(ctx.outFileName),
                      "%s-%s-%04u%02u%02u-%02u%02u%02u-pid%lu.dmp", ctx.filePrefix, roleToken,
                      st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
                      static_cast<unsigned long>(pid));

        wchar_t fileNameW[128]{};
        for (size_t i = 0; i + 1 < std::size(fileNameW) && ctx.outFileName[i] != '\0'; ++i)
            fileNameW[i] = static_cast<wchar_t>(static_cast<unsigned char>(ctx.outFileName[i]));

        wchar_t finalPath[kPathBufLen + 160]{};
        wchar_t tmpPath[kPathBufLen + 168]{};
        const int nFinal =
            std::swprintf(finalPath, std::size(finalPath), L"%s\\%s", ctx.crashesDir, fileNameW);
        const int nTmp = std::swprintf(tmpPath, std::size(tmpPath), L"%s.tmp", finalPath);
        if (nFinal > 0 && static_cast<size_t>(nFinal) < std::size(finalPath) && nTmp > 0 &&
            static_cast<size_t>(nTmp) < std::size(tmpPath)) {
            HANDLE file = CreateFileW(tmpPath, GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                      CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file != INVALID_HANDLE_VALUE) {
                MINIDUMP_EXCEPTION_INFORMATION mei{};
                PMINIDUMP_EXCEPTION_INFORMATION meiPtr = nullptr;
                if (ctx.exceptionPointers) {
                    mei.ThreadId = ctx.threadId;
                    mei.ExceptionPointers = ctx.exceptionPointers;
                    mei.ClientPointers = FALSE;
                    meiPtr = &mei;
                }

                const auto preferredType = static_cast<MINIDUMP_TYPE>(
                    MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules);
                BOOL ok = ctx.writeDumpFn(GetCurrentProcess(), pid, file, preferredType, meiPtr,
                                          nullptr, nullptr);
                if (!ok) {
                    LARGE_INTEGER zero{};
                    if (SetFilePointerEx(file, zero, nullptr, FILE_BEGIN))
                        SetEndOfFile(file);
                    ok = ctx.writeDumpFn(GetCurrentProcess(), pid, file, MiniDumpNormal, meiPtr,
                                         nullptr, nullptr);
                }

                if (ok) {
                    FlushFileBuffers(file);
                    CloseHandle(file);
                    if (MoveFileExW(tmpPath, finalPath,
                                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                        ctx.outOk = true;
                    } else {
                        DeleteFileW(tmpPath);
                    }
                } else {
                    CloseHandle(file);
                    DeleteFileW(tmpPath);
                }
            }
        }
    }

    if (ctx.writeRecord)
        writeCrashRecordNoAlloc(ctx, st);
}

DWORD WINAPI dumpWorkerThreadProc(LPVOID param) noexcept {
    if (auto* ctx = static_cast<DumpWorkerContext*>(param))
        executeDumpCapture(*ctx);
    return 0;
}

void runDumpOnHelperThread(DumpWorkerContext& ctx, bool allowFallbackCurrentThread) noexcept {
    // 在独立短命线程上执行 MiniDumpWriteDump，保证栈溢出（EXCEPTION_STACK_OVERFLOW）
    // 与崩溃线程自身栈帧回溯都能安全完成。
    HANDLE thread = CreateThread(nullptr, 256 * 1024, dumpWorkerThreadProc, &ctx, 0, nullptr);
    if (thread) {
        WaitForSingleObject(thread, kDumpWorkerTimeoutMs);
        CloseHandle(thread);
        return;
    }
    if (allowFallbackCurrentThread)
        executeDumpCapture(ctx);
}

void captureNativeCrash(EXCEPTION_POINTERS* exceptionPointers, const char* kind,
                        DWORD fallbackExceptionCode) noexcept {
    auto& st = state();
    if (!st.installed.load(std::memory_order_acquire))
        return;
    if (st.dumpGuard.test_and_set(std::memory_order_acq_rel))
        return;

    DumpWorkerContext ctx;
    ctx.writeDumpFn = st.writeDumpFn;
    ctx.crashesDir = st.crashesDir;
    ctx.recordPath = st.recordPath;
    ctx.processRole = st.processRole;
    ctx.kind = kind ? kind : "seh";
    ctx.filePrefix = "crash";
    ctx.exceptionPointers = exceptionPointers;
    ctx.threadId = GetCurrentThreadId();
    ctx.fallbackExceptionCode = fallbackExceptionCode;
    ctx.writeRecord = true;

    const bool isStackOverflow =
        exceptionPointers && exceptionPointers->ExceptionRecord &&
        exceptionPointers->ExceptionRecord->ExceptionCode == EXCEPTION_STACK_OVERFLOW;
    runDumpOnHelperThread(ctx, !isStackOverflow);
}

LONG WINAPI unhandledExceptionFilter(EXCEPTION_POINTERS* exceptionPointers) noexcept {
    captureNativeCrash(exceptionPointers, "seh", 0);
    return EXCEPTION_CONTINUE_SEARCH;
}

void captureSynthesizedCrashAndTerminate(const char* kind, DWORD code) noexcept {
    CONTEXT context{};
    RtlCaptureContext(&context);
    EXCEPTION_RECORD record{};
    record.ExceptionCode = code;
    record.ExceptionFlags = EXCEPTION_NONCONTINUABLE;
#if defined(_M_X64) || defined(_M_AMD64)
    record.ExceptionAddress = reinterpret_cast<PVOID>(context.Rip);
#elif defined(_M_ARM64)
    record.ExceptionAddress = reinterpret_cast<PVOID>(context.Pc);
#elif defined(_M_IX86)
    record.ExceptionAddress = reinterpret_cast<PVOID>(context.Eip);
#endif
    EXCEPTION_POINTERS pointers{&record, &context};
    captureNativeCrash(&pointers, kind, code);
    TerminateProcess(GetCurrentProcess(), code);
}

void onTerminate() noexcept {
    captureSynthesizedCrashAndTerminate("terminate", kTerminateExceptionCode);
}

void onPureCall() noexcept {
    captureSynthesizedCrashAndTerminate("purecall", kPureCallExceptionCode);
}

void onInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned int,
                        uintptr_t) noexcept {
    captureSynthesizedCrashAndTerminate("invalid_parameter", kInvalidParamExceptionCode);
}

bool hasSuffixCaseInsensitive(const std::wstring& value, const wchar_t* suffix) {
    const size_t suffixLen = std::wcslen(suffix);
    if (value.size() < suffixLen)
        return false;
    return _wcsicmp(value.c_str() + (value.size() - suffixLen), suffix) == 0;
}

bool isRegularNonSymlink(const std::filesystem::directory_entry& entry) {
    std::error_code ec;
    if (entry.is_symlink(ec) || ec)
        return false;
    return entry.is_regular_file(ec) && !ec;
}

} // namespace

std::filesystem::path crashesDirectory(const std::filesystem::path& configDir) {
    if (configDir.empty())
        return {};
    return configDir / L"crashes";
}

std::filesystem::path mainCrashRecordPath(const std::filesystem::path& configDir) {
    if (configDir.empty())
        return {};
    return configDir / L"last_crash.json";
}

std::filesystem::path smtcCrashRecordPath(const std::filesystem::path& configDir) {
    if (configDir.empty())
        return {};
    return configDir / L"last_crash_smtc.json";
}

void install(const std::filesystem::path& configDir, const char* processRole,
             const char* appVersion) {
    auto& st = state();
    if (configDir.empty())
        return;

    const std::filesystem::path crashDir = crashesDirectory(configDir);
    std::error_code ec;
    std::filesystem::create_directories(crashDir, ec);

    const bool isSmtcHost = processRole && std::strcmp(processRole, "smtc-host") == 0;
    const std::filesystem::path recPath =
        isSmtcHost ? smtcCrashRecordPath(configDir) : mainCrashRecordPath(configDir);

    copyWideBounded(st.configDir, std::size(st.configDir), configDir.c_str());
    copyWideBounded(st.crashesDir, std::size(st.crashesDir), crashDir.c_str());
    copyWideBounded(st.recordPath, std::size(st.recordPath), recPath.c_str());
    copyAsciiBounded(st.processRole, std::size(st.processRole), processRole, "main");
    copyAsciiBounded(st.appVersion, std::size(st.appVersion), appVersion, "unknown");

    if (!st.writeDumpFn) {
        if (!st.dbghelpModule)
            st.dbghelpModule = LoadLibraryW(L"dbghelp.dll");
        if (st.dbghelpModule) {
            st.writeDumpFn = reinterpret_cast<MiniDumpWriteDumpFn>(
                GetProcAddress(st.dbghelpModule, "MiniDumpWriteDump"));
        }
    }

    if (!st.installed.exchange(true, std::memory_order_acq_rel)) {
        st.previousFilter = SetUnhandledExceptionFilter(unhandledExceptionFilter);
        st.previousTerminate = std::set_terminate(onTerminate);
        st.previousPurecall = _set_purecall_handler(onPureCall);
        st.previousInvalidParam = _set_invalid_parameter_handler(onInvalidParameter);
    }
}

void uninstall() {
    auto& st = state();
    if (!st.installed.exchange(false, std::memory_order_acq_rel))
        return;
    SetUnhandledExceptionFilter(st.previousFilter);
    std::set_terminate(st.previousTerminate);
    _set_purecall_handler(st.previousPurecall);
    _set_invalid_parameter_handler(st.previousInvalidParam);
    st.previousFilter = nullptr;
    st.previousTerminate = nullptr;
    st.previousPurecall = nullptr;
    st.previousInvalidParam = nullptr;
}

std::filesystem::path installedConfigDir() {
    const auto& st = state();
    if (st.configDir[0] == L'\0')
        return {};
    return std::filesystem::path(st.configDir);
}

HangDumpResult writeHangDump(const std::filesystem::path& crashesDir, unsigned long hungThreadId) {
    HangDumpResult result;
    if (crashesDir.empty())
        return result;

    auto& st = state();
    if (st.dumpGuard.test_and_set(std::memory_order_acq_rel))
        return result;

    struct GuardRelease {
        std::atomic_flag& flag;
        ~GuardRelease() { flag.clear(std::memory_order_release); }
    } release{st.dumpGuard};

    std::error_code ec;
    std::filesystem::create_directories(crashesDir, ec);

    HMODULE localModule = nullptr;
    MiniDumpWriteDumpFn writeFn = st.writeDumpFn;
    if (!writeFn) {
        localModule = LoadLibraryW(L"dbghelp.dll");
        if (localModule) {
            writeFn = reinterpret_cast<MiniDumpWriteDumpFn>(
                GetProcAddress(localModule, "MiniDumpWriteDump"));
        }
    }
    if (!writeFn) {
        if (localModule)
            FreeLibrary(localModule);
        return result;
    }

    wchar_t dirBuf[kPathBufLen]{};
    copyWideBounded(dirBuf, std::size(dirBuf), crashesDir.c_str());

    DumpWorkerContext ctx;
    ctx.writeDumpFn = writeFn;
    ctx.crashesDir = dirBuf;
    ctx.recordPath = nullptr;
    ctx.processRole = st.processRole[0] ? st.processRole : "main";
    ctx.kind = "ui_hang";
    ctx.filePrefix = "hang";
    ctx.exceptionPointers = nullptr;
    ctx.threadId = static_cast<DWORD>(hungThreadId);
    ctx.writeRecord = false;

    runDumpOnHelperThread(ctx, true);

    if (localModule)
        FreeLibrary(localModule);

    if (ctx.outOk) {
        result.ok = true;
        result.fileName = ctx.outFileName;
    }
    return result;
}

DumpInventory listDumps(const std::filesystem::path& crashesDir, size_t maxCount) {
    DumpInventory inv;
    if (crashesDir.empty())
        return inv;

    struct Candidate {
        DumpFileInfo info;
        std::filesystem::file_time_type writeTime{};
    };
    std::vector<Candidate> candidates;

    std::error_code ec;
    if (!std::filesystem::exists(crashesDir, ec) || ec)
        return inv;

    for (const auto& entry : std::filesystem::directory_iterator(crashesDir, ec)) {
        if (ec)
            break;
        if (!isRegularNonSymlink(entry))
            continue;
        const std::wstring name = entry.path().filename().wstring();
        if (!hasSuffixCaseInsensitive(name, L".dmp"))
            continue;
        std::error_code statEc;
        const uint64_t size = entry.file_size(statEc);
        if (statEc || size == 0)
            continue;
        const auto mtime = entry.last_write_time(statEc);
        if (statEc)
            continue;
        candidates.push_back({{entry.path(), name, size}, mtime});
    }

    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        if (a.writeTime != b.writeTime)
            return a.writeTime > b.writeTime;
        return a.info.fileName > b.info.fileName;
    });

    if (maxCount > 0 && candidates.size() > maxCount)
        candidates.resize(maxCount);

    inv.files.reserve(candidates.size());
    for (auto& item : candidates) {
        inv.totalBytes += item.info.sizeBytes;
        inv.files.push_back(std::move(item.info));
    }
    inv.count = inv.files.size();
    return inv;
}

size_t pruneDumps(const std::filesystem::path& crashesDir, size_t maxKeep) {
    if (crashesDir.empty())
        return 0;

    std::error_code ec;
    if (!std::filesystem::exists(crashesDir, ec) || ec)
        return 0;

    struct Candidate {
        std::filesystem::path path;
        std::wstring name;
        std::filesystem::file_time_type writeTime{};
    };
    std::vector<Candidate> dumps;
    size_t removed = 0;

    for (const auto& entry : std::filesystem::directory_iterator(crashesDir, ec)) {
        if (ec)
            break;
        if (!isRegularNonSymlink(entry))
            continue;
        const std::wstring name = entry.path().filename().wstring();
        if (hasSuffixCaseInsensitive(name, L".tmp")) {
            std::error_code rmEc;
            if (std::filesystem::remove(entry.path(), rmEc) && !rmEc)
                ++removed;
            continue;
        }
        if (!hasSuffixCaseInsensitive(name, L".dmp"))
            continue;
        std::error_code statEc;
        const auto mtime = entry.last_write_time(statEc);
        if (statEc)
            continue;
        dumps.push_back({entry.path(), name, mtime});
    }

    std::sort(dumps.begin(), dumps.end(), [](const Candidate& a, const Candidate& b) {
        if (a.writeTime != b.writeTime)
            return a.writeTime > b.writeTime;
        return a.name > b.name;
    });

    for (size_t i = maxKeep; i < dumps.size(); ++i) {
        std::error_code rmEc;
        if (std::filesystem::remove(dumps[i].path, rmEc) && !rmEc)
            ++removed;
    }
    return removed;
}

} // namespace diagnostics::crash_dump
