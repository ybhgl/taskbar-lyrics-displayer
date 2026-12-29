#include "app/application_internal.h"
#include "diagnostics/crash_dump.h"
#include "diagnostics/diagnostic_bundle.h"
#include "diagnostics/redaction.h"
#include "diagnostics/self_healing.h"
#include "graphics/composition_renderer.h"
#include "media/player_source.h"
#include "settings/display_rules.h"
#include "util/text_encoding.h"

#include <shellscalingapi.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace lyrics_app {
namespace {

constexpr size_t kMaxSingleLogBytes = 2 * 1024 * 1024;
constexpr size_t kMaxPendingLogTailBytes = 256 * 1024;
constexpr size_t kMaxHistoryLogFiles = 2;

std::string nowIsoLocalTimestamp() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char buf[40]{};
    std::snprintf(buf, sizeof(buf), "%04u-%02u-%02u %02u:%02u:%02u", st.wYear, st.wMonth, st.wDay,
                  st.wHour, st.wMinute, st.wSecond);
    return buf;
}

std::wstring defaultDiagnosticZipFileName() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t buf[96]{};
    swprintf_s(buf, L"WindowsTaskbarLyrics-diag-%04u%02u%02u-%02u%02u%02u.zip", st.wYear, st.wMonth,
               st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

std::wstring currentExecutableDirectory() {
    std::wstring path(32768, L'\0');
    const DWORD len = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (len == 0 || len >= path.size())
        return {};
    path.resize(len);
    const size_t slash = path.find_last_of(L'\\');
    return slash == std::wstring::npos ? std::wstring{} : path.substr(0, slash);
}

bool isProcessElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    TOKEN_ELEVATION elevation{};
    DWORD returned = 0;
    const BOOL ok = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation),
                                        &returned);
    CloseHandle(token);
    return ok != FALSE && elevation.TokenIsElevated != 0;
}

bool readRegistryDword(HKEY root, const wchar_t* subKey, const wchar_t* valueName, DWORD& out) {
    DWORD size = sizeof(out);
    DWORD type = 0;
    return RegGetValueW(root, subKey, valueName, RRF_RT_REG_DWORD, &type, &out, &size) ==
           ERROR_SUCCESS;
}

void queryOsEnvironment(diagnostics::DiagnosticBundleInput& out) {
    using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOEXW*);
    OSVERSIONINFOEXW info{};
    info.dwOSVersionInfoSize = sizeof(info);
    if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
        auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"));
        if (fn && fn(&info) == 0) {
            out.osBuild = info.dwBuildNumber;
            const bool isWin11 = info.dwMajorVersion == 10 && info.dwBuildNumber >= 22000;
            out.osVersion = (isWin11 ? "Windows 11 (" : "Windows ") +
                            std::to_string(info.dwMajorVersion) + "." +
                            std::to_string(info.dwMinorVersion) + (isWin11 ? ")" : "");
        }
    }
    if (out.osVersion.empty())
        out.osVersion = "Windows (unknown)";

    DWORD ubr = 0;
    if (readRegistryDword(HKEY_LOCAL_MACHINE,
                          L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"UBR", ubr))
        out.osUbr = ubr;

    SYSTEM_INFO sysInfo{};
    GetNativeSystemInfo(&sysInfo);
    switch (sysInfo.wProcessorArchitecture) {
    case PROCESSOR_ARCHITECTURE_AMD64:
        out.osArchitecture = "x64";
        break;
    case PROCESSOR_ARCHITECTURE_ARM64:
        out.osArchitecture = "arm64";
        break;
    case PROCESSOR_ARCHITECTURE_INTEL:
        out.osArchitecture = "x86";
        break;
    default:
        out.osArchitecture = "unknown";
        break;
    }

    BOOL dwmEnabled = FALSE;
    if (SUCCEEDED(DwmIsCompositionEnabled(&dwmEnabled)))
        out.dwmCompositionEnabled = dwmEnabled != FALSE;

    constexpr wchar_t kPersonalizeKey[] =
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
    DWORD val = 1;
    if (readRegistryDword(HKEY_CURRENT_USER, kPersonalizeKey, L"SystemUsesLightTheme", val))
        out.systemDarkMode = (val == 0);
    val = 1;
    if (readRegistryDword(HKEY_CURRENT_USER, kPersonalizeKey, L"AppsUseLightTheme", val))
        out.appDarkMode = (val == 0);
    val = 0;
    if (readRegistryDword(HKEY_CURRENT_USER, kPersonalizeKey, L"EnableTransparency", val))
        out.transparencyEnabled = (val != 0);
}

diagnostics::RectSnapshot toRectSnapshot(const RECT& r) {
    return {r.left, r.top, r.right, r.bottom};
}

std::string viewModeName(TaskbarViewMode mode) {
    switch (mode) {
    case TaskbarViewMode::Embedded:
        return "Embedded";
    case TaskbarViewMode::Immersive:
        return "Immersive";
    case TaskbarViewMode::AppBar:
        return "AppBar";
    case TaskbarViewMode::Floating:
        return "Floating";
    default:
        return "Unknown";
    }
}

std::string renderModeName(RenderMode mode) {
    switch (mode) {
    case RenderMode::Normal:
        return "Normal";
    case RenderMode::Low:
        return "Low";
    case RenderMode::Stopped:
        return "Stopped";
    case RenderMode::Minimal:
        return "Minimal";
    default:
        return "Unknown";
    }
}

std::string placementStatusName(TaskbarPlacementStatus status) {
    switch (status) {
    case TaskbarPlacementStatus::Safe:
        return "Safe";
    case TaskbarPlacementStatus::Compressed:
        return "Compressed";
    case TaskbarPlacementStatus::Relocated:
        return "Relocated";
    case TaskbarPlacementStatus::ForcedOverlap:
        return "ForcedOverlap";
    case TaskbarPlacementStatus::NoSpace:
        return "NoSpace";
    default:
        return "Unavailable";
    }
}

std::string smtcPlayerName(SmtcPlayerType player) {
    switch (player) {
    case SmtcPlayerType::QQMusic:
        return "QQMusic";
    case SmtcPlayerType::NetEase:
        return "NetEase";
    case SmtcPlayerType::Soda:
        return "Soda";
    case SmtcPlayerType::Spotify:
        return "Spotify";
    case SmtcPlayerType::SaltPlayer:
        return "SaltPlayer";
    case SmtcPlayerType::KuGou:
        return "KuGou";
    case SmtcPlayerType::Generic:
        return "Generic";
    default:
        return "Unknown";
    }
}

std::string playbackStatusName(PlaybackStatus status) {
    switch (status) {
    case PlaybackStatus::Playing:
        return "Playing";
    case PlaybackStatus::Paused:
        return "Paused";
    case PlaybackStatus::Stopped:
        return "Stopped";
    default:
        return "Other";
    }
}

std::string kugouTimelineStateName(KugouTimelineState state) {
    switch (state) {
    case KugouTimelineState::Disabled:
        return "Disabled";
    case KugouTimelineState::Waiting:
        return "Waiting";
    case KugouTimelineState::Searching:
        return "Searching";
    case KugouTimelineState::Attached:
        return "Attached";
    case KugouTimelineState::Unsupported:
        return "Unsupported";
    case KugouTimelineState::Failed:
        return "Failed";
    default:
        return "Unknown";
    }
}

std::vector<diagnostics::MonitorDiagnosticInfo> collectMonitors() {
    std::vector<diagnostics::MonitorDiagnosticInfo> result;
    const auto displays = enumerateTaskbarDisplays();
    APPBARDATA abd{};
    abd.cbSize = sizeof(abd);
    const bool taskbarAutoHide = (SHAppBarMessage(ABM_GETSTATE, &abd) & ABS_AUTOHIDE) != 0;

    for (const auto& d : displays) {
        diagnostics::MonitorDiagnosticInfo info;
        info.deviceName = text_encoding::toUtf8(d.deviceName);
        info.displayName = text_encoding::toUtf8(d.displayName);
        info.primary = d.primary;
        info.monitorRect = toRectSnapshot(d.monitorRect);
        info.hasTaskbar = d.taskbarWindow != nullptr && IsWindow(d.taskbarWindow);
        info.taskbarHorizontal = d.horizontalTaskbar;
        info.taskbarAutoHide = taskbarAutoHide;

        if (d.monitor) {
            MONITORINFOEXW mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(d.monitor, &mi))
                info.workRect = toRectSnapshot(mi.rcWork);

            UINT dpiX = 96;
            UINT dpiY = 96;
            if (SUCCEEDED(GetDpiForMonitor(d.monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY))) {
                info.dpiX = dpiX;
                info.dpiY = dpiY;
                info.scalePercent = static_cast<int>(std::lround(static_cast<double>(dpiX) * 100.0 / 96.0));
            }
        }
        if (!d.deviceName.empty()) {
            DEVMODEW dm{};
            dm.dmSize = sizeof(dm);
            if (EnumDisplaySettingsW(d.deviceName.c_str(), ENUM_CURRENT_SETTINGS, &dm))
                info.refreshHz = dm.dmDisplayFrequency;
        }
        if (info.hasTaskbar) {
            RECT rc{};
            if (GetWindowRect(d.taskbarWindow, &rc))
                info.taskbarRect = toRectSnapshot(rc);
        }
        result.push_back(std::move(info));
    }
    return result;
}

bool readFileSharedUtf8(const std::filesystem::path& path, std::string& out) {
    out.clear();
    HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return false;

    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(handle, &fileSize) || fileSize.QuadPart < 0) {
        CloseHandle(handle);
        return false;
    }

    // 避免单文件过大时全部读入内存：超过上限 2 倍时只读头部与尾部拼接。
    constexpr int64_t kDirectReadLimit = static_cast<int64_t>(kMaxSingleLogBytes) * 2;
    auto readChunk = [handle](std::string& dst, size_t maxRead) {
        std::string buf(maxRead, '\0');
        size_t total = 0;
        while (total < maxRead) {
            const DWORD want = static_cast<DWORD>(std::min<size_t>(maxRead - total, 1024 * 1024));
            DWORD got = 0;
            if (!ReadFile(handle, buf.data() + total, want, &got, nullptr) || got == 0)
                break;
            total += got;
        }
        buf.resize(total);
        dst.append(buf);
    };

    if (fileSize.QuadPart <= kDirectReadLimit) {
        readChunk(out, static_cast<size_t>(fileSize.QuadPart));
    } else {
        const size_t headBytes = 128 * 1024;
        const size_t tailBytes = kMaxSingleLogBytes > headBytes ? kMaxSingleLogBytes - headBytes
                                                                : kMaxSingleLogBytes;
        readChunk(out, headBytes);
        LARGE_INTEGER seekPos{};
        seekPos.QuadPart = fileSize.QuadPart - static_cast<int64_t>(tailBytes);
        if (SetFilePointerEx(handle, seekPos, nullptr, FILE_BEGIN)) {
            out.append("\n... [diagnostic bundle skipped middle of large log] ...\n");
            readChunk(out, tailBytes);
        }
    }
    CloseHandle(handle);
    return true;
}

std::vector<diagnostics::LogFileEntry> collectRecentLogsOnWorker(
    const std::wstring& logDirectory, const std::wstring& sessionFileName,
    const std::string& pendingTail) {
    std::vector<diagnostics::LogFileEntry> entries;
    if (logDirectory.empty())
        return entries;

    const std::filesystem::path dirPath(logDirectory);
    if (!sessionFileName.empty()) {
        std::string raw;
        const auto sessionPath = dirPath / std::filesystem::path(sessionFileName);
        readFileSharedUtf8(sessionPath, raw);
        if (!pendingTail.empty()) {
            const bool alreadyEndedWithTail =
                raw.size() >= pendingTail.size() &&
                raw.compare(raw.size() - pendingTail.size(), pendingTail.size(), pendingTail) == 0;
            if (!alreadyEndedWithTail)
                raw.append(pendingTail);
        }
        if (!raw.empty()) {
            bool truncated = false;
            std::string trimmed = diagnostics::truncateLogContent(raw, kMaxSingleLogBytes, truncated);
            entries.push_back({text_encoding::toUtf8(sessionFileName), std::move(trimmed), truncated});
        }
    }

    struct Candidate {
        std::filesystem::path path;
        std::wstring fileName;
        std::filesystem::file_time_type writeTime{};
    };
    std::vector<Candidate> history;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dirPath, ec)) {
        if (ec)
            break;
        if (!entry.is_regular_file(ec) || ec) {
            ec.clear();
            continue;
        }
        const std::wstring name = entry.path().filename().wstring();
        if (name == sessionFileName)
            continue;
        if (name.rfind(L"QQMusicLyric-", 0) != 0)
            continue;
        if (name.size() < 4 || _wcsicmp(name.c_str() + name.size() - 4, L".log") != 0)
            continue;
        const auto mtime = entry.last_write_time(ec);
        if (ec) {
            ec.clear();
            continue;
        }
        history.push_back({entry.path(), name, mtime});
    }
    std::sort(history.begin(), history.end(),
              [](const Candidate& a, const Candidate& b) { return a.writeTime > b.writeTime; });
    if (history.size() > kMaxHistoryLogFiles)
        history.resize(kMaxHistoryLogFiles);

    for (const auto& item : history) {
        std::string raw;
        if (!readFileSharedUtf8(item.path, raw) || raw.empty())
            continue;
        bool truncated = false;
        std::string trimmed = diagnostics::truncateLogContent(raw, kMaxSingleLogBytes, truncated);
        entries.push_back({text_encoding::toUtf8(item.fileName), std::move(trimmed), truncated});
    }
    return entries;
}

bool readBinaryFileBounded(const std::filesystem::path& path, uint64_t maxBytes,
                           std::string& out) {
    out.clear();
    HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return false;

    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(handle, &fileSize) || fileSize.QuadPart <= 0 ||
        static_cast<uint64_t>(fileSize.QuadPart) > maxBytes) {
        CloseHandle(handle);
        return false;
    }

    const auto expected = static_cast<size_t>(fileSize.QuadPart);
    out.resize(expected);
    size_t total = 0;
    while (total < expected) {
        const DWORD want = static_cast<DWORD>(std::min<size_t>(expected - total, 1024 * 1024));
        DWORD got = 0;
        if (!ReadFile(handle, out.data() + total, want, &got, nullptr) || got == 0)
            break;
        total += got;
    }
    CloseHandle(handle);
    if (total != expected) {
        out.clear();
        return false;
    }
    return true;
}

std::vector<diagnostics::CrashDumpFileEntry> collectCrashDumpsOnWorker(
    const std::wstring& crashesDir, bool includeRawBytes, size_t& localCountOut,
    uint64_t& localBytesOut) {
    std::vector<diagnostics::CrashDumpFileEntry> entries;
    localCountOut = 0;
    localBytesOut = 0;
    if (crashesDir.empty())
        return entries;

    const auto inv = diagnostics::crash_dump::listDumps(
        std::filesystem::path(crashesDir), diagnostics::crash_dump::kMaxRetainedDumps);
    localCountOut = inv.count;
    localBytesOut = inv.totalBytes;

    entries.reserve(inv.files.size());
    for (const auto& item : inv.files) {
        diagnostics::CrashDumpFileEntry entry;
        entry.fileName = text_encoding::toUtf8(item.fileName);
        entry.originalSizeBytes = item.sizeBytes;
        if (includeRawBytes) {
            if (item.sizeBytes > diagnostics::crash_dump::kMaxSingleDumpExportBytes) {
                entry.omittedForSizeLimit = true;
            } else {
                readBinaryFileBounded(item.path,
                                      diagnostics::crash_dump::kMaxSingleDumpExportBytes,
                                      entry.rawBytes);
            }
        }
        entries.push_back(std::move(entry));
    }
    return entries;
}

} // namespace

void App::syncDiagnosticExportBusy() {
    const bool busy = diagnosticSavePickerOpen_ || diagnosticExporting_;
    if (runtimeLogDialog && runtimeLogDialog->isOpen())
        runtimeLogDialog->setExportBusy(busy);
    if (aboutDialog && aboutDialog->isOpen())
        aboutDialog->setExportBusy(busy);
}

void App::syncCrashDumpSummary() {
    const auto inv = diagnostics::crash_dump::listDumps(
        std::filesystem::path(crashesDir_), diagnostics::crash_dump::kMaxRetainedDumps);
    if (runtimeLogDialog && runtimeLogDialog->isOpen())
        runtimeLogDialog->setCrashDumpSummary(inv.count, inv.totalBytes);
    if (aboutDialog && aboutDialog->isOpen())
        aboutDialog->setCrashDumpSummary(inv.count, inv.totalBytes);
}

void App::exportDiagnosticBundle(bool includeCrashDumps) {
    if (shutdownRequested_ || diagnosticSavePickerOpen_ || diagnosticExporting_)
        return;

    runtime_log::writef(L"[action][diagnostics] export-dialog start include-dumps=%d",
                        includeCrashDumps ? 1 : 0);
    diagnosticSavePickerOpen_ = true;
    syncDiagnosticExportBusy();

    const HWND messageWindow = appMessageHwnd_;
    const std::wstring defaultName = defaultDiagnosticZipFileName();

    // IFileSaveDialog 要求 STA；主线程由 C++/WinRT 初始化为 MTA，沿用既有独立 STA 模式。
    std::thread([messageWindow, defaultName, includeCrashDumps] {
        std::wstring selectedPath;
        const HRESULT init =
            CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (SUCCEEDED(init)) {
            IFileSaveDialog* dialog = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER,
                                           IID_PPV_ARGS(&dialog)))) {
                DWORD options = 0;
                if (SUCCEEDED(dialog->GetOptions(&options)))
                    dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT |
                                       FOS_PATHMUSTEXIST);
                const COMDLG_FILTERSPEC filters[] = {
                    {L"诊断包 (*.zip)", L"*.zip"},
                };
                dialog->SetFileTypes(1, filters);
                dialog->SetFileTypeIndex(1);
                dialog->SetDefaultExtension(L"zip");
                dialog->SetTitle(L"导出脱敏诊断包");
                dialog->SetFileName(defaultName.c_str());

                IShellItem* desktop = nullptr;
                if (SUCCEEDED(SHGetKnownFolderItem(FOLDERID_Desktop, KF_FLAG_DEFAULT, nullptr,
                                                   IID_PPV_ARGS(&desktop))) &&
                    desktop) {
                    dialog->SetDefaultFolder(desktop);
                    desktop->Release();
                }

                if (SUCCEEDED(dialog->Show(nullptr))) {
                    IShellItem* item = nullptr;
                    if (SUCCEEDED(dialog->GetResult(&item))) {
                        PWSTR path = nullptr;
                        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                            selectedPath = path;
                            CoTaskMemFree(path);
                        }
                        item->Release();
                    }
                }
                dialog->Release();
            }
            CoUninitialize();
        }

        auto* payload =
            new DiagnosticExportPathPayload{std::move(selectedPath), includeCrashDumps};
        if (!PostMessageW(messageWindow, kMsgDiagnosticExportPathReady, 0,
                          reinterpret_cast<LPARAM>(payload)))
            delete payload;
    }).detach();
}

void App::onDiagnosticExportPathReady(std::unique_ptr<DiagnosticExportPathPayload> payload) {
    diagnosticSavePickerOpen_ = false;
    if (!payload || payload->path.empty() || shutdownRequested_) {
        runtime_log::writef(L"[action][diagnostics] export-dialog cancelled");
        syncDiagnosticExportBusy();
        return;
    }

    const std::wstring outputPath = payload->path;
    const bool includeCrashDumps = payload->includeCrashDumps;
    diagnosticExporting_ = true;
    syncDiagnosticExportBusy();
    runtime_log::writef(L"[action][diagnostics] export start include-dumps=%d",
                        includeCrashDumps ? 1 : 0);

    // 1. 主线程快速采集无阻塞快照（绝不通过 UiThread::invoke 等待任务栏显示线程，
    //    也绝不调用 RuntimeLogger::flushSync）。
    updateRuntimeLogState(monitor.snapshot());
    const auto logSnap = runtimeLogger_.snapshot();
    const auto smtcSnap = monitor.snapshot();
    const auto smtcSelection = monitor.sourceSelection();
    const auto smtcHostDiag = monitor.hostDiagnostics();
    const auto observedGeneric = monitor.observedGenericSources();
    const auto spectrumDiag = spectrum_.diagnostics();
    const auto renderDiag = render_backend::diagnostics();

    diagnostics::DiagnosticBundleInput input;
    input.generatedAt = nowIsoLocalTimestamp();
    input.appName = text_encoding::toUtf8(app_info::kEnglishName);
    input.appVersion = text_encoding::toUtf8(app_info::kVersion);
#if defined(QQMUSICLYRIC_RELEASE_BUILD) && QQMUSICLYRIC_RELEASE_BUILD
    input.buildConfig = "Release";
#else
    input.buildConfig = "Debug";
#endif
    input.processId = GetCurrentProcessId();
    input.isElevated = isProcessElevated();
    input.uptimeMs = GetTickCount64() - startedTickMs_;
    input.startedAfterUiHang = startedAfterUiHang_;
    input.renderModeName = renderModeName(static_cast<RenderMode>(renderMode_));
    input.powerSavingActive = powerSavingActive_;
    input.displaySuspended = displaySuspended_;
    input.fullscreenRenderModeActive = fullscreenRenderModeActive_;
    queryOsEnvironment(input);
    input.monitors = collectMonitors();

    bool anyHostRequestsSpectrum = false;
    size_t hostCount = 0;
    size_t floatingHostCount = 0;
    size_t verticalHostCount = 0;
    size_t nonNormalHostCount = 0;
    forEachHost([&](const TaskbarHost* host) {
        ++hostCount;
        const TaskbarHostDiagnostics h = host->diagnosticsSnapshot();
        const std::wstring devName =
            !h.monitorDeviceName.empty() ? h.monitorDeviceName : host->monitorDeviceName();
        const auto profile = monitorSettingsForDevice(devName);
        const RenderMode hostMode = effectiveRenderModeForHost(host);
        if (profile.viewMode == TaskbarViewMode::Floating)
            ++floatingHostCount;
        if (h.verticalTaskbar)
            ++verticalHostCount;
        if (hostMode != RenderMode::Normal)
            ++nonNormalHostCount;
        if (!taskbarSpectrumSuppressedForNoSpace_ &&
            display_rules::spectrumRequested(settings_, hostMode, h.verticalTaskbar,
                                             profile.viewMode)) {
            anyHostRequestsSpectrum = true;
        }

        diagnostics::TaskbarHostDiagnostic outHost;
        outHost.monitorDeviceName = text_encoding::toUtf8(devName);
        outHost.viewMode = viewModeName(h.viewMode);
        outHost.renderMode = renderModeName(h.renderMode);
        outHost.displayed = h.displayed;
        outHost.verticalTaskbar = h.verticalTaskbar;
        outHost.verticalSystemTaskbar = h.verticalSystemTaskbar;
        outHost.compactTaskbar = h.compactTaskbar;
        outHost.placementStatus = placementStatusName(h.placementStatus);
        outHost.spectrumPlacementStatus = placementStatusName(h.spectrumPlacementStatus);
        outHost.allowOverlap = h.allowOverlap;
        outHost.visibilitySuppressed = h.visibilitySuppressed;
        outHost.displaySuspended = h.displaySuspended;
        outHost.powerSaving = h.powerSaving;
        outHost.dpi = h.dpi;
        outHost.windowRect = toRectSnapshot(h.windowRect);
        outHost.availableMajor = h.availableMajor;
        outHost.probeReady = h.probeReady;
        outHost.uiaButtonCount = h.uiaButtonCount;
        outHost.kugouWindowCount = h.kugouWindowCount;
        outHost.hasTrafficMonitor = h.hasTrafficMonitor;
        outHost.occupiedIntervals = h.occupiedIntervals;
        outHost.deviceGeneration = h.deviceGeneration;
        outHost.lastUpdateTickMs = h.lastUpdateTickMs;
        for (const auto& rate : logSnap.taskbarFrameRates) {
            if (rate.display == devName) {
                outHost.refreshHz = rate.refreshHz;
                outHost.measuredFps = rate.fps;
                break;
            }
        }
        input.taskbarHosts.push_back(std::move(outHost));
    });

    input.renderBackend.preferredBackend =
        renderDiag.preferredBackend == RenderBackend::Software ? "software" : "hardware";
    input.renderBackend.backendGeneration = renderDiag.backendGeneration;
    input.renderBackend.liveSharedDevices = renderDiag.liveSharedDevices;
    input.renderBackend.totalDevicesCreated = renderDiag.totalDevicesCreated;
    input.renderBackend.totalDeviceLost = renderDiag.totalDeviceLost;
    input.renderBackend.totalCreateFailures = renderDiag.totalCreateFailures;
    input.renderBackend.throttleCount = renderDiag.throttleCount;
    input.renderBackend.lastDeviceLostHr = static_cast<uint32_t>(renderDiag.lastDeviceLostHr);
    input.renderBackend.lastCreateFailHr = static_cast<uint32_t>(renderDiag.lastCreateFailHr);
    input.renderBackend.adapterDescription = text_encoding::toUtf8(renderDiag.adapterDescription);
    input.renderBackend.adapterVendorId = renderDiag.adapterVendorId;
    input.renderBackend.adapterDeviceId = renderDiag.adapterDeviceId;
    input.renderBackend.adapterDedicatedVideoMemoryMB = renderDiag.adapterDedicatedVideoMemoryMB;
    input.renderBackend.adapterDriverVersion =
        text_encoding::toUtf8(renderDiag.adapterDriverVersion);

    input.smtc.host.running = smtcHostDiag.running;
    input.smtc.host.pid = smtcHostDiag.pid;
    input.smtc.host.restartCount = smtcHostDiag.restartCount;
    input.smtc.host.lastExitCode = smtcHostDiag.lastExitCode;
    input.smtc.host.lastUptimeMs = smtcHostDiag.lastUptimeMs;
    input.smtc.host.commandOverflowCount = smtcHostDiag.commandOverflowCount;
    input.smtc.sessionAlive = smtcSnap.sessionAlive;
    input.smtc.sessionGeneration = smtcSnap.sessionGeneration;
    input.smtc.player = smtcPlayerName(smtcSnap.player);
    input.smtc.sourceAppUserModelId = text_encoding::toUtf8(smtcSnap.sourceAppUserModelId);
    input.smtc.enhancedSmtc = smtcSnap.enhancedSmtc;
    input.smtc.status = playbackStatusName(smtcSnap.status);
    input.smtc.title = text_encoding::toUtf8(smtcSnap.title);
    input.smtc.artist = text_encoding::toUtf8(smtcSnap.artist);
    input.smtc.album = text_encoding::toUtf8(smtcSnap.album);
    input.smtc.durationMs = smtcSnap.durationMs;
    input.smtc.positionMs = smtcSnap.positionMs;
    input.smtc.timelineStale = smtcSnap.timelineStale;
    input.smtc.canPrev = smtcSnap.canPrev;
    input.smtc.canPlayPause = smtcSnap.canPlayPause;
    input.smtc.canNext = smtcSnap.canNext;
    input.smtc.canSeek = smtcSnap.canSeek;
    input.smtc.canRepeat = smtcSnap.canRepeat;
    input.smtc.canSwitchSource = smtcSnap.canSwitchSource;
    input.smtc.preferredSource = text_encoding::toUtf8(smtcSelection.preferredAppUserModelId);
    for (const auto& src : smtcSelection.available) {
        input.smtc.availableSources.push_back(
            {text_encoding::toUtf8(src.appUserModelId), smtcPlayerName(src.player)});
    }
    for (const auto& id : observedGeneric)
        input.smtc.observedGenericSources.push_back(text_encoding::toUtf8(id));

    refreshKugouTimelinePluginInstall();
    const auto kugouInfo = kugouTimelinePluginInfo();
    diagnostics::PluginDiagnostic kugouPlugin;
    kugouPlugin.id = text_encoding::toUtf8(kugouInfo.id);
    kugouPlugin.name = text_encoding::toUtf8(kugouInfo.name);
    kugouPlugin.bundled = kugouInfo.bundled;
    kugouPlugin.installed = kugouInfo.installed;
    kugouPlugin.enabled = kugouInfo.enabled;
    kugouPlugin.version = text_encoding::toUtf8(kugouInfo.version);
    kugouPlugin.runtimeState = kugouTimelineStateName(kugouTimelineState_);
    kugouPlugin.statusText = text_encoding::toUtf8(kugouInfo.status);
    kugouPlugin.actionStatus = text_encoding::toUtf8(kugouInfo.actionStatus);
    input.plugins.push_back(std::move(kugouPlugin));

    const AudioSessionTarget audioTarget = audioTargetForSnapshot(smtcSnap);
    const bool sourceBlocked = smtcSnap.sessionAlive && audioTarget.empty();
    input.audio.spectrumSettingOn = settings_.spectrumOn_;
    input.audio.spectrumRequested = !displaySuspended_ && anyHostRequestsSpectrum && !sourceBlocked;
    if (settings_.spectrumOn_ && !input.audio.spectrumRequested) {
        if (displaySuspended_)
            input.audio.spectrumSkipReason = "系统处于息屏/锁屏/休眠挂起态";
        else if (hostCount == 0)
            input.audio.spectrumSkipReason = "当前无活跃任务栏宿主";
        else if (taskbarSpectrumSuppressedForNoSpace_)
            input.audio.spectrumSkipReason = "任务栏可用空间不足，已自动隐藏频谱";
        else if (sourceBlocked)
            input.audio.spectrumSkipReason = "当前播放源无法解析为具体音频进程或包族";
        else if (floatingHostCount == hostCount)
            input.audio.spectrumSkipReason = "所有显示器均处于悬浮模式（悬浮模式不显示频谱）";
        else if (verticalHostCount == hostCount)
            input.audio.spectrumSkipReason = "当前任务栏均为竖排布局";
        else if (nonNormalHostCount == hostCount)
            input.audio.spectrumSkipReason = "当前渲染模式非正常模式（低渲染/极简/完全停止）";
        else
            input.audio.spectrumSkipReason = "受当前显示模式或布局约束";
    }
    input.audio.targetDescription = text_encoding::toUtf8(spectrumDiag.targetDescription);
    input.audio.attachedPid = spectrumDiag.attachedPid;
    input.audio.attachedExe = text_encoding::toUtf8(spectrumDiag.attachedExe);
    input.audio.attachSource = text_encoding::toUtf8(spectrumDiag.attachSource);
    input.audio.audioActive = spectrumDiag.audioActive;
    input.audio.lastErrorStage = text_encoding::toUtf8(spectrumDiag.lastErrorStage);
    input.audio.lastErrorHr = static_cast<uint32_t>(spectrumDiag.lastErrorHr);
    input.audio.noDataRebuildCount = spectrumDiag.noDataRebuildCount;

    int volPercent = 0;
    bool volMuted = false;
    input.audio.appVolumeAvailable = appVolume_.query(volPercent, volMuted);
    input.audio.appVolumePercent = volPercent;
    input.audio.appVolumeMuted = volMuted;
    input.audio.otherAppSessionCount = appVolume_.queryOthers().size();

    input.lyric.lyricSource = text_encoding::toUtf8(logSnap.lyricSource);
    input.lyric.coverLoaded = logSnap.coverLoaded;
    input.lyric.coverSource = text_encoding::toUtf8(logSnap.coverSource);
    for (const auto& [label, val] : logSnap.playbackDetails) {
        input.lyric.playbackDetails.emplace_back(text_encoding::toUtf8(label),
                                                 text_encoding::toUtf8(val));
    }
    input.lyric.diagnosticText = text_encoding::toUtf8(logSnap.diagnosticText);
    input.lyric.cpuPercent = logSnap.cpuPercent;
    input.lyric.gpuPercent = logSnap.gpuPercent;
    input.lyric.memoryBytes = logSnap.memoryBytes;
    input.lyric.sessionFileName = text_encoding::toUtf8(logSnap.sessionFileName);
    input.lyric.logRetentionDays = logSnap.retentionDays;

    input.rawSettingsJson = settings_.toJson();
    input.aiApiKeyConfigured = aiApiKeyConfigured_;
    input.tickTickTokenConfigured = idle_.hasTickTickToken();
    input.selfHealing = diagnostics::self_healing::snapshot();
    input.crashDumpsRequested = includeCrashDumps;
    input.redaction = diagnostics::captureSystemRedactionContext(
        configDir(), currentExecutableDirectory(), logSnap.logDirectory);

    const std::wstring logDirectory = logSnap.logDirectory;
    const std::wstring sessionFileName = logSnap.sessionFileName;
    const std::wstring crashesDirectory = crashesDir_;
    const std::string pendingTail = runtimeLogger_.pendingUtf8TailCopy(kMaxPendingLogTailBytes);
    const HWND messageWindow = appMessageHwnd_;

    // 2. 后台可回收线程读取日志与可选转储、脱敏并写 ZIP，结束后投递回主线程。
    diagnosticExportThreads_.start(
        [messageWindow, outputPath, logDirectory, sessionFileName, crashesDirectory, pendingTail,
         includeCrashDumps,
         input = std::move(input)](const std::atomic<bool>& cancelled) mutable {
            if (cancelled.load())
                return;
            input.logFiles =
                collectRecentLogsOnWorker(logDirectory, sessionFileName, pendingTail);
            if (cancelled.load())
                return;
            input.crashDumpFiles = collectCrashDumpsOnWorker(
                crashesDirectory, includeCrashDumps, input.localCrashDumpCount,
                input.localCrashDumpBytes);
            if (cancelled.load())
                return;
            const auto result =
                diagnostics::exportDiagnosticBundle(input, std::filesystem::path(outputPath));
            if (cancelled.load())
                return;
            auto* payload = new DiagnosticExportFinishedPayload{
                result.ok, outputPath, result.bytesWritten, result.includedLogCount,
                result.includedDumpCount, text_encoding::toWide(result.error)};
            if (!PostMessageW(messageWindow, kMsgDiagnosticExportFinished, 0,
                              reinterpret_cast<LPARAM>(payload)))
                delete payload;
        });
}

void App::onDiagnosticExportFinished(std::unique_ptr<DiagnosticExportFinishedPayload> payload) {
    diagnosticExporting_ = false;
    syncDiagnosticExportBusy();
    syncCrashDumpSummary();
    if (!payload || shutdownRequested_)
        return;

    runtime_log::writef(L"[action][diagnostics] export result=%s bytes=%llu logs=%zu dumps=%zu error=%s",
                        payload->ok ? L"ok" : L"failed",
                        static_cast<unsigned long long>(payload->bytesWritten),
                        payload->includedLogCount, payload->includedDumpCount,
                        payload->error.c_str());

    HWND owner = trayHwnd;
    if (runtimeLogDialog && runtimeLogDialog->isOpen())
        owner = runtimeLogDialog->hwnd();
    else if (aboutDialog && aboutDialog->isOpen())
        owner = aboutDialog->hwnd();

    if (!payload->ok) {
        message_dialog::showModal(
            GetModuleHandleW(nullptr), owner, L"导出诊断包失败",
            L"未能生成诊断包，请检查目标目录权限或磁盘空间。\n\n错误详情：" +
                (payload->error.empty() ? L"未知错误" : payload->error),
            L"确定");
        return;
    }

    const std::wstring sizeText = cache_cleanup::formatBytes(payload->bytesWritten);
    std::wstring message;
    if (payload->includedDumpCount > 0) {
        message = L"诊断包已导出（" + sizeText + L"，包含 " +
                  std::to_wstring(payload->includedLogCount) + L" 份近期日志、" +
                  std::to_wstring(payload->includedDumpCount) +
                  L" 份崩溃/卡死转储与异常自愈报告）。\n\n" +
                  L"配置与日志已自动脱敏；所附 .dmp 转储文件为原始二进制快照（未脱敏），"
                  L"请仅在需要定位闪退或卡死时提交。\n\n" +
                  L"保存位置：\n" + payload->outputPath;
    } else {
        message = L"脱敏诊断包已导出（" + sizeText + L"，包含 " +
                  std::to_wstring(payload->includedLogCount) +
                  L" 份近期日志与异常自愈报告）。\n\n" +
                  L"已自动移除 AI API Key、滴答清单与今日诗词 Token 及本地用户路径隐私。\n\n" +
                  L"保存位置：\n" + payload->outputPath;
    }
    const message_dialog::Result choice = message_dialog::showModal(
        GetModuleHandleW(nullptr), owner, L"导出诊断包完成", message, L"打开所在文件夹", L"关闭");
    if (choice == message_dialog::Result::Primary && !shutdownRequested_) {
        const std::wstring arg = L"/select,\"" + payload->outputPath + L"\"";
        ShellExecuteW(nullptr, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
    }
}

} // namespace lyrics_app
