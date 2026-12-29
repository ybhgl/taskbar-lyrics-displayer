#include "runtime_logger.h"
#include "util/text_encoding.h"

#include <windows.h>
#include <psapi.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdarg>
#include <cstdlib>
#include <cwchar>
#include <deque>
#include <filesystem>
#include <fstream>
#include <exception>
#include <mutex>
#include <map>
#include <sstream>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace runtime_log {

namespace {

constexpr wchar_t kLogPrefix[] = L"QQMusicLyric-";
constexpr wchar_t kLogExtension[] = L".log";
constexpr size_t kBufferedBytesLimit = 64 * 1024;
// 日志文件持续不可写（目录失效、磁盘满等）时 pending 只进不出；给内存队列一个
// 硬上限，超出后丢弃最旧的行。正常运行稳态占用远低于 64KB 刷盘阈值，此上限只
// 在故障场景生效
constexpr size_t kPendingHardLimit = 4 * 1024 * 1024;
constexpr auto kFlushInterval = std::chrono::milliseconds(1000);
constexpr auto kSampleInterval = std::chrono::milliseconds(1000);
constexpr auto kResourceLogInterval = std::chrono::seconds(5);
constexpr auto kCleanupInterval = std::chrono::hours(1);
constexpr uint64_t kResourceMemoryDeltaBytes = 1024ull * 1024ull;

std::atomic<RuntimeLogger*> g_activeLogger{nullptr};
std::atomic<ForwardSink> g_forwardSink{nullptr};
// 注册前已存在的处理器（如崩溃转储捕获器），日志处理器写完后转调，不能将其覆盖。
std::atomic<LPTOP_LEVEL_EXCEPTION_FILTER> g_previousExceptionFilter{nullptr};
std::atomic<std::terminate_handler> g_previousTerminateHandler{nullptr};
struct FrameSample {
    TaskbarFrameRate rate;
    uint64_t frames = 0;
    std::chrono::steady_clock::time_point sampledAt = std::chrono::steady_clock::now();
};
std::mutex frameSamplesMutex;
std::map<uintptr_t, FrameSample> frameSamples;

std::wstring nowStamp(bool includeMilliseconds) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t buffer[64]{};
    if (includeMilliseconds) {
        swprintf_s(buffer, L"%04u-%02u-%02u %02u:%02u:%02u.%03u", st.wYear, st.wMonth,
                   st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    } else {
        swprintf_s(buffer, L"%04u%02u%02u-%02u%02u%02u-%03u", st.wYear, st.wMonth,
                   st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    }
    return buffer;
}

std::wstring formatMessage(const wchar_t* format, va_list args) {
    if (!format)
        return {};

    va_list lengthArgs;
    va_copy(lengthArgs, args);
    const int length = _vscwprintf(format, lengthArgs);
    va_end(lengthArgs);
    if (length <= 0)
        return length == 0 ? std::wstring() : std::wstring(L"[logger] format failed");

    std::wstring result(static_cast<size_t>(length) + 1, L'\0');
    va_list valueArgs;
    va_copy(valueArgs, args);
    _vsnwprintf_s(result.data(), result.size(), _TRUNCATE, format, valueArgs);
    va_end(valueArgs);
    result.resize(static_cast<size_t>(length));
    return result;
}

uint64_t fileTimeValue(const FILETIME& value) {
    ULARGE_INTEGER result{};
    result.LowPart = value.dwLowDateTime;
    result.HighPart = value.dwHighDateTime;
    return result.QuadPart;
}

struct CpuSample {
    uint64_t process = 0;
    uint64_t system = 0;
    bool valid = false;
};

CpuSample readCpuSample() {
    FILETIME creation{}, exit{}, kernel{}, user{};
    FILETIME idle{}, systemKernel{}, systemUser{};
    if (!GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user) ||
        !GetSystemTimes(&idle, &systemKernel, &systemUser))
        return {};
    return {fileTimeValue(kernel) + fileTimeValue(user),
            fileTimeValue(systemKernel) + fileTimeValue(systemUser), true};
}

struct GpuSampler {
    PDH_HQUERY query = nullptr;
    PDH_HCOUNTER counter = nullptr;
    const std::wstring instancePrefix = L"pid_" + std::to_wstring(GetCurrentProcessId()) + L"_";
    bool firstSample = true;

    ~GpuSampler() {
        reset();
    }

    void reset() {
        if (query)
            PdhCloseQuery(query);
        query = nullptr;
        counter = nullptr;
        firstSample = true;
    }

    bool initialize() {
        if (PdhOpenQueryW(nullptr, 0, &query) != ERROR_SUCCESS)
            return false;

        // 渲染设备重建后，通配查询可采集新出现的 GPU 引擎实例。
        if (PdhAddEnglishCounterW(query, L"\\GPU Engine(*)\\Utilization Percentage", 0,
                                  &counter) == ERROR_SUCCESS)
            return true;

        reset();
        return false;
    }

    double sample() {
        if (!query && !initialize())
            return -1.0;

        const PDH_STATUS collectStatus = PdhCollectQueryData(query);
        if (collectStatus != ERROR_SUCCESS) {
            firstSample = true;
            if (collectStatus != PDH_NO_DATA)
                reset();
            return -1.0;
        }
        if (firstSample) {
            firstSample = false;
            return -1.0;
        }

        DWORD bufferSize = 0;
        DWORD itemCount = 0;
        if (PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &bufferSize, &itemCount,
                                         nullptr) != PDH_MORE_DATA || bufferSize == 0)
            return -1.0;

        std::vector<uint8_t> buffer(bufferSize);
        auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
        if (PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &bufferSize, &itemCount,
                                         items) != ERROR_SUCCESS)
            return -1.0;

        double maximum = 0.0;
        bool valid = false;
        for (DWORD i = 0; i < itemCount; ++i) {
            const auto& item = items[i];
            const auto& value = item.FmtValue;
            if (!item.szName || !std::wstring_view(item.szName).starts_with(instancePrefix) ||
                (value.CStatus != PDH_CSTATUS_NEW_DATA &&
                 value.CStatus != PDH_CSTATUS_VALID_DATA) || !std::isfinite(value.doubleValue))
                continue;
            maximum = std::max(maximum, value.doubleValue);
            valid = true;
        }
        if (!valid)
            return -1.0;
        return std::clamp(maximum, 0.0, 100.0);
    }
};

struct ResourceSample {
    double cpu = -1.0;
    double gpu = -1.0;
    uint64_t memory = 0;
    uint64_t commit = 0;
    DWORD handles = 0;
    DWORD threads = 0;
    bool processCountsValid = false;
};

class ResourceSampler {
public:
    ResourceSample sample() {
        ResourceSample result;
        const CpuSample cpu = readCpuSample();
        if (cpu.valid && previousCpu_.valid && cpu.system > previousCpu_.system) {
            const uint64_t processDelta = cpu.process - previousCpu_.process;
            const uint64_t systemDelta = cpu.system - previousCpu_.system;
            if (systemDelta > 0)
                result.cpu = std::clamp(static_cast<double>(processDelta) * 100.0 /
                                            static_cast<double>(systemDelta),
                                        0.0, 100.0);
        }
        previousCpu_ = cpu;
        result.gpu = gpu_.sample();

        PROCESS_MEMORY_COUNTERS_EX2 memory{};
        memory.cb = sizeof(memory);
        if (GetProcessMemoryInfo(GetCurrentProcess(),
                                 reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),
                                 sizeof(memory)))
        {
            result.memory = static_cast<uint64_t>(memory.PrivateWorkingSetSize);
            result.commit = static_cast<uint64_t>(memory.PrivateUsage);
        }
        return result;
    }

    void addProcessCounts(ResourceSample& result) const {
        DWORD handleCount = 0;
        const bool handlesValid = GetProcessHandleCount(GetCurrentProcess(), &handleCount) != 0;

        DWORD threadCount = 0;
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        bool threadsValid = snapshot != INVALID_HANDLE_VALUE;
        if (threadsValid) {
            THREADENTRY32 entry{};
            entry.dwSize = sizeof(entry);
            if (Thread32First(snapshot, &entry)) {
                do {
                    if (entry.th32OwnerProcessID == GetCurrentProcessId())
                        ++threadCount;
                } while (Thread32Next(snapshot, &entry));
            } else {
                threadsValid = false;
            }
            CloseHandle(snapshot);
        }

        result.handles = handleCount;
        result.threads = threadCount;
        result.processCountsValid = handlesValid && threadsValid;
    }

private:
    CpuSample previousCpu_;
    GpuSampler gpu_;
};

LONG WINAPI unhandledExceptionFilter(EXCEPTION_POINTERS* pointers) {
    // 先交给先前的处理器写转储：随后的 flushSync 需要取日志锁，崩溃现场可能等不到。
    LONG disposition = EXCEPTION_CONTINUE_SEARCH;
    if (const auto previous = g_previousExceptionFilter.load(std::memory_order_acquire))
        disposition = previous(pointers);
    RuntimeLogger* logger = g_activeLogger.load(std::memory_order_acquire);
    if (logger) {
        const DWORD code = pointers && pointers->ExceptionRecord
                               ? pointers->ExceptionRecord->ExceptionCode
                               : 0;
        const void* address = pointers && pointers->ExceptionRecord
                                  ? pointers->ExceptionRecord->ExceptionAddress
                                  : nullptr;
        logger->writef(L"[crash] unhandled exception: code=0x%08lX address=%p", code,
                       address);
        logger->flushSync();
    }
    return disposition;
}

[[noreturn]] void terminateHandler() {
    RuntimeLogger* logger = g_activeLogger.load(std::memory_order_acquire);
    if (logger) {
        logger->write(L"[crash] std::terminate invoked");
        logger->flushSync();
    }
    // 先前的处理器（崩溃转储）写完转储后自行结束进程，不会返回。
    if (const auto previous = g_previousTerminateHandler.load(std::memory_order_acquire))
        previous();
    std::abort();
}

} // namespace

struct RuntimeLogger::Impl {
    struct Entry {
        std::wstring diagnostic;
        std::string utf8;
    };
    // mutex 只保护队列与界面快照；磁盘和控制台操作只能持有 ioMutex。
    // 同时需要两把锁时，先取得 ioMutex，不能带着 mutex 等待 I/O。
    mutable std::recursive_mutex mutex;
    std::recursive_mutex ioMutex;
    std::condition_variable_any wake;
    std::deque<Entry> pending;
    size_t pendingBytes = 0;
    std::ofstream file;
    std::wstring filePath;
    std::wstring directory;
    std::wstring sessionFileName;
    int retentionDays = 30;
    bool started = false;
    bool stopping = false;
    bool cleanupRequested = false;
    std::thread worker;
    RuntimeLogSnapshot snapshot;

    // 调用方持有 ioMutex；状态锁只用于复制路径，不能覆盖文件系统操作。
    void openFileLocked() {
        if (file.is_open() && file)
            return;
        if (file.is_open())
            file.close();
        file.clear();
        std::wstring directoryCopy;
        std::wstring sessionCopy;
        {
            std::lock_guard<std::recursive_mutex> lock(mutex);
            directoryCopy = directory;
            sessionCopy = sessionFileName;
        }
        if (directoryCopy.empty())
            return;
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::path(directoryCopy), ec);
        const auto path = std::filesystem::path(directoryCopy) /
                          std::filesystem::path(sessionCopy);
        filePath = path.wstring();
        file.open(path, std::ios::binary | std::ios::app);
        if (!file)
            OutputDebugStringW(L"[logger] failed to open runtime log file\n");
    }

    void trimPendingLocked() {
        while (pendingBytes > kPendingHardLimit && !pending.empty()) {
            pendingBytes -= pending.front().utf8.size();
            pending.pop_front();
        }
    }

    void enqueueLocked(Entry entry) {
        if (entry.utf8.empty())
            return;
        pendingBytes += entry.utf8.size();
        pending.push_back(std::move(entry));
        trimPendingLocked();
        wake.notify_one();
    }

    void writePendingLocked() {
        std::deque<Entry> batch;
        {
            std::lock_guard<std::recursive_mutex> lock(mutex);
            batch.swap(pending);
            pendingBytes = 0;
        }
        if (batch.empty())
            return;

        // 控制台和调试器都可能阻塞。每批只输出一次，正常操作线程只负责入队。
        std::wstring diagnostics;
        for (auto& entry : batch) {
            diagnostics += entry.diagnostic;
            entry.diagnostic.clear();
        }
        if (!diagnostics.empty()) {
            std::fputws(diagnostics.c_str(), stdout);
            OutputDebugStringW(diagnostics.c_str());
        }
        openFileLocked();
        while (file && !batch.empty()) {
            const std::string& line = batch.front().utf8;
            file.write(line.data(), static_cast<std::streamsize>(line.size()));
            if (!file)
                break;
            batch.pop_front();
        }
        // 沿用原有写入失败保留队列的行为，旧日志仍排在新日志之前。
        if (!batch.empty()) {
            std::lock_guard<std::recursive_mutex> lock(mutex);
            while (!batch.empty()) {
                pendingBytes += batch.back().utf8.size();
                pending.push_front(std::move(batch.back()));
                batch.pop_back();
            }
            trimPendingLocked();
        }
    }

    void flushLocked() {
        writePendingLocked();
        if (file)
            file.flush();
    }

    void cleanupLogs() {
        std::wstring directoryCopy;
        std::wstring currentFileCopy;
        int days = 0;
        {
            std::lock_guard<std::recursive_mutex> lock(mutex);
            directoryCopy = directory;
            currentFileCopy = sessionFileName;
            days = retentionDays;
        }
        if (directoryCopy.empty() || days <= 0)
            return;

        const auto now = std::filesystem::file_time_type::clock::now();
        const auto cutoff = now - std::chrono::hours(24 * days);
        std::error_code ec;
        for (std::filesystem::directory_iterator it(std::filesystem::path(directoryCopy), ec), end;
             it != end && !ec; it.increment(ec)) {
            const auto& entry = *it;
            if (!entry.is_regular_file(ec) || ec)
                continue;
            const std::wstring name = entry.path().filename().wstring();
            if (name == currentFileCopy || name.rfind(kLogPrefix, 0) != 0 ||
                entry.path().extension().wstring() != kLogExtension)
                continue;
            const auto modified = entry.last_write_time(ec);
            if (ec || modified >= cutoff)
                continue;
            std::error_code removeEc;
            std::filesystem::remove(entry.path(), removeEc);
        }
    }

    void run() {
        ResourceSampler resources;
        auto nextSample = std::chrono::steady_clock::now();
        auto nextResourceLog = nextSample;
        auto nextCleanup = std::chrono::steady_clock::now();
        auto nextFlush = std::chrono::steady_clock::now() + kFlushInterval;
        bool hasResourceLog = false;
        uint64_t lastLoggedMemory = 0;

        for (;;) {
            std::unique_lock<std::recursive_mutex> lock(mutex);
            if (!stopping && !cleanupRequested && pending.empty()) {
                wake.wait_for(lock, std::chrono::milliseconds(250), [this] {
                    return stopping || cleanupRequested || !pending.empty();
                });
            } else if (!stopping && !cleanupRequested && pendingBytes < kBufferedBytesLimit) {
                wake.wait_until(lock, nextFlush, [this] {
                    return stopping || cleanupRequested || pendingBytes >= kBufferedBytesLimit;
                });
            }
            const auto now = std::chrono::steady_clock::now();
            const bool shouldStop = stopping;
            const bool shouldCleanup = std::exchange(cleanupRequested, false);
            const bool shouldFlush = !pending.empty() &&
                                      (pendingBytes >= kBufferedBytesLimit || now >= nextFlush);
            lock.unlock();
            if (shouldFlush || shouldStop) {
                std::lock_guard<std::recursive_mutex> ioLock(ioMutex);
                flushLocked();
                nextFlush = now + kFlushInterval;
            }

            if (now >= nextSample) {
                ResourceSample sample = resources.sample();
                {
                    std::lock_guard<std::recursive_mutex> stateLock(mutex);
                    snapshot.cpuPercent = sample.cpu;
                    snapshot.gpuPercent = sample.gpu;
                    snapshot.memoryBytes = sample.memory;
                }

                const uint64_t memoryDelta =
                    sample.memory >= lastLoggedMemory ? sample.memory - lastLoggedMemory
                                                       : lastLoggedMemory - sample.memory;
                const bool intervalDue = now >= nextResourceLog;
                const bool memoryChanged = hasResourceLog && sample.memory > 0 &&
                                            lastLoggedMemory > 0 &&
                                            memoryDelta >= kResourceMemoryDeltaBytes;
                if (!hasResourceLog || intervalDue || memoryChanged) {
                    resources.addProcessCounts(sample);
                    const double privateMb =
                        static_cast<double>(sample.memory) / (1024.0 * 1024.0);
                    const double commitMb =
                        static_cast<double>(sample.commit) / (1024.0 * 1024.0);
                    const double deltaMb =
                        hasResourceLog
                            ? static_cast<double>(static_cast<int64_t>(sample.memory) -
                                                  static_cast<int64_t>(lastLoggedMemory)) /
                                  (1024.0 * 1024.0)
                            : 0.0;
                    const wchar_t* reason =
                        !hasResourceLog ? L"initial" : intervalDue ? L"interval" : L"memory-change";
                    runtime_log::writef(
                        L"[resource][snapshot] reason=%s private=%.1fMB delta=%+.1fMB "
                        L"commit=%.1fMB handles=%lu threads=%lu detail=%s",
                        reason, privateMb, deltaMb, commitMb,
                        static_cast<unsigned long>(sample.handles),
                        static_cast<unsigned long>(sample.threads),
                        sample.processCountsValid ? L"ok" : L"partial");
                    hasResourceLog = true;
                    if (sample.memory > 0)
                        lastLoggedMemory = sample.memory;
                    nextResourceLog = now + kResourceLogInterval;
                }
                nextSample = now + kSampleInterval;
            }
            if (shouldCleanup || now >= nextCleanup) {
                cleanupLogs();
                nextCleanup = now + kCleanupInterval;
            }
            if (shouldStop)
                break;
        }
    }
};

RuntimeLogger::RuntimeLogger() : impl_(std::make_unique<Impl>()) {}

RuntimeLogger::~RuntimeLogger() {
    stop();
}

void RuntimeLogger::start(const std::wstring& directory, int retentionDays) {
    if (!impl_)
        return;
    stop();

    const std::wstring initialDirectory = directory.empty() ? defaultDirectory() : directory;
    const std::wstring session = std::wstring(kLogPrefix) + nowStamp(false) + kLogExtension;
    {
        std::lock_guard<std::recursive_mutex> lock(impl_->mutex);
        impl_->directory = initialDirectory;
        impl_->retentionDays = std::clamp(retentionDays, 0, 3650);
        impl_->sessionFileName = session;
        impl_->stopping = false;
        impl_->cleanupRequested = false;
        impl_->started = true;
        impl_->snapshot.logDirectory = impl_->directory;
        impl_->snapshot.sessionFileName = session;
        impl_->snapshot.retentionDays = impl_->retentionDays;
        g_activeLogger.store(this, std::memory_order_release);
    }
    {
        std::lock_guard<std::recursive_mutex> ioLock(impl_->ioMutex);
        impl_->openFileLocked();
    }

    // 更换日志目录会再次进入 start，此时取回的是自身处理器，不能记为先前处理器，否则转调成环。
    if (const auto previous = std::set_terminate(terminateHandler); previous != terminateHandler)
        g_previousTerminateHandler.store(previous, std::memory_order_release);
    if (const auto previous = SetUnhandledExceptionFilter(unhandledExceptionFilter);
        previous != unhandledExceptionFilter)
        g_previousExceptionFilter.store(previous, std::memory_order_release);
    impl_->worker = std::thread([this] { impl_->run(); });
    writef(L"[lifecycle] runtime logger started: file=%s", session.c_str());
    // 编译时间戳：排查时用它确认当前跑的到底是不是刚编出来的那一版。
    writef(L"[lifecycle] build=%hs %hs", __DATE__, __TIME__);
}

void RuntimeLogger::stop() {
    if (!impl_)
        return;
    {
        std::lock_guard<std::recursive_mutex> lock(impl_->mutex);
        if (!impl_->started && !impl_->worker.joinable())
            return;
        impl_->stopping = true;
        impl_->wake.notify_all();
    }
    if (impl_->worker.joinable())
        impl_->worker.join();
    {
        std::lock_guard<std::recursive_mutex> ioLock(impl_->ioMutex);
        {
            std::lock_guard<std::recursive_mutex> lock(impl_->mutex);
            impl_->started = false;
        }
        impl_->flushLocked();
        if (impl_->file.is_open())
            impl_->file.close();
        impl_->filePath.clear();
        std::lock_guard<std::recursive_mutex> lock(impl_->mutex);
        impl_->stopping = false;
    }
    RuntimeLogger* expected = this;
    g_activeLogger.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
}

void RuntimeLogger::write(const std::wstring& message) {
    try {
        if (!impl_ || message.empty())
            return;

        std::wstring normalized = message;
        while (!normalized.empty() &&
               (normalized.back() == L'\r' || normalized.back() == L'\n'))
            normalized.pop_back();
        if (normalized.empty())
            return;

        const std::wstring line = L"[" + nowStamp(true) + L"] " + normalized + L"\r\n";
        const std::string utf8 = text_encoding::toUtf8(line);
        if (utf8.empty())
            return;

        {
            std::lock_guard<std::recursive_mutex> lock(impl_->mutex);
            if (impl_->started) {
                impl_->enqueueLocked({line, utf8});
                return;
            }
        }
        // 未启动日志工作线程时，保持原有诊断输出。
        std::fputws(line.c_str(), stdout);
        OutputDebugStringW(line.c_str());
    } catch (...) {
        OutputDebugStringW(L"[logger] write failed\n");
    }
}

void RuntimeLogger::writef(const wchar_t* format, ...) {
    try {
        va_list args;
        va_start(args, format);
        const std::wstring message = formatMessage(format, args);
        va_end(args);
        write(message);
    } catch (...) {
        OutputDebugStringW(L"[logger] format failed\n");
    }
}

void RuntimeLogger::flushSync() {
    if (!impl_)
        return;
    std::lock_guard<std::recursive_mutex> ioLock(impl_->ioMutex);
    impl_->flushLocked();
    const std::wstring filePath = impl_->filePath;
    if (!filePath.empty()) {
        HANDLE handle = CreateFileW(filePath.c_str(), GENERIC_WRITE,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE,
                                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle != INVALID_HANDLE_VALUE) {
            FlushFileBuffers(handle);
            CloseHandle(handle);
        }
    }
}

void RuntimeLogger::setDirectory(const std::wstring& directory) {
    if (!impl_ || directory.empty())
        return;
    {
        std::lock_guard<std::recursive_mutex> ioLock(impl_->ioMutex);
        {
            std::lock_guard<std::recursive_mutex> lock(impl_->mutex);
            if (impl_->directory == directory)
                return;
        }
        impl_->flushLocked();
        if (impl_->file.is_open())
            impl_->file.close();
        {
            std::lock_guard<std::recursive_mutex> lock(impl_->mutex);
            impl_->directory = directory;
            impl_->snapshot.logDirectory = directory;
        }
        impl_->openFileLocked();
    }
    writef(L"[logger] log directory changed: %s", directory.c_str());
}

void RuntimeLogger::setRetentionDays(int days) {
    if (!impl_)
        return;
    days = std::clamp(days, 0, 3650);
    {
        std::lock_guard<std::recursive_mutex> lock(impl_->mutex);
        impl_->retentionDays = days;
        impl_->snapshot.retentionDays = days;
        impl_->cleanupRequested = true;
        impl_->wake.notify_one();
    }
    writef(L"[logger] retention changed: %d days", days);
}

std::wstring RuntimeLogger::directory() const {
    if (!impl_)
        return {};
    std::lock_guard<std::recursive_mutex> lock(impl_->mutex);
    return impl_->directory;
}

int RuntimeLogger::retentionDays() const {
    if (!impl_)
        return 0;
    std::lock_guard<std::recursive_mutex> lock(impl_->mutex);
    return impl_->retentionDays;
}

void RuntimeLogger::openDirectory() const {
    const std::wstring path = directory();
    if (!path.empty())
        ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

std::vector<cache_cleanup::FileRule> RuntimeLogger::historyFileRules() const {
    std::wstring directoryCopy;
    std::wstring sessionCopy;
    if (impl_) {
        std::lock_guard<std::recursive_mutex> lock(impl_->mutex);
        directoryCopy = impl_->directory;
        sessionCopy = impl_->sessionFileName;
    }
    std::vector<cache_cleanup::FileRule> rules;
    if (!directoryCopy.empty())
        rules.push_back({directoryCopy, kLogPrefix, kLogExtension, sessionCopy});
    const std::wstring legacy = legacyDefaultDirectory();
    auto stripTrailingSlash = [](std::wstring path) {
        while (path.size() > 3 && (path.back() == L'\\' || path.back() == L'/'))
            path.pop_back();
        return path;
    };
    if (!legacy.empty() &&
        _wcsicmp(stripTrailingSlash(legacy).c_str(),
                 stripTrailingSlash(directoryCopy).c_str()) != 0)
        rules.push_back({legacy, kLogPrefix, kLogExtension, sessionCopy});
    return rules;
}

void RuntimeLogger::setPlayback(const std::wstring& title, const std::wstring& artist,
                                int64_t durationMs, bool active) {
    if (!impl_)
        return;
    std::lock_guard<std::recursive_mutex> lock(impl_->mutex);
    impl_->snapshot.playbackActive = active;
    impl_->snapshot.currentTitle = active ? title : L"";
    impl_->snapshot.currentArtist = active ? artist : L"";
    impl_->snapshot.durationMs = active ? std::max<int64_t>(0, durationMs) : 0;
    if (!active) {
        impl_->snapshot.lyricSource = L"未加载";
        impl_->snapshot.coverLoaded = false;
        impl_->snapshot.coverSource.clear();
        impl_->snapshot.coverImage.reset();
    }
}

void RuntimeLogger::setLyricSource(const std::wstring& source) {
    if (!impl_)
        return;
    std::lock_guard<std::recursive_mutex> lock(impl_->mutex);
    impl_->snapshot.lyricSource = source;
}

void RuntimeLogger::setDetails(std::vector<std::pair<std::wstring, std::wstring>> details,
                               std::wstring diagnosticText, std::wstring renderMode) {
    if (!impl_)
        return;
    std::lock_guard<std::recursive_mutex> lock(impl_->mutex);
    impl_->snapshot.playbackDetails = std::move(details);
    impl_->snapshot.diagnosticText = std::move(diagnosticText);
    impl_->snapshot.renderMode = std::move(renderMode);
}

void RuntimeLogger::setCoverImage(
    const std::shared_ptr<const std::vector<uint8_t>>& cover,
    const std::wstring& source) {
    if (!impl_)
        return;
    std::lock_guard<std::recursive_mutex> lock(impl_->mutex);
    impl_->snapshot.coverImage = cover;
    impl_->snapshot.coverLoaded = cover && !cover->empty();
    impl_->snapshot.coverSource = impl_->snapshot.coverLoaded ? source : L"";
}

void RuntimeLogger::setCoverLoaded(bool loaded) {
    if (!impl_)
        return;
    std::lock_guard<std::recursive_mutex> lock(impl_->mutex);
    impl_->snapshot.coverLoaded = loaded;
    if (!loaded) {
        impl_->snapshot.coverSource.clear();
        impl_->snapshot.coverImage.reset();
    }
}

RuntimeLogSnapshot RuntimeLogger::snapshot() const {
    if (!impl_)
        return {};
    std::lock_guard<std::recursive_mutex> lock(impl_->mutex);
    RuntimeLogSnapshot result = impl_->snapshot;
    {
        std::lock_guard<std::mutex> frameLock(frameSamplesMutex);
        const auto now = std::chrono::steady_clock::now();
        for (auto& [window, sample] : frameSamples) {
            const double elapsed = std::chrono::duration<double>(now - sample.sampledAt).count();
            if (elapsed >= 0.5) {
                sample.rate.fps = static_cast<double>(sample.frames) / elapsed;
                sample.frames = 0;
                sample.sampledAt = now;
            }
            result.taskbarFrameRates.push_back(sample.rate);
        }
    }
    result.logDirectory = impl_->directory;
    result.sessionFileName = impl_->sessionFileName;
    result.retentionDays = impl_->retentionDays;
    return result;
}

std::string RuntimeLogger::pendingUtf8TailCopy(size_t maxBytes) const {
    if (!impl_ || maxBytes == 0)
        return {};
    std::lock_guard<std::recursive_mutex> lock(impl_->mutex);
    if (impl_->pending.empty())
        return {};
    size_t startIndex = impl_->pending.size();
    size_t total = 0;
    while (startIndex > 0) {
        const size_t entrySize = impl_->pending[startIndex - 1].utf8.size();
        if (total + entrySize > maxBytes && total > 0)
            break;
        total += entrySize;
        --startIndex;
    }
    std::string out;
    out.reserve(total);
    for (size_t i = startIndex; i < impl_->pending.size(); ++i)
        out.append(impl_->pending[i].utf8);
    return out;
}

void recordTaskbarFrame(uintptr_t window, const std::wstring& display, unsigned displayHz) {
    std::lock_guard<std::mutex> lock(frameSamplesMutex);
    auto& sample = frameSamples[window];
    if (sample.rate.display != display || sample.rate.refreshHz != displayHz)
        sample = {};
    sample.rate.display = display;
    sample.rate.refreshHz = displayHz;
    ++sample.frames;
}

void removeTaskbarFrameRate(uintptr_t window) {
    std::lock_guard<std::mutex> lock(frameSamplesMutex);
    frameSamples.erase(window);
}

std::wstring RuntimeLogger::defaultDirectory() {
    DWORD capacity = MAX_PATH;
    for (;;) {
        std::vector<wchar_t> buffer(capacity);
        const DWORD length = GetTempPathW(capacity, buffer.data());
        if (length == 0)
            return {};
        if (length < capacity) {
            std::wstring result(buffer.data(), length);
            while (!result.empty() && (result.back() == L'\\' || result.back() == L'/'))
                result.pop_back();
            if (result.empty())
                return {};
            return result + L"\\QQMusicLyric\\logs";
        }
        if (length >= 32768)
            return {};
        capacity = length + 1;
    }
}

std::wstring RuntimeLogger::legacyDefaultDirectory() {
    PWSTR raw = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &raw)) || !raw)
        return {};
    std::wstring result = raw;
    CoTaskMemFree(raw);
    result += L"\\QQMusicLyric\\logs";
    return result;
}

void writef(const wchar_t* format, ...) {
    try {
        va_list args;
        va_start(args, format);
        const std::wstring message = formatMessage(format, args);
        va_end(args);
        if (RuntimeLogger* logger = g_activeLogger.load(std::memory_order_acquire)) {
            logger->write(message);
        } else if (ForwardSink sink = g_forwardSink.load(std::memory_order_acquire)) {
            sink(message);
        } else {
            OutputDebugStringW(message.c_str());
            OutputDebugStringW(L"\n");
        }
    } catch (...) {
        OutputDebugStringW(L"[logger] format failed\n");
    }
}

void setForwardSink(ForwardSink sink) {
    g_forwardSink.store(sink, std::memory_order_release);
}

} // namespace runtime_log
