#include "media/smtc_host_process.h"

#include "diagnostics/crash_dump.h"
#include "diagnostics/self_healing.h"
#include "logging/runtime_logger.h"
#include "util/text_encoding.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <system_error>

namespace {

constexpr DWORD kInitialRestartDelayMs = 1000;
constexpr DWORD kMaxRestartDelayMs = 30000;
// 子进程连续运行超过该时长视为已恢复稳定，下次重启间隔回到初始值。
constexpr ULONGLONG kStableRunMs = 60000;
constexpr DWORD kGracefulExitWaitMs = 3000;
// 子进程冻结时命令只会堆积；单条命令仅几十字节，正常运行时队列几乎总是空的。
constexpr size_t kMaxQueuedCommands = 64;

std::wstring executablePath() {
    std::wstring path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size())
        return {};
    path.resize(length);
    return path;
}

void closeHandle(HANDLE& handle) {
    if (handle) {
        CloseHandle(handle);
        handle = nullptr;
    }
}

std::wstring handleArgument(HANDLE handle) {
    return std::to_wstring(static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(handle)));
}

} // namespace

SmtcHostProcess::~SmtcHostProcess() {
    stop();
}

void SmtcHostProcess::start(Callbacks callbacks) {
    if (thread_.joinable())
        return;
    callbacks_ = std::move(callbacks);
    stopping_ = false;
    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stopEvent_) {
        runtime_log::writef(L"[smtc-host] start failed: stop event error=%lu", GetLastError());
        return;
    }
    // 主进程退出或被看门狗强制结束时，作业关闭会连带结束子进程。
    job_ = CreateJobObjectW(nullptr, nullptr);
    if (job_) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags =
            JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
        if (!SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &limits,
                                     sizeof(limits))) {
            runtime_log::writef(L"[smtc-host] job limit failed error=%lu", GetLastError());
            closeHandle(job_);
        }
    } else {
        runtime_log::writef(L"[smtc-host] job create failed error=%lu", GetLastError());
    }
    thread_ = std::thread([this] { run(); });
}

void SmtcHostProcess::stop() {
    if (!thread_.joinable())
        return;
    stopping_ = true;
    SetEvent(stopEvent_);
    {
        // 写线程随即关闭命令管道，子进程读到管道结束后自行退出；写线程若正被冻结的
        // 子进程阻塞，由下面的强制结束解除。
        std::lock_guard<std::mutex> lock(queueMutex_);
        accepting_ = false;
        queue_.clear();
    }
    queueCv_.notify_all();
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (process_ && WaitForSingleObject(process_, kGracefulExitWaitMs) != WAIT_OBJECT_0)
            TerminateProcess(process_, 1);
    }
    thread_.join();
    closeHandle(job_);
    closeHandle(stopEvent_);
}

bool SmtcHostProcess::send(smtc_ipc::Writer& message) {
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        if (!accepting_)
            return false;
        if (queue_.size() >= kMaxQueuedCommands) {
            commandOverflowCount_.fetch_add(1, std::memory_order_relaxed);
            if (!overflowLogged_) {
                overflowLogged_ = true;
                runtime_log::writef(L"[smtc-host] command queue full, dropping commands until "
                                    L"host restarts");
            }
            return false;
        }
        queue_.push_back(message.frame());
    }
    queueCv_.notify_one();
    return true;
}

SmtcHostDiagnostics SmtcHostProcess::diagnostics() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    SmtcHostDiagnostics out = diag_;
    out.commandOverflowCount = commandOverflowCount_.load(std::memory_order_relaxed);
    return out;
}

void SmtcHostProcess::writeCommands(HANDLE pipe) {
    for (;;) {
        std::vector<uint8_t> frame;
        {
            std::unique_lock<std::mutex> lock(queueMutex_);
            queueCv_.wait(lock, [this] { return !accepting_ || !queue_.empty(); });
            if (!accepting_)
                break;
            frame = std::move(queue_.front());
            queue_.pop_front();
        }
        if (!smtc_ipc::writeFrame(pipe, frame)) {
            const DWORD error = GetLastError();
            {
                std::lock_guard<std::mutex> lock(queueMutex_);
                accepting_ = false;
                queue_.clear();
            }
            runtime_log::writef(L"[smtc-host] command pipe write failed error=%lu", error);
            break;
        }
    }
    CloseHandle(pipe);
}

void SmtcHostProcess::disconnect() {
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        accepting_ = false;
        queue_.clear();
    }
    queueCv_.notify_all();
    if (writer_.joinable())
        writer_.join();
}

bool SmtcHostProcess::launch() {
    const std::wstring executable = executablePath();
    if (executable.empty()) {
        runtime_log::writef(L"[smtc-host] launch failed: executable path unavailable");
        return false;
    }

    SECURITY_ATTRIBUTES inheritable{};
    inheritable.nLength = static_cast<DWORD>(sizeof(inheritable));
    inheritable.bInheritHandle = TRUE;
    HANDLE commandRead = nullptr;
    HANDLE commandWrite = nullptr;
    HANDLE eventRead = nullptr;
    HANDLE eventWrite = nullptr;
    const auto closeAll = [&] {
        closeHandle(commandRead);
        closeHandle(commandWrite);
        closeHandle(eventRead);
        closeHandle(eventWrite);
    };
    if (!CreatePipe(&commandRead, &commandWrite, &inheritable, 0) ||
        !CreatePipe(&eventRead, &eventWrite, &inheritable, 0) ||
        !SetHandleInformation(commandWrite, HANDLE_FLAG_INHERIT, 0) ||
        !SetHandleInformation(eventRead, HANDLE_FLAG_INHERIT, 0)) {
        runtime_log::writef(L"[smtc-host] launch failed: pipe error=%lu", GetLastError());
        closeAll();
        return false;
    }

    // 只把子进程使用的两端管道交给它，不继承主进程的其他可继承句柄。
    HANDLE inherited[] = {commandRead, eventWrite};
    SIZE_T attributeBytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeBytes);
    std::vector<uint8_t> attributeBuffer(attributeBytes);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributeBuffer.data());
    if (attributeBuffer.empty() ||
        !InitializeProcThreadAttributeList(attributes, 1, 0, &attributeBytes)) {
        runtime_log::writef(L"[smtc-host] launch failed: attribute list error=%lu", GetLastError());
        closeAll();
        return false;
    }
    if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited,
                                   sizeof(inherited), nullptr, nullptr)) {
        runtime_log::writef(L"[smtc-host] launch failed: handle list error=%lu", GetLastError());
        DeleteProcThreadAttributeList(attributes);
        closeAll();
        return false;
    }

    std::wstring commandLine = L"\"" + executable + L"\" --smtc-host " +
                               handleArgument(commandRead) + L" " + handleArgument(eventWrite);
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.lpAttributeList = attributes;
    PROCESS_INFORMATION info{};
    const BOOL created = CreateProcessW(
        executable.c_str(), commandLine.data(), nullptr, nullptr, TRUE,
        EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr,
        &startup.StartupInfo, &info);
    const DWORD createError = GetLastError();
    DeleteProcThreadAttributeList(attributes);
    closeHandle(commandRead);
    closeHandle(eventWrite);
    if (!created) {
        runtime_log::writef(L"[smtc-host] launch failed: create process error=%lu", createError);
        closeAll();
        return false;
    }
    if (job_ && !AssignProcessToJobObject(job_, info.hProcess))
        runtime_log::writef(L"[smtc-host] assign job failed error=%lu", GetLastError());
    ResumeThread(info.hThread);
    CloseHandle(info.hThread);

    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        process_ = info.hProcess;
        diag_.running = true;
        diag_.pid = info.dwProcessId;
    }
    eventRead_ = eventRead;
    bool connected = false;
    {
        // 与 stop() 互斥：停止已开始时不再接收命令，立即结束刚创建的子进程。
        std::lock_guard<std::mutex> lock(queueMutex_);
        if (!stopping_) {
            accepting_ = true;
            overflowLogged_ = false;
            queue_.clear();
            connected = true;
        }
    }
    if (connected) {
        try {
            writer_ = std::thread([this, commandWrite] { writeCommands(commandWrite); });
        } catch (const std::system_error&) {
            runtime_log::writef(L"[smtc-host] command writer start failed");
            std::lock_guard<std::mutex> lock(queueMutex_);
            accepting_ = false;
            connected = false;
        }
    }
    if (!connected) {
        TerminateProcess(info.hProcess, 1);
        closeHandle(commandWrite);
    }
    runtime_log::writef(L"[smtc-host] launched pid=%lu", info.dwProcessId);
    return true;
}

void SmtcHostProcess::run() {
    DWORD restartDelayMs = kInitialRestartDelayMs;
    unsigned restarts = 0;
    while (!stopping_) {
        if (launch()) {
            const ULONGLONG launchedAt = GetTickCount64();
            if (callbacks_.onLaunched)
                callbacks_.onLaunched();
            bool protocolError = false;
            smtc_ipc::MessageType type{};
            std::vector<uint8_t> payload;
            while (smtc_ipc::readFrame(eventRead_, type, payload)) {
                if (!callbacks_.onMessage || !callbacks_.onMessage(type, payload)) {
                    protocolError = true;
                    break;
                }
            }

            HANDLE process = nullptr;
            {
                std::lock_guard<std::mutex> lock(stateMutex_);
                process = process_;
            }
            if (protocolError) {
                runtime_log::writef(L"[smtc-host] malformed message type=%u, terminating",
                                    static_cast<unsigned>(type));
                TerminateProcess(process, 1);
            }
            if (WaitForSingleObject(process, kGracefulExitWaitMs) != WAIT_OBJECT_0) {
                TerminateProcess(process, 1);
                WaitForSingleObject(process, kGracefulExitWaitMs);
            }
            DWORD exitCode = 0;
            GetExitCodeProcess(process, &exitCode);
            // 子进程已结束，写线程即使阻塞在写入上也已返回失败，可以等待它退出。
            disconnect();
            closeHandle(eventRead_);
            const ULONGLONG uptimeMs = GetTickCount64() - launchedAt;
            {
                std::lock_guard<std::mutex> lock(stateMutex_);
                closeHandle(process_);
                diag_.running = false;
                diag_.pid = 0;
                diag_.lastExitCode = exitCode;
                diag_.lastUptimeMs = uptimeMs;
            }
            if (stopping_) {
                runtime_log::writef(L"[smtc-host] stopped exit-code=0x%08lX", exitCode);
                break;
            }
            if (uptimeMs >= kStableRunMs)
                restartDelayMs = kInitialRestartDelayMs;
            ++restarts;
            {
                std::lock_guard<std::mutex> lock(stateMutex_);
                diag_.restartCount = restarts;
            }
            char detailBuf[160]{};
            std::snprintf(detailBuf, sizeof(detailBuf),
                          "exit=0x%08lX uptime=%llums restarts=%u retry_in=%lums%s", exitCode,
                          static_cast<unsigned long long>(uptimeMs), restarts, restartDelayMs,
                          protocolError ? " protocol_error=1" : "");
            diagnostics::self_healing::record(diagnostics::HealingCategory::SmtcHostRestart,
                                              diagnostics::HealingOutcome::Recovered,
                                              "schedule_restart", detailBuf);
            if (const auto cfgDir = diagnostics::crash_dump::installedConfigDir();
                !cfgDir.empty()) {
                if (const auto crashRec = diagnostics::consumeLastCrashRecord(
                        diagnostics::crash_dump::smtcCrashRecordPath(cfgDir))) {
                    const std::string crashSummary =
                        diagnostics::formatCrashRecordSummary(*crashRec);
                    diagnostics::self_healing::record(
                        diagnostics::HealingCategory::NativeCrash,
                        crashRec->dumpWritten ? diagnostics::HealingOutcome::Degraded
                                              : diagnostics::HealingOutcome::Failed,
                        "smtc_host_native_crash", crashSummary);
                    diagnostics::crash_dump::pruneDumps(
                        diagnostics::crash_dump::crashesDirectory(cfgDir));
                    runtime_log::writef(L"[crash] smtc-host native crash detected %s",
                                        text_encoding::toWide(crashSummary).c_str());
                }
            }
            runtime_log::writef(
                L"[smtc-host] exited code=0x%08lX uptime=%llums restarts=%u restart-in=%lums",
                exitCode, static_cast<unsigned long long>(uptimeMs), restarts, restartDelayMs);
        } else {
            diagnostics::self_healing::record(diagnostics::HealingCategory::SmtcHostRestart,
                                              diagnostics::HealingOutcome::Failed, "launch_retry",
                                              "retry_in=" + std::to_string(restartDelayMs) + "ms");
            runtime_log::writef(L"[smtc-host] launch retry-in=%lums", restartDelayMs);
        }
        if (WaitForSingleObject(stopEvent_, restartDelayMs) == WAIT_OBJECT_0)
            break;
        restartDelayMs = std::min(restartDelayMs * 2, kMaxRestartDelayMs);
    }
}
