#include "app/application_internal.h"
#include "diagnostics/self_healing.h"
#include "plugins/kugou/kugou_timeline_protocol.h"
#include "ui/settings/ids.h"
#include "util/text_encoding.h"

#include <winver.h>

namespace lyrics_app {
namespace {

constexpr UINT kKugouPluginRemoveRetryMs = 500;
// 子进程收到停用配置后立即结束插件；超过约 5 秒仍无法删除时放弃并提示稍后重试。
constexpr int kKugouPluginRemoveMaxAttempts = 10;
// 安装包勾选「安装酷狗音乐进度插件」后写入的待安装标记，由程序启动时读取一次并删除。
constexpr wchar_t kInstallerRequestKey[] = L"Software\\QQMusicLyric";
constexpr wchar_t kInstallerKugouPluginValue[] = L"PendingKugouTimelinePluginInstall";

// 只读取版本资源，不执行所选文件；PluginId 与协议版本都匹配才视为可用插件。
bool readKugouPluginVersion(const std::wstring& path, std::wstring& version) {
    if (path.empty())
        return false;
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
    if (size == 0)
        return false;
    std::vector<uint8_t> data(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data()))
        return false;
    struct Translation {
        WORD language;
        WORD codePage;
    };
    Translation* translations = nullptr;
    UINT translationBytes = 0;
    if (!VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation",
                        reinterpret_cast<void**>(&translations), &translationBytes) ||
        !translations || translationBytes < sizeof(Translation))
        return false;
    const auto query = [&](const wchar_t* name) -> std::wstring {
        wchar_t key[96]{};
        swprintf_s(key, L"\\StringFileInfo\\%04x%04x\\%s", translations[0].language,
                   translations[0].codePage, name);
        wchar_t* value = nullptr;
        UINT length = 0;
        if (!VerQueryValueW(data.data(), key, reinterpret_cast<void**>(&value), &length) ||
            !value || length == 0)
            return {};
        return std::wstring(value);
    };
    if (query(L"PluginId") != kugou_timeline::kPluginId ||
        query(L"PluginProtocol") != kugou_timeline::kProtocolVersionText)
        return false;
    version = query(L"ProductVersion");
    return true;
}

// 先复制为临时文件再替换，避免复制中断时留下不完整的插件。
bool copyKugouPluginFile(const std::wstring& source, const std::wstring& target, DWORD& error) {
    const size_t slash = target.find_last_of(L'\\');
    if (slash == std::wstring::npos) {
        error = ERROR_PATH_NOT_FOUND;
        return false;
    }
    const std::wstring directory = target.substr(0, slash);
    if (!CreateDirectoryW(directory.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        error = GetLastError();
        return false;
    }
    const std::wstring temporary = target + L".tmp";
    if (!CopyFileW(source.c_str(), temporary.c_str(), FALSE)) {
        error = GetLastError();
        return false;
    }
    if (!MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        error = GetLastError();
        DeleteFileW(temporary.c_str());
        return false;
    }
    return true;
}

bool takeInstallerKugouPluginRequest() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kInstallerRequestKey, 0, KEY_QUERY_VALUE | KEY_SET_VALUE,
                      &key) != ERROR_SUCCESS)
        return false;
    const bool pending = RegQueryValueExW(key, kInstallerKugouPluginValue, nullptr, nullptr,
                                          nullptr, nullptr) == ERROR_SUCCESS;
    if (pending)
        RegDeleteValueW(key, kInstallerKugouPluginValue);
    RegCloseKey(key);
    return pending;
}

} // namespace

std::wstring App::kugouTimelinePluginPath() const {
    const std::wstring dir = configDir();
    return dir.empty() ? std::wstring()
                       : dir + L"\\plugins\\" + kugou_timeline::kExecutableName;
}

// 安装包随主程序附带插件：位于主程序所在目录的 plugins 子目录。
std::wstring App::bundledKugouTimelinePluginPath() const {
    std::wstring executable(32768, L'\0');
    const DWORD length =
        GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    if (length == 0 || length >= executable.size())
        return {};
    executable.resize(length);
    const size_t slash = executable.find_last_of(L'\\');
    if (slash == std::wstring::npos)
        return {};
    return executable.substr(0, slash) + L"\\plugins\\" + kugou_timeline::kExecutableName;
}

void App::refreshKugouTimelinePluginInstall() {
    std::wstring version;
    kugouPluginInstalled_ = readKugouPluginVersion(kugouTimelinePluginPath(), version);
    kugouPluginVersion_ = kugouPluginInstalled_ ? version : std::wstring();
    std::wstring bundledVersion;
    kugouPluginBundled_ = readKugouPluginVersion(bundledKugouTimelinePluginPath(), bundledVersion);
}

// 把程序目录附带的插件复制到配置目录（已存在时覆盖），失败原因写入操作结果。
bool App::copyBundledKugouTimelinePlugin(const wchar_t* trigger) {
    const std::wstring source = bundledKugouTimelinePluginPath();
    const std::wstring target = kugouTimelinePluginPath();
    std::wstring version;
    DWORD error = 0;
    bool copied = false;
    if (!readKugouPluginVersion(source, version)) {
        kugouPluginActionStatus_ = L"程序目录中的插件文件缺失或已损坏，请重新安装本软件。";
    } else if (target.empty() || !copyKugouPluginFile(source, target, error)) {
        kugouPluginActionStatus_ =
            L"复制插件文件失败（错误码 " + std::to_wstring(error) + L"），请稍后重试。";
    } else {
        copied = true;
    }
    runtime_log::writef(L"[action][kugou-timeline] %s result=%s version=%s error=%lu", trigger,
                        copied ? L"installed" : L"failed", version.c_str(), error);
    refreshKugouTimelinePluginInstall();
    if (!copied)
        return false;
    if (!kugouPluginInstalled_) {
        kugouPluginActionStatus_ = L"安装后未能读取插件文件，请重新安装。";
        return false;
    }
    kugouPluginActionStatus_.clear();
    return true;
}

// 在 SMTC 子进程启动前调用，此时插件尚未运行；已安装时用附带的新版覆盖，成功后开启插件。
void App::applyInstallerKugouTimelinePluginRequest() {
    if (!takeInstallerKugouPluginRequest())
        return;
    if (copyBundledKugouTimelinePlugin(L"installer-request") &&
        !settings_.kugouTimelinePluginEnabled_) {
        settings_.kugouTimelinePluginEnabled_ = true;
        saveSettings();
    }
}

void App::syncKugouTimelinePluginToMonitor() {
    const bool active =
        kugouPluginInstalled_ && settings_.kugouTimelinePluginEnabled_ && !kugouPluginRemoving_;
    monitor.setKugouTimelinePlugin(active ? kugouTimelinePluginPath() : std::wstring());
}

std::wstring App::kugouTimelinePluginStatusText() const {
    if (!kugouPluginInstalled_)
        return {};
    if (kugouPluginRemoving_)
        return L"正在停止插件…";
    if (!settings_.kugouTimelinePluginEnabled_)
        return L"已关闭，酷狗音乐的歌词不随播放进度滚动。";
    switch (kugouTimelineState_) {
    case KugouTimelineState::Searching:
        return L"正在查找酷狗音乐的播放进度…";
    case KugouTimelineState::Attached:
        return L"正在读取酷狗音乐的播放进度。";
    case KugouTimelineState::Unsupported:
        return L"当前酷狗音乐版本不受支持，需要更新插件。";
    case KugouTimelineState::Failed:
        return L"插件启动失败或异常退出，稍后自动重试；详情见运行日志。";
    default:
        return L"已开启，播放酷狗音乐时自动读取播放进度。";
    }
}

void App::applyKugouTimelinePluginEnabled(bool on) {
    if (settings_.kugouTimelinePluginEnabled_ == on)
        return;
    settings_.kugouTimelinePluginEnabled_ = on;
    kugouPluginActionStatus_.clear();
    syncKugouTimelinePluginToMonitor();
    logSettingBool(L"kugou-timeline-plugin", on);
    refreshSettingsDialog();
    saveSettings();
}

SettingsPluginInfo App::kugouTimelinePluginInfo() const {
    SettingsPluginInfo info;
    info.id = kugou_timeline::kPluginId;
    info.name = L"酷狗音乐进度插件";
    info.description = L"酷狗音乐不提供播放进度；插件只读读取酷狗进程中的进度，用于同步歌词。";
    info.version = kugouPluginVersion_;
    info.status = kugouTimelinePluginStatusText();
    info.actionStatus = kugouPluginActionStatus_;
    info.bundled = kugouPluginBundled_;
    info.installed = kugouPluginInstalled_;
    info.enabled = settings_.kugouTimelinePluginEnabled_;
    info.busy = kugouPluginRemoving_;
    return info;
}

// 插件约 110 KB，校验版本资源与复制都很快，直接在主线程完成。
void App::installKugouTimelinePlugin() {
    if (kugouPluginInstalled_ || kugouPluginRemoving_ || shutdownRequested_)
        return;
    if (copyBundledKugouTimelinePlugin(L"install")) {
        settings_.kugouTimelinePluginEnabled_ = true;
        syncKugouTimelinePluginToMonitor();
        saveSettings();
    }
    refreshSettingsDialog(true);
}

void App::uninstallKugouTimelinePlugin() {
    if (!kugouPluginInstalled_ || kugouPluginRemoving_ || shutdownRequested_)
        return;
    const HWND owner =
        settingsDialog && settingsDialog->isOpen() ? settingsDialog->hwnd() : trayHwnd;
    const message_dialog::Result result = message_dialog::showModal(
        GetModuleHandleW(nullptr), owner, L"卸载酷狗音乐进度插件",
        L"将停止插件并删除已安装的插件文件。卸载后酷狗音乐的歌词不再随播放进度滚动，"
        L"之后可以重新安装。",
        L"卸载", L"取消", false);
    // 提示框期间可能已开始退出或状态已变化，返回后重新确认。
    if (result != message_dialog::Result::Primary || !kugouPluginInstalled_ ||
        kugouPluginRemoving_ || shutdownRequested_)
        return;
    if (!trayHwnd ||
        !SetTimer(trayHwnd, kTimerKugouPluginRemove, kKugouPluginRemoveRetryMs, nullptr)) {
        kugouPluginActionStatus_ = L"卸载失败，请稍后重试。";
        refreshSettingsDialog(true);
        return;
    }
    kugouPluginRemoving_ = true;
    kugouPluginRemoveAttempts_ = 0;
    kugouPluginActionStatus_.clear();
    // 先停用插件，等待 SMTC 子进程结束插件进程后再删除文件。
    syncKugouTimelinePluginToMonitor();
    runtime_log::writef(L"[action][kugou-timeline] uninstall start");
    refreshSettingsDialog(true);
}

void App::onKugouTimelinePluginRemoveTimer() {
    if (!kugouPluginRemoving_) {
        KillTimer(trayHwnd, kTimerKugouPluginRemove);
        return;
    }
    const std::wstring path = kugouTimelinePluginPath();
    DWORD error = 0;
    bool removed = !path.empty() && DeleteFileW(path.c_str());
    if (!removed) {
        error = path.empty() ? ERROR_PATH_NOT_FOUND : GetLastError();
        removed = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
    }
    if (!removed && ++kugouPluginRemoveAttempts_ < kKugouPluginRemoveMaxAttempts)
        return;
    KillTimer(trayHwnd, kTimerKugouPluginRemove);
    kugouPluginRemoving_ = false;
    if (removed) {
        settings_.kugouTimelinePluginEnabled_ = false;
        kugouPluginActionStatus_ = L"已卸载插件。";
        saveSettings();
    } else {
        kugouPluginActionStatus_ =
            L"卸载失败：插件文件仍被占用（错误码 " + std::to_wstring(error) + L"），请稍后重试。";
    }
    runtime_log::writef(L"[action][kugou-timeline] uninstall result=%s error=%lu",
                        removed ? L"removed" : L"failed", error);
    refreshKugouTimelinePluginInstall();
    syncKugouTimelinePluginToMonitor();
    refreshSettingsDialog(true);
}

void App::onKugouTimelineStatusChanged() {
    const KugouTimelineState state = monitor.kugouTimelineState();
    if (state == kugouTimelineState_)
        return;
    kugouTimelineState_ = state;
    if (state == KugouTimelineState::Unsupported || state == KugouTimelineState::Failed) {
        diagnostics::self_healing::record(
            diagnostics::HealingCategory::PluginRetry,
            state == KugouTimelineState::Unsupported ? diagnostics::HealingOutcome::Degraded
                                                     : diagnostics::HealingOutcome::Failed,
            state == KugouTimelineState::Unsupported ? "kugou_plugin_unsupported"
                                                     : "kugou_plugin_failed",
            "version=" + text_encoding::toUtf8(kugouPluginVersion_));
    }
    refreshSettingsDialog(true);
}

// 只在酷狗音乐正在播放时提示：未安装插件提示安装，已安装但关闭提示开启，两类各提示一次。
// 通知发出成功后才记为已提示，托盘尚未就绪时留到下次播放再试。
void App::maybePromptKugouTimelinePlugin(const SmtcSnapshot& snap) {
    if (!snap.sessionAlive || snap.player != SmtcPlayerType::KuGou ||
        snap.status != PlaybackStatus::Playing || kugouPluginRemoving_ || shutdownRequested_)
        return;
    const bool needInstall =
        !kugouPluginInstalled_ && kugouPluginBundled_ && !settings_.kugouPluginInstallPrompted_;
    const bool needEnable = kugouPluginInstalled_ && !settings_.kugouTimelinePluginEnabled_ &&
                            !settings_.kugouPluginEnablePrompted_;
    if (!needInstall && !needEnable)
        return;
    const bool shown = showTrayNotification(
        TrayNotificationKind::KugouPlugin,
        needInstall ? L"安装酷狗音乐进度插件" : L"开启酷狗音乐进度插件",
        needInstall ? L"酷狗音乐不提供播放进度，安装插件后歌词可随播放进度滚动。点击前往设置安装。"
                    : L"酷狗音乐进度插件已关闭，开启后歌词可随播放进度滚动。点击前往设置开启。");
    runtime_log::writef(L"[action][kugou-timeline] system-notification kind=%s ok=%d",
                        needInstall ? L"install" : L"enable", shown ? 1 : 0);
    if (!shown)
        return;
    if (needInstall)
        settings_.kugouPluginInstallPrompted_ = true;
    else
        settings_.kugouPluginEnablePrompted_ = true;
    saveSettings();
}

// 点击通知时打开设置并定位到插件列表。
void App::revealKugouTimelinePluginSetting() {
    showSettings();
    if (settingsDialog && settingsDialog->isOpen())
        settingsDialog->revealSetting(settings_ui::kIdPlugins);
}

} // namespace lyrics_app
