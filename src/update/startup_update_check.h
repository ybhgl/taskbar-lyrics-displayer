#pragma once

#include "update/update_service.h"

#include <windows.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

// 后台自动更新检查调度器：覆盖启动延迟首查、长周期轮询、失败退避重试与系统休眠唤醒，
// 不直接创建窗口、绘图资源或读写磁盘配置。
class StartupUpdateCheck {
public:
    struct PersistedState {
        int64_t lastCheckUnixSec = 0;
        std::string githubEtag;
        std::wstring githubEtagVersion;
        std::string giteeEtag;
        std::wstring giteeEtagVersion;
        std::wstring skippedVersion;
    };

    struct Callbacks {
        std::function<void(const std::wstring&)> onAvailable;
        std::function<void(const PersistedState&)> onPersistState;
        std::function<bool()> isManualCheckBusy;
    };

    StartupUpdateCheck(bool enabled, bool useGiteeUpdateSource, PersistedState initialState,
                       Callbacks callbacks);
    ~StartupUpdateCheck();
    StartupUpdateCheck(const StartupUpdateCheck&) = delete;
    StartupUpdateCheck& operator=(const StartupUpdateCheck&) = delete;

    // 绑定用于承载 WM_TIMER 的主线程托盘窗口；传 nullptr 解除绑定并停止定时器。
    void setTimerWindow(HWND hwnd, UINT_PTR timerId);
    void onTimer();
    void onSystemResume();

    void setEnabled(bool enabled);
    void setUseGiteeUpdateSource(bool useGiteeUpdateSource);
    void skipVersion(const std::wstring& version);
    void recordManualCheckResult(update_service::UpdateSource source,
                                 const update_service::UpdateCheckResult& result);

    // 若已检查到与指定更新源匹配且未被跳过的新版本，返回可展示版本号。
    std::wstring availableVersion(update_service::UpdateSource source) const;

    // 若已检查到与指定更新源匹配的新版本，返回其副本供关于窗口复用。
    std::optional<update_service::UpdateCheckResult> cachedAvailableResult(
        update_service::UpdateSource source) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
