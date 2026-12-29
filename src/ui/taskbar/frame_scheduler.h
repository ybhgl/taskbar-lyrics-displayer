#pragma once

#include <windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace taskbar_detail {

// 优先通过 DisplayConfig 读取显示器真实分数刷新率（如 59.94Hz / 119.88Hz / 143.97Hz），
// 失败时回退到 EnumDisplaySettingsW，避免整数截断在定时器回退路径或分频计算中引入拍频漂移。
inline double queryDisplayRefreshHz(HMONITOR monitor, std::wstring* deviceNameOut = nullptr) {
    if (!monitor)
        return 60.0;
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info))
        return 60.0;
    if (deviceNameOut)
        *deviceNameOut = info.szDevice;

    for (int attempt = 0; attempt < 3; ++attempt) {
        UINT32 pathCount = 0;
        UINT32 modeCount = 0;
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) !=
                ERROR_SUCCESS ||
            pathCount == 0)
            break;
        std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
        const LONG queryStatus = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(),
                                                    &modeCount, modes.data(), nullptr);
        if (queryStatus == ERROR_INSUFFICIENT_BUFFER)
            continue;
        if (queryStatus != ERROR_SUCCESS)
            break;
        for (UINT32 i = 0; i < pathCount; ++i) {
            DISPLAYCONFIG_SOURCE_DEVICE_NAME sourceName{};
            sourceName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            sourceName.header.size = sizeof(sourceName);
            sourceName.header.adapterId = paths[i].sourceInfo.adapterId;
            sourceName.header.id = paths[i].sourceInfo.id;
            if (DisplayConfigGetDeviceInfo(&sourceName.header) != ERROR_SUCCESS)
                continue;
            if (_wcsicmp(sourceName.viewGdiDeviceName, info.szDevice) != 0)
                continue;
            const auto& rate = paths[i].targetInfo.refreshRate;
            if (rate.Numerator > 0 && rate.Denominator > 0) {
                const double hz =
                    static_cast<double>(rate.Numerator) / static_cast<double>(rate.Denominator);
                if (std::isfinite(hz) && hz >= 24.0 && hz <= 1000.0)
                    return hz;
            }
        }
        break;
    }

    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode) &&
        (mode.dmFields & DM_DISPLAYFREQUENCY) && mode.dmDisplayFrequency >= 24) {
        return static_cast<double>(mode.dmDisplayFrequency);
    }
    return 60.0;
}

class FrameScheduler {
public:
    ~FrameScheduler() { stop(); }

    bool start(HWND window, UINT message, double intervalMs, bool alignToVSync = true) {
        stop();
        timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                       TIMER_MODIFY_STATE | SYNCHRONIZE);
        changed_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        stopped_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!timer_ || !changed_ || !stopped_) {
            stop();
            return false;
        }
        intervalMs_.store(std::max(1.0, intervalMs), std::memory_order_release);
        alignToVSync_.store(alignToVSync, std::memory_order_release);
        try {
            worker_ = std::thread([this, window, message] { run(window, message); });
        } catch (const std::system_error&) {
            stop();
            return false;
        }
        return true;
    }

    void setSchedule(double intervalMs, bool alignToVSync) {
        const double clamped = std::max(1.0, intervalMs);
        const bool intervalChanged =
            intervalMs_.exchange(clamped, std::memory_order_acq_rel) != clamped;
        const bool vsyncChanged =
            alignToVSync_.exchange(alignToVSync, std::memory_order_acq_rel) != alignToVSync;
        if ((intervalChanged || vsyncChanged) && changed_)
            SetEvent(changed_);
    }

    void setInterval(double intervalMs) {
        setSchedule(intervalMs, alignToVSync_.load(std::memory_order_acquire));
    }

    void acknowledge() { pending_.store(false, std::memory_order_release); }

    void stop() {
        if (stopped_)
            SetEvent(stopped_);
        if (worker_.joinable())
            worker_.join();
        if (timer_)
            CloseHandle(timer_);
        if (changed_)
            CloseHandle(changed_);
        if (stopped_)
            CloseHandle(stopped_);
        timer_ = changed_ = stopped_ = nullptr;
        pending_.store(false, std::memory_order_release);
    }

private:
    using WaitForCompositorClockFn = DWORD(WINAPI*)(UINT, const HANDLE*, DWORD);
    static constexpr DWORD kStatusGraphicsPresentOccluded = 0xC01E0505u;
    // 目标周期达到低频巡检区间时不挂合成器时钟，避免高刷屏后台线程无效唤醒。
    static constexpr double kVSyncMaxIntervalMs = 45.0;
    static constexpr DWORD kCompositorWaitTimeoutMs = 250;

    static WaitForCompositorClockFn resolveCompositorClock() {
        static WaitForCompositorClockFn fn = []() -> WaitForCompositorClockFn {
            HMODULE dcomp = GetModuleHandleW(L"dcomp.dll");
            if (!dcomp)
                dcomp = LoadLibraryW(L"dcomp.dll");
            if (!dcomp)
                return nullptr;
            return reinterpret_cast<WaitForCompositorClockFn>(
                GetProcAddress(dcomp, "DCompositionWaitForCompositorClock"));
        }();
        return fn;
    }

    void postFrame(HWND window, UINT message) {
        if (!pending_.exchange(true, std::memory_order_acq_rel) &&
            !PostMessageW(window, message, 0, 0)) {
            pending_.store(false, std::memory_order_release);
        }
    }

    void run(HWND window, UINT message) {
        using Clock = std::chrono::steady_clock;
        const WaitForCompositorClockFn waitClock = resolveCompositorClock();
        const HANDLE waitHandles[]{stopped_, changed_};
        const HANDLE timerHandles[]{stopped_, changed_, timer_};

        auto timerNext = Clock::now();
        bool timerAnchored = false;
        Clock::time_point lastClockTick{};
        double observedClockMs = 0.0;
        double accumMs = 0.0;
        int slowClockStreak = 0;
        Clock::time_point timerFallbackUntil{};

        auto resetPacing = [&] {
            timerAnchored = false;
            lastClockTick = {};
            accumMs = 0.0;
            slowClockStreak = 0;
        };

        for (;;) {
            const double targetMs = intervalMs_.load(std::memory_order_acquire);
            const bool wantVSync = alignToVSync_.load(std::memory_order_acquire);
            const auto now = Clock::now();
            const bool inFallback = timerFallbackUntil != Clock::time_point{} &&
                                    now < timerFallbackUntil;
            const bool useCompositorClock =
                waitClock != nullptr && wantVSync && targetMs < kVSyncMaxIntervalMs && !inFallback;

            if (useCompositorClock) {
                timerAnchored = false;
                const DWORD result = waitClock(2, waitHandles, kCompositorWaitTimeoutMs);
                if (result == WAIT_OBJECT_0)
                    return;
                if (result == WAIT_OBJECT_0 + 1) {
                    timerFallbackUntil = {};
                    resetPacing();
                    continue;
                }
                if (result != WAIT_OBJECT_0 + 2) {
                    // 息屏遮挡（STATUS_GRAPHICS_PRESENT_OCCLUDED）、远程断开或超时时
                    // 立即退避到定时器模式，防止紧循环占满 CPU。
                    timerFallbackUntil = Clock::now() + std::chrono::seconds(2);
                    resetPacing();
                    continue;
                }

                const auto tickNow = Clock::now();
                double dtMs = 0.0;
                if (lastClockTick != Clock::time_point{}) {
                    dtMs = std::chrono::duration<double, std::milli>(tickNow - lastClockTick).count();
                    if (dtMs >= 1.0 && dtMs <= 100.0) {
                        observedClockMs =
                            observedClockMs > 0.0 ? (observedClockMs * 0.8 + dtMs * 0.2) : dtMs;
                    }
                }
                lastClockTick = tickNow;

                // 多屏异刷保护：主合成器时钟显著慢于当前窗口目标刷新率时（如 60Hz 主屏 +
                // 144Hz 副屏跟随刷新率），切回精确分数刷新率的高精度定时器避免被锁低帧率。
                if (observedClockMs > 0.0 && observedClockMs > targetMs * 1.25) {
                    if (++slowClockStreak >= 4) {
                        timerFallbackUntil = tickNow + std::chrono::seconds(5);
                        resetPacing();
                        postFrame(window, message);
                        continue;
                    }
                } else {
                    slowClockStreak = 0;
                }

                const double clockStepMs = observedClockMs > 1.0 ? observedClockMs : targetMs;
                if (targetMs <= clockStepMs * 1.05) {
                    // 原生刷新率（或略快于合成器时钟）：每个 VSync 节拍发一帧。
                    accumMs = 0.0;
                    postFrame(window, message);
                } else {
                    // 向下分频（如 144Hz 跑 60fps/30fps，或 144Hz 主屏带 60Hz 副屏）：
                    // 用相位累加器对齐到最接近目标周期的 VSync 边沿。
                    accumMs = std::min(accumMs + (dtMs > 0.0 ? dtMs : clockStepMs), targetMs * 2.0);
                    if (dtMs == 0.0 || accumMs + 0.45 * clockStepMs >= targetMs) {
                        accumMs = std::max(-0.5 * clockStepMs, accumMs - targetMs);
                        postFrame(window, message);
                    }
                }
                continue;
            }

            // 高精度等待定时器路径（Windows 10、低频巡检或异刷/遮挡回退）。
            const auto period = std::chrono::duration_cast<Clock::duration>(
                std::chrono::duration<double, std::milli>(targetMs));
            if (!timerAnchored) {
                timerNext = now + period;
                timerAnchored = true;
            } else {
                timerNext += period;
                if (timerNext <= now)
                    timerNext = now + period;
            }
            LARGE_INTEGER due{};
            due.QuadPart = -std::max<LONGLONG>(
                1, std::chrono::duration_cast<std::chrono::nanoseconds>(timerNext - now).count() /
                       100);
            if (!SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE))
                return;
            const DWORD result = WaitForMultipleObjects(3, timerHandles, FALSE, INFINITE);
            if (result == WAIT_OBJECT_0 + 1) {
                timerFallbackUntil = {};
                resetPacing();
                continue;
            }
            if (result != WAIT_OBJECT_0 + 2)
                return;
            postFrame(window, message);
        }
    }

    HANDLE timer_ = nullptr;
    HANDLE changed_ = nullptr;
    HANDLE stopped_ = nullptr;
    std::thread worker_;
    std::atomic<double> intervalMs_{33.0};
    std::atomic<bool> alignToVSync_{true};
    std::atomic<bool> pending_{false};
};

} // namespace taskbar_detail
