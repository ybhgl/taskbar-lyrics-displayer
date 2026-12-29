#include "monitor/ui_hang_watchdog.h"

#include <algorithm>
#include <chrono>
#include <optional>
#include <system_error>
#include <vector>

namespace ui_watchdog {
namespace {

constexpr auto kProbeInterval = std::chrono::seconds(2);
constexpr UINT kProbeTimeoutMs = 1000;
// 单次等待或单次探测正常不超过 2 秒；任一步骤耗时远超于此，说明期间系统睡眠
// 或进程被调试器挂起，已累计的失败不再连续，需要全部重新计数。
constexpr ULONGLONG kSuspendGapMs = 8000;
constexpr int kMinFailures = 5;
constexpr ULONGLONG kHangThresholdMs = 15000;

struct Entry {
    HWND hwnd = nullptr;
    const wchar_t* role = L"";
    DWORD threadId = 0;
    int failures = 0;
    ULONGLONG firstFailureMs = 0;
};

struct Registry {
    std::mutex mutex;
    std::vector<Entry> entries;
};

Registry& registry() {
    static Registry instance;
    return instance;
}

std::vector<Entry>::iterator findEntry(std::vector<Entry>& entries, HWND hwnd) {
    return std::find_if(entries.begin(), entries.end(),
                        [hwnd](const Entry& entry) { return entry.hwnd == hwnd; });
}

// 推进检查点；返回 true 表示上一检查点以来进程曾被挂起。
bool advanceCheckpoint(ULONGLONG& checkpoint) {
    const ULONGLONG now = GetTickCount64();
    const bool suspended = now - checkpoint > kSuspendGapMs;
    checkpoint = now;
    return suspended;
}

void resetFailures(std::vector<Entry>& entries) {
    for (Entry& entry : entries) {
        entry.failures = 0;
        entry.firstFailureMs = 0;
    }
}

template<class StopRequested>
std::optional<UiHangInfo> probeRegisteredWindows(ULONGLONG& checkpoint, bool resumed,
                                                 StopRequested stopRequested) {
    Registry& reg = registry();
    std::vector<Entry> targets;
    {
        std::lock_guard<std::mutex> lock(reg.mutex);
        if (resumed)
            resetFailures(reg.entries);
        targets = reg.entries;
    }

    for (const Entry& target : targets) {
        // 每个窗口最多阻塞一次探测超时，停止请求需在单次超时内生效。
        if (stopRequested())
            return std::nullopt;
        DWORD_PTR result = 0;
        const bool responded =
            SendMessageTimeoutW(target.hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK,
                                kProbeTimeoutMs, &result) != 0;
        // 探测调用期间被挂起时，其他窗口已累计的失败同样跨越了挂起时间。
        if (advanceCheckpoint(checkpoint)) {
            std::lock_guard<std::mutex> lock(reg.mutex);
            resetFailures(reg.entries);
            continue;
        }
        // 窗口已随线程正常退出时跳过；窗口仍在却无响应才计为一次失败，
        // 不依赖 GetLastError，SMTO_ABORTIFHUNG 命中时同样返回 0。
        if (!responded && !IsWindow(target.hwnd))
            continue;
        const ULONGLONG now = checkpoint;
        std::lock_guard<std::mutex> lock(reg.mutex);
        const auto entry = findEntry(reg.entries, target.hwnd);
        if (entry == reg.entries.end() || entry->threadId != target.threadId)
            continue;
        if (responded) {
            entry->failures = 0;
            entry->firstFailureMs = 0;
            continue;
        }
        if (entry->failures++ == 0)
            entry->firstFailureMs = now;
        const ULONGLONG hungMs = now - entry->firstFailureMs;
        if (entry->failures >= kMinFailures && hungMs >= kHangThresholdMs)
            return UiHangInfo{entry->role, entry->threadId, entry->hwnd, hungMs};
    }
    return std::nullopt;
}

} // namespace

void registerWindow(HWND hwnd, const wchar_t* role, DWORD threadId) {
    if (!hwnd)
        return;
    Registry& reg = registry();
    std::lock_guard<std::mutex> lock(reg.mutex);
    const auto entry = findEntry(reg.entries, hwnd);
    if (entry != reg.entries.end())
        *entry = Entry{hwnd, role ? role : L"", threadId};
    else
        reg.entries.push_back(Entry{hwnd, role ? role : L"", threadId});
}

void unregisterWindow(HWND hwnd) {
    Registry& reg = registry();
    std::lock_guard<std::mutex> lock(reg.mutex);
    const auto entry = findEntry(reg.entries, hwnd);
    if (entry != reg.entries.end())
        reg.entries.erase(entry);
}

UiHangWatchdog::~UiHangWatchdog() {
    stop();
}

bool UiHangWatchdog::start(std::function<void(const UiHangInfo&)> onHang) {
    if (worker_.joinable() || !onHang)
        return false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = false;
        paused_ = false;
        shutdownArmed_ = false;
        shutdownStartedMs_ = 0;
        shutdownTimeoutMs_ = 0;
        onShutdownTimeout_ = nullptr;
    }
    onHang_ = std::move(onHang);
    try {
        worker_ = std::thread([this] { run(); });
    } catch (const std::system_error&) {
        onHang_ = nullptr;
        return false;
    }
    return true;
}

void UiHangWatchdog::setPaused(bool paused) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        // 退出超时已武装时保持看门狗运行，避免息屏/锁屏状态下的退出绕过超时兜底。
        const bool effectivePaused = paused && !shutdownArmed_;
        if (paused_ == effectivePaused)
            return;
        paused_ = effectivePaused;
    }
    wake_.notify_all();
}

void UiHangWatchdog::armShutdownTimeout(std::chrono::milliseconds timeout,
                                        std::function<void(ULONGLONG)> onTimeout) {
    if (!onTimeout || timeout.count() <= 0)
        return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (shutdownArmed_)
            return;
        shutdownArmed_ = true;
        shutdownStartedMs_ = GetTickCount64();
        shutdownTimeoutMs_ = static_cast<ULONGLONG>(timeout.count());
        onShutdownTimeout_ = std::move(onTimeout);
        paused_ = false;
    }
    wake_.notify_all();
}

void UiHangWatchdog::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
        paused_ = false;
        shutdownArmed_ = false;
    }
    wake_.notify_all();
    if (worker_.joinable())
        worker_.join();
}

void UiHangWatchdog::run() {
    ULONGLONG checkpoint = GetTickCount64();
    std::unique_lock<std::mutex> lock(mutex_);
    auto checkShutdownTimeoutLocked = [&]() -> bool {
        if (!shutdownArmed_ || stopping_ || !onShutdownTimeout_)
            return false;
        const ULONGLONG elapsed = GetTickCount64() - shutdownStartedMs_;
        if (elapsed < shutdownTimeoutMs_)
            return false;
        auto callback = onShutdownTimeout_;
        shutdownArmed_ = false;
        lock.unlock();
        callback(elapsed);
        return true;
    };
    for (;;) {
        if (stopping_)
            return;
        if (checkShutdownTimeoutLocked())
            return;
        if (paused_) {
            // 息屏/锁屏挂起期间完全休眠，避免每 2 秒向全部 UI 线程发 WM_NULL 造成待机唤醒。
            wake_.wait(lock, [this] { return stopping_ || !paused_; });
            if (stopping_)
                return;
            checkpoint = GetTickCount64();
            {
                Registry& reg = registry();
                std::lock_guard<std::mutex> regLock(reg.mutex);
                resetFailures(reg.entries);
            }
            continue;
        }
        if (wake_.wait_for(lock, kProbeInterval, [this] { return stopping_ || paused_; }))
            continue;
        if (checkShutdownTimeoutLocked())
            return;
        lock.unlock();
        const bool resumed = advanceCheckpoint(checkpoint);
        const std::optional<UiHangInfo> hung =
            probeRegisteredWindows(checkpoint, resumed, [this] {
                std::lock_guard<std::mutex> stopLock(mutex_);
                return stopping_ || paused_;
            });
        if (hung) {
            // 回调负责结束进程；即使返回也不再继续探测，避免重复处理同一次卡死。
            onHang_(*hung);
            return;
        }
        lock.lock();
    }
}

} // namespace ui_watchdog
