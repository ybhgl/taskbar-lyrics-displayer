#pragma once

#include <windows.h>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

namespace ui_watchdog {

struct UiHangInfo {
    const wchar_t* role = L"";
    DWORD threadId = 0;
    HWND hwnd = nullptr;
    ULONGLONG hungMs = 0;
};

// UI 线程按自身生命周期登记派发窗口，role 必须是静态字符串。
// 登记表只保存探测所需的轻量字段，不做任何 Win32 调用。
void registerWindow(HWND hwnd, const wchar_t* role, DWORD threadId);
void unregisterWindow(HWND hwnd);

// 独立线程周期性探测已登记窗口。驱动等外部原因卡死的 UI 线程无法在进程内
// 恢复，判定卡死后由 onHang 在看门狗线程上处理，不能依赖主线程。
class UiHangWatchdog {
public:
    UiHangWatchdog() = default;
    ~UiHangWatchdog();
    UiHangWatchdog(const UiHangWatchdog&) = delete;
    UiHangWatchdog& operator=(const UiHangWatchdog&) = delete;

    bool start(std::function<void(const UiHangInfo&)> onHang);
    void setPaused(bool paused);
    // 退出流程启动后设置总超时：若主线程清理阻塞超过 timeout，则在看门狗线程触发回调兜底终止。
    void armShutdownTimeout(std::chrono::milliseconds timeout,
                            std::function<void(ULONGLONG)> onTimeout);
    void stop();

private:
    void run();

    std::mutex mutex_;
    std::condition_variable wake_;
    bool stopping_ = false;
    bool paused_ = false;
    bool shutdownArmed_ = false;
    ULONGLONG shutdownStartedMs_ = 0;
    ULONGLONG shutdownTimeoutMs_ = 0;
    std::thread worker_;
    std::function<void(const UiHangInfo&)> onHang_;
    std::function<void(ULONGLONG)> onShutdownTimeout_;
};

} // namespace ui_watchdog
