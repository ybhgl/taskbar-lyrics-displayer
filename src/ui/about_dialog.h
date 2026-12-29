#pragma once

#include "update/update_service.h"

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

class StartupUpdateCheck;

// 软件关于窗口：显示应用信息，并从用户选择的 GitHub/Gitee Release 检查正式版本更新。
class AboutDialog {
public:
    AboutDialog();
    ~AboutDialog();

    AboutDialog(const AboutDialog&) = delete;
    AboutDialog& operator=(const AboutDialog&) = delete;

    bool create(
        HINSTANCE inst, HWND parent, bool autoCheckOnStartup = true,
        bool useGiteeUpdateSource = false, bool useSystemUpdateNotification = false,
        std::function<void(bool)> onAutoCheckChanged = {},
        std::function<void(bool)> onUpdateSourceChanged = {},
        std::function<void(bool)> onNotifyStyleChanged = {},
        std::function<void(bool)> onPreviewNotification = {},
        std::function<bool(const std::wstring&)> onInstallUpdate = {},
        StartupUpdateCheck* startupCheck = nullptr,
        std::function<void(update_service::UpdateSource, const update_service::UpdateCheckResult&)>
            onCheckResult = {},
        std::function<void(bool includeCrashDumps)> onExportDiagnostics = {},
        bool exportBusy = false, size_t crashDumpCount = 0, uint64_t crashDumpBytes = 0);
    void setExportBusy(bool busy);
    void setCrashDumpSummary(size_t count, uint64_t totalBytes);
    void show(bool downloadUpdate = false);
    void focusWindow();
    void destroy();
    bool isOpen() const;
    bool isUpdateBusy() const;
    HWND hwnd() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
