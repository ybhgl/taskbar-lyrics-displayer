#include "media/kugou_timeline_runner.h"

#include "logging/runtime_logger.h"
#include "plugins/kugou/kugou_timeline_protocol.h"

#include <algorithm>
#include <cstdlib>
#include <system_error>
#include <utility>
#include <vector>

namespace {

constexpr DWORD kInitialRestartDelayMs = 2000;
constexpr DWORD kMaxRestartDelayMs = 60000;
// 插件连续运行超过该时长视为已恢复稳定，下次重启间隔回到初始值。
constexpr ULONGLONG kStableRunMs = 60000;
constexpr DWORD kStopWaitMs = 2000;
// 进度与基准外推值相差超过该阈值时视为跳变，唤醒轮询线程重新回报。
constexpr int64_t kJumpThresholdMs = 400;
constexpr ULONGLONG kMinWakeIntervalMs = 250;
// 相邻两帧的进度增量不超过帧间隔加该容差时视为正常前进；酷狗进度字段约每 50 毫秒更新一次。
constexpr int64_t kSettledToleranceMs = 150;

const wchar_t* stateName(KugouTimelineState state) noexcept {
    switch (state) {
    case KugouTimelineState::Disabled:
        return L"disabled";
    case KugouTimelineState::Waiting:
        return L"waiting";
    case KugouTimelineState::Searching:
        return L"searching";
    case KugouTimelineState::Attached:
        return L"attached";
    case KugouTimelineState::Unsupported:
        return L"unsupported";
    default:
        return L"failed";
    }
}

bool readAll(HANDLE pipe, void* buffer, size_t size) {
    auto* out = static_cast<uint8_t*>(buffer);
    size_t received = 0;
    while (received < size) {
        DWORD chunk = 0;
        if (!ReadFile(pipe, out + received, static_cast<DWORD>(size - received), &chunk,
                      nullptr) ||
            chunk == 0)
            return false;
        received += chunk;
    }
    return true;
}

void closeHandle(HANDLE& handle) {
    if (handle) {
        CloseHandle(handle);
        handle = nullptr;
    }
}

} // namespace

KugouTimelineRunner::KugouTimelineRunner(std::function<void()> onChanged)
    : onChanged_(std::move(onChanged)), restartDelayMs_(kInitialRestartDelayMs) {}

KugouTimelineRunner::~KugouTimelineRunner() {
    stop();
}

void KugouTimelineRunner::update(const std::wstring& executablePath, bool active) {
    bool exited = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        exited = readerExited_;
    }
    if (process_ && exited) {
        DWORD exitCode = 0;
        WaitForSingleObject(process_, kStopWaitMs);
        GetExitCodeProcess(process_, &exitCode);
        const ULONGLONG now = GetTickCount64();
        const ULONGLONG uptimeMs = now - launchedAtMs_;
        runtime_log::writef(L"[kugou-timeline] plugin exited pid=%lu code=%lu uptime=%llums",
                            processId_, exitCode, static_cast<unsigned long long>(uptimeMs));
        stopProcess();
        if (uptimeMs >= kStableRunMs)
            restartDelayMs_ = kInitialRestartDelayMs;
        nextLaunchAtMs_ = now + restartDelayMs_;
        restartDelayMs_ = std::min(restartDelayMs_ * 2, kMaxRestartDelayMs);
        setState(KugouTimelineState::Failed);
    }

    if (executablePath.empty() || !active) {
        if (process_) {
            runtime_log::writef(L"[kugou-timeline] plugin stopped pid=%lu reason=%s", processId_,
                                executablePath.empty() ? L"disabled" : L"session-inactive");
            stopProcess();
        }
        nextLaunchAtMs_ = 0;
        restartDelayMs_ = kInitialRestartDelayMs;
        setState(executablePath.empty() ? KugouTimelineState::Disabled
                                        : KugouTimelineState::Waiting);
        return;
    }
    if (process_ && executablePath != launchedPath_) {
        runtime_log::writef(L"[kugou-timeline] plugin stopped pid=%lu reason=path-changed",
                            processId_);
        stopProcess();
    }
    if (process_ || GetTickCount64() < nextLaunchAtMs_)
        return;
    if (!launch(executablePath)) {
        nextLaunchAtMs_ = GetTickCount64() + restartDelayMs_;
        restartDelayMs_ = std::min(restartDelayMs_ * 2, kMaxRestartDelayMs);
        setState(KugouTimelineState::Failed);
    }
}

KugouTimelineState KugouTimelineRunner::state() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_;
}

std::optional<KugouTimelineRunner::Sample> KugouTimelineRunner::sample() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_ != KugouTimelineState::Attached)
        return std::nullopt;
    return latest_;
}

void KugouTimelineRunner::markReported(const Sample& reported, bool playing) {
    std::lock_guard<std::mutex> lock(mutex_);
    reported_ = reported;
    reportedPlaying_ = playing;
}

void KugouTimelineRunner::stop() {
    if (process_)
        runtime_log::writef(L"[kugou-timeline] plugin stopped pid=%lu reason=host-exit",
                            processId_);
    stopProcess();
    setState(KugouTimelineState::Disabled);
}

void KugouTimelineRunner::setState(KugouTimelineState state) {
    std::lock_guard<std::mutex> lock(mutex_);
    state_ = state;
}

bool KugouTimelineRunner::jumpedLocked(const Sample& sample) const {
    if (!reported_ || sample.durationMs != reported_->durationMs)
        return true;
    const int64_t elapsed =
        reportedPlaying_ ? std::max<int64_t>(0, sample.sampleUtcMs - reported_->sampleUtcMs) : 0;
    return std::llabs(sample.positionMs - (reported_->positionMs + elapsed)) > kJumpThresholdMs;
}

bool KugouTimelineRunner::launch(const std::wstring& executablePath) {
    if (GetFileAttributesW(executablePath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        runtime_log::writef(L"[kugou-timeline] launch failed: plugin missing path=%s",
                            executablePath.c_str());
        return false;
    }
    SECURITY_ATTRIBUTES inheritable{};
    inheritable.nLength = static_cast<DWORD>(sizeof(inheritable));
    inheritable.bInheritHandle = TRUE;
    HANDLE readEnd = nullptr;
    HANDLE writeEnd = nullptr;
    if (!CreatePipe(&readEnd, &writeEnd, &inheritable, 0) ||
        !SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0)) {
        runtime_log::writef(L"[kugou-timeline] launch failed: pipe error=%lu", GetLastError());
        closeHandle(readEnd);
        closeHandle(writeEnd);
        return false;
    }

    // 只把管道写端交给插件，不继承子进程的其他可继承句柄。
    HANDLE inherited[] = {writeEnd};
    SIZE_T attributeBytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeBytes);
    std::vector<uint8_t> attributeBuffer(attributeBytes);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributeBuffer.data());
    if (attributeBuffer.empty() ||
        !InitializeProcThreadAttributeList(attributes, 1, 0, &attributeBytes)) {
        runtime_log::writef(L"[kugou-timeline] launch failed: attribute list error=%lu",
                            GetLastError());
        closeHandle(readEnd);
        closeHandle(writeEnd);
        return false;
    }
    if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited,
                                   sizeof(inherited), nullptr, nullptr)) {
        runtime_log::writef(L"[kugou-timeline] launch failed: handle list error=%lu",
                            GetLastError());
        DeleteProcThreadAttributeList(attributes);
        closeHandle(readEnd);
        closeHandle(writeEnd);
        return false;
    }

    std::wstring commandLine = L"\"" + executablePath + L"\"";
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdOutput = writeEnd;
    startup.lpAttributeList = attributes;
    PROCESS_INFORMATION info{};
    const BOOL created = CreateProcessW(
        executablePath.c_str(), commandLine.data(), nullptr, nullptr, TRUE,
        EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, nullptr,
        nullptr, &startup.StartupInfo, &info);
    const DWORD createError = GetLastError();
    DeleteProcThreadAttributeList(attributes);
    // 子进程已持有写端副本；关闭本端后，插件退出时读取立即结束。
    closeHandle(writeEnd);
    if (!created) {
        runtime_log::writef(L"[kugou-timeline] launch failed: create process error=%lu",
                            createError);
        closeHandle(readEnd);
        return false;
    }
    CloseHandle(info.hThread);

    {
        std::lock_guard<std::mutex> lock(mutex_);
        readerExited_ = false;
        latest_.reset();
        reported_.reset();
        state_ = KugouTimelineState::Searching;
    }
    process_ = info.hProcess;
    pipe_ = readEnd;
    processId_ = info.dwProcessId;
    launchedPath_ = executablePath;
    launchedAtMs_ = GetTickCount64();
    try {
        reader_ = std::thread([this, readEnd] { readFrames(readEnd); });
    } catch (const std::system_error&) {
        runtime_log::writef(L"[kugou-timeline] launch failed: reader thread start failed");
        stopProcess();
        return false;
    }
    runtime_log::writef(L"[kugou-timeline] plugin launched pid=%lu", processId_);
    return true;
}

void KugouTimelineRunner::stopProcess() {
    if (process_) {
        TerminateProcess(process_, 0);
        WaitForSingleObject(process_, kStopWaitMs);
    }
    if (reader_.joinable()) {
        // 插件已结束时读取会因管道断开立即返回；仍未结束时取消阻塞的同步读取。
        CancelSynchronousIo(reader_.native_handle());
        reader_.join();
    }
    closeHandle(pipe_);
    closeHandle(process_);
    processId_ = 0;
    launchedPath_.clear();
    std::lock_guard<std::mutex> lock(mutex_);
    readerExited_ = false;
    latest_.reset();
    reported_.reset();
}

void KugouTimelineRunner::readFrames(HANDLE pipe) {
    using kugou_timeline::Frame;
    using kugou_timeline::FrameState;
    for (;;) {
        Frame frame{};
        if (!readAll(pipe, &frame, sizeof(frame)))
            break;
        if (frame.magic != kugou_timeline::kFrameMagic ||
            frame.version != kugou_timeline::kProtocolVersion ||
            frame.state > static_cast<uint16_t>(FrameState::Unsupported)) {
            runtime_log::writef(L"[kugou-timeline] malformed frame version=%u state=%u",
                                static_cast<unsigned>(frame.version),
                                static_cast<unsigned>(frame.state));
            break;
        }
        const auto frameState = static_cast<FrameState>(frame.state);
        const KugouTimelineState next = frameState == FrameState::Attached
                                            ? KugouTimelineState::Attached
                                        : frameState == FrameState::Unsupported
                                            ? KugouTimelineState::Unsupported
                                            : KugouTimelineState::Searching;
        bool wake = false;
        bool stateChanged = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stateChanged = next != state_;
            state_ = next;
            if (next == KugouTimelineState::Attached) {
                Sample sample{frame.positionMs, frame.durationMs, frame.sampleUtcMs};
                if (latest_) {
                    const int64_t elapsed = sample.sampleUtcMs - latest_->sampleUtcMs;
                    const int64_t moved = sample.positionMs - latest_->positionMs;
                    sample.settled = sample.durationMs == latest_->durationMs && moved > 0 &&
                                     moved <= elapsed + kSettledToleranceMs;
                }
                latest_ = sample;
                const ULONGLONG now = GetTickCount64();
                // 播放中进度字段停住或刚跳变时不唤醒：主进程适配器此时沿用当前锚点，
                // 等字段恢复前进后再按一次跳变回报；暂停中的拖动仍立即回报。
                const bool reportable = sample.settled || !reportedPlaying_;
                if (stateChanged || (reportable && jumpedLocked(sample) &&
                                     now - lastWakeMs_ >= kMinWakeIntervalMs)) {
                    lastWakeMs_ = now;
                    wake = true;
                }
            } else {
                latest_.reset();
                wake = stateChanged;
            }
        }
        if (stateChanged)
            runtime_log::writef(L"[kugou-timeline] state=%s kugou-pid=%lu", stateName(next),
                                static_cast<unsigned long>(frame.processId));
        if (wake && onChanged_)
            onChanged_();
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        readerExited_ = true;
        latest_.reset();
    }
    if (onChanged_)
        onChanged_();
}
