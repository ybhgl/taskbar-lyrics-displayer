#pragma once
#include "lyric/cover_provider.h"
#include "lyric/lyric_provider.h"
#include "idle/idle_quote_provider.h"
#include "idle/ticktick_provider.h"
#include "app_info.h"
#include "ui/font_style.h"
#include "ui/lyric_window.h"
#include "ui/taskbar_host.h"
#include "ui/app_icon.h"
#include "ui/about_dialog.h"
#include "update/startup_update_check.h"
#include "ui/manual_search_dialog.h"
#include "ui/font_picker_dialog.h"
#include "ui/font_color_dialog.h"
#include "ui/idle_app_name_dialog.h"
#include "ui/onboarding_dialog.h"
#include "ui/settings_dialog.h"
#include "ui/settings/cache_info.h"
#include "ui/song_toast.h"
#include "ui/battery_alert_dialog.h"
#include "ui/battery_poll_dialog.h"
#include "ui/battery_alert_toast.h"
#include "model/battery_alert.h"
#include "monitor/battery_status_monitor.h"
#include "ui/runtime_log_dialog.h"
#include "ui/dialog_notify.h"
#include "ui/message_dialog.h"
#include "ui/fluent_chrome.h"
#include "ui/fluent_dialog_surface.h"
#include "ui/fluent_menu.h"
#include "ui/fluent_theme.h"
#include "ui/settings_icons.h"
#include "ui/platform_icon.h"
#include "media/smtc_monitor.h"
#include "media/audio_spectrum.h"
#include "media/app_volume.h"
#include "media/playback_controller.h"
#include "media/track_identity.h"
#include "logging/runtime_logger.h"
#include "monitor/ui_hang_watchdog.h"
#include "settings/settings_store.h"
#include "settings/app_settings.h"
#include "model/taskbar_appearance.h"
#include "idle/idle_controller.h"
#include "app/messages.h"
#include "app/presentation_model.h"
#include "util/background_threads.h"
#include "util/cache_cleanup.h"

#include <windows.h>
#include <windowsx.h>
#include <winrt/Windows.Foundation.h>
#include <dwmapi.h>
#include <propkey.h>
#include <propsys.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wtsapi32.h>

#include <nlohmann/json.hpp>

#include <atomic>
#include <array>
#include <cstdio>
#include <cwctype>
#include <exception>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <io.h>
#include <algorithm>
#include <cmath>
#include <ctime>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace lyrics_app {

// QQ 与椒盐音乐切歌时 SMTC 可能把媒体属性与时间线拆成多条事件投递，歌词请求延迟到
// 这批事件合并完成后发出，避免按不完整的标题/歌手/时长先发出无效请求。
constexpr UINT_PTR kTimerLyricDebounce = 3;
// 切歌弹窗等待封面的超时：SMTC 把封面拆在切歌事件批的后续事件里投递，
// 短暂等待可以带封面弹出；超时则按无封面弹出，不再干等。
constexpr UINT_PTR kTimerSongToastCover = 4;
// 每日一言只按本地周期检查；命中同一周期时不会重复请求网络。
constexpr UINT_PTR kTimerIdleQuote = 5;
// 开机自启时网络或滴答清单服务可能尚未就绪；启动同步失败后按递增间隔补试，
// 避免一次瞬时网络失败让今日任务在本次运行中一直缺席。
constexpr UINT_PTR kTimerTaskbarAutoRestore = 7;
constexpr UINT_PTR kTimerBackgroundSettingsSave = 8;
constexpr UINT_PTR kTimerTaskbarDisplayRebuildRetry = 9;
constexpr UINT_PTR kTimerFullscreenCheck = 10;
constexpr UINT_PTR kTimerTaskbarMissingMonitorCheck = 11;
constexpr UINT_PTR kTimerAutoUpdateCheck = 12;
// 卸载酷狗进度插件时等待插件进程结束后再删除文件，按固定间隔重试。
constexpr UINT_PTR kTimerKugouPluginRemove = 13;
// 启动完成后延后执行一次全量缓存 LRU 巡检，避开冷启动高峰。
constexpr UINT_PTR kTimerCacheStartupEvict = 14;
constexpr UINT kCacheStartupEvictDelayMs = 20 * 1000;
constexpr UINT kTaskbarAutoRestoreMs = 1000;
constexpr UINT kTaskbarDisplayRebuildRetryMs = 500;
constexpr int kTaskbarDisplayRebuildMaxRetries = 6;
constexpr UINT kTaskbarMissingMonitorCheckMs = 1000;
constexpr int kTaskbarMissingMonitorMaxChecks = 12;
constexpr UINT kSongToastCoverWaitMs = 350;
constexpr UINT kBackgroundSettingsSaveDebounceMs = 300;
constexpr UINT kIdleQuoteCheckMs = 60 * 1000;
constexpr UINT kFullscreenCheckMs = 500;
constexpr UINT kTrayMsg = WM_APP + 200;
constexpr UINT kTrayIconId = 1;
constexpr UINT kCmdToggleTaskbar = 101;
constexpr UINT kCmdOnboarding = 102;
constexpr UINT kCmdPickFont = 105;
constexpr UINT kCmdExit = 106;
constexpr UINT kCmdManualSearch = 107;
constexpr UINT kCmdFontColorEffect = 108;
constexpr UINT kCmdSpectrum = 111;
constexpr UINT kCmdAutoStart = 112;
constexpr UINT kCmdAutoStartElevated = 110;
constexpr UINT kCmdFollowAlbum = 113;
constexpr UINT kCmdSecondaryTranslation = 114;
constexpr UINT kCmdSecondaryRomanization = 115;
constexpr UINT kCmdSongInfo = 116;
constexpr UINT kCmdAlbumCover = 117;
constexpr UINT kCmdAlbumCoverEffectDefault = 118;
constexpr UINT kCmdAlbumCoverEffectVinyl = 119;
constexpr UINT kCmdDoubleLineLyrics = 120;
constexpr UINT kCmdPlatformIcon = 121;
constexpr UINT kCmdAbout = 122;
constexpr UINT kCmdLyricAlignLeft = 123;
constexpr UINT kCmdLyricAlignCenter = 124;
constexpr UINT kCmdLyricAlignRight = 125;
constexpr UINT kCmdHoverPlaybackControls = 126;
constexpr UINT kCmdSettings = 127;
constexpr UINT kCmdSwitchLyricSource = 128;
constexpr UINT kCmdRuntimeLog = 129;
constexpr UINT kCmdRenderModeNormal = 130;
constexpr UINT kCmdRenderModeLow = 131;
constexpr UINT kCmdRenderModeStopped = 132;
constexpr UINT kCmdRenderModeMinimal = 133;
constexpr UINT kCmdSecondaryOff = 134;
constexpr UINT kCmdTaskbarModeEmbedded = 135;
constexpr UINT kCmdTaskbarModeImmersive = 136;
constexpr UINT kCmdTaskbarModeAppBar = 137;
constexpr UINT kCmdAppBarTop = 138;
constexpr UINT kCmdAppBarBottom = 139;
constexpr UINT kCmdRestart = 140;
constexpr UINT kCmdGenericSmtc = 141;
constexpr UINT kCmdAiSecondaryRomanization = 143;
constexpr UINT kCmdTaskbarModeFloating = 144;
constexpr UINT kCmdFloatingStyleBar = 145;
constexpr UINT kCmdFloatingStyleCapsule = 146;
constexpr UINT kCmdFloatingCapsuleAutoHide = 147;
constexpr UINT kCmdFloatingTopmost = 148;
constexpr UINT kCmdFloatingLocked = 149;
// 显示器菜单占用 kCmdTaskbarMonitorBase 起的连续编号，新增命令使用其前方空闲编号。
constexpr UINT kCmdFloatingCapsuleHorizontal = 142;
constexpr UINT kCmdFloatingCapsuleVertical = 104;
constexpr UINT kCmdFloatingStylePanel = 103;
constexpr int kCmdTaskbarMonitorAll = 150;
constexpr int kCmdTaskbarMonitorBase = 151;
constexpr int kDockQuickAppCommandBase = 21000;
constexpr int kCmdTaskbarAnchorBase = 22000;
constexpr int kCmdTaskbarAnchorMax = 64;
constexpr int kCmdPlaybackSourceLatest = 23000;
constexpr int kCmdPlaybackSourceCustom = kCmdPlaybackSourceLatest + 1;
constexpr int kCmdPlaybackSourceBase = kCmdPlaybackSourceCustom + 1;
constexpr int kCmdAiTranslationStyleBase = 24000;
constexpr int kCmdManagePlaybackPriority = 24999;
constexpr int kUpdatePromptReleasePage = 1;
constexpr int kUpdatePromptDownload = 2;
constexpr int kUpdatePromptAbout = 3;
constexpr int kUpdatePromptSkipVersion = 4;
enum class TaskbarCreateResult {
    Created,
    NoSpace,
    Pending, // 系统任务栏尚未就绪，已交给现有重建机制等待恢复。
    Failed,
};

constexpr size_t kIdleCustomWelcomeMaxLen = 20;

// 开机自启动三态：
// - Standard：当前用户 Run 键（无需管理员权限）；
// - Elevated：登录触发的计划任务（最高权限，登录时静默以管理员身份启动，不弹 UAC）。
// 以系统真源（计划任务 / 注册表）实时读取，互斥切换。
constexpr const wchar_t* kRunKeyPath = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr const wchar_t* kAutoStartValueName = L"QQMusicLyric";
constexpr const wchar_t* kAutoStartTaskName = L"QQMusicLyric";
enum class AutoStartMode { Off = 0, Standard = 1, Elevated = 2 };
constexpr wchar_t kApplyAutoStartArgument[] = L"--apply-autostart";

const wchar_t* trayCommandName(int command);
const wchar_t* coverSourceDisplayName(CoverSource source);
COLORREF defaultFloatingCardBackgroundColor();
const wchar_t* fontStyleLabel(LyricFontStyle style);
int spectrumStyleIndex(SpectrumStyle style);
int idleQuoteBackgroundIndex(IdleQuoteBackground background);
int idleQuoteBackgroundScopeIndex(IdleQuoteBackgroundScope scope);
std::wstring normalizeIdleCustomWelcome(std::wstring text);
bool validExePath(const std::wstring& path);
std::wstring fallbackExeName(const std::wstring& path);
std::wstring configDir();
void registerProcessNotificationIdentity();
AutoStartMode autoStartMode();
bool applyAutoStartMode(AutoStartMode mode);
AudioSessionTarget audioTargetForSnapshot(const SmtcSnapshot& snap);
fluent::NativeMenuIcon ownMenuIcon(HICON icon);
fluent::NativeMenuIcon shellIconForPath(const std::wstring& path);

struct QqLocalFolderPayload {
    std::wstring path;
};

struct IdleAppPayload {
    std::wstring path;
};

struct AiConnectionTestPayload {
    uint64_t revision = 0;
    AiConnectionResult result;
};

struct AiModelListPayload {
    uint64_t revision = 0;
    AiModelListResult result;
};

struct CacheUsagePayload {
    uint64_t revision = 0;
    std::array<cache_cleanup::Usage, kCacheCategoryCount> usage{};
};

struct CacheCleanupPayload {
    std::optional<CacheCategory> singleCategory;
    cache_cleanup::RemovalResult files;
    size_t onlineLyrics = 0;
    bool idleData = false;
};

// 后台电池轮询结果投递到主线程：按值复制全部已连接电池样本。
struct BatteryStatusPayload {
    std::vector<system_monitor::BatteryDeviceSample> batteries;
};

struct CacheEvictPayload {
    uint64_t removedFiles = 0;
    uint64_t removedBytes = 0;
    uint64_t removedTempFiles = 0;
    uint64_t skippedFiles = 0;
    bool anyBucketChanged = false;
};

struct DiagnosticExportPathPayload {
    std::wstring path;
    bool includeCrashDumps = false;
};

struct DiagnosticExportFinishedPayload {
    bool ok = false;
    std::wstring outputPath;
    uint64_t bytesWritten = 0;
    size_t includedLogCount = 0;
    size_t includedDumpCount = 0;
    std::wstring error;
};

class App {
public:
    App() = default;
    ~App();
    bool initialize(HINSTANCE inst, bool wantTaskbar, bool startedAfterUiHang);
    int messageLoop();
    void finish();
    void requestQuitAsync() const noexcept;

private:
    void onUiThreadHung(const ui_watchdog::UiHangInfo& info);
    void dispatchAppMessage(const MSG& msg);
    bool translateDialogMessage(MSG& msg);
    AppSettings settings_;
    ResourceHardwareCatalog resourceHardwareCatalog_; // 采样器上报的可用硬件目录
    DWORD mainThread = GetCurrentThreadId();
    HWND appMessageHwnd_ = nullptr;
    runtime_log::RuntimeLogger runtimeLogger_;
    SmtcMonitor monitor;
    PlaybackController playback_{[this] { return monitor.snapshot(); },
                                 [this](const SmtcSnapshot& snap, PresentationUpdate update) {
                                     publishPresentationFrame(snap, update);
                                 },
                                 [this](const SmtcSnapshot& snap) { updateRuntimeLogState(snap); },
                                 [this] { tryExtractAlbumColor(); }};
    IdleController idle_{
        settings_,
        [this] { saveSettings(); },
        [this] { publishPresentationFrame(monitor.snapshot(), {.lyricsChanged = true}); },
        [this] { refreshSettingsDialog(); },
        [this] { return monitor.snapshot().sessionAlive; }};
    AppVolumeController appVolume_;           // 当前音乐应用的独立音量（音量合成器中该应用的一格）
    AppVolumeState appVolumeState_;           // 最近推送给宿主的音量状态（去重用）
    uint64_t appVolumeRequestRevision_ = 0;    // 主线程最近处理的音量请求版本
    // 会话事件来自 COM 线程，同一时刻最多投递一条音量变化消息。
    std::shared_ptr<std::atomic_bool> appVolumeChangePending_ =
        std::make_shared<std::atomic_bool>(false);
    AudioMixerState audioMixerState_;          // 最近推送给宿主的其他应用音量（去重用）
    // 其他应用：主线程最近处理的请求版本，以及按分组键缓存的展示名与图标（仅保留仍在列表中的应用）
    std::unordered_map<std::wstring, uint64_t> otherAppVolumeRevisions_;
    struct OtherAppIdentity {
        bool resolved = false;
        std::wstring exePath;
        std::wstring sessionName;
        std::wstring name;
        std::shared_ptr<const std::vector<uint8_t>> iconPixels;
        unsigned iconWidth = 0;
        unsigned iconHeight = 0;
    };
    std::unordered_map<std::wstring, OtherAppIdentity> otherAppIdentities_;
    std::unique_ptr<TaskbarHost> taskbarHost; // 具体类型：歌词描边光晕是任务栏独有接口
    std::vector<std::unique_ptr<TaskbarHost>> additionalTaskbarHosts_;
    std::vector<std::wstring> activeTaskbarDisplayIds_;
    std::wstring settingsEditingMonitorId_; // 设置页「展示模式」当前正在编辑的显示器设备名
    std::wstring activeMenuMonitorId_;      // 当前弹出右键菜单对应的目标显示器设备名
    // 托盘或任务栏右键菜单的序号与重建方式，异步状态变化时原地刷新仍打开的菜单。
    uint64_t mainMenuSerial_ = 0;
    std::function<std::vector<fluent::FluentMenuItem>()> mainMenuRebuild_;
    std::vector<std::pair<int, std::wstring>> taskbarMonitorMenuItems_;
    std::unordered_map<const TaskbarHost*, std::vector<TaskbarAnchorOption>> taskbarAnchorOptions_;
    // 各宿主最近一次同步的排版方向与小任务栏状态，供 syncTaskbarOrientation 判断变化；随宿主一同清空。
    struct TaskbarOrientationState {
        bool vertical = false;
        bool compact = false;
    };
    std::unordered_map<const TaskbarHost*, TaskbarOrientationState> taskbarOrientations_;
    std::vector<TaskbarAnchorSpec> activeTaskbarAnchorMenuSpecs_;
    std::vector<std::wstring> playbackSourceMenuIds_; // 菜单打开期间保留 ID，供原地刷新后的命令定位。
    bool taskbarAllowOverlap_ = false;
    bool taskbarNoSpaceClosePending_ = false;
    bool taskbarRebuildPending_ = false;
    bool taskbarPendingDisplayRebuild_ = false;
    bool taskbarRebuildAllowOverlap_ = false;
    int taskbarDisplayRebuildRetries_ = 0;
    int taskbarMissingMonitorChecks_ = 0;
    // 任务栏空间不足时自动隐藏；宿主本身继续保留并后台探测空间变化。
    bool taskbarAutoClosedForNoSpace_ = false;
    bool taskbarSpectrumSuppressedForNoSpace_ = false;
    bool taskbarSpectrumRestoring_ = false;
    bool taskbarAutoRestorePending_ = false;
    bool taskbarManualOpenPending_ = false;
    // 完全停止模式只是临时隐藏任务栏歌词；退出时按进入前的用户开启状态恢复。
    // 在退出后的重新探测期间保留该状态，窗口恢复显示后由实际显示状态接管。
    bool taskbarEnabledBeforeStopped_ = false;
    std::unique_ptr<AboutDialog> aboutDialog;
    std::unique_ptr<OnboardingDialog> onboardingDialog;
    // 启动时没有设置文件（首次安装）：初始化完成后自动打开新手引导。
    bool onboardingPending_ = false;
    std::unique_ptr<StartupUpdateCheck> startupUpdateCheck_;
    std::unique_ptr<ManualSearchDialog> manualSearchDialog;
    std::wstring manualSearchTrackKey;
    std::unique_ptr<FontPickerDialog> fontPickerDialog;
    std::unique_ptr<FontPickerDialog> uiFontPickerDialog;
    std::unique_ptr<FontColorDialog> fontColorDialog;
    std::unique_ptr<IdleAppNameDialog> idleAppNameDialog;
    std::unique_ptr<IdleAppNameDialog> idleWelcomeDialog;
    std::unique_ptr<IdleAppNameDialog> tickTickApiTokenDialog;
    std::unique_ptr<IdleAppNameDialog> aiServiceFieldDialog_;
    std::unique_ptr<SettingsDialog> settingsDialog;
    std::unique_ptr<RuntimeLogDialog> runtimeLogDialog;
    bool songToastCoverWaitArmed_ = false; // 切歌弹窗正在等待封面补齐
    PresentationModel presentation_;

    HWND trayHwnd = nullptr;
    std::vector<std::wstring> dockQuickAppActions_;
    UINT taskbarCreatedMsg_ =
        0; // Explorer 重启广播（只有顶层窗口收得到，托盘窗口不能用 HWND_MESSAGE）
    // 主线程写入；卡死看门狗线程读取以区分退出过程中的卡死与阻塞阶段。
    std::atomic<bool> shutdownRequested_{false};
    std::atomic<const wchar_t*> shutdownStage_{L"none"};
    // 由显示线程卡死自动重启拉起时置位，启动后只读，供看门狗判定短时间内重复卡死。
    bool startedAfterUiHang_ = false;
    ULONGLONG startedTickMs_ = 0;
    ui_watchdog::UiHangWatchdog uiHangWatchdog_;

    // 滴答清单今日任务：普通用户 API 口令由 TickTickProvider 保存在 Windows
    // 凭据管理器；这里只保留连接状态和当前展示快照。
    bool tickTickEnableAfterTokenSave_ = false;

    // AI 补全：API Key 只保存在凭据管理器，这里缓存是否已配置；连接测试结果仅本次运行有效。
    bool aiApiKeyConfigured_ = false;
    bool aiConnectionTesting_ = false;
    uint64_t aiConnectionTestRevision_ = 0;
    std::wstring aiConnectionStatus_;
    bool aiModelsLoading_ = false;
    uint64_t aiModelListRevision_ = 0;
    std::wstring aiModelStatus_;
    POINT aiModelMenuPoint_{};
    AiFeature aiModelPickerTarget_ = AiFeature::Default;
    std::wstring aiModelListRequestBaseUrl_;
    std::wstring aiModelListCachedBaseUrl_;
    std::vector<AiModelInfo> aiModelListCache_;

    // 缓存治理与清理：占用统计按版本接收；清除与自动淘汰由后台串行执行，互不并发删盘。
    struct CacheWriteTracker {
        std::mutex mutex;
        std::array<uint64_t, kCacheCategoryCount> filesSinceEvict{};
        std::array<uint64_t, kCacheCategoryCount> bytesSinceEvict{};
        std::array<ULONGLONG, kCacheCategoryCount> lastTriggerTick{};
        std::array<std::wstring, kCacheCategoryCount> normalizedDirs;
    };
    std::shared_ptr<CacheWriteTracker> cacheWriteTracker_ =
        std::make_shared<CacheWriteTracker>();
    uint64_t cacheUsageRevision_ = 0;
    bool cacheUsageReady_ = false;
    bool cacheUsageLoading_ = false;
    std::array<cache_cleanup::Usage, kCacheCategoryCount> cacheUsage_{};
    bool cacheCleanupRunning_ = false;
    std::optional<CacheCategory> cacheCleanupTarget_;
    std::wstring cacheCleanupStatus_;
    bool cacheEvictRunning_ = false;
    std::array<bool, kCacheCategoryCount> cacheEvictPending_{};
    std::atomic<bool> cacheTasksStopping_{false};
    std::thread cacheUsageThread_;
    std::thread cacheCleanupThread_;
    std::thread cacheEvictThread_;

    // 酷狗进度插件：随安装包附带在程序目录，安装时复制到用户配置目录。是否附带、
    // 是否已安装以插件文件为准，启动及安装、卸载后重新读取；运行状态由 SMTC 子进程回报，
    // 安装与卸载结果仅本次运行显示。
    bool kugouPluginBundled_ = false;
    bool kugouPluginInstalled_ = false;
    std::wstring kugouPluginVersion_;
    bool kugouPluginRemoving_ = false;
    int kugouPluginRemoveAttempts_ = 0;
    KugouTimelineState kugouTimelineState_ = KugouTimelineState::Disabled;
    std::wstring kugouPluginActionStatus_;

    bool backgroundBlurSettingsSavePending_ = false;
    bool immersiveBackgroundBlurLogPending_ = false;
    bool dockBackgroundBlurLogPending_ = false;
    bool floatingSliderLogPending_ = false;
    bool embeddedLengthLogPending_ = false;
    bool spectrumOpacityLogPending_ = false;
    bool progressBackgroundOpacityLogPending_ = false;
    bool coverBackgroundOpacityLogPending_ = false;
    bool songToastDurationLogPending_ = false;
    // 切歌弹窗（灵动岛）：主屏幕中下方短暂弹出歌曲信息，固定鼠标穿透
    std::unique_ptr<SongToast> songToast_;
    // 低电量提醒：独立显示偏好与设备规则，后台轮询电池；弹窗、配置窗口和提醒记录均仅本次运行有效。
    bool batteryAlertDurationLogPending_ = false;
    std::unique_ptr<BatteryAlertDialog> batteryAlertDialog_;
    std::unique_ptr<BatteryPollDialog> batteryPollDialog_;
    std::unique_ptr<BatteryAlertToast> batteryAlertToast_;
    std::unique_ptr<system_monitor::BatteryStatusMonitor> batteryStatusMonitor_;
    std::vector<system_monitor::BatteryDeviceSample> batteryStatusSamples_;
    battery_alert::Tracker batteryAlertTracker_;
    // 渲染模式：0 正常；1 低渲染（~30fps，降低 GPU/CPU 占用）；2 完全停止；
    // 3 极简（不降低歌词刷新率，只关闭附加视觉与弹窗）
    int renderMode_ = 0;
    int userRenderMode_ = 0;
    // 当天所在法定节假日，由 syncLyricEggFestival 唯一写入，用于歌词彩蛋外观；不保存。
    LyricEggFestival lyricEggFestival_ = LyricEggFestival::None;
    bool fullscreenRenderModeActive_ = false;
    // 运行期系统电源与会话状态（不持久化）：锁屏、断开、息屏或系统睡眠时挂起调度与频谱捕获，
    // 开启 Windows 节电模式时仅在运行期降帧并暂停动态背景，解除后自动还原偏好。
    HPOWERNOTIFY displayStatePowerNotify_ = nullptr;
    HPOWERNOTIFY powerSavingNotify_ = nullptr;
    bool sessionNotificationRegistered_ = false;
    bool sessionLocked_ = false;
    bool sessionDisconnected_ = false;
    bool monitorOff_ = false;
    bool systemSuspended_ = false;
    bool displaySuspended_ = false;
    bool powerSavingActive_ = false;
    std::pair<HWND, HMONITOR> lastFullscreenDiagnosticCandidate_{};
    bool taskbarVertical_ = false; // 当前任务栏是否为左右侧的竖向布局
    bool taskbarCompact_ = false;
    bool mediaSessionAlive_ = false; // 用于同步依赖播放会话的设置可用态
    // 最近一次完整处理的 SMTC 快照：只有进度变化的上报据此走逐帧补丁的轻量路径。
    std::optional<SmtcSnapshot> lastSmtcSnapshot_;

    // 频谱（任务栏歌词独有）：开关持久化，开启时捕获线程跟随任务栏宿主启停
    AudioSpectrum spectrum_;
    bool spectrumSessionAlive_ = false;
    bool spectrumSessionPlaying_ = false;
    std::wstring spectrumSessionKey_;

    HWND updatePromptHwnd_ = nullptr;
    bool updatePromptBackdrop_ = false;
    fluent::FluentDialogSurface updatePromptSurface_;
    fluent::CaptionBar updatePromptCaption_;
    std::wstring updatePromptLatestVersion_;
    bool updatePromptPreview_ = false;
    D2D1_RECT_F updatePromptSubtitleRect_{};
    D2D1_RECT_F updatePromptVersionCardRect_{};
    D2D1_RECT_F updatePromptCurrentVersionRect_{};
    D2D1_RECT_F updatePromptLatestVersionRect_{};
    D2D1_RECT_F updatePromptSkipRect_{};
    D2D1_RECT_F updatePromptReleasePageRect_{};
    D2D1_RECT_F updatePromptDownloadRect_{};
    D2D1_RECT_F updatePromptAboutRect_{};
    int updatePromptHoverId_ = 0;
    int updatePromptPressedId_ = 0;
    int updatePromptFocusedId_ = kUpdatePromptAbout;
    bool updatePromptFocusVisible_ = false;
    std::wstring settingsPath_;
    std::wstring recoveryRecordPath_;
    std::wstring crashesDir_;
    bool qqLocalLyricsPickerOpen_ = false;
    bool customLocalLyricsPickerOpen_ = false;
    bool logDirectoryPickerOpen_ = false;
    bool diagnosticSavePickerOpen_ = false;
    bool diagnosticExporting_ = false;
    BackgroundThreads diagnosticExportThreads_;
    // 可在设置中增删的播放器规则列表，共用同一套添加菜单和 EXE 选择流程。
    // OpenProgram 为点击封面时的打开方式列表，选好播放器后还需选择要运行的程序。
    enum class PlayerRuleList { CustomLocalLyrics, AiTrackMatchFirst, OpenProgram };
    bool playerRuleExePickerOpen_ = false;
    PlayerRuleList playerRuleExePickerList_ = PlayerRuleList::CustomLocalLyrics;
    bool playerOpenProgramPickerOpen_ = false;
    // 打开方式列表中已选好、正在等待选择程序的播放器。
    std::optional<GenericSmtcAppRule> pendingPlayerOpenRule_;
    bool idleAppPickerOpen_ = false;
    bool genericSmtcAppPickerOpen_ = false;

    template <typename Fn> void forEachHost(Fn&& fn) {
        if (taskbarHost)
            fn(taskbarHost.get());
        for (auto& host : additionalTaskbarHosts_) {
            if (host)
                fn(host.get());
        }
    }

    template <typename Fn> void forEachHost(Fn&& fn) const {
        if (taskbarHost)
            fn(taskbarHost.get());
        for (const auto& host : additionalTaskbarHosts_) {
            if (host)
                fn(host.get());
        }
    }

    std::vector<TaskbarDisplayInfo> desiredTaskbarDisplaysFrom(
        const std::vector<TaskbarDisplayInfo>& displays) const;
    std::vector<TaskbarDisplayInfo> desiredTaskbarDisplays(const SmtcSnapshot& snap) const;
    bool hasMissingEnabledTaskbarDisplay(const std::vector<TaskbarDisplayInfo>& allDisplays) const;

    MonitorTaskbarSettings monitorSettingsForDisplay(const TaskbarDisplayInfo& display) const;
    MonitorTaskbarSettings monitorSettingsForDevice(const std::wstring& deviceName) const;
    MonitorTaskbarSettings monitorSettingsForHost(const TaskbarHost* host) const;
    TaskbarHost* findHostForMonitor(const std::wstring& deviceName) const;
    std::wstring resolveEditingMonitorDeviceName(
        const std::vector<TaskbarDisplayInfo>& displays) const;
    void materializeConnectedMonitorSettings(const std::vector<TaskbarDisplayInfo>& displays);
    bool updateMonitorSettings(const std::wstring& deviceName,
                               const std::function<void(MonitorTaskbarSettings&)>& mutator);
    bool anyEmbeddedHostConfigured() const;
    // 设置窗口当前配置显示器的配置与实际环境；设置页可用态和对应保存入口共用同一结果。
    // 除展示模式外的显示器相关设置均为全局配置，只在该显示器已启用且所用模式支持时允许调整。
    struct EditingMonitorScope {
        MonitorTaskbarSettings profile;
        const TaskbarHost* host = nullptr;
        bool multiMonitor = false;
        int otherEnabledCount = 0;
        bool enabled = true;
        bool hasTaskbar = true;
        bool vertical = false;
        bool layoutVertical = false; // 竖排布局：竖向任务栏（Dock 除外）或竖向胶囊
        bool compact = false;        // 小任务栏
        bool floatingCapsule = false;
        // 以下均要求该显示器已启用
        bool inlineLayout = false; // 内嵌或悬浮：内嵌控件、悬浮卡片与内容背景
        bool quickStartEditable = false; // 内嵌、悬浮或 Dock：悬浮卡片或 Dock 快捷应用入口
        bool hoverControlsEditable = false; // 媒体控件页的播放控件设置（歌词面板改用自身开关）
        bool horizontalInline = false;
        bool alignmentEditable = false;
        bool songInfoEditable = false;           // 透明歌词条以外显示封面与歌曲信息
        bool songInfoPositionEditable = false;   // 非悬浮模式可选择歌曲信息位置
        bool songInfoAlignmentEditable = false;  // 横排且显示歌曲信息时可调整对齐
        bool pauseContentEditable = false;       // 内嵌模式可在暂停时隐藏内容
        // 歌曲信息位于歌词上方：双行歌词、翻译与罗马音、星尘跟唱暂停，偏好保留
        bool songInfoAbove = false;
        bool doubleLineEditable = false;         // 横排、非歌词面板且不是小任务栏
        bool idleQuoteAlignmentEditable = false; // 横排、非透明歌词条与歌词面板
        bool easterEggsAvailable = false;        // 横排、非小任务栏、非胶囊与歌词面板
        bool songTransitionAvailable = false;    // 悬浮模式仅媒体卡片播放切歌动画
        bool spectrumAvailable = false;          // 非悬浮且横排
    };
    EditingMonitorScope editingMonitorScope() const;
    bool editingMonitorAllowsSpectrum() const;

    std::wstring taskbarDisplayLabel(const TaskbarDisplayInfo& display) const;

    std::wstring taskbarMonitorLabel() const;

    void selectTaskbarMonitor(const std::wstring& deviceName);

    void showTaskbarMonitorMenu();

    void applyMonitorEnabled(bool on);

    void applyMonitorSettingsToAll();

    bool fullscreenTargetAllMonitors() const;

    std::wstring fullscreenRenderModeMonitorLabel() const;

    void selectFullscreenRenderModeMonitor(const std::wstring& deviceName);

    void showFullscreenRenderModeMonitorMenu();

    void updateRuntimeLogState(const SmtcSnapshot& snap);

    // 设置变更只有一个 UI 同步入口，避免每个动作都重复判断窗口生命周期。
    void refreshSettingsDialog(bool onlyWhenOpen = false);

    void enforceSecondaryLyricConstraint();

    void commitAppearanceSettings();

    void logSettingBool(const wchar_t* name, bool value);

    void logSettingInt(const wchar_t* name, int value);

    // 设置项统一直接生效入口：右键菜单与设置页共用同一套应用逻辑
    void applySongInfoVisible(bool on);

    void applySongInfoContent(int content);

    void applySongInfoPosition(int position);

    void applySongInfoAlignment(int alignment);

    void applyAlbumCoverVisible(bool on);

    void applyPlatformIconVisible(bool on);

    void applyPauseHideLyrics(bool on);

    void applyPauseHideCover(bool on);

    void applyPauseHideSongInfo(bool on);

    void applyCoverEffect(AlbumCoverEffect effect);

    void applySpectrumOn(bool on);

    void applySpectrumStyle(int style);

    void applySpectrumColorMode(int mode);

    void applySpectrumColor(COLORREF color);

    void applySpectrumGradient(bool on);

    void applySpectrumEffect(int effect, bool on);

    void applyLyricEffect(int effect, bool on);

    void applySpectrumBackground(bool on);

    void applySpectrumOpacity(int percent);

    void applyProgressBackground(bool on);

    void applyProgressBackgroundOpacity(int percent);

    void applyTaskbarBackground(int mode);

    void applyCoverBackgroundOpacity(int percent);

    bool taskbarExpandedConfigured() const;

    void requestTaskbarRebuild();

    void cancelTaskbarDisplayRebuildRetry();

    void scheduleTaskbarDisplayRebuildRetry(bool allowOverlap);

    void cancelMissingMonitorCheck();

    void scheduleMissingMonitorCheck();

    void onMissingMonitorCheckTimer();

    // 仅由最外层主消息循环调用；重建期间的新显示通知留到下一轮处理。
    void rebuildTaskbarIfPending();

    void syncTaskbarView(const SmtcSnapshot& snap);

    void applyTaskbarViewMode(int mode);
    void applyTaskbarViewModeForMonitor(const std::wstring& deviceName, int mode);
    void applySongTransitionEnabled(bool on);
    void applySongTransitionStyle(int style);

    void applyAppBarEdge(int edge);
    void applyAppBarEdgeForMonitor(const std::wstring& deviceName, int edge);

    // 悬浮模式偏好按显示器保存；拖动回报只合并位置字段，锁定与样式以应用层为准。
    void updateFloatingLayoutForMonitor(const std::wstring& deviceName,
                                        const std::function<void(FloatingLayout&)>& mutator,
                                        const wchar_t* logName, int logValue,
                                        bool continuous = false);
    // deviceName 为空时作用于设置窗口当前编辑的显示器。
    void applyFloatingStyle(const std::wstring& deviceName, int style);
    void applyFloatingCapsuleAutoHide(const std::wstring& deviceName, bool on);
    void applyFloatingCapsuleVertical(const std::wstring& deviceName, bool vertical);
    void applyFloatingInvertBackground(const std::wstring& deviceName, bool on);
    void applyFloatingTopmost(const std::wstring& deviceName, bool on);
    void applyFloatingIgnoreFullscreen(const std::wstring& deviceName, bool on);
    void applyFloatingLocked(const std::wstring& deviceName, bool on);
    // 滑块只作用于设置窗口当前编辑的显示器，拖动期间合并保存。
    void applyFloatingBarScale(int percent);
    void applyFloatingBarSecondaryScale(int percent);
    void applyFloatingBarSecondaryEffects(bool on);
    void applyFloatingPanelScale(int percent);
    void applyFloatingPanelLines(int lines);
    void applyFloatingPanelPitch(int degrees);
    void applyFloatingPanelYaw(int degrees);
    void applyFloatingPanelTiltPreset(int preset);
    void applyFloatingPanelArrangement(int arrangement);
    void applyFloatingPanelControls(bool on);
    void applyFloatingPanelFanCurvature(int percent);
    void applyFloatingPanelDepthBlur(bool on);
    void applyFloatingPanelDepthBlurStrength(int percent);
    // 按当前配置显示器的任务栏方向写入内嵌宽度或高度百分比；拖动期间合并保存。
    void applyEmbeddedLength(int percent);
    void applyFloatingBackgroundOpacity(int percent);
    void onFloatingLayoutDragged(TaskbarHost* host, const FloatingLayout& layout);

    void applyImmersiveBackgroundBlur(int percent);

    void applyDockBackgroundBlur(int percent);

    void scheduleBackgroundBlurSettingsSave(bool immersive);
    void scheduleSliderSettingsSave(bool& logPending);

    void flushBackgroundBlurSettingsSave();

    void applyImmersiveBackgroundAdjustment(int mode);

    void applyDockBackgroundAdjustment(int mode);

    void applyDockResourceVisibility();

    void applyEmbeddedResourceMonitor(bool on);
    // 内嵌内容长度策略：自动跟随任务栏最大空白区，或使用用户设定的最大长度。
    void applyEmbeddedWidthPolicy(bool autoWidth, int maxWidthDip);
    void applyResourceDoubleClickLaunch(bool on);
    void onResourceLaunchAppPicked(const std::wstring& path);
    void pushResourceLaunchTarget();
    void pickResourceLaunchApp();

    void applyDockResourceCpuUsage(bool on);

    void applyDockResourceMemoryUsage(bool on);

    void applyDockResourceGpuUsage(bool on);

    void applyDockResourceNetwork(bool download, bool on);

    void applyDockResourceCpuFrequency(bool on);

    void applyDockResourceDiskUsage(bool on);

    void applyDockResourceBatteryUsage(bool on);

    void applyDockResourceSmallFont(bool on);

    void applyDockResourceLabelStyle(int style);

    void applyDockResourcePlacement(int placement);

    void applyDockResourceReorder(int metric, int targetIndex);

    void applyResourceHardwareSelection(ResourceHardwareKind kind, const std::wstring& hardwareId);
    void applyResourceBatterySelection(const std::vector<std::wstring>& batteries,
                                       const std::vector<std::wstring>& order);
    void applyBatteryPollValues(const std::vector<BatteryPollDialogDevice>& devices);

    void applyResourcePublicNetworkProbe(bool on);
    // 开机自启动方式切换：涉及计划任务且当前非管理员时通过提权辅助进程创建/删除任务。
    void applyAutoStartModeSetting(AutoStartMode mode);

    bool isRenderMode(RenderMode mode) const;

    bool isMinimalRenderMode() const;

    bool isNormalRenderMode() const;

    // 各设置字段保存用户的常规配置；极简模式只在推送到宿主时临时覆盖有效值，
    // 退出后重新推送原配置，避免用户切换性能模式时丢失显示偏好。竖向任务栏则
    // 额外关闭不适合窄栏的有效显示，但歌词相关配置仍保留，切回横向即可继续使用。
    TaskbarAppearance appearanceForHost(bool vertical, RenderMode mode,
                                        const MonitorTaskbarSettings* monitorSettings = nullptr) const;
    TaskbarAppearance appearanceForHost(bool vertical) const;
    TaskbarAppearance appearanceForHost(const TaskbarHost* host) const;
    void publishTaskbarAppearance();
    // 按本地日期与节假日数据重新推导当天节日，变化时重新发布任务栏外观。
    void syncLyricEggFestival();
    void applyEffectiveTaskbarSettings();

    // 频谱实际启停 = 用户开关 && 横向任务栏 && 正常渲染模式 && 宿主存在；
    // 低渲染/完全停止/极简模式及竖向任务栏都强制暂停捕获线程。
    void syncSpectrumWithMode();

    void tryRestoreSpectrumAfterNoSpace();

    void syncTaskbarOrientation();

    RenderMode effectiveRenderModeForHost(const TaskbarHost* host) const;
    // 悬浮宿主可以选择不受“全屏应用时自动切换模式”影响。
    bool hostIgnoresFullscreenRenderMode(const TaskbarHost* host) const;

    int desiredRenderMode() const;

    bool applyEffectiveRenderMode(int mode);

    void syncHostRenderModes();

    void updateFullscreenCheckTimer();

    void syncFullscreenRenderMode(bool forceSync = false);

    void applyFullscreenRenderModeEnabled(bool on);

    void applyFullscreenRenderMode(int index);

    // 切换渲染后端（硬件/软件光栅），不重启进程。
    void applySoftwareRender(bool on);

    void applyRenderMode(int mode);

    void applyHoverControls(bool on);

    void applyTaskbarContextMenu(bool on);

    void applyPetVisible(bool on);
    void applyPetEmbeddedVisible(bool on);

    void applyHoverControlStyle(int style);

    void applyInlineControlDisplayMode(int mode);

    void applyFloatingCardTrigger(int mode);

    void applyFloatingCardBackground(int mode);

    void applyFloatingCardFollowAlbum(bool on);

    void applyFloatingCardAutoTextContrast(bool on);

    void applyFloatingCardLyricPanel(bool on);

    void applySongToastEnabled(bool on);

    void applySongToastDuration(int seconds);

    void applySongToastSkipFullscreen(bool on);

    void applyShowOtherAppVolumes(bool on);

    void applySongToastFollowMouseMonitor(bool follow);

    void applySongToastPosition(int position);

    void applyBatteryAlertEnabled(bool on);
    void applyBatteryAlertDuration(int seconds);
    void applyBatteryAlertSkipFullscreen(bool on);
    void applyBatteryAlertPosition(int position);
    void applyBatteryAlertFollowMouseMonitor(bool follow);
    void previewBatteryAlert();
    // 配置窗口修改某设备勾选或阈值：即时保存并清除该设备本次运行的提醒记录。
    void applyBatteryAlertRule(const std::wstring& deviceId, bool enabled, int thresholdPercent);
    void showBatteryAlertDialog();
    void refreshBatteryAlertDialog();
    void showBatteryPollDialog();
    void refreshBatteryPollDialog();
    std::vector<BatteryPollDialogDevice> batteryPollDialogDevices() const;
    void updateBatteryStatusMonitor();
    void onBatteryStatusUpdated(std::vector<system_monitor::BatteryDeviceSample> batteries);
    void checkBatteryAlerts();
    void notifyBatteryAlert(const battery_alert::AlertEvent& event,
                            const system_monitor::BatteryDeviceSample& sample);
    std::wstring batteryAlertSummary() const;
    std::vector<BatteryAlertDialogDevice> batteryAlertDialogDevices() const;
    void applySongToastInteractive(bool interactive);

    // 前台窗口覆盖整块显示器（无边框全屏和独占全屏都命中）时视为全屏应用；
    // 桌面、任务栏等外壳窗口不算。
    bool foregroundFullscreen(std::wstring* monitorDeviceName = nullptr);

    void cancelSongToastCoverWait();

    // 切歌确认后弹出灵动岛；弹窗懒创建，关闭功能时不创建窗口。
    void notifySongToast();
    PopupCardTheme toastCardTheme() const;
    void syncToastCardThemes();

    void refreshThemeWindows();

    void refreshTheme();

    void applyTaskbarTheme(fluent::ThemeMode mode);

    void applyWindowTheme(fluent::ThemeMode mode);

    void applyFollowAlbum(bool on);

    void applyDoubleLineLyrics(bool on);

    void applyLyricAlignment(int alignment);

    void applyIdleQuoteAlignment(int alignment);

    void applyIdleQuoteBackground(int background);

    void applyIdleQuoteBackgroundScope(int scope);

    void applySecondaryEnabled(bool on);

    void applyPreferRomanization(bool on);

    // userInitiated 为 true 时重试本首歌已失败的 AI 请求。
    void applySecondaryChoice(bool romanization, bool userInitiated = false);
    void applyAiSecondaryEnabled(bool on);
    void applyAiServiceEnabled(bool on);
    void applyAiTranslationStyle(int style);
    void applyAiAlwaysTranslate(bool on);
    void applyAiTrackMatchEnabled(bool on);
    void applyAiSyllableTimingEnabled(bool on);
    void applyAiEasterEggsEnabled(bool on);
    void applyAiPetChoreographyEnabled(bool on);
    void applyAiPetRemarksEnabled(bool on);
    void applyPetRemarkTone(int tone);
    void applyPetRemarkFrequency(int frequency);
    // 返回含 API Key 的识别配置；未开启、未配置或读取凭据失败时返回空。
    // identifyFirst 为 true 时仅对前置识别列表中的播放器返回配置。
    std::optional<AiTrackMatchOptions> aiTrackMatchOptions(const SmtcSnapshot& snap,
                                                           bool identifyFirst);
    std::wstring onlineLyricsCacheDir() const;
    std::wstring coverCacheDir() const;
    std::wstring aiSecondaryCacheDir() const;
    std::wstring aiTrackMatchCacheDir() const;
    std::wstring aiSyllableTimingCacheDir() const;
    std::wstring aiEasterEggsCacheDir() const;
    std::wstring aiPetChoreographyCacheDir() const;
    std::wstring aiPetRemarksCacheDir() const;
    std::vector<cache_cleanup::FileRule> cacheFileRules(CacheCategory category) const;
    cache_cleanup::LruPolicy cacheLruPolicy(CacheCategory category) const;
    void initializeCacheGovernance();
    void onCacheStartupEvictTimer();
    void scheduleCacheEviction(CacheCategory category);
    void scheduleCacheEvictionAll();
    void scheduleCacheEvictionForGroup(bool mediaGroup, bool aiGroup);
    void runPendingCacheEviction();
    void onCacheEvictReady(std::unique_ptr<CacheEvictPayload> payload);
    void requestCacheUsage();
    void onCacheUsageReady(std::unique_ptr<CacheUsagePayload> payload);
    void clearCacheCategory(CacheCategory category);
    void clearAllRenewableCaches();
    void executeCacheCleanup(const std::array<bool, kCacheCategoryCount>& selection,
                             std::optional<CacheCategory> singleCategory);
    void onCacheCleanupReady(std::unique_ptr<CacheCleanupPayload> payload);
    void applyMediaCacheLimit(int optionIndex);
    void applyAiCacheLimit(int optionIndex);
    std::vector<SettingsCacheItem> buildSettingsCacheItems() const;
    std::wstring cacheOverviewSummary() const;
    bool hasAnyRenewableCacheData() const;
    void showAiTranslationStyleMenu();
    std::vector<fluent::FluentMenuItem> aiTranslationStyleMenuItems(int idBase) const;
    bool aiServiceConfigured() const;
    // 总开关开启且服务已配置；所有运行期 AI 请求以此为准。
    bool aiServiceActive() const;
    ManualSearchAiSettings manualSearchAiSettings() const;
    // 返回含 API Key 的服务配置；未配置或读取凭据失败时返回空。
    std::optional<ManualSearchAiService> manualSearchAiService();
    // AI 辅助歌词已开启且服务已配置。
    bool aiSecondaryAvailable() const;
    // 罗马音忽略 style。
    SecondaryVersion aiSecondaryVersion(AiSecondaryKind kind,
                                        AiTranslationStyle style = AiTranslationStyle::Standard) const;
    // AI 可用且当前歌词正文含外文，菜单可提供该类的「AI 生成」版本。
    bool aiSecondaryOffered(AiSecondaryKind kind) const;
    // 自动获取的歌词（非手动搜索）在开启「始终使用 AI 翻译」时默认使用设置版本。
    bool alwaysAiTranslationApplies() const;
    // 当前歌曲该类辅助歌词应使用的版本：本首歌的选择优先，其次「始终使用 AI 翻译」，其余为接口内容。
    SecondaryVersion effectiveSecondaryVersion(AiSecondaryKind kind) const;
    // 按功能解析生效的 AI 服务配置（含 API Key）；未配置或凭据读取失败时返回 false。
    bool resolveAiServiceConfig(AiFeature feature, AiServiceConfig& out);
    // 让显示内容与 effectiveSecondaryVersion 一致：改回接口内容，或为正在显示的一类请求 AI 结果。
    void syncAiSecondary(bool userInitiated = false);
    // 模拟逐字与 AI 音节估算均开启且服务可用时为当前歌词请求估算，否则撤下已应用的结果。
    void syncAiSyllables();
    // AI 歌词彩蛋开启、服务可用、存在可显示彩蛋的活跃宿主且当前歌词有逐字或模拟逐字时间轴时请求判定；
    // 功能关闭或服务不可用时撤下已应用的结果。
    bool anyHostDisplaysLyricEasterEggs() const;
    // 伴听宠物与 AI 宠物编排开启、服务可用且存在会显示宠物的宿主（沉浸模式，或开启内嵌宠物的
    // 横向标准任务栏）时，在歌词加载结束后请求编排；功能关闭或服务不可用时撤下已接收的结果。
    bool anyHostShowsPet() const;
    // 统一协调歌词彩蛋、宠物编排与宠物评论：清理已停用项，并将未尝试项按生效模型合并提交。
    void syncAiSongAnalysis();
    PetRemarkContext petRemarkContext() const;
    // 菜单中选择版本：「始终」生效时 AI 翻译版本写入设置，其余记为本首歌的选择；同时显示该类。
    void chooseSecondaryVersion(AiSecondaryKind kind, const SecondaryVersion& version);
    std::optional<fluent::FluentMenuItem> secondaryLyricMenuItem() const;
    std::wstring aiSecondaryStatusText() const;
    void editAiServiceField(int field);
    void pickAiModel(AiFeature target);
    void fetchAiModels(AiFeature target, bool forceRefresh = false);
    void showAiModelMenu(AiFeature target);
    void applyAiModel(AiFeature target, const std::wstring& model);
    void onAiModelListReady(std::unique_ptr<AiModelListPayload> payload);
    void resetAiServiceStatus();
    // 已打开的手动搜索窗口按当前 AI 开关与服务配置撤下预览、作废在途请求。
    void syncManualSearchAi();
    void testAiConnection();
    void onAiConnectionTestReady(std::unique_ptr<AiConnectionTestPayload> payload);

    void applyQqLocalLyricsEnabled(bool on);

    void applyQqLocalLyricsPersistOrder(bool on);

    void applyCustomLocalLyricsEnabled(bool on);

    void applyCustomLocalLyricsScope(int scope);

    void syncCustomLocalLyricsScopeToProvider();

    // 当前不可编辑时返回空（自定义本地歌词需选择“仅指定播放器”）；打开方式列表另含程序路径，同样返回空。
    std::vector<GenericSmtcAppRule>* editablePlayerRuleList(PlayerRuleList list);

    // 列表中已有的播放器，用于添加时的已添加标记与数量限制；不可编辑时返回空。
    std::optional<std::vector<GenericSmtcAppRule>> playerRuleListPlayers(PlayerRuleList list) const;

    // 校验数量与重复后加入列表；打开方式列表先记下播放器，选好程序后才加入。
    void commitPlayerRule(PlayerRuleList list, GenericSmtcAppRule rule);

    void onPlayerRuleListChanged(PlayerRuleList list);

    void showAddPlayerRuleMenu(PlayerRuleList list);

    void startExePicker(UINT message, const wchar_t* title, const wchar_t* logName);

    void pickPlayerRuleExe(PlayerRuleList list);

    void pickPlayerOpenProgram(GenericSmtcAppRule player);

    void addPlayerOpenRule(const std::wstring& programPath);

    void removePlayerOpenRule(int index);

    // 点击封面打开播放器：命中打开方式列表时运行指定程序，否则按默认方式唤醒播放器。
    void openSourcePlayer(const std::wstring& source);

    void addPlayerRuleBuiltin(PlayerRuleList list, SmtcPlayerType player);

    void addPlayerRuleFromSource(PlayerRuleList list, const std::wstring& sourceId);

    void addPlayerRuleFromExe(PlayerRuleList list, const std::wstring& exePath);

    void removePlayerRule(PlayerRuleList list, int index);

    bool aiTrackMatchIdentifiesFirst(const SmtcSnapshot& snap) const;

    void applyGenericSmtcEnabled(bool on);

    void applyGenericSmtcFilterMode(int mode);

    void syncSmtcSelectionConfigToMonitor();
    void selectAutomaticPlaybackSource(bool latestFirst);
    static std::wstring playbackSourceDisplayName(const std::wstring& sourceId);
    void showAddPlaybackPriorityMenu();
    void setHighPriorityPlaybackSource(const std::wstring& sourceId, bool highPriority);
    void moveHighPriorityPlaybackSource(const std::wstring& sourceId, int direction);
    void commitPlaybackPriorities();

    void showAddGenericSmtcAppMenu();

    void pickGenericSmtcAppExe();

    void addGenericSmtcRuleFromSource(const std::wstring& sourceId);

    void addGenericSmtcRuleFromExe(const std::wstring& exePath);

    void removeGenericSmtcRule(int index);

    void prepareGenericSmtcRuleIcons(std::vector<GenericSmtcAppRule>& rules) const;
    void prepareGenericSmtcRuleIcon(GenericSmtcAppRule& rule) const;

    std::wstring kugouTimelinePluginPath() const;
    std::wstring bundledKugouTimelinePluginPath() const;
    void refreshKugouTimelinePluginInstall();
    bool copyBundledKugouTimelinePlugin(const wchar_t* trigger);
    void applyInstallerKugouTimelinePluginRequest();
    void syncKugouTimelinePluginToMonitor();
    std::wstring kugouTimelinePluginStatusText() const;
    SettingsPluginInfo kugouTimelinePluginInfo() const;
    void applyKugouTimelinePluginEnabled(bool on);
    void installKugouTimelinePlugin();
    void uninstallKugouTimelinePlugin();
    void onKugouTimelinePluginRemoveTimer();
    void onKugouTimelineStatusChanged();
    // 播放酷狗音乐且插件未安装或已关闭时，各发出一次系统通知提示。
    void maybePromptKugouTimelinePlugin(const SmtcSnapshot& snap);
    void revealKugouTimelinePluginSetting();

    void refreshIdleWelcome();

    void addIdleApp(const std::wstring& path);

    void editIdleApp(int index);

    void editIdleWelcome();

    void setIdleAppNamesVisible(bool show);

    void removeIdleApp(int index);

    void reorderIdleApps(int fromIndex, int toIndex);

    void pickIdleApp();

    IdleFrameInput buildIdleFrameInput(TaskbarViewMode effectiveMode,
                                       bool embeddedResourceMonitor,
                                       bool hasResourceMetrics) const;

    const PresentationFrame& preparePresentationFrame(const SmtcSnapshot& snap,
                                                      PresentationUpdate update);

    void applyPresentationFrameToHost(TaskbarHost* host, const SmtcSnapshot& snap);

    void publishPresentationFrame(const SmtcSnapshot& snap, PresentationUpdate update,
                                  bool notifyNewSong = false);

    void armTaskbarAutoRestore();

    void cancelTaskbarAutoRestore();

    void tryRestoreTaskbarAfterNoSpace();

    void configureTaskbarHostCallbacks(TaskbarHost* host, bool primary);

    bool isLiveTaskbarHost(const TaskbarHost* host) const;

    void applyTaskbarAnchor(const TaskbarAnchorSpec& anchor, const wchar_t* logSource,
                            const TaskbarHost* alreadyAppliedHost = nullptr,
                            const std::wstring& targetMonitorDeviceName = {});

    TaskbarCreateResult createTaskbar(HINSTANCE inst, bool allowOverlap = false);

    void destroyTaskbar();

    bool taskbarEnabledForUserAction();

    void restartApplication();

    // 非管理员时通过 UAC 提权拉起新实例并退出当前实例；已在管理员权限下退化为普通重启。
    void restartApplicationElevated();

    void requestQuit();

    void toggleTaskbar();

    void showManualSearch(HINSTANCE inst);

    // 把当前播放状态同步给某个宿主（新建宿主时避免显示“等待播放…”）
    void syncHost(TaskbarHost* host);

    void onControl(MediaControl c, uint64_t sessionGeneration, int64_t positionMs);

    // 读取当前音乐应用的会话音量并推送给各宿主；状态未变时跳过
    void pushAppVolume();
    // 读取其他应用的会话音量并推送给各宿主；设置关闭时推送空列表，状态未变时跳过
    void pushAudioMixer();
    const OtherAppIdentity& otherAppIdentity(const AppVolumeController::OtherSessionGroup& group);

    // SMTC 来源播放器切换时更新音量控制目标进程；无会话时清空（音量不可用）
    void syncAppVolumeTarget(const SmtcSnapshot& snap);

    // 发起一次歌词请求：网易云逻辑保持不变（事件完整、可直接请求）；
    // QQ 由防抖定时器在切歌事件合并完成后调用。

    // 防抖到点：此时切歌事件批已处理完（投递消息优先于 WM_TIMER 派发），
    // 快照身份必然已等于 playback_.state().currentKey；不等说明还有未处理事件，直接放弃本轮，
    // 由该事件的 onSmtcChanged 重新武装。

    // 状态机：无会话(隐藏) -> 播放中(滚动渲染) <-> 暂停(静止显示)
    void onSmtcChanged();

    // 30fps：插值进度 -> 二分定位当前行
    void onFrame();

    // 统一托盘图标
    bool createTrayWindow(HINSTANCE inst);
    bool createAppMessageWindow(HINSTANCE inst);
    void destroyTray();
    void updateTrayIcon();
    // menuHostVerticalSystemTaskbar 为菜单请求携带的 menuHost 系统任务栏方向；为空时同步查询宿主。
    std::vector<fluent::FluentMenuItem> buildMenuItems(
        bool fullTrayMenu, const TaskbarHost* menuHost, bool includePlaybackSources,
        std::optional<bool> menuHostVerticalSystemTaskbar = std::nullopt);
    void showTrayMenu();
    void showTrayMenu(POINT screenPt, bool includePlaybackSources = true);
    void showTaskbarMenu(const TaskbarContextMenuRequest& request, const TaskbarHost* menuHost);
    void refreshMainMenu();
    void showDockQuickApps(POINT screenPt);
    std::vector<fluent::FluentMenuItem> buildDockQuickAppItems();
    void onDockQuickAppCommand(int command);
    void launchIdleApp(const std::wstring& path);
    void onMenuCommand(int cmd, const wchar_t* source);
    void showRuntimeLog();
    void exportDiagnosticBundle(bool includeCrashDumps = false);
    void onDiagnosticExportPathReady(std::unique_ptr<DiagnosticExportPathPayload> payload);
    void onDiagnosticExportFinished(std::unique_ptr<DiagnosticExportFinishedPayload> payload);
    void syncDiagnosticExportBusy();
    void syncCrashDumpSummary();
    void initializeRuntimeLogger();
    void setLogDirectory(const std::wstring& path);
    void setLogRetentionDays(int days);
    void showSettings();
    SettingsState currentSettingsState() const;
    SettingsActions buildSettingsActions();
    void pickFont();
    void pickUiFont();
    void applyUiFont();
    void showFontColorDialog();
    void showAbout(bool downloadUpdate = false);
    void showOnboarding();
    // 新手引导打开时按当前播放会话和展示配置刷新显示内容。
    void refreshOnboarding();
    OnboardingState onboardingState() const;
    // 新手引导的预设：0 简洁、1 标准、2 丰富特效、3 省资源。
    void applyOnboardingPreset(int preset);
    void openDocsPage() const;
    void openOrFocusAbout();
    void notifyUpdateAvailable(const std::wstring& latestVersion);
    void previewUpdateNotification(bool useSystemNotification);
    void showUpdateSystemNotification(const std::wstring& latestVersion, bool preview = false);
    // 托盘气泡通知只有一个点击入口，记录最后发出的类型用于分流。
    enum class TrayNotificationKind { Update, KugouPlugin };
    TrayNotificationKind trayNotificationKind_ = TrayNotificationKind::Update;
    bool showTrayNotification(TrayNotificationKind kind, const std::wstring& title,
                              const std::wstring& body);
    void showUpdatePrompt(const std::wstring& latestVersion, bool preview = false);
    void onTaskbarPlacementStatus(TaskbarPlacementStatus status);
    void handleTaskbarNoSpace();
    void showTaskbarSpacePrompt();
    void layoutUpdatePrompt();
    void paintUpdatePrompt(fluent::FluentDialogSurface::Painter& painter, float width,
                           float height);
    void drawUpdatePromptButton(fluent::FluentDialogSurface::Painter& painter,
                                const D2D1_RECT_F& rect, const wchar_t* text, bool accent, int id);
    int hitTestUpdatePrompt(float x, float y) const;
    void focusStepUpdatePrompt(int direction);
    void closeUpdatePrompt();
    void onUpdatePromptCommand(int command);
    bool launchUpdateInstaller(const std::wstring& path);
    void onDialogClosed(DialogKind kind);
    void joinCacheThreads();
    void setAutoCheckOnStartup(bool enabled);
    void setUseSystemUpdateNotification(bool useSystem);
    void applyUpdateCheckPersistedState(const StartupUpdateCheck::PersistedState& state);
    void pickQqLocalLyricsPath();
    void applyQqLocalLyricsPath(const std::wstring& path);
    void pickCustomLocalLyricsPath();
    void pickLogDirectory();
    void applyCustomLocalLyricsPath(const std::wstring& path);
    void applyTickTickEnabled(bool enabled);
    void disconnectTickTick();
    void editTickTickApiToken(bool enableAfterSave = false);
    void applyFontAppearance();
    void applyFontColors();
    COLORREF effectivePlayedColor() const;
    COLORREF effectivePlayedColor(const LyricAppearance& appearance) const;
    COLORREF effectiveFloatingCardBackgroundColor() const;
    void applyFloatingCardBackgroundColor(COLORREF color);
    const LyricAppearance& currentLyricAppearance() const;
    // 指定深浅色下的歌词颜色与效果；全局配置时两种深浅色共用。
    const LyricAppearance& lyricAppearanceForTheme(bool dark) const;
    void tryExtractAlbumColor();
    void loadSettings();
    void saveSettings();
    void showSettingsError(const wchar_t* operation, const std::wstring& message);
    void registerPowerAndSessionNotifications(HWND hwnd);
    void unregisterPowerAndSessionNotifications(HWND hwnd);
    void handlePowerBroadcast(WPARAM wp, LPARAM lp);
    void handleSessionChange(WPARAM wp);
    void syncDisplaySuspensionState(const wchar_t* reason);
    void applyPowerSavingState(bool active, const wchar_t* reason);
    static LRESULT CALLBACK trayWndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK appMessageWndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK updatePromptWndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);
};
} // namespace lyrics_app
