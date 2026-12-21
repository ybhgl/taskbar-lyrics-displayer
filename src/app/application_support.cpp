#include "app/application_internal.h"
#include "media/player_source.h"
#include "util/process_elevation.h"
#include <shellapi.h>
#include <sddl.h>
#include <taskschd.h>
#include <oleauto.h>
namespace lyrics_app {
const wchar_t* trayCommandName(int command) {
    switch (command) {
    case kCmdToggleTaskbar:
        return L"toggle-taskbar";
    case kCmdSpectrum:
        return L"spectrum";
    case kCmdAutoStart:
        return L"autostart";
    case kCmdAutoStartElevated:
        return L"autostart-elevated";
    case kCmdFollowAlbum:
        return L"follow-album";
    case kCmdSecondaryTranslation:
        return L"secondary-translation";
    case kCmdSecondaryRomanization:
        return L"secondary-romanization";
    case kCmdAiSecondaryRomanization:
        return L"ai-secondary-romanization";
    case kCmdSongInfo:
        return L"song-info";
    case kCmdAlbumCover:
        return L"album-cover";
    case kCmdAlbumCoverEffectDefault:
        return L"album-cover-effect-default";
    case kCmdAlbumCoverEffectVinyl:
        return L"album-cover-effect-vinyl";
    case kCmdDoubleLineLyrics:
        return L"double-line-lyrics";
    case kCmdPlatformIcon:
        return L"platform-icon";
    case kCmdAbout:
        return L"about";
    case kCmdOnboarding:
        return L"onboarding";
    case kCmdLyricAlignLeft:
        return L"lyric-align-left";
    case kCmdLyricAlignCenter:
        return L"lyric-align-center";
    case kCmdLyricAlignRight:
        return L"lyric-align-right";
    case kCmdHoverPlaybackControls:
        return L"hover-playback-controls";
    case kCmdSettings:
        return L"settings";
    case kCmdSwitchLyricSource:
        return L"switch-lyric-source";
    case kCmdRuntimeLog:
        return L"runtime-log";
    case kCmdRenderModeNormal:
        return L"render-mode-normal";
    case kCmdRenderModeLow:
        return L"render-mode-low";
    case kCmdRenderModeStopped:
        return L"render-mode-stopped";
    case kCmdRenderModeMinimal:
        return L"render-mode-minimal";
    case kCmdSecondaryOff:
        return L"secondary-off";
    case kCmdTaskbarModeEmbedded:
        return L"taskbar-mode-embedded";
    case kCmdTaskbarModeImmersive:
        return L"taskbar-mode-immersive";
    case kCmdTaskbarModeAppBar:
        return L"taskbar-mode-appbar";
    case kCmdAppBarTop:
        return L"appbar-top";
    case kCmdAppBarBottom:
        return L"appbar-bottom";
    case kCmdTaskbarModeFloating:
        return L"taskbar-mode-floating";
    case kCmdFloatingStyleBar:
        return L"floating-style-bar";
    case kCmdFloatingStyleCapsule:
        return L"floating-style-capsule";
    case kCmdFloatingStylePanel:
        return L"floating-style-panel";
    case kCmdFloatingCapsuleAutoHide:
        return L"floating-capsule-auto-collapse";
    case kCmdFloatingCapsuleHorizontal:
        return L"floating-capsule-horizontal";
    case kCmdFloatingCapsuleVertical:
        return L"floating-capsule-vertical";
    case kCmdFloatingTopmost:
        return L"floating-topmost";
    case kCmdFloatingLocked:
        return L"floating-locked";
    case kCmdPickFont:
        return L"pick-font";
    case kCmdFontColorEffect:
        return L"font-color-effect";
    case kCmdManualSearch:
        return L"manual-search";
    case kCmdRestart:
        return L"restart";
    case kCmdGenericSmtc:
        return L"generic-smtc";
    case kCmdExit:
        return L"exit";
    default:
        if (command >= kCmdTaskbarAnchorBase &&
            command < kCmdTaskbarAnchorBase + kCmdTaskbarAnchorMax)
            return L"taskbar-position-anchor";
        return L"unknown";
    }
}

const wchar_t* coverSourceDisplayName(CoverSource source) {
    switch (source) {
    case CoverSource::Smtc:
        return L"系统 SMTC";
    case CoverSource::QqApi:
        return L"QQ 音乐接口";
    case CoverSource::NeteaseApi:
        return L"网易云音乐接口";
    case CoverSource::MusicBrainz:
        return L"MusicBrainz / Cover Art Archive";
    default:
        return L"";
    }
}

COLORREF defaultFloatingCardBackgroundColor() {
    return fluent::isDarkMode(fluent::ThemeTarget::Window) ? RGB(0, 0, 0) : RGB(255, 255, 255);
}

const wchar_t* fontStyleLabel(LyricFontStyle style) {
    switch (style) {
    case LyricFontStyle::Bold:
        return L"加粗";
    case LyricFontStyle::Italic:
        return L"斜体";
    case LyricFontStyle::BoldItalic:
        return L"粗斜体";
    default:
        return L"常规";
    }
}

int spectrumStyleIndex(SpectrumStyle style) {
    switch (style) {
    case SpectrumStyle::Bars:
        return 1;
    case SpectrumStyle::DreamyWave:
        return 2;
    case SpectrumStyle::Segmented:
        return 3;
    case SpectrumStyle::BottomBand:
        return 4;
    case SpectrumStyle::Default:
    default:
        return 0;
    }
}

int idleQuoteBackgroundIndex(IdleQuoteBackground background) {
    switch (background) {
    case IdleQuoteBackground::FallingLeaves:
        return 1;
    case IdleQuoteBackground::TwinklingStars:
        return 2;
    case IdleQuoteBackground::BinaryRain:
        return 3;
    case IdleQuoteBackground::FloatingParticles:
        return 4;
    case IdleQuoteBackground::None:
    default:
        return 0;
    }
}

int idleQuoteBackgroundScopeIndex(IdleQuoteBackgroundScope scope) {
    switch (scope) {
    case IdleQuoteBackgroundScope::Lyrics:
        return 2;
    case IdleQuoteBackgroundScope::All:
        return 3;
    case IdleQuoteBackgroundScope::None:
        return 0;
    case IdleQuoteBackgroundScope::DailyQuote:
    default:
        return 1;
    }
}

std::wstring normalizeIdleCustomWelcome(std::wstring text) {
    if (text.size() > kIdleCustomWelcomeMaxLen)
        text.resize(kIdleCustomWelcomeMaxLen);
    const bool allSpace =
        std::all_of(text.begin(), text.end(), [](wchar_t c) { return iswspace(c) != 0; });
    if (allSpace)
        text.clear();
    return text;
}

bool validExePath(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
        return false;
    const size_t dot = path.find_last_of(L'.');
    return dot != std::wstring::npos && _wcsicmp(path.c_str() + dot, L".exe") == 0;
}

std::wstring fallbackExeName(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    const size_t start = slash == std::wstring::npos ? 0 : slash + 1;
    std::wstring name = path.substr(start);
    const size_t dot = name.find_last_of(L'.');
    if (dot != std::wstring::npos)
        name.resize(dot);
    return name;
}

std::wstring configDir() {
    PWSTR p = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p)) && p) {
        dir = p;
        CoTaskMemFree(p);
        dir += L"\\QQMusicLyric";
        CreateDirectoryW(dir.c_str(), nullptr);
    }
    return dir;
}

void registerProcessNotificationIdentity() {
    // 导出内嵌通知图标到用户配置目录，供 Windows 11 AUMID 注册表 IconUri 引用。
    std::wstring iconPath;
    if (const std::wstring dir = configDir(); !dir.empty()) {
        iconPath = dir + L"\\notification-icon.ico";
        HMODULE module = GetModuleHandleW(nullptr);
        if (HRSRC res = FindResourceW(module, MAKEINTRESOURCEW(104), RT_RCDATA)) {
            const DWORD resSize = SizeofResource(module, res);
            if (HGLOBAL loaded = LoadResource(module, res); loaded && resSize > 0) {
                if (const void* bytes = LockResource(loaded)) {
                    std::error_code ec;
                    const bool exists = std::filesystem::exists(iconPath, ec);
                    const auto existingSize = exists ? std::filesystem::file_size(iconPath, ec) : 0;
                    if (!exists || ec || existingSize != static_cast<uintmax_t>(resSize)) {
                        std::ofstream out(std::filesystem::path(iconPath),
                                          std::ios::binary | std::ios::trunc);
                        if (out)
                            out.write(static_cast<const char*>(bytes),
                                      static_cast<std::streamsize>(resSize));
                    }
                }
            }
        }
    }

    const std::wstring keyPath =
        std::wstring(L"Software\\Classes\\AppUserModelId\\") + app_info::kAppUserModelId;
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, keyPath.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr,
                        &key, nullptr) == ERROR_SUCCESS) {
        const std::wstring displayName = app_info::kName;
        RegSetValueExW(key, L"DisplayName", 0, REG_SZ,
                       reinterpret_cast<const BYTE*>(displayName.c_str()),
                       static_cast<DWORD>((displayName.size() + 1) * sizeof(wchar_t)));
        std::error_code ec;
        if (!iconPath.empty() && std::filesystem::exists(iconPath, ec)) {
            RegSetValueExW(key, L"IconUri", 0, REG_SZ,
                           reinterpret_cast<const BYTE*>(iconPath.c_str()),
                           static_cast<DWORD>((iconPath.size() + 1) * sizeof(wchar_t)));
        }
        RegCloseKey(key);
    }

    SetCurrentProcessExplicitAppUserModelID(app_info::kAppUserModelId);
}

namespace {

template <typename T>
class ComRef {
public:
    ComRef() = default;
    ~ComRef() { reset(); }
    ComRef(const ComRef&) = delete;
    ComRef& operator=(const ComRef&) = delete;
    T** put() {
        reset();
        return &ptr_;
    }
    T* get() const { return ptr_; }
    T* operator->() const { return ptr_; }
    explicit operator bool() const { return ptr_ != nullptr; }
    void reset() {
        if (ptr_) {
            ptr_->Release();
            ptr_ = nullptr;
        }
    }

private:
    T* ptr_ = nullptr;
};

std::wstring moduleFilePath() {
    std::wstring path(32768, L'\0');
    const DWORD length =
        GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size())
        return {};
    path.resize(length);
    return path;
}

bool runAutoStartValueExists() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
        return false;
    DWORD type = 0, size = 0;
    const LONG ret = RegQueryValueExW(key, kAutoStartValueName, nullptr, &type, nullptr, &size);
    RegCloseKey(key);
    return ret == ERROR_SUCCESS && type == REG_SZ;
}

bool writeRunAutoStart(bool enable) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS)
        return false;
    LONG ret = ERROR_SUCCESS;
    if (enable) {
        const std::wstring executable = moduleFilePath();
        if (executable.empty()) {
            RegCloseKey(key);
            return false;
        }
        std::wstring cmd = L"\""; // 引号包裹，防止含空格路径解析失败
        cmd += executable;
        cmd += L"\"";
        ret = RegSetValueExW(key, kAutoStartValueName, 0, REG_SZ,
                             reinterpret_cast<const BYTE*>(cmd.c_str()),
                             static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        ret = RegDeleteValueW(key, kAutoStartValueName);
        if (ret == ERROR_FILE_NOT_FOUND)
            ret = ERROR_SUCCESS;
    }
    RegCloseKey(key);
    return ret == ERROR_SUCCESS;
}

bool connectTaskService(ComRef<ITaskService>& service, ComRef<ITaskFolder>& folder) {
    if (FAILED(CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER,
                                IID_ITaskService, reinterpret_cast<void**>(service.put()))))
        return false;
    VARIANT empty;
    VariantInit(&empty);
    if (FAILED(service->Connect(empty, empty, empty, empty)))
        return false;
    BSTR rootPath = SysAllocString(L"\\");
    if (!rootPath)
        return false;
    const HRESULT hr = service->GetFolder(rootPath, folder.put());
    SysFreeString(rootPath);
    return SUCCEEDED(hr) && folder.get();
}

bool elevatedAutoStartTaskExists() {
    ComRef<ITaskService> service;
    ComRef<ITaskFolder> folder;
    if (!connectTaskService(service, folder))
        return false;
    ComRef<IRegisteredTask> task;
    BSTR name = SysAllocString(kAutoStartTaskName);
    if (!name)
        return false;
    const HRESULT hr = folder->GetTask(name, task.put());
    SysFreeString(name);
    return SUCCEEDED(hr) && task.get();
}

bool deleteElevatedAutoStartTask() {
    ComRef<ITaskService> service;
    ComRef<ITaskFolder> folder;
    if (!connectTaskService(service, folder))
        return false;
    BSTR name = SysAllocString(kAutoStartTaskName);
    if (!name)
        return false;
    ComRef<IRegisteredTask> existing;
    if (FAILED(folder->GetTask(name, existing.put())) || !existing) {
        SysFreeString(name);
        return true; // 任务本就不存在，无需写权限
    }
    const HRESULT hr = folder->DeleteTask(name, 0);
    SysFreeString(name);
    return SUCCEEDED(hr) || hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
}

std::wstring currentUserSidString() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) || !token)
        return {};
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    if (size == 0) {
        CloseHandle(token);
        return {};
    }
    std::vector<BYTE> buffer(size);
    const bool ok = GetTokenInformation(token, TokenUser, buffer.data(), size, &size) != FALSE;
    CloseHandle(token);
    if (!ok)
        return {};
    const auto* user = reinterpret_cast<const TOKEN_USER*>(buffer.data());
    LPWSTR sidText = nullptr;
    if (!ConvertSidToStringSidW(user->User.Sid, &sidText) || !sidText)
        return {};
    std::wstring result = sidText;
    LocalFree(sidText);
    return result;
}

bool createElevatedAutoStartTask() {
    const std::wstring executable = moduleFilePath();
    if (executable.empty())
        return false;
    std::wstring workingDirectory = executable;
    const size_t slash = workingDirectory.find_last_of(L"\\/");
    if (slash == std::wstring::npos)
        return false;
    workingDirectory.resize(slash);
    const std::wstring userSid = currentUserSidString();

    ComRef<ITaskService> service;
    ComRef<ITaskFolder> folder;
    if (!connectTaskService(service, folder))
        return false;
    ComRef<ITaskDefinition> task;
    if (FAILED(service->NewTask(0, task.put())) || !task)
        return false;

    ComRef<IRegistrationInfo> registrationInfo;
    if (SUCCEEDED(task->get_RegistrationInfo(registrationInfo.put())) && registrationInfo) {
        if (BSTR author = SysAllocString(L"WindowsTaskbarLyrics")) {
            registrationInfo->put_Author(author);
            SysFreeString(author);
        }
        if (BSTR description =
                SysAllocString(L"登录时以管理员权限启动 Windows 任务栏歌词，用于完整显示按进程网络流量。")) {
            registrationInfo->put_Description(description);
            SysFreeString(description);
        }
    }

    ComRef<IPrincipal> principal;
    if (FAILED(task->get_Principal(principal.put())) || !principal)
        return false;
    if (FAILED(principal->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN)) ||
        FAILED(principal->put_RunLevel(TASK_RUNLEVEL_HIGHEST)))
        return false;
    if (!userSid.empty()) {
        if (BSTR userId = SysAllocString(userSid.c_str())) {
            principal->put_UserId(userId);
            SysFreeString(userId);
        }
    }

    ComRef<ITriggerCollection> triggers;
    if (FAILED(task->get_Triggers(triggers.put())) || !triggers)
        return false;
    ComRef<ITrigger> baseTrigger;
    if (FAILED(triggers->Create(TASK_TRIGGER_LOGON, baseTrigger.put())) || !baseTrigger)
        return false;
    ComRef<ILogonTrigger> logonTrigger;
    if (FAILED(baseTrigger->QueryInterface(IID_ILogonTrigger,
                                           reinterpret_cast<void**>(logonTrigger.put()))))
        return false;
    if (!userSid.empty()) {
        if (BSTR userId = SysAllocString(userSid.c_str())) {
            logonTrigger->put_UserId(userId);
            SysFreeString(userId);
        }
    }
    logonTrigger->put_Enabled(VARIANT_TRUE);

    ComRef<IActionCollection> actions;
    if (FAILED(task->get_Actions(actions.put())) || !actions)
        return false;
    ComRef<IAction> baseAction;
    if (FAILED(actions->Create(TASK_ACTION_EXEC, baseAction.put())) || !baseAction)
        return false;
    ComRef<IExecAction> execAction;
    if (FAILED(baseAction->QueryInterface(IID_IExecAction,
                                          reinterpret_cast<void**>(execAction.put()))))
        return false;
    if (BSTR path = SysAllocString(executable.c_str())) {
        execAction->put_Path(path);
        SysFreeString(path);
    }
    if (BSTR directory = SysAllocString(workingDirectory.c_str())) {
        execAction->put_WorkingDirectory(directory);
        SysFreeString(directory);
    }

    ComRef<ITaskSettings> settings;
    if (FAILED(task->get_Settings(settings.put())) || !settings)
        return false;
    settings->put_DisallowStartIfOnBatteries(VARIANT_FALSE);
    settings->put_StopIfGoingOnBatteries(VARIANT_FALSE);
    settings->put_StartWhenAvailable(VARIANT_TRUE);
    settings->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW);
    settings->put_Enabled(VARIANT_TRUE);
    if (BSTR noLimit = SysAllocString(L"PT0S")) {
        settings->put_ExecutionTimeLimit(noLimit);
        SysFreeString(noLimit);
    }

    VARIANT empty;
    VariantInit(&empty);
    BSTR name = SysAllocString(kAutoStartTaskName);
    if (!name)
        return false;
    const HRESULT hr = folder->RegisterTaskDefinition(
        name, task.get(), TASK_CREATE_OR_UPDATE, empty, empty, TASK_LOGON_INTERACTIVE_TOKEN, empty,
        nullptr);
    SysFreeString(name);
    return SUCCEEDED(hr);
}

// 当前非管理员时，以 runas 拉起自身辅助进程完成计划任务创建/删除；用户取消 UAC 不视为错误弹窗。
bool launchElevatedAutoStartHelper(AutoStartMode mode, bool& cancelled) {
    cancelled = false;
    const std::wstring executable = moduleFilePath();
    if (executable.empty())
        return false;
    std::wstring parameters = kApplyAutoStartArgument;
    parameters += L" ";
    parameters += std::to_wstring(static_cast<int>(mode));
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    info.lpVerb = L"runas";
    info.lpFile = executable.c_str();
    info.lpParameters = parameters.c_str();
    info.nShow = SW_HIDE;
    if (!ShellExecuteExW(&info)) {
        cancelled = GetLastError() == ERROR_CANCELLED;
        return false;
    }
    if (!info.hProcess)
        return false;
    const DWORD wait = WaitForSingleObject(info.hProcess, 30000);
    DWORD exitCode = 1;
    const bool exited =
        wait == WAIT_OBJECT_0 && GetExitCodeProcess(info.hProcess, &exitCode) != FALSE;
    CloseHandle(info.hProcess);
    return exited && exitCode == 0;
}

} // namespace

AutoStartMode autoStartMode() {
    if (elevatedAutoStartTaskExists())
        return AutoStartMode::Elevated;
    return runAutoStartValueExists() ? AutoStartMode::Standard : AutoStartMode::Off;
}

bool applyAutoStartMode(AutoStartMode mode) {
    switch (mode) {
    case AutoStartMode::Off:
        return deleteElevatedAutoStartTask() && writeRunAutoStart(false);
    case AutoStartMode::Standard:
        if (!deleteElevatedAutoStartTask())
            return false;
        return writeRunAutoStart(true);
    case AutoStartMode::Elevated:
        if (!createElevatedAutoStartTask())
            return false;
        return writeRunAutoStart(false);
    }
    return false;
}

void App::applyAutoStartModeSetting(AutoStartMode mode) {
    const AutoStartMode current = autoStartMode();
    if (current == mode) {
        refreshSettingsDialog(true);
        return;
    }
    const bool taskChangeNeeded =
        current == AutoStartMode::Elevated || mode == AutoStartMode::Elevated;
    bool ok = false;
    if (taskChangeNeeded && !process_elevation::isElevated()) {
        bool cancelled = false;
        ok = launchElevatedAutoStartHelper(mode, cancelled);
        runtime_log::writef(L"[autostart] helper mode=%d ok=%d cancelled=%d",
                            static_cast<int>(mode), ok ? 1 : 0, cancelled ? 1 : 0);
        if (!ok && !cancelled) {
            message_dialog::showModal(
                GetModuleHandleW(nullptr), trayHwnd, L"开机自启动",
                L"设置管理员权限开机自启动失败，请重试或以管理员权限运行后再设置。", L"确定");
        }
    } else {
        ok = applyAutoStartMode(mode);
        runtime_log::writef(L"[autostart] apply mode=%d ok=%d", static_cast<int>(mode),
                            ok ? 1 : 0);
        if (!ok) {
            message_dialog::showModal(GetModuleHandleW(nullptr), trayHwnd, L"开机自启动",
                                      L"保存开机自启动设置失败。", L"确定");
        }
    }
    refreshSettingsDialog(true);
}

AudioSessionTarget audioTargetForSnapshot(const SmtcSnapshot& snap) {
    if (!snap.sessionAlive)
        return {};
    return platform_icon::resolveSourceAudioTarget(snap.player, snap.sourceAppUserModelId);
}

fluent::NativeMenuIcon ownMenuIcon(HICON icon) {
    return fluent::NativeMenuIcon(icon, [](std::remove_pointer_t<HICON>* value) {
        if (value)
            DestroyIcon(value);
    });
}

fluent::NativeMenuIcon shellIconForPath(const std::wstring& path) {
    if (path.empty())
        return {};
    SHFILEINFOW info{};
    if (SHGetFileInfoW(path.c_str(), 0, &info, sizeof(info), SHGFI_ICON | SHGFI_SMALLICON) == 0 ||
        !info.hIcon)
        return {};
    return ownMenuIcon(info.hIcon);
}
} // namespace lyrics_app
