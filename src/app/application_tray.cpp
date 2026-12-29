#include "app/application_internal.h"
#include "media/player_source.h"
#include "settings/display_rules.h"
#include "ui/settings/ids.h"
#include "ui/taskbar/placement.h"
#include <cstring>
namespace lyrics_app {
namespace {
constexpr GUID kGuidConsoleDisplayState{
    0x6fe69556, 0x704a, 0x47a0, {0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47}};
constexpr GUID kGuidPowerSavingStatus{
    0xe00958c0, 0xc213, 0x4ace, {0xac, 0x77, 0xfe, 0xcc, 0xed, 0x2e, 0xee, 0xa5}};
} // namespace

// 辅助歌词菜单：翻译、罗马音各自分为「接口提供」与「AI 生成」两组，勾选项为正在生成或当前显示的版本；
// 选择任一版本即显示该类辅助歌词。接口未提供且正文没有外文时不显示该类入口。
// AI 辅助歌词未开启或服务未配置时，翻译、罗马音为直接切换的单项，只列出接口提供的类别。
// 子菜单中的选项不带图标，选中状态只由勾选标记表示。
std::optional<fluent::FluentMenuItem> App::secondaryLyricMenuItem() const {
    const auto& state = playback_.state();
    auto anyText = [](const std::vector<std::wstring>& texts) {
        return std::any_of(texts.begin(), texts.end(),
                           [](const std::wstring& text) { return !text.empty(); });
    };
    auto groupHeader = [](const wchar_t* text) {
        fluent::FluentMenuItem item;
        item.text = text;
        item.enabled = false;
        return item;
    };
    auto separator = [] {
        fluent::FluentMenuItem item;
        item.separator = true;
        return item;
    };

    fluent::FluentMenuItem secondary;
    secondary.text = L"辅助歌词";
    secondary.icon = settings_icon::Kind::Translate;
    const bool aiAvailable = aiSecondaryAvailable();

    auto addKind = [&](AiSecondaryKind kind) {
        const bool translation = kind == AiSecondaryKind::Translation;
        const bool sourceAvailable =
            anyText(translation ? state.sourceTranslations_ : state.sourceRomanizations_);
        if (!aiAvailable) {
            if (!sourceAvailable)
                return;
            fluent::FluentMenuItem entry;
            entry.id = translation ? kCmdSecondaryTranslation : kCmdSecondaryRomanization;
            entry.text = translation ? L"翻译" : L"罗马音";
            entry.checked = settings_.secondaryLyricEnabled_ &&
                            settings_.preferRomanization_ == !translation;
            secondary.submenu.push_back(std::move(entry));
            return;
        }
        const SecondaryVersion& shown = playback_.shownSecondary(kind);
        const bool offered = aiSecondaryOffered(kind);
        if (!sourceAvailable && !offered && !shown.ai)
            return;
        const auto& task = playback_.aiSecondaryTask(kind);
        const SecondaryVersion& selected = task.pending ? task.version : shown;

        fluent::FluentMenuItem entry;
        entry.text = translation ? L"翻译" : L"罗马音";
        entry.checked = settings_.secondaryLyricEnabled_ &&
                        settings_.preferRomanization_ == !translation;
        entry.rightText = task.pending ? L"生成中…"
            : shown.ai      ? (translation ? aiTranslationStyleLabel(shown.style) : L"AI 生成")
            : sourceAvailable ? (translation ? L"原翻译" : L"原罗马音")
                              : L"";

        entry.submenu.push_back(groupHeader(L"接口提供"));
        fluent::FluentMenuItem source;
        source.id = translation ? kCmdSecondaryTranslation : kCmdSecondaryRomanization;
        source.text = translation ? L"原翻译" : L"原罗马音";
        source.enabled = sourceAvailable;
        source.checked = sourceAvailable && !selected.ai;
        if (!sourceAvailable)
            source.rightText = L"未提供";
        entry.submenu.push_back(std::move(source));

        if (offered || shown.ai) {
            entry.submenu.push_back(separator());
            entry.submenu.push_back(groupHeader(L"AI 生成"));
            auto addAiItem = [&](int id, const wchar_t* text, const SecondaryVersion& version) {
                const bool pendingVersion = task.pending && task.version == version;
                fluent::FluentMenuItem item;
                item.id = id;
                item.text = text;
                item.checked = selected == version;
                // 勾选项保持可用以统一选中样式；再次选择生成中的版本不会重复请求。
                item.enabled = offered;
                if (pendingVersion)
                    item.rightText = L"生成中…";
                entry.submenu.push_back(std::move(item));
            };
            if (translation) {
                for (int i = 0; i < kAiTranslationStyleCount; ++i) {
                    const auto style = static_cast<AiTranslationStyle>(i);
                    addAiItem(kCmdAiTranslationStyleBase + i, aiTranslationStyleLabel(style),
                              aiSecondaryVersion(kind, style));
                }
            } else {
                addAiItem(static_cast<int>(kCmdAiSecondaryRomanization), L"AI 罗马音",
                          aiSecondaryVersion(kind));
            }
        }
        secondary.submenu.push_back(std::move(entry));
    };
    addKind(AiSecondaryKind::Translation);
    addKind(AiSecondaryKind::Romanization);

    if (secondary.submenu.empty())
        return std::nullopt;
    if (aiAvailable)
        secondary.submenu.push_back(separator());
    fluent::FluentMenuItem secondaryOff;
    secondaryOff.id = kCmdSecondaryOff;
    secondaryOff.text = L"关闭显示辅助歌词";
    secondaryOff.checked = !settings_.secondaryLyricEnabled_;
    secondary.submenu.push_back(std::move(secondaryOff));
    return secondary;
}
bool App::createTrayWindow(HINSTANCE inst) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = App::trayWndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"QQMusicLyricTray";
    RegisterClassExW(&wc);

    // 必须是不可见的顶层窗口（不能用 HWND_MESSAGE）：系统广播（如 Explorer 重启时的
    // TaskbarCreated）只投递给顶层窗口，message-only 窗口收不到，任务栏歌词将无法恢复
    trayHwnd = CreateWindowExW(0, L"QQMusicLyricTray", L"QQMusicLyricTray", 0, 0, 0, 0, 0, nullptr,
                               nullptr, inst, this);
    if (!trayHwnd)
        return false;
    idle_.setTimerWindow(trayHwnd);
    playback_.setTimerWindow(trayHwnd);
    taskbarCreatedMsg_ = RegisterWindowMessageW(L"TaskbarCreated");
    registerPowerAndSessionNotifications(trayHwnd);
    updateTrayIcon();
    SetTimer(trayHwnd, kTimerIdleQuote, kIdleQuoteCheckMs, nullptr);
    updateFullscreenCheckTimer();
    return true;
}

void App::registerPowerAndSessionNotifications(HWND hwnd) {
    if (!hwnd)
        return;
    SYSTEM_POWER_STATUS powerStatus{};
    if (GetSystemPowerStatus(&powerStatus))
        powerSavingActive_ = powerStatus.SystemStatusFlag == 1;
    displayStatePowerNotify_ = RegisterPowerSettingNotification(
        hwnd, &kGuidConsoleDisplayState, DEVICE_NOTIFY_WINDOW_HANDLE);
    powerSavingNotify_ = RegisterPowerSettingNotification(
        hwnd, &kGuidPowerSavingStatus, DEVICE_NOTIFY_WINDOW_HANDLE);
    sessionNotificationRegistered_ =
        WTSRegisterSessionNotification(hwnd, NOTIFY_FOR_THIS_SESSION) != FALSE;
}

void App::unregisterPowerAndSessionNotifications(HWND hwnd) {
    if (displayStatePowerNotify_) {
        UnregisterPowerSettingNotification(displayStatePowerNotify_);
        displayStatePowerNotify_ = nullptr;
    }
    if (powerSavingNotify_) {
        UnregisterPowerSettingNotification(powerSavingNotify_);
        powerSavingNotify_ = nullptr;
    }
    if (sessionNotificationRegistered_ && hwnd)
        WTSUnRegisterSessionNotification(hwnd);
    sessionNotificationRegistered_ = false;
}

void App::syncDisplaySuspensionState(const wchar_t* reason) {
    if (shutdownRequested_)
        return;
    const bool nextSuspended =
        sessionLocked_ || sessionDisconnected_ || monitorOff_ || systemSuspended_;
    if (displaySuspended_ == nextSuspended)
        return;
    displaySuspended_ = nextSuspended;
    runtime_log::writef(
        L"[power] display-suspend=%s reason=%s (lock=%d disconnect=%d monitorOff=%d suspend=%d)",
        displaySuspended_ ? L"on" : L"off", reason ? reason : L"unknown", sessionLocked_ ? 1 : 0,
        sessionDisconnected_ ? 1 : 0, monitorOff_ ? 1 : 0, systemSuspended_ ? 1 : 0);
    if (displaySuspended_) {
        cancelSongToastCoverWait();
        if (songToast_)
            songToast_->hideImmediate();
        updateFullscreenCheckTimer();
        syncSpectrumWithMode();
        forEachHost([](TaskbarHost* host) { host->setDisplaySuspended(true); });
        uiHangWatchdog_.setPaused(true);
        return;
    }
    uiHangWatchdog_.setPaused(false);
    updateFullscreenCheckTimer();
    syncFullscreenRenderMode();
    const SmtcSnapshot resumeSnap = monitor.snapshot();
    forEachHost([&](TaskbarHost* host) {
        host->setDisplaySuspended(false);
        if (effectiveRenderModeForHost(host) != RenderMode::Stopped)
            applyPresentationFrameToHost(host, resumeSnap);
    });
    syncSpectrumWithMode();
}

void App::applyPowerSavingState(bool active, const wchar_t* reason) {
    if (shutdownRequested_ || powerSavingActive_ == active)
        return;
    powerSavingActive_ = active;
    runtime_log::writef(L"[power] energy-saver=%s reason=%s",
                        powerSavingActive_ ? L"on" : L"off", reason ? reason : L"unknown");
    forEachHost([active](TaskbarHost* host) { host->setPowerSaving(active); });
}

void App::handlePowerBroadcast(WPARAM wp, LPARAM lp) {
    if (wp == PBT_APMSUSPEND) {
        systemSuspended_ = true;
        syncDisplaySuspensionState(L"system-suspend");
        return;
    }
    if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND) {
        if (wp == PBT_APMRESUMEAUTOMATIC && startupUpdateCheck_)
            startupUpdateCheck_->onSystemResume();
        systemSuspended_ = false;
        syncDisplaySuspensionState(wp == PBT_APMRESUMESUSPEND ? L"system-resume-user"
                                                              : L"system-resume");
        return;
    }
    if (wp != PBT_POWERSETTINGCHANGE || !lp)
        return;
    const auto* setting = reinterpret_cast<const POWERBROADCAST_SETTING*>(lp);
    if (setting->DataLength < sizeof(DWORD))
        return;
    DWORD value = 0;
    std::memcpy(&value, setting->Data, sizeof(value));
    if (IsEqualGUID(setting->PowerSetting, kGuidConsoleDisplayState)) {
        // PowerMonitorOff(0) 时挂起；PowerMonitorOn(1) 与 PowerMonitorDim(2) 仍可见，不挂起。
        const bool off = value == 0;
        if (monitorOff_ != off) {
            monitorOff_ = off;
            syncDisplaySuspensionState(off ? L"monitor-off" : L"monitor-on");
        }
    } else if (IsEqualGUID(setting->PowerSetting, kGuidPowerSavingStatus)) {
        applyPowerSavingState(value != 0, L"power-setting");
    }
}

void App::handleSessionChange(WPARAM wp) {
    switch (wp) {
    case WTS_SESSION_LOCK:
        sessionLocked_ = true;
        syncDisplaySuspensionState(L"session-lock");
        break;
    case WTS_SESSION_UNLOCK:
        sessionLocked_ = false;
        syncDisplaySuspensionState(L"session-unlock");
        break;
    case WTS_CONSOLE_DISCONNECT:
    case WTS_REMOTE_DISCONNECT:
        sessionDisconnected_ = true;
        syncDisplaySuspensionState(L"session-disconnect");
        break;
    case WTS_CONSOLE_CONNECT:
    case WTS_REMOTE_CONNECT:
        sessionDisconnected_ = false;
        syncDisplaySuspensionState(L"session-connect");
        break;
    default:
        break;
    }
}

void App::destroyTray() {
    if (trayHwnd) {
        HWND hwnd = trayHwnd;
        trayHwnd = nullptr;
        unregisterPowerAndSessionNotifications(hwnd);
        KillTimer(hwnd, kTimerIdleQuote);
        KillTimer(hwnd, kTimerTickTickStartupRetry);
        KillTimer(hwnd, kTimerTaskbarAutoRestore);
        KillTimer(hwnd, kTimerTaskbarDisplayRebuildRetry);
        KillTimer(hwnd, kTimerTaskbarMissingMonitorCheck);
        KillTimer(hwnd, kTimerFullscreenCheck);
        KillTimer(hwnd, kTimerAutoUpdateCheck);
        KillTimer(hwnd, kTimerKugouPluginRemove);
        KillTimer(hwnd, kTimerCacheStartupEvict);
        taskbarAutoRestorePending_ = false;
        idle_.resetTickTickStartupRetry();
        idle_.setTimerWindow(nullptr);
        playback_.setTimerWindow(nullptr);
        if (startupUpdateCheck_)
            startupUpdateCheck_->setTimerWindow(nullptr, 0);
        // 先关闭可能打开的 Fluent 菜单（其窗口由托盘窗口所有）
        fluent::FluentMenu::dismiss();
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = hwnd;
        nid.uID = kTrayIconId;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        DestroyWindow(hwnd);
    }
}

void App::updateTrayIcon() {
    if (!trayHwnd || shutdownRequested_)
        return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = trayHwnd;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = kTrayMsg;
    nid.hIcon = app_icon::taskbarIcon();
    lstrcpyW(nid.szTip, app_info::kName);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
    // 首次创建时 MODIFY 不会生效，用 ADD
    Shell_NotifyIconW(NIM_ADD, &nid);
}

void App::showUpdateSystemNotification(const std::wstring& latestVersion, bool preview) {
    if (!trayHwnd || latestVersion.empty())
        return;

    const std::wstring visibleVersion = update_service::displayVersion(latestVersion);
    const std::wstring title = preview ? L"发现新版本（预览）" : L"发现新版本";
    const std::wstring body = L"检测到新版本 " + visibleVersion + L"，点击打开检查更新页面";
    const bool ok = showTrayNotification(TrayNotificationKind::Update, title, body);
    runtime_log::writef(L"[action][update] system-notification version=%s preview=%d ok=%d",
                        visibleVersion.c_str(), preview ? 1 : 0, ok ? 1 : 0);
}

bool App::showTrayNotification(TrayNotificationKind kind, const std::wstring& title,
                               const std::wstring& body) {
    if (!trayHwnd)
        return false;
    // 先清除旧通知，避免短时间内重复预览同一内容被系统静默合并。
    NOTIFYICONDATAW clearNid{};
    clearNid.cbSize = sizeof(clearNid);
    clearNid.hWnd = trayHwnd;
    clearNid.uID = kTrayIconId;
    clearNid.uFlags = NIF_INFO;
    clearNid.szInfo[0] = L'\0';
    clearNid.szInfoTitle[0] = L'\0';
    Shell_NotifyIconW(NIM_MODIFY, &clearNid);

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = trayHwnd;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = NIIF_USER | NIIF_LARGE_ICON;
    nid.hBalloonIcon = app_icon::windowIcon();
    wcsncpy_s(nid.szInfoTitle, title.c_str(), _TRUNCATE);
    wcsncpy_s(nid.szInfo, body.c_str(), _TRUNCATE);
    const BOOL ok = Shell_NotifyIconW(NIM_MODIFY, &nid);
    // 托盘只保留最后一条通知，点击时按最后发出的通知类型分流。
    if (ok)
        trayNotificationKind_ = kind;
    return ok != FALSE;
}

std::vector<fluent::FluentMenuItem> App::buildMenuItems(bool fullTrayMenu,
                                                        const TaskbarHost* menuHost,
                                                        bool includePlaybackSources,
                                                        std::optional<bool> menuHostVerticalSystemTaskbar) {
    activeTaskbarAnchorMenuSpecs_.clear();
    std::vector<fluent::FluentMenuItem> items;
    auto addItem = [&items](int id, const wchar_t* text, settings_icon::Kind icon,
                            bool checked = false, bool enabled = true) {
        fluent::FluentMenuItem it;
        it.id = id;
        it.text = text;
        it.icon = icon;
        it.checked = checked;
        it.enabled = enabled;
        items.push_back(std::move(it));
    };
    auto addSeparator = [&items] {
        fluent::FluentMenuItem it;
        it.separator = true;
        items.push_back(std::move(it));
    };

    const SmtcSnapshot snap = monitor.snapshot();
    const bool taskbarEnabled = taskbarEnabledForUserAction();
    addItem(kCmdToggleTaskbar, taskbarEnabled ? L"关闭任务栏歌词" : L"开启任务栏歌词",
            settings_icon::Kind::Display);
    fluent::FluentMenuItem performance;
    performance.text = L"性能模式";
    performance.icon = settings_icon::Kind::Performance;
    auto addRenderMode = [this, &performance](int id, const wchar_t* text, RenderMode mode) {
        fluent::FluentMenuItem it;
        it.id = id;
        it.text = text;
        it.checked = isRenderMode(mode);
        performance.submenu.push_back(std::move(it));
    };
    addRenderMode(kCmdRenderModeNormal, L"正常", RenderMode::Normal);
    addRenderMode(kCmdRenderModeLow, L"低渲染", RenderMode::Low);
    addRenderMode(kCmdRenderModeStopped, L"完全停止", RenderMode::Stopped);
    addRenderMode(kCmdRenderModeMinimal, L"极简", RenderMode::Minimal);
    items.push_back(std::move(performance));
    if (taskbarEnabled) {
        const TaskbarHost* targetHost =
            menuHost ? menuHost
                     : (!activeMenuMonitorId_.empty() ? findHostForMonitor(activeMenuMonitorId_)
                                                      : taskbarHost.get());
        if (!targetHost)
            targetHost = taskbarHost.get();
        const std::wstring targetMonitorId =
            targetHost ? targetHost->monitorDeviceName() : activeMenuMonitorId_;
        const MonitorTaskbarSettings targetProfile = monitorSettingsForDevice(targetMonitorId);
        const bool targetVertical =
            menuHost && menuHostVerticalSystemTaskbar ? *menuHostVerticalSystemTaskbar
            : targetHost ? targetHost->isVerticalSystemTaskbar()
                         : taskbarVertical_;
        if (targetProfile.viewMode == TaskbarViewMode::Embedded) {
            std::vector<TaskbarAnchorOption> anchorOptions;
            if (targetHost) {
                const auto found = taskbarAnchorOptions_.find(targetHost);
                if (found != taskbarAnchorOptions_.end())
                    anchorOptions = found->second;
            }
            if (anchorOptions.empty()) {
                const int posMode = targetProfile.taskbarPosition;
                anchorOptions = {
                    {TaskbarAnchorSpec::outerStart(), 0, 1, true, targetVertical, posMode == 1},
                    {TaskbarAnchorSpec::outerEnd(), 0, 1, true, targetVertical, posMode != 1},
                };
            }

            fluent::FluentMenuItem pos;
            pos.text = L"任务栏位置";
            pos.icon = settings_icon::Kind::Position;
            const size_t limit =
                std::min(anchorOptions.size(), static_cast<size_t>(kCmdTaskbarAnchorMax));
            for (size_t i = 0; i < limit; ++i) {
                const std::wstring label =
                    taskbar_detail::formatTaskbarAnchorLabel(anchorOptions, i);
                if (label.empty())
                    continue;
                fluent::FluentMenuItem sub;
                sub.id =
                    kCmdTaskbarAnchorBase + static_cast<int>(activeTaskbarAnchorMenuSpecs_.size());
                sub.text = label;
                sub.checked = anchorOptions[i].active;
                pos.submenu.push_back(std::move(sub));
                activeTaskbarAnchorMenuSpecs_.push_back(anchorOptions[i].spec);
            }
            if (!pos.submenu.empty())
                items.push_back(std::move(pos));
        }
        fluent::FluentMenuItem viewMode;
        viewMode.text = L"展示模式";
        viewMode.icon = settings_icon::Kind::Layout;
        const auto displays = enumerateTaskbarDisplays();
        // 未开启系统任务栏的显示器不能切换为内嵌或沉浸（与设置页一致）。
        const auto targetDisplay =
            std::find_if(displays.begin(), displays.end(), [&](const TaskbarDisplayInfo& display) {
                return !targetMonitorId.empty() && display.deviceName == targetMonitorId;
            });
        const bool targetHasTaskbar =
            targetDisplay == displays.end() || targetDisplay->taskbarWindow != nullptr;
        if (displays.size() > 1) {
            const auto compactDeviceName = [](std::wstring deviceName) {
                if (deviceName.rfind(L"\\\\.\\", 0) == 0)
                    deviceName.erase(0, 4);
                return deviceName;
            };
            const auto selected = std::find_if(displays.begin(), displays.end(),
                                               [&](const TaskbarDisplayInfo& display) {
                                                   return !targetMonitorId.empty() &&
                                                          display.deviceName == targetMonitorId;
                                               });
            if (selected != displays.end()) {
                viewMode.rightText =
                    selected->primary ? L"主显示器" : compactDeviceName(selected->deviceName);
            } else {
                viewMode.rightText =
                    targetMonitorId.empty() ? L"主显示器" : compactDeviceName(targetMonitorId);
            }
        }
        auto addViewMode = [&targetProfile, &viewMode](int id, const wchar_t* text,
                                                       TaskbarViewMode mode,
                                                       bool enabled = true) {
            fluent::FluentMenuItem sub;
            sub.id = id;
            sub.text = text;
            sub.checked = targetProfile.viewMode == mode;
            sub.enabled = enabled;
            viewMode.submenu.push_back(std::move(sub));
        };
        addViewMode(kCmdTaskbarModeEmbedded, L"内嵌", TaskbarViewMode::Embedded,
                    targetHasTaskbar);
        addViewMode(kCmdTaskbarModeImmersive, L"沉浸", TaskbarViewMode::Immersive,
                    targetHasTaskbar && !targetVertical);
        addViewMode(kCmdTaskbarModeAppBar, L"Dock 模式", TaskbarViewMode::AppBar);
        addViewMode(kCmdTaskbarModeFloating, L"悬浮", TaskbarViewMode::Floating);
        items.push_back(std::move(viewMode));
        if (targetProfile.viewMode == TaskbarViewMode::AppBar) {
            fluent::FluentMenuItem edge;
            edge.text = L"Dock 位置";
            edge.icon = settings_icon::Kind::DockEdge;
            fluent::FluentMenuItem sub;
            sub.id = kCmdAppBarTop;
            sub.text = L"顶部";
            sub.checked = targetProfile.appBarEdge == AppBarEdge::Top;
            edge.submenu.push_back(sub);
            sub.id = kCmdAppBarBottom;
            sub.text = L"底部";
            sub.checked = targetProfile.appBarEdge == AppBarEdge::Bottom;
            edge.submenu.push_back(sub);
            items.push_back(std::move(edge));
        }
        if (targetProfile.viewMode == TaskbarViewMode::Floating) {
            const FloatingLayout& floating = targetProfile.floating;
            fluent::FluentMenuItem style;
            style.text = L"悬浮样式";
            style.icon = settings_icon::Kind::FloatingBar;
            fluent::FluentMenuItem sub;
            sub.id = kCmdFloatingStyleBar;
            sub.text = L"透明歌词条";
            sub.checked = floating.style == FloatingStyle::LyricBar;
            style.submenu.push_back(sub);
            sub.id = kCmdFloatingStyleCapsule;
            sub.text = L"胶囊";
            sub.checked = floating.style == FloatingStyle::Capsule;
            style.submenu.push_back(sub);
            sub.id = kCmdFloatingStylePanel;
            sub.text = L"歌词面板";
            sub.checked = floating.style == FloatingStyle::LyricPanel;
            style.submenu.push_back(sub);
            items.push_back(std::move(style));
            if (floating.style == FloatingStyle::Capsule) {
                fluent::FluentMenuItem orientation;
                orientation.text = L"胶囊布局";
                orientation.icon = settings_icon::Kind::Orientation;
                sub.id = kCmdFloatingCapsuleHorizontal;
                sub.text = L"横向";
                sub.checked = !floating.capsuleVertical;
                orientation.submenu.push_back(sub);
                sub.id = kCmdFloatingCapsuleVertical;
                sub.text = L"竖向";
                sub.checked = floating.capsuleVertical;
                orientation.submenu.push_back(sub);
                items.push_back(std::move(orientation));
                addItem(kCmdFloatingCapsuleAutoHide, L"贴边自动折叠", settings_icon::Kind::Collapse,
                        floating.capsuleAutoHide);
            }
            addItem(kCmdFloatingTopmost, L"悬浮窗口置顶", settings_icon::Kind::Pin,
                    floating.topmost);
            addItem(kCmdFloatingLocked, L"锁定悬浮歌词（鼠标穿透）", settings_icon::Kind::Lock,
                    floating.locked);
        }
    }
    const auto sourceSelection =
        includePlaybackSources ? monitor.sourceSelection() : SmtcSourceSelection{};
    const bool hasCustomOrder = !settings_.highPriorityPlaybackSources_.empty();
    if (includePlaybackSources && (!sourceSelection.available.empty() || hasCustomOrder)) {
        const bool automatic = sourceSelection.preferredAppUserModelId.empty();
        const bool customOrder = settings_.usesCustomPlaybackOrder();
        fluent::FluentMenuItem sources;
        sources.text = L"播放来源";
        sources.icon = settings_icon::Kind::PlayerDetect;

        fluent::FluentMenuItem latest;
        latest.id = kCmdPlaybackSourceLatest;
        latest.text = L"自动选择（最新优先）";
        latest.checked = automatic && !customOrder;
        sources.submenu.push_back(std::move(latest));

        fluent::FluentMenuItem custom;
        custom.id = kCmdPlaybackSourceCustom;
        custom.text = L"自定义顺序";
        custom.enabled = hasCustomOrder;
        custom.checked = automatic && customOrder;
        sources.submenu.push_back(std::move(custom));

        for (const auto& source : sourceSelection.available) {
            const auto& id = source.appUserModelId;
            fluent::FluentMenuItem option;
            option.text = playbackSourceDisplayName(id);
            const auto existing = player_source::playbackPriorityIndex(playbackSourceMenuIds_, id);
            const int index = static_cast<int>(existing.value_or(playbackSourceMenuIds_.size()));
            if (!existing)
                playbackSourceMenuIds_.push_back(id);

            option.id = kCmdPlaybackSourceBase + index;
            option.checked = _wcsicmp(id.c_str(), sourceSelection.preferredAppUserModelId.c_str()) == 0;
            for (auto& other : sources.submenu) {
                if (other.id >= kCmdPlaybackSourceBase && other.text == option.text) {
                    other.rightText = playbackSourceMenuIds_[other.id - kCmdPlaybackSourceBase];
                    option.rightText = id;
                }
            }
            sources.submenu.push_back(std::move(option));
        }
        fluent::FluentMenuItem manage;
        manage.id = kCmdManagePlaybackPriority;
        manage.text = L"打开播放器设置…";
        sources.submenu.push_back(std::move(manage));
        items.push_back(std::move(sources));
    }
    const bool customLocalAvailable =
        playback_.lyricProvider().isCustomLocalEnabledFor(snap.player, snap.sourceAppUserModelId);
    const bool qqLocalAvailable = snap.player == SmtcPlayerType::QQMusic &&
                                  settings_.qqLocalLyricsEnabled_ &&
                                  !settings_.qqLocalLyricsPath_.empty();
    const bool canSwitchLyricSource =
        snap.sessionAlive && !playback_.state().lyricLoading_ &&
        !playback_.state().currentLyrics_.empty() &&
        (customLocalAvailable || qqLocalAvailable) &&
        !playback_.state().currentLyricsFromManual_;
    addItem(kCmdManualSearch, L"手动搜索歌词", settings_icon::Kind::Search);
    // 歌词来源切换与当前播放内容直接相关，托盘菜单和任务栏歌词右键菜单都应提供。
    if (canSwitchLyricSource) {
        const bool fromLocal = playback_.state().currentLyricsFromLocal_;
        addItem(kCmdSwitchLyricSource, fromLocal ? L"切换到在线版歌词" : L"切换到本地版歌词",
                fromLocal ? settings_icon::Kind::Globe : settings_icon::Kind::LocalLyrics);
    }
    if (std::optional<fluent::FluentMenuItem> secondary = secondaryLyricMenuItem())
        items.push_back(std::move(*secondary));
    addSeparator();
    if (fullTrayMenu)
        addItem(kCmdRuntimeLog, L"运行日志", settings_icon::Kind::Log);
    addItem(kCmdSettings, L"设置…", settings_icon::Kind::Settings);
    if (fullTrayMenu) {
        addItem(kCmdOnboarding, L"新手引导", settings_icon::Kind::Guide);
        addItem(kCmdGenericSmtc, L"通用 SMTC 识别", settings_icon::Kind::MediaSession,
                settings_.genericSmtcEnabled_);
        const AutoStartMode startMode = autoStartMode();
        addItem(kCmdAutoStart, L"开机自启动", settings_icon::Kind::Power,
                startMode == AutoStartMode::Standard);
        addItem(kCmdAutoStartElevated, L"以管理员权限开机自启动", settings_icon::Kind::Shield,
                startMode == AutoStartMode::Elevated);
        addSeparator();
        addItem(kCmdAbout, L"检查更新…", settings_icon::Kind::Download);
        const update_service::UpdateSource updateSource = update_service::UpdateSource::GitHub;
        const std::wstring availableUpdate =
            startupUpdateCheck_ ? startupUpdateCheck_->availableVersion(updateSource)
                                : std::wstring{};
        items.back().rightText = availableUpdate.empty() ? std::wstring(app_info::kVersion)
                                                         : (L"新版本 " + availableUpdate);
        addItem(kCmdRestart, L"重启应用", settings_icon::Kind::Restart);
        addItem(kCmdExit, L"退出", settings_icon::Kind::Exit);
    }
    return items;
}

void App::showTrayMenu() {
    POINT pt{};
    GetCursorPos(&pt);
    activeMenuMonitorId_ = taskbarHost ? taskbarHost->monitorDeviceName() : std::wstring{};
    showTrayMenu(pt);
}

void App::showTrayMenu(POINT screenPt, bool includePlaybackSources) {
    if (activeMenuMonitorId_.empty() && taskbarHost)
        activeMenuMonitorId_ = taskbarHost->monitorDeviceName();
    playbackSourceMenuIds_.clear();
    mainMenuRebuild_ = [this, includePlaybackSources] {
        return buildMenuItems(true, nullptr, includePlaybackSources);
    };
    mainMenuSerial_ = fluent::FluentMenu::show(trayHwnd, screenPt, mainMenuRebuild_(),
                                               [this](int cmd) { onMenuCommand(cmd, L"tray"); });
}

void App::showTaskbarMenu(const TaskbarContextMenuRequest& request, const TaskbarHost* menuHost) {
    activeMenuMonitorId_ = menuHost ? menuHost->monitorDeviceName()
                                    : (taskbarHost ? taskbarHost->monitorDeviceName() : std::wstring{});
    const auto configuredMode = monitorSettingsForDevice(activeMenuMonitorId_).viewMode;
    // 方向由菜单请求携带，构建菜单时不同步等待宿主线程；GPU 繁忙时宿主线程可能正卡在画面提交。
    const bool vertical = configuredMode == TaskbarViewMode::Immersive && request.verticalTaskbar;
    const auto effectiveMode = display_rules::effectiveTaskbarViewMode(configuredMode, vertical);
    const bool embedded = display_rules::viewModeUsesInlineLayout(effectiveMode);
    // 刷新时按显示器重新查找宿主，不保存可能随后销毁的宿主指针。
    const std::wstring hostMonitor = menuHost ? menuHost->monitorDeviceName() : std::wstring{};
    const auto buildItems = [this, hostMonitor, embedded](std::optional<bool> verticalSystemTaskbar) {
        const TaskbarHost* host = hostMonitor.empty() ? nullptr : findHostForMonitor(hostMonitor);
        return buildMenuItems(false, host, embedded, verticalSystemTaskbar);
    };
    playbackSourceMenuIds_.clear();
    mainMenuRebuild_ = [buildItems] { return buildItems(std::nullopt); };
    mainMenuSerial_ = fluent::FluentMenu::show(
        trayHwnd, request.screenPoint, buildItems(request.verticalSystemTaskbar),
        [this](int cmd) { onMenuCommand(cmd, L"taskbar-menu"); });
}

void App::refreshMainMenu() {
    if (mainMenuRebuild_ && fluent::FluentMenu::isOpen(mainMenuSerial_))
        fluent::FluentMenu::refresh(mainMenuSerial_, mainMenuRebuild_());
}

std::vector<fluent::FluentMenuItem> App::buildDockQuickAppItems() {
    dockQuickAppActions_.clear();

    std::vector<fluent::FluentMenuItem> items;
    fluent::FluentMenuItem header;
    header.text = L"快捷应用";
    header.icon = settings_icon::Kind::QuickLaunch;
    header.enabled = false;
    items.push_back(std::move(header));

    fluent::FluentMenuItem separator;
    separator.separator = true;
    items.push_back(std::move(separator));

    for (const auto& app : settings_.idleApps_) {
        fluent::FluentMenuItem item;
        item.id = kDockQuickAppCommandBase + static_cast<int>(dockQuickAppActions_.size());
        item.text = app.name.empty() ? fallbackExeName(app.path) : app.name;
        item.icon = settings_icon::Kind::QuickLaunch;
        item.nativeIcon = shellIconForPath(app.path);
        item.enabled = app.pathValid;
        items.push_back(std::move(item));
        dockQuickAppActions_.push_back(app.path);
    }

    if (dockQuickAppActions_.empty()) {
        fluent::FluentMenuItem empty;
        empty.text = L"请在设置的“快捷启动”中添加应用";
        empty.enabled = false;
        items.push_back(std::move(empty));
    }
    return items;
}

void App::showDockQuickApps(POINT screenPt) {
    if (!settings_.quickStartEnabled_)
        return;
    fluent::FluentMenu::show(trayHwnd, screenPt, buildDockQuickAppItems(),
                             [this](int command) { onDockQuickAppCommand(command); });
}

void App::onDockQuickAppCommand(int command) {
    if (!settings_.quickStartEnabled_)
        return;
    const int index = command - kDockQuickAppCommandBase;
    if (index < 0 || static_cast<size_t>(index) >= dockQuickAppActions_.size())
        return;
    launchIdleApp(dockQuickAppActions_[static_cast<size_t>(index)]);
}

void App::launchIdleApp(const std::wstring& path) {
    const auto result = platform_icon::launchConfiguredExe(path);
    runtime_log::writef(L"[action][idle-entry] app-open path=%s result=%s", path.c_str(),
                        platform_icon::appLaunchResultName(result));
    if (result == platform_icon::AppLaunchResult::Failed) {
        for (auto& app : settings_.idleApps_) {
            if (_wcsicmp(app.path.c_str(), path.c_str()) == 0) {
                app.pathValid = validExePath(app.path);
                break;
            }
        }
        refreshSettingsDialog();
        publishPresentationFrame(monitor.snapshot(), {.lyricsChanged = true});
    }
}

void App::onMenuCommand(int cmd, const wchar_t* source) {
    if (cmd == kCmdManagePlaybackPriority) {
        showSettings();
        if (settingsDialog && settingsDialog->isOpen())
            settingsDialog->revealSetting(settings_ui::kIdPlaybackPriority);
        return;
    }
    if (cmd == kCmdPlaybackSourceLatest || cmd == kCmdPlaybackSourceCustom) {
        const bool latestFirst = cmd == kCmdPlaybackSourceLatest;
        runtime_log::writef(L"[action][%s] playback-source=%s", source, latestFirst ? L"latest" : L"custom");
        selectAutomaticPlaybackSource(latestFirst);
        return;
    }
    if (cmd >= kCmdPlaybackSourceBase && cmd < kCmdAiTranslationStyleBase &&
        cmd < kCmdPlaybackSourceBase + static_cast<int>(playbackSourceMenuIds_.size())) {
        const auto& id = playbackSourceMenuIds_[cmd - kCmdPlaybackSourceBase];
        runtime_log::writef(L"[action][%s] playback-source=%s", source, id.c_str());
        monitor.selectSource(id);
        return;
    }
    runtime_log::writef(L"[action][%s] command=%s id=%d", source, trayCommandName(cmd), cmd);
    const std::wstring menuMonitorId =
        !activeMenuMonitorId_.empty()
            ? activeMenuMonitorId_
            : (taskbarHost ? taskbarHost->monitorDeviceName() : std::wstring{});
    if (cmd >= kCmdTaskbarAnchorBase &&
        cmd < kCmdTaskbarAnchorBase + static_cast<int>(activeTaskbarAnchorMenuSpecs_.size())) {
        if (monitorSettingsForDevice(menuMonitorId).viewMode == TaskbarViewMode::Embedded) {
            const size_t index = static_cast<size_t>(cmd - kCmdTaskbarAnchorBase);
            applyTaskbarAnchor(activeTaskbarAnchorMenuSpecs_[index], L"taskbar-position", nullptr,
                               menuMonitorId);
        }
        return;
    }
    if (cmd >= kCmdAiTranslationStyleBase &&
        cmd < kCmdAiTranslationStyleBase + kAiTranslationStyleCount) {
        chooseSecondaryVersion(
            AiSecondaryKind::Translation,
            aiSecondaryVersion(AiSecondaryKind::Translation,
                               static_cast<AiTranslationStyle>(cmd - kCmdAiTranslationStyleBase)));
        return;
    }
    switch (cmd) {
    case kCmdToggleTaskbar:
        toggleTaskbar();
        saveSettings();
        break;
    case kCmdRenderModeNormal:
        applyRenderMode(static_cast<int>(RenderMode::Normal));
        break;
    case kCmdRenderModeLow:
        applyRenderMode(static_cast<int>(RenderMode::Low));
        break;
    case kCmdRenderModeStopped:
        applyRenderMode(static_cast<int>(RenderMode::Stopped));
        break;
    case kCmdRenderModeMinimal:
        applyRenderMode(static_cast<int>(RenderMode::Minimal));
        break;
    case kCmdTaskbarModeEmbedded:
        applyTaskbarViewModeForMonitor(menuMonitorId, 0);
        break;
    case kCmdTaskbarModeImmersive: {
        const TaskbarHost* host = findHostForMonitor(menuMonitorId);
        const bool vertical = host ? host->isVerticalSystemTaskbar() : taskbarVertical_;
        if (!vertical)
            applyTaskbarViewModeForMonitor(menuMonitorId, 1);
        break;
    }
    case kCmdTaskbarModeAppBar:
        applyTaskbarViewModeForMonitor(menuMonitorId, 2);
        break;
    case kCmdAppBarTop:
        applyAppBarEdgeForMonitor(menuMonitorId, 0);
        break;
    case kCmdAppBarBottom:
        applyAppBarEdgeForMonitor(menuMonitorId, 1);
        break;
    case kCmdTaskbarModeFloating:
        applyTaskbarViewModeForMonitor(menuMonitorId, 3);
        break;
    case kCmdFloatingStyleBar:
        applyFloatingStyle(menuMonitorId, 0);
        break;
    case kCmdFloatingStyleCapsule:
        applyFloatingStyle(menuMonitorId, 1);
        break;
    case kCmdFloatingStylePanel:
        applyFloatingStyle(menuMonitorId, 2);
        break;
    case kCmdFloatingCapsuleAutoHide:
        applyFloatingCapsuleAutoHide(
            menuMonitorId, !monitorSettingsForDevice(menuMonitorId).floating.capsuleAutoHide);
        break;
    case kCmdFloatingCapsuleHorizontal:
        applyFloatingCapsuleVertical(menuMonitorId, false);
        break;
    case kCmdFloatingCapsuleVertical:
        applyFloatingCapsuleVertical(menuMonitorId, true);
        break;
    case kCmdFloatingTopmost:
        applyFloatingTopmost(menuMonitorId, !monitorSettingsForDevice(menuMonitorId).floating.topmost);
        break;
    case kCmdFloatingLocked:
        applyFloatingLocked(menuMonitorId, !monitorSettingsForDevice(menuMonitorId).floating.locked);
        break;
    case kCmdSpectrum:
        applySpectrumOn(!settings_.spectrumOn_);
        break;
    case kCmdHoverPlaybackControls:
        applyHoverControls(!settings_.hoverPlaybackControls_);
        break;
    case kCmdPickFont:
        pickFont();
        break;
    case kCmdFontColorEffect:
        showFontColorDialog();
        break;
    case kCmdFollowAlbum:
        applyFollowAlbum(!settings_.lyricFollowAlbum_);
        break;
    case kCmdManualSearch:
        showManualSearch(GetModuleHandleW(nullptr));
        break;
    case kCmdSwitchLyricSource:
        if (playback_.state().currentLyricsFromLocal_)
            playback_.reloadCurrentLyrics(true, false, settings_.qqLocalLyricsPersistOrder_);
        else if (!playback_.state().currentLyricsFromManual_)
            playback_.reloadCurrentLyrics(false, true, settings_.qqLocalLyricsPersistOrder_);
        break;
    case kCmdRuntimeLog:
        showRuntimeLog();
        break;
    case kCmdSecondaryTranslation:
        chooseSecondaryVersion(AiSecondaryKind::Translation, {});
        break;
    case kCmdSecondaryOff:
        applySecondaryEnabled(false);
        break;
    case kCmdDoubleLineLyrics:
        applyDoubleLineLyrics(!settings_.doubleLineLyricsEnabled_);
        break;
    case kCmdLyricAlignLeft:
    case kCmdLyricAlignCenter:
    case kCmdLyricAlignRight:
        applyLyricAlignment(cmd == kCmdLyricAlignCenter ? 1 : cmd == kCmdLyricAlignRight ? 2 : 0);
        break;
    case kCmdSongInfo:
        applySongInfoVisible(!settings_.songInfoVisible_);
        break;
    case kCmdAlbumCover:
        applyAlbumCoverVisible(!settings_.albumCoverVisible_);
        break;
    case kCmdPlatformIcon:
        applyPlatformIconVisible(!settings_.platformIconVisible_);
        break;
    case kCmdAlbumCoverEffectDefault:
    case kCmdAlbumCoverEffectVinyl:
        applyCoverEffect(cmd == kCmdAlbumCoverEffectVinyl ? AlbumCoverEffect::Vinyl
                                                          : AlbumCoverEffect::Default);
        break;
    case kCmdSecondaryRomanization:
        chooseSecondaryVersion(AiSecondaryKind::Romanization, {});
        break;
    case kCmdAiSecondaryRomanization:
        chooseSecondaryVersion(AiSecondaryKind::Romanization,
                               aiSecondaryVersion(AiSecondaryKind::Romanization));
        break;
    case kCmdSettings:
        showSettings();
        break;
    case kCmdGenericSmtc:
        applyGenericSmtcEnabled(!settings_.genericSmtcEnabled_);
        break;
    case kCmdAutoStart:
        applyAutoStartModeSetting(autoStartMode() == AutoStartMode::Standard
                                      ? AutoStartMode::Off
                                      : AutoStartMode::Standard);
        break;
    case kCmdAutoStartElevated:
        applyAutoStartModeSetting(autoStartMode() == AutoStartMode::Elevated
                                      ? AutoStartMode::Off
                                      : AutoStartMode::Elevated);
        break;
    case kCmdAbout:
        showAbout();
        break;
    case kCmdOnboarding:
        showOnboarding();
        break;
    case kCmdExit:
        requestQuit();
        break;
    case kCmdRestart:
        restartApplication();
        break;
    }
}

LRESULT CALLBACK App::trayWndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_CREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return 0;
    }
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (!app)
        return DefWindowProcW(h, msg, wp, lp);
    if (msg == WM_SETTINGCHANGE || msg == WM_THEMECHANGED) {
        app->refreshTheme();
        if (msg == WM_SETTINGCHANGE)
            app->syncTaskbarView(app->monitor.snapshot());
        return 0;
    }
    if (msg == WM_QUERYENDSESSION)
        return TRUE;
    if (msg == WM_ENDSESSION) {
        if (wp)
            app->requestQuit();
        return 0;
    }
    if (msg == WM_CLOSE) {
        app->requestQuit();
        return 0;
    }
    if (msg == kMsgTaskbarNoSpace) {
        app->handleTaskbarNoSpace();
        return 0;
    }
    if (msg == WM_TIMER && wp == kTimerLyricDebounce) {
        KillTimer(h, kTimerLyricDebounce);
        app->playback_.onLyricDebounce();
        return 0;
    }
    if (msg == WM_TIMER && wp == kTimerBackgroundSettingsSave) {
        KillTimer(h, kTimerBackgroundSettingsSave);
        app->flushBackgroundBlurSettingsSave();
        return 0;
    }
    if (msg == WM_TIMER && wp == kTimerSongToastCover) {
        if (!app->songToastCoverWaitArmed_)
            return 0;
        app->cancelSongToastCoverWait();
        // 等待封面超时：按当前媒体信息弹出（可能无封面）
        app->notifySongToast();
        return 0;
    }
    if (msg == WM_TIMER && wp == kTimerIdleQuote) {
        app->idle_.refreshHolidayCalendar(false);
        app->syncLyricEggFestival();
        app->idle_.refreshIdleQuote(false);
        app->refreshIdleWelcome();
        return 0;
    }
    if (msg == WM_TIMER && wp == kTimerFullscreenCheck) {
        app->syncFullscreenRenderMode();
        return 0;
    }
    if (msg == WM_TIMER && wp == kTimerTickTickStartupRetry) {
        KillTimer(h, kTimerTickTickStartupRetry);
        if (app->idle_.state().startupTaskSummaryPending_)
            app->idle_.refreshTickTickTasks();
        return 0;
    }
    if (msg == WM_TIMER && wp == kTimerTaskbarAutoRestore) {
        app->tryRestoreTaskbarAfterNoSpace();
        return 0;
    }
    if (msg == WM_TIMER && wp == kTimerTaskbarDisplayRebuildRetry) {
        KillTimer(h, kTimerTaskbarDisplayRebuildRetry);
        app->requestTaskbarRebuild();
        return 0;
    }
    if (msg == WM_TIMER && wp == kTimerTaskbarMissingMonitorCheck) {
        app->onMissingMonitorCheckTimer();
        return 0;
    }
    if (msg == WM_TIMER && wp == kTimerAutoUpdateCheck) {
        if (app->startupUpdateCheck_)
            app->startupUpdateCheck_->onTimer();
        return 0;
    }
    if (msg == WM_TIMER && wp == kTimerKugouPluginRemove) {
        app->onKugouTimelinePluginRemoveTimer();
        return 0;
    }
    if (msg == WM_TIMER && wp == kTimerCacheStartupEvict) {
        app->onCacheStartupEvictTimer();
        return 0;
    }
    if (msg == WM_POWERBROADCAST) {
        app->handlePowerBroadcast(wp, lp);
        return TRUE;
    }
    if (msg == WM_WTSSESSION_CHANGE) {
        app->handleSessionChange(wp);
        return 0;
    }
    if (msg == kMsgDialogClosed) {
        app->onDialogClosed(static_cast<DialogKind>(wp));
        return 0;
    }
    if (msg == kTrayMsg && LOWORD(lp) == WM_RBUTTONUP) {
        app->showTrayMenu();
        return 0;
    }
    if (msg == kTrayMsg && LOWORD(lp) == NIN_BALLOONUSERCLICK) {
        if (app->trayNotificationKind_ == TrayNotificationKind::KugouPlugin) {
            runtime_log::writef(L"[action][kugou-timeline] system-notification-click");
            app->revealKugouTimelinePluginSetting();
        } else {
            runtime_log::writef(L"[action][update] system-notification-click");
            app->openOrFocusAbout();
        }
        return 0;
    }
    if (msg == WM_DISPLAYCHANGE) {
        app->taskbarDisplayRebuildRetries_ = 0;
        app->taskbarMissingMonitorChecks_ = 0;
        app->requestTaskbarRebuild();
        app->refreshSettingsDialog(true);
        return 0;
    }
    if (msg == kMsgTaskbarRebuild) {
        // 只负责唤醒；即使被菜单等嵌套消息循环取出，也保留重建请求。
        return 0;
    }
    if (msg == WM_DESTROY) {
        app->destroyTray();
        return 0;
    }
    if (app->taskbarCreatedMsg_ && msg == app->taskbarCreatedMsg_) {
        // Explorer 重启：通知区域被清空，托盘图标必须重新添加；
        // 任务栏歌词窗口可能已随 Shell_TrayWnd 一起被销毁，交给宿主重建/重附着
        app->updateTrayIcon();
        if (app->taskbarHost) {
            app->forEachHost([](TaskbarHost* host) { host->onTaskbarCreated(); });
            if (!app->isRenderMode(RenderMode::Stopped)) {
                const auto allDisplays = enumerateTaskbarDisplays();
                const auto desired = app->desiredTaskbarDisplaysFrom(allDisplays);
                const bool missingReady = std::any_of(
                    desired.begin(), desired.end(), [app](const TaskbarDisplayInfo& display) {
                        return std::find(app->activeTaskbarDisplayIds_.begin(),
                                         app->activeTaskbarDisplayIds_.end(),
                                         display.deviceName) == app->activeTaskbarDisplayIds_.end();
                    });
                if (missingReady) {
                    app->taskbarMissingMonitorChecks_ = 0;
                    app->requestTaskbarRebuild();
                } else if (app->hasMissingEnabledTaskbarDisplay(allDisplays)) {
                    app->taskbarMissingMonitorChecks_ = 0;
                    app->scheduleMissingMonitorCheck();
                }
            }
        } else if (app->taskbarPendingDisplayRebuild_ && !app->isRenderMode(RenderMode::Stopped)) {
            app->taskbarDisplayRebuildRetries_ = 0;
            app->requestTaskbarRebuild();
        } else if (app->taskbarAutoClosedForNoSpace_ && !app->isRenderMode(RenderMode::Stopped)) {
            app->armTaskbarAutoRestore();
            app->tryRestoreTaskbarAfterNoSpace();
        }
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}
} // namespace lyrics_app
