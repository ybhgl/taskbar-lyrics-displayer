#include "app/application_internal.h"
#include "app/application.h"
#include "diagnostics/crash_dump.h"
#include "diagnostics/self_healing.h"
#include "graphics/gdiplus_runtime.h"
#include "logging/ui_timing.h"
#include "media/smtc_host.h"
#include "ui/dock_backdrop.h"
#include "util/process_elevation.h"
#include "util/text_encoding.h"
#include <objbase.h>
#include <shellapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cwctype>
#include <mutex>
#include <string>
namespace lyrics_app {
namespace {
// 同一进程在显示线程卡死自动重启后的这段时间内再次卡死时，不再继续重启。
constexpr ULONGLONG kRepeatedUiHangWindowMs = 5 * 60 * 1000;
// 卡死重启的新进程最多等待旧进程退出这么久，超时说明旧进程无法结束。
constexpr DWORD kUiHangRestartParentWaitMs = 15000;
// 退出清理总超时：避免主线程在后台线程/外部 COM 调用中无限阻塞，留下托盘或僵尸进程。
constexpr auto kShutdownTimeout = std::chrono::seconds(10);

std::wstring currentExecutablePath() {
    std::wstring executable(32768, L'\0');
    const DWORD length =
        GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    if (length == 0 || length >= executable.size())
        return {};
    executable.resize(length);
    return executable;
}

// 只负责拉起等待当前进程退出的新实例，不显示界面，可在看门狗线程调用。
DWORD launchRestartProcess(const std::wstring& executable, bool afterUiHang) {
    std::wstring commandLine =
        L"\"" + executable + L"\" --restart-parent " + std::to_wstring(GetCurrentProcessId());
    if (afterUiHang)
        commandLine += L" --after-ui-hang";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(executable.c_str(), commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        nullptr, &startup, &process))
        return GetLastError();
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return ERROR_SUCCESS;
}

// 以管理员权限（UAC 提权）拉起等待当前进程退出的新实例；用户取消 UAC 时返回 ERROR_CANCELLED。
DWORD launchElevatedRestartProcess(const std::wstring& executable) {
    std::wstring parameters = L"--restart-parent " + std::to_wstring(GetCurrentProcessId());
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    info.lpVerb = L"runas";
    info.lpFile = executable.c_str();
    info.lpParameters = parameters.c_str();
    info.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&info))
        return GetLastError();
    if (info.hProcess)
        CloseHandle(info.hProcess);
    return ERROR_SUCCESS;
}
} // namespace

App::~App() {
    // 初始化失败时不会经过 requestQuit；析构阶段的卡死同样只结束进程、不重启。
    shutdownRequested_ = true;
    shutdownStage_.store(L"dtor-diagnostic-threads", std::memory_order_release);
    diagnosticExportThreads_.stopAndJoin();
    shutdownStage_.store(L"dtor-cache-threads", std::memory_order_release);
    joinCacheThreads();
    startupUpdateCheck_.reset();
    // 显示线程可能仍读取频谱原子快照；必须在采样器等成员析构前停止宿主。
    shutdownStage_.store(L"dtor-destroy-taskbar", std::memory_order_release);
    destroyTaskbar();
    // 切歌弹窗线程与宿主线程一样纳入看门狗，必须在看门狗停止前结束。
    shutdownStage_.store(L"dtor-destroy-song-toast", std::memory_order_release);
    songToast_.reset();
    // 电池轮询线程先于应用消息窗口结束（避免向已销毁窗口投递结果）；提醒弹窗同样纳入看门狗。
    batteryStatusMonitor_.reset();
    batteryAlertToast_.reset();
    batteryAlertDialog_.reset();
    batteryPollDialog_.reset();
    if (appMessageHwnd_)
        DestroyWindow(std::exchange(appMessageHwnd_, nullptr));
    // 宿主销毁同样可能卡在显示线程上，看门狗需要覆盖到这一步之后再停止。
    uiHangWatchdog_.stop();
}

void App::restartApplication() {
    if (shutdownRequested_)
        return;
    const std::wstring executable = currentExecutablePath();
    if (executable.empty()) {
        message_dialog::showModal(GetModuleHandleW(nullptr), trayHwnd, L"重启应用",
                                  L"无法获取应用路径，重启失败。", L"确定");
        return;
    }
    if (const DWORD error = launchRestartProcess(executable, false); error != ERROR_SUCCESS) {
        runtime_log::writef(L"[lifecycle] restart failed error=%lu", error);
        message_dialog::showModal(GetModuleHandleW(nullptr), trayHwnd, L"重启应用",
                                  L"无法启动应用，重启失败。", L"确定");
        return;
    }
    runtimeLogger_.write(L"[lifecycle] restart requested");
    requestQuit();
}

void App::restartApplicationElevated() {
    if (shutdownRequested_)
        return;
    if (process_elevation::isElevated()) {
        restartApplication();
        return;
    }
    const std::wstring executable = currentExecutablePath();
    if (executable.empty()) {
        message_dialog::showModal(GetModuleHandleW(nullptr), trayHwnd, L"以管理员权限启动",
                                  L"无法获取应用路径，重启失败。", L"确定");
        return;
    }
    const DWORD error = launchElevatedRestartProcess(executable);
    if (error == ERROR_CANCELLED) {
        runtimeLogger_.write(L"[lifecycle] elevated restart cancelled");
        return;
    }
    if (error != ERROR_SUCCESS) {
        runtimeLogger_.writef(L"[lifecycle] elevated restart failed error=%lu", error);
        message_dialog::showModal(GetModuleHandleW(nullptr), trayHwnd, L"以管理员权限启动",
                                  L"无法以管理员权限启动应用，重启失败。", L"确定");
        return;
    }
    runtimeLogger_.write(L"[lifecycle] elevated restart requested");
    requestQuit();
}

void App::onUiThreadHung(const ui_watchdog::UiHangInfo& info) {
    // 运行在看门狗线程：卡死的显示线程无法在进程内恢复，主线程也可能正同步
    // 等待它，因此只访问日志器和启动后不再变化的字段，直接结束进程，不走析构。
    const bool quitting = shutdownRequested_.load();
    runtimeLogger_.writef(
        L"[watchdog] ui-thread-hung role=%s tid=%lu hwnd=%p hung=%llums quitting=%d "
        L"after-hang=%d",
        info.role, static_cast<unsigned long>(info.threadId), info.hwnd,
        static_cast<unsigned long long>(info.hungMs), quitting ? 1 : 0,
        startedAfterUiHang_ ? 1 : 0);
    if (quitting) {
        runtimeLogger_.flushSync();
        TerminateProcess(GetCurrentProcess(), 1);
        return;
    }
    const auto hangDump =
        diagnostics::crash_dump::writeHangDump(std::filesystem::path(crashesDir_), info.threadId);
    runtimeLogger_.writef(L"[watchdog] hang-dump written=%d file=%s", hangDump.ok ? 1 : 0,
                          hangDump.ok ? text_encoding::toWide(hangDump.fileName).c_str() : L"none");
    if (startedAfterUiHang_ && GetTickCount64() - startedTickMs_ < kRepeatedUiHangWindowMs) {
        diagnostics::LastHangRecord record;
        record.role = info.role ? text_encoding::toUtf8(info.role) : "unknown";
        record.threadId = info.threadId;
        record.hungMs = info.hungMs;
        record.restartLaunched = false;
        record.suppressed = true;
        record.dumpFileName = hangDump.fileName;
        record.dumpWritten = hangDump.ok;
        diagnostics::writeLastHangRecord(std::filesystem::path(recoveryRecordPath_), record);
        runtimeLogger_.write(L"[watchdog] restart suppressed: repeated hang within 5m");
        runtimeLogger_.flushSync();
        TerminateProcess(GetCurrentProcess(), 1);
        return;
    }
    const std::wstring executable = currentExecutablePath();
    bool restartLaunched = false;
    if (executable.empty()) {
        runtimeLogger_.write(L"[watchdog] restart failed: executable path unavailable");
    } else if (const DWORD error = launchRestartProcess(executable, true);
               error != ERROR_SUCCESS) {
        runtimeLogger_.writef(L"[watchdog] restart failed error=%lu", error);
    } else {
        restartLaunched = true;
        runtimeLogger_.write(L"[watchdog] restart launched");
    }
    diagnostics::LastHangRecord record;
    record.role = info.role ? text_encoding::toUtf8(info.role) : "unknown";
    record.threadId = info.threadId;
    record.hungMs = info.hungMs;
    record.restartLaunched = restartLaunched;
    record.suppressed = false;
    record.dumpFileName = hangDump.fileName;
    record.dumpWritten = hangDump.ok;
    diagnostics::writeLastHangRecord(std::filesystem::path(recoveryRecordPath_), record);
    runtimeLogger_.flushSync();
    TerminateProcess(GetCurrentProcess(), 1);
}

void App::requestQuit() {
    if (shutdownRequested_)
        return;
    shutdownRequested_ = true;
    shutdownStage_.store(L"prepare", std::memory_order_release);
    uiHangWatchdog_.armShutdownTimeout(kShutdownTimeout, [this](ULONGLONG elapsedMs) {
        const wchar_t* stage = shutdownStage_.load(std::memory_order_acquire);
        runtimeLogger_.writef(L"[watchdog] shutdown-timeout stage=%s elapsed=%llums",
                              stage ? stage : L"unknown",
                              static_cast<unsigned long long>(elapsedMs));
        runtimeLogger_.flushSync();
        TerminateProcess(GetCurrentProcess(), 1);
    });
    startupUpdateCheck_.reset();
    flushBackgroundBlurSettingsSave();
    runtimeLogger_.write(L"[lifecycle] quit requested");
    runtimeLogger_.flushSync();

    // 先销毁托盘图标和托盘窗口，避免后续停止后台线程或销毁任务栏窗口耗时或阻塞时
    // 在通知区域残留无响应的托盘图标。
    shutdownStage_.store(L"cancel-timers", std::memory_order_release);
    cancelTaskbarAutoRestore();
    cancelTaskbarDisplayRebuildRetry();
    cancelMissingMonitorCheck();
    cancelSongToastCoverWait();
    // 先释放本分支独有的后台采样与浮窗对象；songToast_ 的销毁沿用上游统一放在 destroy-song-toast 阶段。
    batteryStatusMonitor_.reset();
    batteryAlertToast_.reset();
    batteryAlertDialog_.reset();
    batteryPollDialog_.reset();
    closeUpdatePrompt();
    shutdownStage_.store(L"destroy-tray", std::memory_order_release);
    destroyTray();

    // 显式区分停止频谱与销毁任务栏窗口两个阶段，便于退出超时日志准确定位卡点。
    shutdownStage_.store(L"stop-spectrum", std::memory_order_release);
    spectrum_.stop();
    shutdownStage_.store(L"destroy-taskbar", std::memory_order_release);
    destroyTaskbar();
    shutdownStage_.store(L"destroy-song-toast", std::memory_order_release);
    songToast_.reset();
    shutdownStage_.store(L"post-quit", std::memory_order_release);
    runtimeLogger_.write(L"[lifecycle] quit cleanup complete");
    PostQuitMessage(0);
}
} // namespace lyrics_app

namespace lyrics_app {
void App::dispatchAppMessage(const MSG& msg) {
    if (msg.message == kMsgSmtcChanged) {
        onSmtcChanged();
    } else if (msg.message == kMsgAppVolumeChanged) {
        appVolumeChangePending_->store(false, std::memory_order_release);
        pushAppVolume();
    } else if (msg.message == kMsgLyricReady) {
        playback_.onLyricReady(
            std::unique_ptr<LyricPayload>(reinterpret_cast<LyricPayload*>(msg.lParam)));
        syncAiSecondary();
        syncAiSyllables();
        syncAiSongAnalysis();
    } else if (msg.message == kMsgAiTrackMatchReady) {
        playback_.onAiTrackMatchReady(std::unique_ptr<AiTrackMatchPayload>(
            reinterpret_cast<AiTrackMatchPayload*>(msg.lParam)));
    } else if (msg.message == kMsgAiSecondaryReady) {
        playback_.onAiSecondaryReady(std::unique_ptr<AiSecondaryPayload>(
            reinterpret_cast<AiSecondaryPayload*>(msg.lParam)));
        refreshMainMenu();
    } else if (msg.message == kMsgAiSyllablesReady) {
        playback_.onAiSyllablesReady(std::unique_ptr<AiSyllablePayload>(
            reinterpret_cast<AiSyllablePayload*>(msg.lParam)));
    } else if (msg.message == kMsgAiEasterEggsReady) {
        playback_.onAiEasterEggsReady(std::unique_ptr<AiEasterEggPayload>(
            reinterpret_cast<AiEasterEggPayload*>(msg.lParam)));
    } else if (msg.message == kMsgAiPetChoreographyReady) {
        playback_.onAiPetChoreographyReady(std::unique_ptr<AiPetChoreographyPayload>(
            reinterpret_cast<AiPetChoreographyPayload*>(msg.lParam)));
    } else if (msg.message == kMsgAiPetRemarksReady) {
        playback_.onAiPetRemarksReady(std::unique_ptr<AiPetRemarksPayload>(
            reinterpret_cast<AiPetRemarksPayload*>(msg.lParam)));
    } else if (msg.message == kMsgAiSongAnalysisReady) {
        playback_.onAiSongAnalysisReady(std::unique_ptr<AiSongAnalysisPayload>(
            reinterpret_cast<AiSongAnalysisPayload*>(msg.lParam)));
    } else if (msg.message == kMsgAiConnectionTestReady) {
        onAiConnectionTestReady(std::unique_ptr<AiConnectionTestPayload>(
            reinterpret_cast<AiConnectionTestPayload*>(msg.lParam)));
    } else if (msg.message == kMsgAiModelListReady) {
        onAiModelListReady(
            std::unique_ptr<AiModelListPayload>(reinterpret_cast<AiModelListPayload*>(msg.lParam)));
    } else if (msg.message == kMsgCacheUsageReady) {
        onCacheUsageReady(
            std::unique_ptr<CacheUsagePayload>(reinterpret_cast<CacheUsagePayload*>(msg.lParam)));
    } else if (msg.message == kMsgCacheCleanupReady) {
        onCacheCleanupReady(std::unique_ptr<CacheCleanupPayload>(
            reinterpret_cast<CacheCleanupPayload*>(msg.lParam)));
    } else if (msg.message == kMsgCacheEvictNeeded) {
        const auto index = static_cast<int>(msg.wParam);
        if (index >= 0 && index < kCacheCategoryCount)
            scheduleCacheEviction(static_cast<CacheCategory>(index));
    } else if (msg.message == kMsgCacheEvictReady) {
        onCacheEvictReady(std::unique_ptr<CacheEvictPayload>(
            reinterpret_cast<CacheEvictPayload*>(msg.lParam)));
    } else if (msg.message == kMsgCoverReady) {
        playback_.onCoverReady(
            std::unique_ptr<CoverPayload>(reinterpret_cast<CoverPayload*>(msg.lParam)));
    } else if (msg.message == kMsgQqCoverInfoReady) {
        playback_.onQqCoverInfoReady(
            std::unique_ptr<QqCoverInfoPayload>(reinterpret_cast<QqCoverInfoPayload*>(msg.lParam)));
    } else if (msg.message == kMsgQqLocalFolderReady) {
        auto payload = std::unique_ptr<QqLocalFolderPayload>(
            reinterpret_cast<QqLocalFolderPayload*>(msg.lParam));
        qqLocalLyricsPickerOpen_ = false;
        if (payload)
            applyQqLocalLyricsPath(payload->path);
    } else if (msg.message == kMsgCustomLocalFolderReady) {
        auto payload = std::unique_ptr<QqLocalFolderPayload>(
            reinterpret_cast<QqLocalFolderPayload*>(msg.lParam));
        customLocalLyricsPickerOpen_ = false;
        if (payload)
            applyCustomLocalLyricsPath(payload->path);
    } else if (msg.message == kMsgLogDirectoryReady) {
        auto payload = std::unique_ptr<QqLocalFolderPayload>(
            reinterpret_cast<QqLocalFolderPayload*>(msg.lParam));
        logDirectoryPickerOpen_ = false;
        if (payload && !payload->path.empty())
            setLogDirectory(payload->path);
    } else if (msg.message == kMsgDiagnosticExportPathReady) {
        onDiagnosticExportPathReady(std::unique_ptr<DiagnosticExportPathPayload>(
            reinterpret_cast<DiagnosticExportPathPayload*>(msg.lParam)));
    } else if (msg.message == kMsgDiagnosticExportFinished) {
        onDiagnosticExportFinished(std::unique_ptr<DiagnosticExportFinishedPayload>(
            reinterpret_cast<DiagnosticExportFinishedPayload*>(msg.lParam)));
    } else if (msg.message == kMsgPlayerRuleExeReady) {
        auto payload =
            std::unique_ptr<IdleAppPayload>(reinterpret_cast<IdleAppPayload*>(msg.lParam));
        playerRuleExePickerOpen_ = false;
        if (payload && !payload->path.empty())
            addPlayerRuleFromExe(playerRuleExePickerList_, payload->path);
    } else if (msg.message == kMsgPlayerOpenProgramReady) {
        auto payload =
            std::unique_ptr<IdleAppPayload>(reinterpret_cast<IdleAppPayload*>(msg.lParam));
        playerOpenProgramPickerOpen_ = false;
        addPlayerOpenRule(payload ? payload->path : std::wstring{});
    } else if (msg.message == kMsgIdleAppReady) {
        auto payload =
            std::unique_ptr<IdleAppPayload>(reinterpret_cast<IdleAppPayload*>(msg.lParam));
        idleAppPickerOpen_ = false;
        if (payload && !payload->path.empty())
            addIdleApp(payload->path);
    } else if (msg.message == kMsgResourceLaunchAppReady) {
        auto payload =
            std::unique_ptr<IdleAppPayload>(reinterpret_cast<IdleAppPayload*>(msg.lParam));
        if (payload && !payload->path.empty())
            onResourceLaunchAppPicked(payload->path);
    } else if (msg.message == kMsgGenericSmtcAppReady) {
        auto payload =
            std::unique_ptr<IdleAppPayload>(reinterpret_cast<IdleAppPayload*>(msg.lParam));
        genericSmtcAppPickerOpen_ = false;
        if (payload && !payload->path.empty())
            addGenericSmtcRuleFromExe(payload->path);
    } else if (msg.message == kMsgKugouTimelineStatus) {
        onKugouTimelineStatusChanged();
    } else if (msg.message == kMsgKugouPluginUninstallRequested) {
        uninstallKugouTimelinePlugin();
    } else if (msg.message == kMsgIdleQuoteReady) {
        idle_.onIdleQuoteReady(
            std::unique_ptr<IdleQuotePayload>(reinterpret_cast<IdleQuotePayload*>(msg.lParam)));
    } else if (msg.message == kMsgHolidayReady) {
        idle_.onHolidayReady(
            std::unique_ptr<HolidayPayload>(reinterpret_cast<HolidayPayload*>(msg.lParam)));
        syncLyricEggFestival();
    } else if (msg.message == kMsgTickTickTasksReady) {
        idle_.onTickTickTasksReady(std::unique_ptr<TickTickTasksPayload>(
            reinterpret_cast<TickTickTasksPayload*>(msg.lParam)));
    } else if (msg.message == kMsgTickTickTaskCompleteReady) {
        idle_.onTickTickTaskCompleteReady(std::unique_ptr<TickTickTaskCompletePayload>(
            reinterpret_cast<TickTickTaskCompletePayload*>(msg.lParam)));
    } else if (msg.message == kMsgBatteryStatusUpdated) {
        auto payload = std::unique_ptr<BatteryStatusPayload>(
            reinterpret_cast<BatteryStatusPayload*>(msg.lParam));
        if (payload)
            onBatteryStatusUpdated(std::move(payload->batteries));
    } else if (msg.message == kMsgRequestQuit) {
        requestQuit();
    }
}

bool App::translateDialogMessage(MSG& msg) {
    if (aboutDialog && aboutDialog->isOpen() && IsDialogMessageW(aboutDialog->hwnd(), &msg))
        return true;
    if (onboardingDialog && onboardingDialog->isOpen() &&
        IsDialogMessageW(onboardingDialog->hwnd(), &msg))
        return true;
    if (updatePromptHwnd_ && IsDialogMessageW(updatePromptHwnd_, &msg))
        return true;
    if (idleAppNameDialog && idleAppNameDialog->isOpen() &&
        IsDialogMessageW(idleAppNameDialog->hwnd(), &msg))
        return true;
    if (tickTickApiTokenDialog && tickTickApiTokenDialog->isOpen() &&
        IsDialogMessageW(tickTickApiTokenDialog->hwnd(), &msg))
        return true;
    if (aiServiceFieldDialog_ && aiServiceFieldDialog_->isOpen() &&
        IsDialogMessageW(aiServiceFieldDialog_->hwnd(), &msg))
        return true;
    if (batteryAlertDialog_ && batteryAlertDialog_->isOpen() &&
        IsDialogMessageW(batteryAlertDialog_->hwnd(), &msg))
        return true;
    if (batteryPollDialog_ && batteryPollDialog_->isOpen() &&
        IsDialogMessageW(batteryPollDialog_->hwnd(), &msg))
        return true;
    // 设置、手动搜索和选择字体使用窗口级自绘输入框，字符输入必须经过
    // TranslateMessage 生成 WM_CHAR，再由各自窗口处理；不能交给
    // IsDialogMessageW 抢先消费键盘消息。
    if (fontColorDialog && fontColorDialog->isOpen() && fontColorDialog->isDialogMessage(&msg))
        return true;

    return false;
}

void App::finish() {
    shutdownStage_.store(L"finish-diagnostic-threads", std::memory_order_release);
    diagnosticExportThreads_.stopAndJoin();
    shutdownStage_.store(L"finish-cache-threads", std::memory_order_release);
    joinCacheThreads();
    closeUpdatePrompt();
    destroyTray();
    shutdownStage_.store(L"finished", std::memory_order_release);
    runtimeLogger_.write(L"[lifecycle] message loop ended");
    runtimeLogger_.flushSync();
}

void App::requestQuitAsync() const noexcept {
    if (const HWND hwnd = trayHwnd)
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
    if (mainThread != 0)
        PostThreadMessageW(mainThread, kMsgRequestQuit, 0, 0);
}

int App::messageLoop() {
    MSG msg;
    for (;;) {
        rebuildTaskbarIfPending();
        // 重建内部的模态循环可能已取走唤醒消息；有新请求时不能先阻塞等待。
        if (taskbarRebuildPending_)
            continue;
        const BOOL result = GetMessageW(&msg, nullptr, 0, 0);
        if (result <= 0)
            return result == 0 ? 0 : 1;

        // 覆盖线程消息和 IsDialogMessage 内部触发的按钮操作，不能只量 DispatchMessage。
        struct MessageTiming {
            UINT message;
            wchar_t windowClass[128]{};
            ULONGLONG start;
            explicit MessageTiming(const MSG& value)
                : message(value.message), start(runtime_log::uiTimeMs()) {
                if (value.hwnd)
                    GetClassNameW(value.hwnd, windowClass, _countof(windowClass));
            }
            ~MessageTiming() {
                const ULONGLONG elapsed = runtime_log::uiTimeMs() - start;
                if (elapsed >= 32) {
                    runtime_log::writef(
                        L"[ui][slow-message] class=%s message=0x%04X elapsed=%llums",
                        windowClass[0] ? windowClass : L"thread",
                        static_cast<unsigned>(message), static_cast<unsigned long long>(elapsed));
                }
            }
        } timing(msg);
        if (msg.hwnd == nullptr) {
            dispatchAppMessage(msg);
            continue;
        }
        if (translateDialogMessage(msg))
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    return 0;
}

bool App::createAppMessageWindow(HINSTANCE inst) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = App::appMessageWndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"QQMusicLyricAppMessages";
    RegisterClassExW(&wc);

    // 后台结果投递给窗口而非线程：模态框、窗口拖动和系统菜单的嵌套消息循环
    // 只分发窗口消息，线程消息会被直接丢弃。
    appMessageHwnd_ = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE,
                                      nullptr, inst, this);
    if (!appMessageHwnd_)
        return false;
    idle_.setMessageWindow(appMessageHwnd_);
    playback_.setMessageWindow(appMessageHwnd_);
    return true;
}

LRESULT CALLBACK App::appMessageWndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return DefWindowProcW(h, msg, wp, lp);
    }
    if (msg == WM_NCDESTROY) {
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        return DefWindowProcW(h, msg, wp, lp);
    }
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (app && msg >= WM_APP && msg <= 0xBFFF) {
        app->dispatchAppMessage(MSG{h, msg, wp, lp});
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

bool App::initialize(HINSTANCE inst, bool wantTaskbar, bool startedAfterUiHang) {
    startedAfterUiHang_ = startedAfterUiHang;
    startedTickMs_ = GetTickCount64();
    const std::wstring cfgDir = configDir();
    if (!cfgDir.empty()) {
        recoveryRecordPath_ = cfgDir + L"\\last_recovery.json";
        crashesDir_ = diagnostics::crash_dump::crashesDirectory(cfgDir).wstring();
    }
    loadSettings();
    applyUiFont();
    idle_.prepareIdleApps();
    initializeRuntimeLogger();
    if (!crashesDir_.empty()) {
        const size_t pruned =
            diagnostics::crash_dump::pruneDumps(std::filesystem::path(crashesDir_));
        if (pruned > 0)
            runtime_log::writef(L"[crash] pruned old dump files count=%zu", pruned);
    }
    if (const auto lastHang =
            diagnostics::consumeLastHangRecord(std::filesystem::path(recoveryRecordPath_))) {
        std::string summary =
            "time=" + lastHang->timestamp + " role=" + lastHang->role +
            " tid=" + std::to_string(lastHang->threadId) +
            " hung=" + std::to_string(lastHang->hungMs) + "ms" +
            (lastHang->suppressed ? " suppressed=1" : "") +
            (lastHang->restartLaunched ? " restarted=1" : "");
        if (lastHang->dumpWritten && !lastHang->dumpFileName.empty())
            summary += " dump=" + lastHang->dumpFileName;
        diagnostics::self_healing::setStartupRecoveryContext(startedAfterUiHang_, summary);
        diagnostics::self_healing::record(
            diagnostics::HealingCategory::UiHang,
            lastHang->suppressed
                ? diagnostics::HealingOutcome::Suppressed
                : (lastHang->restartLaunched ? diagnostics::HealingOutcome::Recovered
                                             : diagnostics::HealingOutcome::Failed),
            startedAfterUiHang_ ? "restarted_after_ui_hang" : "previous_ui_hang_record", summary);
    } else if (startedAfterUiHang_) {
        diagnostics::self_healing::setStartupRecoveryContext(true, "started_with_after_ui_hang_flag");
        diagnostics::self_healing::record(diagnostics::HealingCategory::UiHang,
                                          diagnostics::HealingOutcome::Recovered,
                                          "restarted_after_ui_hang",
                                          "recovery_record_missing");
    }
    if (!cfgDir.empty()) {
        bool recordedStartupCrash = false;
        if (const auto lastCrash = diagnostics::consumeLastCrashRecord(
                diagnostics::crash_dump::mainCrashRecordPath(cfgDir))) {
            const std::string summary = diagnostics::formatCrashRecordSummary(*lastCrash);
            diagnostics::self_healing::setPreviousCrashContext(true, summary);
            diagnostics::self_healing::record(
                diagnostics::HealingCategory::NativeCrash,
                lastCrash->dumpWritten ? diagnostics::HealingOutcome::Degraded
                                       : diagnostics::HealingOutcome::Failed,
                "previous_native_crash", summary);
            runtime_log::writef(L"[crash] previous native crash detected %s",
                                text_encoding::toWide(summary).c_str());
            recordedStartupCrash = true;
        }
        if (const auto smtcCrash = diagnostics::consumeLastCrashRecord(
                diagnostics::crash_dump::smtcCrashRecordPath(cfgDir))) {
            const std::string summary = diagnostics::formatCrashRecordSummary(*smtcCrash);
            if (!recordedStartupCrash)
                diagnostics::self_healing::setPreviousCrashContext(true, summary);
            diagnostics::self_healing::record(
                diagnostics::HealingCategory::NativeCrash,
                smtcCrash->dumpWritten ? diagnostics::HealingOutcome::Degraded
                                       : diagnostics::HealingOutcome::Failed,
                "previous_smtc_host_crash", summary);
            runtime_log::writef(L"[crash] previous smtc-host crash detected %s",
                                text_encoding::toWide(summary).c_str());
        }
    }
    if (startedAfterUiHang_)
        runtime_log::writef(L"[watchdog] started after ui-thread hang restart");
    // 先于任何显示线程创建启动，宿主创建阶段的卡死同样纳入判定。
    if (!uiHangWatchdog_.start(
            [this](const ui_watchdog::UiHangInfo& info) { onUiThreadHung(info); }))
        runtime_log::writef(L"[watchdog] start failed");
    if (!createAppMessageWindow(inst)) {
        runtime_log::writef(L"failed to create app message window");
        return false;
    }
    // 无命令行参数时始终开启任务栏歌词（沿用原"所有宿主都关闭则强制任务栏"的行为，
    // 避免用户关闭后找不到显示入口；运行中仍可通过托盘菜单随时关闭）
    if (!createTrayWindow(inst)) {
        runtime_log::writef(L"failed to create tray window");
        return false;
    }
    // 对话框按需创建；后台更新检查常驻运行，按启动延迟、冷却周期与唤醒事件调度。
    StartupUpdateCheck::PersistedState updateState;
    updateState.lastCheckUnixSec = settings_.updateLastCheckUnixSec_;
    updateState.githubEtag = settings_.updateGithubEtag_;
    updateState.githubEtagVersion = settings_.updateGithubEtagVersion_;
    updateState.skippedVersion = settings_.skippedUpdateVersion_;
    StartupUpdateCheck::Callbacks updateCallbacks;
    updateCallbacks.onAvailable = [this](const std::wstring& version) {
        notifyUpdateAvailable(version);
    };
    updateCallbacks.onPersistState = [this](const StartupUpdateCheck::PersistedState& state) {
        applyUpdateCheckPersistedState(state);
    };
    updateCallbacks.isManualCheckBusy = [this]() {
        return aboutDialog && aboutDialog->isUpdateBusy();
    };
    startupUpdateCheck_ = std::make_unique<StartupUpdateCheck>(
        settings_.autoCheckOnStartup_, false, std::move(updateState),
        std::move(updateCallbacks));
    startupUpdateCheck_->setTimerWindow(trayHwnd, kTimerAutoUpdateCheck);
    if (wantTaskbar) {
        const TaskbarCreateResult result = createTaskbar(inst);
        if (result == TaskbarCreateResult::Failed) {
            runtime_log::writef(L"failed to create taskbar window");
            return false;
        }
        if (result == TaskbarCreateResult::NoSpace)
            runtime_log::writef(L"[taskbar] started tray-only reason=no-space");
        else if (result == TaskbarCreateResult::Pending)
            runtime_log::writef(L"[taskbar] started tray-only reason=taskbar-not-ready");
    }

    playback_.lyricProvider().setSourceTargetResolver([](const std::wstring& sourceId) {
        return platform_icon::resolveSourceAudioTarget(SmtcPlayerType::Generic, sourceId);
    });
    playback_.setAiTrackMatchSource([this](const SmtcSnapshot& snap, bool identifyFirst) {
        return aiTrackMatchOptions(snap, identifyFirst);
    });
    initializeCacheGovernance();
    syncSmtcSelectionConfigToMonitor();
    refreshKugouTimelinePluginInstall();
    applyInstallerKugouTimelinePluginRequest();
    syncKugouTimelinePluginToMonitor();
    monitor.start(
        [window = appMessageHwnd_] { PostMessageW(window, kMsgSmtcChanged, 0, 0); },
        [window = appMessageHwnd_] { PostMessageW(window, kMsgKugouTimelineStatus, 0, 0); });
    idle_.refreshHolidayCalendar(false);
    syncLyricEggFestival();
    idle_.refreshIdleQuote(false);
    idle_.refreshTickTickTasks();
    refreshIdleWelcome();
    appVolume_.setChangedCallback([window = appMessageHwnd_, pending = appVolumeChangePending_] {
        if (pending->exchange(true, std::memory_order_acq_rel))
            return;
        if (!PostMessageW(window, kMsgAppVolumeChanged, 0, 0))
            pending->store(false, std::memory_order_release);
    });
    appVolume_.setTrackOthers(settings_.showOtherAppVolumes_);
    pushAppVolume();

    updateBatteryStatusMonitor();
    runtime_log::writef(L"%s started, waiting for QQ Music, NetEase Music, Soda Music, Spotify or "
                        L"Salt Player...",
                        app_info::kEnglishName);
    if (std::exchange(onboardingPending_, false))
        showOnboarding();

    return true;
}

namespace {
struct ConsoleQuitBridge {
    std::mutex mutex;
    std::condition_variable cv;
    const App* app = nullptr;
    bool finished = false;

    void bind(const App* instance) {
        std::lock_guard<std::mutex> lock(mutex);
        app = instance;
        finished = false;
    }

    void notifyFinished() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            app = nullptr;
            finished = true;
        }
        cv.notify_all();
    }

    void requestQuitAndWait(DWORD ctrlType) {
        runtime_log::writef(L"[lifecycle] console ctrl event=%lu",
                            static_cast<unsigned long>(ctrlType));
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (finished || !app)
                return;
            app->requestQuitAsync();
        }

        std::unique_lock<std::mutex> lock(mutex);
        cv.wait_for(lock, std::chrono::seconds(4), [this] { return finished; });
    }
};

ConsoleQuitBridge& consoleQuitBridge() {
    static ConsoleQuitBridge bridge;
    return bridge;
}

BOOL WINAPI onConsoleCtrlEvent(DWORD ctrlType) {
    switch (ctrlType) {
    case CTRL_C_EVENT:
    case CTRL_BREAK_EVENT:
    case CTRL_CLOSE_EVENT:
    case CTRL_LOGOFF_EVENT:
    case CTRL_SHUTDOWN_EVENT:
        consoleQuitBridge().requestQuitAndWait(ctrlType);
        return TRUE;
    default:
        return FALSE;
    }
}

struct ConsoleCtrlGuard {
    void bind(const App& app) {
        consoleQuitBridge().bind(&app);
        SetConsoleCtrlHandler(onConsoleCtrlEvent, TRUE);
        registered = true;
    }
    ~ConsoleCtrlGuard() {
        if (!registered)
            return;
        consoleQuitBridge().notifyFinished();
        SetConsoleCtrlHandler(onConsoleCtrlEvent, FALSE);
    }

private:
    bool registered = false;
};

struct StartupOptions {
    bool valid = true;
    bool verifyRelease = false;
    bool wantTaskbar = true;
    bool afterUiHang = false;
    DWORD restartParent = 0;
    // 提权辅助进程：仅执行开机自启动方式写入/清理后退出，不创建界面。
    int applyAutoStart = -1;
    // SMTC 子进程：由主进程拉起，携带两条继承的匿名管道句柄。
    bool smtcHost = false;
    HANDLE smtcCommandPipe = nullptr;
    HANDLE smtcEventPipe = nullptr;
};

bool parsePipeHandleArgument(const wchar_t* text, HANDLE& handle) {
    try {
        const std::wstring argument = text;
        size_t parsed = 0;
        const unsigned long long value = std::stoull(argument, &parsed);
        if (parsed != argument.size() || value == 0)
            return false;
        handle = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(value));
        return GetFileType(handle) == FILE_TYPE_PIPE;
    } catch (const std::exception&) {
        return false;
    }
}

StartupOptions parseStartupOptions() {
    StartupOptions options;
    int verifyArgc = 0;
    LPWSTR* verifyArgv = CommandLineToArgvW(GetCommandLineW(), &verifyArgc);
    if (verifyArgv) {
        for (int i = 1; i < verifyArgc; ++i) {
            if (wcscmp(verifyArgv[i], L"--smtc-host") == 0) {
                options.smtcHost = true;
                options.valid = i + 2 < verifyArgc &&
                                parsePipeHandleArgument(verifyArgv[i + 1], options.smtcCommandPipe) &&
                                parsePipeHandleArgument(verifyArgv[i + 2], options.smtcEventPipe);
                break;
            }
            if (wcscmp(verifyArgv[i], L"--restart-parent") == 0 && i + 1 < verifyArgc) {
                const std::wstring parentArgument = verifyArgv[++i];
                try {
                    size_t parsed = 0;
                    const unsigned long parentId = std::stoul(parentArgument, &parsed);
                    if (parsed != parentArgument.size() || parentId == 0 ||
                        parentId == GetCurrentProcessId()) {
                        LocalFree(verifyArgv);
                        options.valid = false;
                        return options;
                    }
                    options.restartParent = parentId;
                } catch (const std::exception&) {
                    LocalFree(verifyArgv);
                    options.valid = false;
                    return options;
                }
            }
            if (wcscmp(verifyArgv[i], L"--taskbar") == 0)
                options.wantTaskbar = true;
            if (wcscmp(verifyArgv[i], L"--after-ui-hang") == 0)
                options.afterUiHang = true;
            if (wcscmp(verifyArgv[i], L"--verify-release") == 0) {
                options.verifyRelease = true;
                break;
            }
            if (wcscmp(verifyArgv[i], kApplyAutoStartArgument) == 0) {
                if (i + 1 >= verifyArgc) {
                    LocalFree(verifyArgv);
                    options.valid = false;
                    return options;
                }
                const std::wstring modeArgument = verifyArgv[++i];
                if (modeArgument == L"0")
                    options.applyAutoStart = 0;
                else if (modeArgument == L"1")
                    options.applyAutoStart = 1;
                else if (modeArgument == L"2")
                    options.applyAutoStart = 2;
                else {
                    LocalFree(verifyArgv);
                    options.valid = false;
                    return options;
                }
            }
        }
        LocalFree(verifyArgv);
    }

    return options;
}
constexpr wchar_t kSingleInstanceMutexName[] =
    L"Local\\QQMusicLyric.SingleInstance.{7E3A9C41-2B5D-4F1E-9A6C-0D8B3E5F2A74}";

bool fileStemIsAppExecutable(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    std::wstring name = slash == std::wstring::npos ? path : path.substr(slash + 1);
    for (auto& ch : name)
        ch = static_cast<wchar_t>(std::towlower(ch));
    return name == L"windowstaskbarlyrics.exe" || name == L"taskbar-toolbox-displayer.exe";
}

// 请求已运行的旧实例退出：先向托盘/任务栏窗口发 WM_CLOSE 走正常清理；
// 超时或未找到窗口时，按进程名结束同会话的旧应用进程。
bool closeExistingInstance() {
    std::vector<DWORD> pids;
    const auto addWindowPid = [&pids](const wchar_t* className) {
        HWND window = FindWindowW(className, nullptr);
        if (!window)
            return;
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        if (pid != 0 && pid != GetCurrentProcessId() &&
            std::find(pids.begin(), pids.end(), pid) == pids.end()) {
            pids.push_back(pid);
            PostMessageW(window, WM_CLOSE, 0, 0);
        }
    };
    addWindowPid(L"QQMusicLyricTray");
    addWindowPid(L"QQMusicLyricTaskbar");

    if (pids.empty()) {
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot != INVALID_HANDLE_VALUE) {
            PROCESSENTRY32W entry{};
            entry.dwSize = sizeof(entry);
            if (Process32FirstW(snapshot, &entry)) {
                do {
                    if (entry.th32ProcessID != GetCurrentProcessId() &&
                        fileStemIsAppExecutable(entry.szExeFile)) {
                        pids.push_back(entry.th32ProcessID);
                    }
                } while (Process32NextW(snapshot, &entry));
            }
            CloseHandle(snapshot);
        }
    }
    if (pids.empty())
        return false;

    std::vector<HANDLE> processes;
    for (DWORD pid : pids) {
        HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, pid);
        if (process)
            processes.push_back(process);
    }
    const DWORD waitMs = pids.size() > 0 ? 4000 : 0;
    if (!processes.empty() && waitMs > 0)
        WaitForMultipleObjects(static_cast<DWORD>(processes.size()), processes.data(), TRUE,
                               waitMs);
    for (HANDLE process : processes) {
        if (WaitForSingleObject(process, 0) != WAIT_OBJECT_0) {
            TerminateProcess(process, 0);
            WaitForSingleObject(process, 1500);
        }
        CloseHandle(process);
    }
    return true;
}

} // namespace

int runApplication() {
    // 安装脚本用这个无界面参数确认候选文件确实来自 Release 配置；
    // 必须在单实例检查之前处理，否则已有程序运行时会掩盖构建类型。
    const StartupOptions options = parseStartupOptions();
    if (!options.valid)
        return 1;
    // SMTC 子进程不参与单实例检查，也不创建任何界面。
    if (options.smtcHost) {
        const std::string versionUtf8 = text_encoding::toUtf8(app_info::kVersion);
        diagnostics::crash_dump::install(std::filesystem::path(configDir()), "smtc-host",
                                         versionUtf8.c_str());
        return smtc_host::run(options.smtcCommandPipe, options.smtcEventPipe,
                              [](const std::wstring& sourceId) {
            return platform_icon::resolveSourceAudioTarget(SmtcPlayerType::Generic, sourceId);
        });
    }
    if (options.verifyRelease) {
#if defined(QQMUSICLYRIC_RELEASE_BUILD) && QQMUSICLYRIC_RELEASE_BUILD
        return 0;
#else
        return 1;
#endif
    }

    // 提权辅助进程：单实例检查与界面创建之前处理，任务完成后直接退出。
    if (options.applyAutoStart >= 0) {
        const HRESULT comInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool applied =
            applyAutoStartMode(static_cast<AutoStartMode>(options.applyAutoStart));
        if (SUCCEEDED(comInit))
            CoUninitialize();
        return applied ? 0 : 1;
    }

    if (options.restartParent != 0) {
        HANDLE parentProcess = OpenProcess(SYNCHRONIZE, FALSE, options.restartParent);
        if (parentProcess) {
            // 手动重启保持无限等待；卡死重启时旧进程可能无法结束，超时后静默放弃。
            const DWORD result = WaitForSingleObject(
                parentProcess, options.afterUiHang ? kUiHangRestartParentWaitMs : INFINITE);
            CloseHandle(parentProcess);
            if (result != WAIT_OBJECT_0)
                return 1;
        } else if (GetLastError() != ERROR_INVALID_PARAMETER) {
            return 1;
        }
    }

    // 单实例限制：命名互斥体（Local\ 会话级）。进程退出（含崩溃）时内核自动销毁，
    // 无需手动释放；句柄保持到进程结束即可
    HANDLE singleInstance = CreateMutexW(nullptr, TRUE, kSingleInstanceMutexName);
    if (singleInstance && GetLastError() == ERROR_ALREADY_EXISTS) {
        // 卡死重启由程序自动发起，用户未主动启动，不弹出重复运行提示。
        if (options.afterUiHang) {
            CloseHandle(singleInstance);
            return 1;
        }
        // 以管理员身份启动时，若已有普通权限实例在运行，提示后关闭旧实例再继续，
        // 否则管理员运行会直接被单实例拦截，SRUM 进程网络等需要管理员的功能仍不可用。
        if (process_elevation::isElevated()) {
            const auto choice = message_dialog::showModal(
                GetModuleHandleW(nullptr), nullptr, L"以管理员权限运行",
                L"检测到已有普通权限的实例正在运行。是否关闭旧实例并以管理员权限继续运行？",
                L"继续并关闭旧实例", L"取消");
            if (choice == message_dialog::Result::Primary) {
                CloseHandle(singleInstance);
                singleInstance = nullptr;
                closeExistingInstance();
                for (int attempt = 0; attempt < 100 && !singleInstance; ++attempt) {
                    HANDLE retried = CreateMutexW(nullptr, TRUE, kSingleInstanceMutexName);
                    if (retried && GetLastError() != ERROR_ALREADY_EXISTS) {
                        singleInstance = retried;
                        break;
                    }
                    if (retried)
                        CloseHandle(retried);
                    Sleep(50);
                }
                if (!singleInstance) {
                    message_dialog::showModal(GetModuleHandleW(nullptr), nullptr,
                                              L"以管理员权限运行",
                                              L"旧实例未能退出，请手动退出后重试。", L"确定");
                    return 1;
                }
            } else {
                CloseHandle(singleInstance);
                return 0;
            }
        } else {
            message_dialog::showModal(GetModuleHandleW(nullptr), nullptr, L"QQ 音乐任务栏歌词",
                                      L"QQ 音乐任务栏歌词已在运行中，请勿重复启动。", L"确定");
            CloseHandle(singleInstance);
            return 0;
        }
    }

    SetConsoleOutputCP(CP_UTF8);
    _setmode(_fileno(stdout), _O_U8TEXT); // 否则 wprintf 中文输出为 '?'
    {
        const std::string versionUtf8 = text_encoding::toUtf8(app_info::kVersion);
        diagnostics::crash_dump::install(std::filesystem::path(configDir()), "main",
                                         versionUtf8.c_str());
    }
    // DPI 感知由 app.manifest 声明 PerMonitorV2（运行时 API 请求 V2 会被静默降级为 V1）
    // 核心视觉动画已迁至 FrameScheduler（合成器时钟 / 高精度等待定时器），不再常驻请求 1ms 系统时钟粒度。
    winrt::init_apartment();
    // 必须在创建托盘图标和窗口前注册进程 AUMID，使 Windows 系统通知标题显示应用中文名。
    registerProcessNotificationIdentity();
    // 主线程上的 WinRT 线程局部缓存（例如 UISettings）必须在 uninit_apartment() 前释放。
    struct WinrtThreadResourcesGuard {
        ~WinrtThreadResourcesGuard() {
            DockBackdrop::shutdownThreadResources();
            fluent::releaseThreadThemeResources();
        }
    } winrtThreadResourcesGuard;
    graphics::gdiplusStatus();

    ConsoleCtrlGuard consoleCtrlGuard;
    App app;
    if (!app.initialize(GetModuleHandleW(nullptr), options.wantTaskbar, options.afterUiHang))
        return 1;
    consoleCtrlGuard.bind(app);
    const int exitCode = app.messageLoop();
    app.finish();
    return exitCode;
}

} // namespace lyrics_app
