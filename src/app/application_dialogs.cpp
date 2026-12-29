#include "app/application_internal.h"
#include "diagnostics/crash_dump.h"
#include "lyric/custom_local_lyric_index.h"
#include "media/player_source.h"
#include "ui/fluent_chrome.h"
#include "ui/font_sizes.h"
namespace lyrics_app {
void App::refreshSettingsDialog(bool onlyWhenOpen) {
    auto* dialog = settingsDialog.get();
    if (dialog && (!onlyWhenOpen || dialog->isOpen()))
        dialog->updateState(currentSettingsState());
    refreshOnboarding();
}

std::wstring App::playbackSourceDisplayName(const std::wstring& sourceId) {
    if (const auto* known = player_source::find(sourceId))
        return known->displayName;
    auto name = platform_icon::resolveSourceDisplayName(sourceId);
    return name.empty() || name == L"未知应用" ? sourceId : name;
}

void App::showAddPlaybackPriorityMenu() {
    const auto sourceSelection = monitor.sourceSelection();
    std::vector<std::wstring> sourceIds;
    std::vector<fluent::FluentMenuItem> items;
    for (const auto& source : sourceSelection.available) {
        auto key = player_source::playbackPriorityKey(source.appUserModelId);
        if (player_source::playbackPriorityIndex(settings_.highPriorityPlaybackSources_, key) ||
            player_source::playbackPriorityIndex(sourceIds, key))
            continue;

        fluent::FluentMenuItem item;
        item.id = static_cast<int>(sourceIds.size()) + 1;
        item.text = playbackSourceDisplayName(key);
        if (!player_source::find(key) && item.text != key)
            item.rightText = key;
        items.push_back(std::move(item));
        sourceIds.push_back(std::move(key));
    }
    if (items.empty()) {
        fluent::FluentMenuItem empty;
        empty.text = sourceSelection.available.empty() ? L"暂无已识别的播放来源"
                                                       : L"已识别的播放器均已加入名单";
        empty.enabled = false;
        items.push_back(std::move(empty));
    }
    POINT pt{};
    GetCursorPos(&pt);
    const HWND owner = (settingsDialog && settingsDialog->isOpen()) ? settingsDialog->hwnd() : trayHwnd;
    fluent::FluentMenu::show(owner, pt, std::move(items), [this, sourceIds = std::move(sourceIds)](int cmd) {
        if (cmd > 0 && static_cast<size_t>(cmd) <= sourceIds.size())
            setHighPriorityPlaybackSource(sourceIds[cmd - 1], true);
    });
}

void App::addIdleApp(const std::wstring& path) {
    if (settings_.idleApps_.size() >= kMaxIdleApps)
        return;
    if (!validExePath(path))
        return;
    for (const auto& app : settings_.idleApps_) {
        if (_wcsicmp(app.path.c_str(), path.c_str()) == 0)
            return;
    }
    IdleAppInfo app;
    app.path = path;
    settings_.idleApps_.push_back(std::move(app));
    idle_.prepareIdleApps();
    runtime_log::writef(L"[action][idle-entry] app-added path=%s", path.c_str());
    saveSettings();
    refreshSettingsDialog();
    publishPresentationFrame(monitor.snapshot(), {.lyricsChanged = true});
}

void App::editIdleApp(int index) {
    if (index < 0 || static_cast<size_t>(index) >= settings_.idleApps_.size())
        return;
    if (idleAppNameDialog && idleAppNameDialog->isOpen()) {
        SetForegroundWindow(idleAppNameDialog->hwnd());
        return;
    }
    idleAppNameDialog.reset();

    auto dialog = std::make_unique<IdleAppNameDialog>();
    const auto& app = settings_.idleApps_[static_cast<size_t>(index)];
    const std::wstring initial = app.customName.empty() ? app.name : app.customName;
    HWND parent = settingsDialog ? settingsDialog->hwnd() : trayHwnd;
    if (!dialog->create(GetModuleHandleW(nullptr), parent, initial))
        return;
    dialog->setApplyCallback([this, index](const std::wstring& name) {
        if (index < 0 || static_cast<size_t>(index) >= settings_.idleApps_.size())
            return;
        auto& app = settings_.idleApps_[static_cast<size_t>(index)];
        if (app.customName == name || (app.customName.empty() && app.name == name))
            return;
        app.customName = name;
        idle_.prepareIdleApps();
        runtime_log::writef(L"[action][idle-entry] app-name-changed index=%d name=%s", index,
                            app.name.c_str());
        saveSettings();
        refreshSettingsDialog();
        publishPresentationFrame(monitor.snapshot(), {.lyricsChanged = true});
    });
    idleAppNameDialog = std::move(dialog);
    idleAppNameDialog->show();
}

void App::editIdleWelcome() {
    if (idleWelcomeDialog && idleWelcomeDialog->isOpen()) {
        SetForegroundWindow(idleWelcomeDialog->hwnd());
        return;
    }
    idleWelcomeDialog.reset();

    auto dialog = std::make_unique<IdleAppNameDialog>();
    HWND parent = settingsDialog ? settingsDialog->hwnd() : trayHwnd;
    if (!dialog->create(GetModuleHandleW(nullptr), parent, settings_.idleCustomWelcome_,
                        L"自定义欢迎语", L"最多 20 个字符，留空后恢复默认欢迎语", L"输入欢迎语",
                        static_cast<int>(kIdleCustomWelcomeMaxLen)))
        return;
    dialog->setApplyCallback([this](const std::wstring& text) {
        const std::wstring normalized = normalizeIdleCustomWelcome(text);
        if (settings_.idleCustomWelcome_ == normalized)
            return;
        settings_.idleCustomWelcome_ = normalized;
        runtime_log::writef(L"[action][idle-quote] custom-welcome len=%llu",
                            static_cast<unsigned long long>(normalized.size()));
        saveSettings();
        publishPresentationFrame(monitor.snapshot(), {.lyricsChanged = true});
    });
    idleWelcomeDialog = std::move(dialog);
    idleWelcomeDialog->show();
}

void App::removeIdleApp(int index) {
    if (index < 0 || static_cast<size_t>(index) >= settings_.idleApps_.size())
        return;
    runtime_log::writef(L"[action][idle-entry] app-removed path=%s",
                        settings_.idleApps_[static_cast<size_t>(index)].path.c_str());
    settings_.idleApps_.erase(settings_.idleApps_.begin() + index);
    saveSettings();
    refreshSettingsDialog();
    publishPresentationFrame(monitor.snapshot(), {.lyricsChanged = true});
}

void App::reorderIdleApps(int fromIndex, int toIndex) {
    if (fromIndex < 0 || static_cast<size_t>(fromIndex) >= settings_.idleApps_.size() ||
        toIndex < 0 || toIndex > static_cast<int>(settings_.idleApps_.size()))
        return;
    if (toIndex == fromIndex || toIndex == fromIndex + 1)
        return;

    const std::wstring path = settings_.idleApps_[static_cast<size_t>(fromIndex)].path;
    auto begin = settings_.idleApps_.begin();
    if (toIndex > fromIndex) {
        std::rotate(begin + fromIndex, begin + fromIndex + 1, begin + toIndex);
    } else {
        std::rotate(begin + toIndex, begin + fromIndex, begin + fromIndex + 1);
    }
    runtime_log::writef(L"[action][idle-entry] app-reordered from=%d to=%d path=%s", fromIndex,
                        toIndex, path.c_str());
    saveSettings();
    refreshSettingsDialog();
    publishPresentationFrame(monitor.snapshot(), {.lyricsChanged = true});
}

void App::pickIdleApp() {
    if (idleAppPickerOpen_)
        return;

    idleAppPickerOpen_ = true;
    runtime_log::writef(L"[action][idle-entry] choose-app start");
    const HWND messageWindow = appMessageHwnd_;

    // 主线程由 C++/WinRT 初始化为 MTA；IFileDialog 的模态界面放到独立 STA，
    // 避免在设置窗口的消息处理过程中同步 Show 导致整个 UI 无响应。
    std::thread([messageWindow] {
        std::wstring selectedPath;
        const HRESULT init =
            CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (SUCCEEDED(init)) {
            IFileOpenDialog* dialog = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                           IID_PPV_ARGS(&dialog)))) {
                const COMDLG_FILTERSPEC filters[] = {{L"应用程序 (*.exe)", L"*.exe"}};
                DWORD options = 0;
                if (SUCCEEDED(dialog->GetOptions(&options)))
                    dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST |
                                       FOS_PATHMUSTEXIST);
                dialog->SetFileTypes(_countof(filters), filters);
                dialog->SetTitle(L"添加可打开的应用");
                if (SUCCEEDED(dialog->Show(nullptr))) {
                    IShellItem* item = nullptr;
                    if (SUCCEEDED(dialog->GetResult(&item)) && item) {
                        PWSTR path = nullptr;
                        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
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

        runtime_log::writef(L"[action][idle-entry] choose-app result=%s path=%s",
                            selectedPath.empty() ? L"cancelled" : L"selected",
                            selectedPath.c_str());
        auto* payload = new IdleAppPayload{std::move(selectedPath)};
        if (!PostMessageW(messageWindow, kMsgIdleAppReady, 0, reinterpret_cast<LPARAM>(payload)))
            delete payload;
    }).detach();
}

void App::pickResourceLaunchApp() {
    const DWORD mainThreadId = mainThread;
    runtime_log::writef(L"[action][resource-launch] choose-app start");
    // 与添加快捷启动应用一致：文件对话框放到独立 STA，避免阻塞主线程消息处理。
    std::thread([mainThreadId] {
        std::wstring selectedPath;
        const HRESULT init =
            CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (SUCCEEDED(init)) {
            IFileOpenDialog* dialog = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                           IID_PPV_ARGS(&dialog)))) {
                const COMDLG_FILTERSPEC filters[] = {{L"应用程序 (*.exe)", L"*.exe"}};
                DWORD options = 0;
                if (SUCCEEDED(dialog->GetOptions(&options)))
                    dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST |
                                       FOS_PATHMUSTEXIST);
                dialog->SetFileTypes(_countof(filters), filters);
                dialog->SetTitle(L"选择双击资源监视区域时启动的应用");
                if (SUCCEEDED(dialog->Show(nullptr))) {
                    IShellItem* item = nullptr;
                    if (SUCCEEDED(dialog->GetResult(&item)) && item) {
                        PWSTR path = nullptr;
                        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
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

        runtime_log::writef(L"[action][resource-launch] choose-app result=%s path=%s",
                            selectedPath.empty() ? L"cancelled" : L"selected",
                            selectedPath.c_str());
        auto* payload = new IdleAppPayload{std::move(selectedPath)};
        if (!PostThreadMessageW(mainThreadId, kMsgResourceLaunchAppReady, 0,
                                reinterpret_cast<LPARAM>(payload)))
            delete payload;
    }).detach();
}

namespace {

bool ruleAlreadyExists(const std::vector<GenericSmtcAppRule>& rules,
                       const GenericSmtcAppRule& candidate) {
    for (const auto& existing : rules) {
        if (!candidate.sourceId.empty() && !existing.sourceId.empty() &&
            _wcsicmp(existing.sourceId.c_str(), candidate.sourceId.c_str()) == 0)
            return true;
        if (!candidate.packageFamilyName.empty() && !existing.packageFamilyName.empty() &&
            _wcsicmp(existing.packageFamilyName.c_str(), candidate.packageFamilyName.c_str()) == 0)
            return true;
        if (!candidate.processName.empty() && !existing.processName.empty() &&
            candidate.sourceId.empty() && existing.sourceId.empty() &&
            _wcsicmp(existing.processName.c_str(), candidate.processName.c_str()) == 0)
            return true;
    }
    return false;
}

bool sourceMatchesRuleList(const std::vector<GenericSmtcAppRule>& rules,
                           const std::wstring& sourceId) {
    const AudioSessionTarget target =
        platform_icon::resolveSourceAudioTarget(SmtcPlayerType::Generic, sourceId);
    for (const auto& rule : rules) {
        if (!rule.sourceId.empty() && _wcsicmp(sourceId.c_str(), rule.sourceId.c_str()) == 0)
            return true;
        if (!rule.packageFamilyName.empty() && !target.packageFamilyName.empty() &&
            _wcsicmp(target.packageFamilyName.c_str(), rule.packageFamilyName.c_str()) == 0)
            return true;
        if (!rule.processName.empty()) {
            for (const auto& proc : target.processNames) {
                if (_wcsicmp(proc.c_str(), rule.processName.c_str()) == 0)
                    return true;
            }
        }
    }
    return false;
}

} // namespace

void App::prepareGenericSmtcRuleIcons(std::vector<GenericSmtcAppRule>& rules) const {
    for (auto& rule : rules)
        prepareGenericSmtcRuleIcon(rule);
}

void App::prepareGenericSmtcRuleIcon(GenericSmtcAppRule& rule) const {
    if (rule.iconPixels && !rule.iconPixels->empty())
        return;
    std::vector<BYTE> pixels;
    UINT width = 0;
    UINT height = 0;
    bool loaded = false;
    if (!rule.sourceId.empty())
        loaded = platform_icon::readSourceIconPixels(rule.sourceId, pixels, width, height);
    if (!loaded && !rule.processName.empty())
        loaded = platform_icon::readSourceIconPixels(rule.processName, pixels, width, height);
    if (loaded && !pixels.empty() && width > 0 && height > 0) {
        rule.iconPixels = std::make_shared<std::vector<uint8_t>>(pixels.begin(), pixels.end());
        rule.iconWidth = width;
        rule.iconHeight = height;
    }
}

void App::showAddGenericSmtcAppMenu() {
    if (settings_.genericSmtcFilterMode_ == GenericSmtcFilterMode::All)
        return;
    const auto& currentList =
        settings_.genericSmtcFilterMode_ == GenericSmtcFilterMode::AllowList
            ? settings_.genericSmtcAllowList_
            : settings_.genericSmtcBlockList_;
    if (currentList.size() >= kMaxGenericSmtcRules)
        return;

    std::vector<std::wstring> detected = monitor.observedGenericSources();
    const SmtcSnapshot snap = monitor.snapshot();
    if (snap.sessionAlive && snap.player == SmtcPlayerType::Generic &&
        !snap.sourceAppUserModelId.empty()) {
        const bool exists = std::any_of(detected.begin(), detected.end(), [&](const auto& id) {
            return _wcsicmp(id.c_str(), snap.sourceAppUserModelId.c_str()) == 0;
        });
        if (!exists)
            detected.insert(detected.begin(), snap.sourceAppUserModelId);
    }

    constexpr int kCmdPickExe = 1;
    constexpr int kCmdDetectedBase = 100;
    std::vector<fluent::FluentMenuItem> items;
    if (!detected.empty()) {
        fluent::FluentMenuItem header;
        header.text = L"已检测到的 SMTC 应用";
        header.enabled = false;
        items.push_back(std::move(header));

        for (size_t i = 0; i < detected.size(); ++i) {
            const std::wstring& sourceId = detected[i];
            const bool alreadyAdded = sourceMatchesRuleList(currentList, sourceId);
            std::wstring label = platform_icon::resolveSourceDisplayName(sourceId);
            if (label == L"未知应用")
                label += L" (" + sourceId + L")";
            fluent::FluentMenuItem item;
            item.id = kCmdDetectedBase + static_cast<int>(i);
            item.text = std::move(label);
            item.icon = settings_icon::Kind::MusicNote;
            const std::wstring exePath = platform_icon::resolveSourceExePath(sourceId);
            if (!exePath.empty())
                item.nativeIcon = shellIconForPath(exePath);
            item.checked = alreadyAdded;
            item.enabled = !alreadyAdded;
            items.push_back(std::move(item));
        }
    } else {
        fluent::FluentMenuItem empty;
        empty.text = L"暂未检测到其他应用（播放一下即可识别）";
        empty.enabled = false;
        items.push_back(std::move(empty));
    }

    fluent::FluentMenuItem sep;
    sep.separator = true;
    items.push_back(std::move(sep));

    fluent::FluentMenuItem pickExe;
    pickExe.id = kCmdPickExe;
    pickExe.text = L"选择本地 EXE 文件…";
    pickExe.icon = settings_icon::Kind::Folder;
    items.push_back(std::move(pickExe));

    POINT pt{};
    GetCursorPos(&pt);
    HWND owner = (settingsDialog && settingsDialog->isOpen()) ? settingsDialog->hwnd() : trayHwnd;
    fluent::FluentMenu::show(owner, pt, std::move(items), [this, detected](int cmd) {
        if (cmd == kCmdPickExe) {
            pickGenericSmtcAppExe();
            return;
        }
        if (cmd >= kCmdDetectedBase) {
            const size_t idx = static_cast<size_t>(cmd - kCmdDetectedBase);
            if (idx < detected.size())
                addGenericSmtcRuleFromSource(detected[idx]);
        }
    });
}

void App::pickGenericSmtcAppExe() {
    if (genericSmtcAppPickerOpen_)
        return;

    genericSmtcAppPickerOpen_ = true;
    runtime_log::writef(L"[action][generic-smtc] choose-exe start");
    const HWND messageWindow = appMessageHwnd_;

    std::thread([messageWindow] {
        std::wstring selectedPath;
        const HRESULT init =
            CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (SUCCEEDED(init)) {
            IFileOpenDialog* dialog = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                           IID_PPV_ARGS(&dialog)))) {
                const COMDLG_FILTERSPEC filters[] = {{L"应用程序 (*.exe)", L"*.exe"}};
                DWORD options = 0;
                if (SUCCEEDED(dialog->GetOptions(&options)))
                    dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST |
                                       FOS_PATHMUSTEXIST);
                dialog->SetFileTypes(_countof(filters), filters);
                dialog->SetTitle(L"选择要添加的应用程序");
                if (SUCCEEDED(dialog->Show(nullptr))) {
                    IShellItem* item = nullptr;
                    if (SUCCEEDED(dialog->GetResult(&item)) && item) {
                        PWSTR path = nullptr;
                        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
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

        runtime_log::writef(L"[action][generic-smtc] choose-exe result=%s path=%s",
                            selectedPath.empty() ? L"cancelled" : L"selected",
                            selectedPath.c_str());
        auto* payload = new IdleAppPayload{std::move(selectedPath)};
        if (!PostMessageW(messageWindow, kMsgGenericSmtcAppReady, 0,
                          reinterpret_cast<LPARAM>(payload)))
            delete payload;
    }).detach();
}

void App::addGenericSmtcRuleFromSource(const std::wstring& sourceId) {
    if (sourceId.empty() || settings_.genericSmtcFilterMode_ == GenericSmtcFilterMode::All)
        return;
    auto& targetList =
        settings_.genericSmtcFilterMode_ == GenericSmtcFilterMode::AllowList
            ? settings_.genericSmtcAllowList_
            : settings_.genericSmtcBlockList_;
    if (targetList.size() >= kMaxGenericSmtcRules)
        return;

    const AudioSessionTarget audioTarget =
        platform_icon::resolveSourceAudioTarget(SmtcPlayerType::Generic, sourceId);
    GenericSmtcAppRule rule;
    rule.sourceId = sourceId;
    if (!audioTarget.processNames.empty())
        rule.processName = audioTarget.processNames.front();
    rule.packageFamilyName = audioTarget.packageFamilyName;
    rule.displayName = platform_icon::resolveSourceDisplayName(sourceId);
    if (ruleAlreadyExists(targetList, rule))
        return;

    targetList.push_back(std::move(rule));
    runtime_log::writef(L"[action][generic-smtc] rule-added mode=%d source=%s",
                        static_cast<int>(settings_.genericSmtcFilterMode_), sourceId.c_str());
    syncSmtcSelectionConfigToMonitor();
    saveSettings();
    refreshSettingsDialog();
}

void App::addGenericSmtcRuleFromExe(const std::wstring& exePath) {
    if (exePath.empty() || !validExePath(exePath) ||
        settings_.genericSmtcFilterMode_ == GenericSmtcFilterMode::All)
        return;
    auto& targetList =
        settings_.genericSmtcFilterMode_ == GenericSmtcFilterMode::AllowList
            ? settings_.genericSmtcAllowList_
            : settings_.genericSmtcBlockList_;
    if (targetList.size() >= kMaxGenericSmtcRules)
        return;

    const size_t slash = exePath.find_last_of(L"\\/");
    const std::wstring fileName =
        slash == std::wstring::npos ? exePath : exePath.substr(slash + 1);
    if (fileName.empty())
        return;

    GenericSmtcAppRule rule;
    rule.processName = fileName;
    if (!platform_icon::readExeDisplayName(exePath, rule.displayName) || rule.displayName.empty())
        rule.displayName = fallbackExeName(exePath);
    std::vector<BYTE> pixels;
    UINT width = 0;
    UINT height = 0;
    if (platform_icon::readExeIconPixels(exePath, pixels, width, height) && !pixels.empty()) {
        rule.iconPixels = std::make_shared<std::vector<uint8_t>>(pixels.begin(), pixels.end());
        rule.iconWidth = width;
        rule.iconHeight = height;
    }
    if (ruleAlreadyExists(targetList, rule))
        return;

    targetList.push_back(std::move(rule));
    runtime_log::writef(L"[action][generic-smtc] rule-added mode=%d exe=%s",
                        static_cast<int>(settings_.genericSmtcFilterMode_), fileName.c_str());
    syncSmtcSelectionConfigToMonitor();
    saveSettings();
    refreshSettingsDialog();
}

void App::removeGenericSmtcRule(int index) {
    if (settings_.genericSmtcFilterMode_ == GenericSmtcFilterMode::All)
        return;
    auto& targetList =
        settings_.genericSmtcFilterMode_ == GenericSmtcFilterMode::AllowList
            ? settings_.genericSmtcAllowList_
            : settings_.genericSmtcBlockList_;
    if (index < 0 || static_cast<size_t>(index) >= targetList.size())
        return;

    const auto& removed = targetList[static_cast<size_t>(index)];
    runtime_log::writef(L"[action][generic-smtc] rule-removed mode=%d name=%s",
                        static_cast<int>(settings_.genericSmtcFilterMode_),
                        removed.displayName.c_str());
    targetList.erase(targetList.begin() + index);
    syncSmtcSelectionConfigToMonitor();
    saveSettings();
    refreshSettingsDialog();
}

std::vector<GenericSmtcAppRule>* App::editablePlayerRuleList(PlayerRuleList list) {
    if (list == PlayerRuleList::AiTrackMatchFirst)
        return &settings_.aiTrackMatchFirstPlayers_;
    if (list == PlayerRuleList::OpenProgram)
        return nullptr;
    if (settings_.customLocalLyricsScope_ != CustomLocalLyricsScope::SelectedPlayers)
        return nullptr;
    return &settings_.customLocalLyricsPlayers_;
}

std::optional<std::vector<GenericSmtcAppRule>>
App::playerRuleListPlayers(PlayerRuleList list) const {
    switch (list) {
    case PlayerRuleList::AiTrackMatchFirst:
        return settings_.aiTrackMatchFirstPlayers_;
    case PlayerRuleList::OpenProgram: {
        std::vector<GenericSmtcAppRule> players;
        players.reserve(settings_.playerOpenRules_.size());
        for (const auto& rule : settings_.playerOpenRules_)
            players.push_back(rule.player);
        return players;
    }
    case PlayerRuleList::CustomLocalLyrics:
        break;
    }
    if (settings_.customLocalLyricsScope_ != CustomLocalLyricsScope::SelectedPlayers)
        return std::nullopt;
    return settings_.customLocalLyricsPlayers_;
}

void App::commitPlayerRule(PlayerRuleList list, GenericSmtcAppRule rule) {
    const auto players = playerRuleListPlayers(list);
    if (!players || players->size() >= kMaxGenericSmtcRules || ruleAlreadyExists(*players, rule))
        return;
    if (list == PlayerRuleList::OpenProgram) {
        pickPlayerOpenProgram(std::move(rule));
        return;
    }
    auto* targetList = editablePlayerRuleList(list);
    if (!targetList)
        return;
    runtime_log::writef(L"[action][player-rules] player-added list=%d name=%s source=%s process=%s",
                        static_cast<int>(list), rule.displayName.c_str(), rule.sourceId.c_str(),
                        rule.processName.c_str());
    targetList->push_back(std::move(rule));
    onPlayerRuleListChanged(list);
}

void App::onPlayerRuleListChanged(PlayerRuleList list) {
    saveSettings();
    if (list == PlayerRuleList::AiTrackMatchFirst) {
        // 前置识别从下一次歌词请求起生效，不打断当前已显示的歌词。
        refreshSettingsDialog(true);
        return;
    }
    syncCustomLocalLyricsScopeToProvider();
    playback_.reloadCurrentLyrics();
}

bool App::aiTrackMatchIdentifiesFirst(const SmtcSnapshot& snap) const {
    const auto& rules = settings_.aiTrackMatchFirstPlayers_;
    if (rules.empty())
        return false;
    const AudioSessionTarget target =
        snap.sourceAppUserModelId.empty()
            ? AudioSessionTarget{}
            : platform_icon::resolveSourceAudioTarget(SmtcPlayerType::Generic,
                                                      snap.sourceAppUserModelId);
    return lyric_detail::matchesCustomLocalPlayerRules(snap.player, snap.sourceAppUserModelId,
                                                       target, rules);
}

void App::showAddPlayerRuleMenu(PlayerRuleList list) {
    const auto players = playerRuleListPlayers(list);
    if (!players)
        return;
    const auto& currentList = *players;
    if (currentList.size() >= kMaxGenericSmtcRules)
        return;

    constexpr SmtcPlayerType kBuiltinPlayers[] = {
        SmtcPlayerType::QQMusic, SmtcPlayerType::NetEase, SmtcPlayerType::Soda,
        SmtcPlayerType::Spotify, SmtcPlayerType::SaltPlayer, SmtcPlayerType::KuGou,
    };
    auto builtinAlreadyAdded = [&](SmtcPlayerType player) {
        const auto* def = player_source::find(player);
        for (const auto& rule : currentList) {
            if (lyric_detail::parseBuiltinPlayerRuleSourceId(rule.sourceId) == player)
                return true;
            if (def && !rule.processName.empty()) {
                for (const wchar_t* proc : def->processNames) {
                    if (_wcsicmp(proc, rule.processName.c_str()) == 0)
                        return true;
                }
            }
        }
        return false;
    };

    std::vector<std::wstring> detected = monitor.observedGenericSources();
    const SmtcSnapshot snap = monitor.snapshot();
    if (snap.sessionAlive && snap.player == SmtcPlayerType::Generic &&
        !snap.sourceAppUserModelId.empty()) {
        const bool exists = std::any_of(detected.begin(), detected.end(), [&](const auto& id) {
            return _wcsicmp(id.c_str(), snap.sourceAppUserModelId.c_str()) == 0;
        });
        if (!exists)
            detected.insert(detected.begin(), snap.sourceAppUserModelId);
    }

    constexpr int kCmdPickExe = 1;
    constexpr int kCmdBuiltinBase = 10;
    constexpr int kCmdDetectedBase = 100;
    std::vector<fluent::FluentMenuItem> items;

    if (list == PlayerRuleList::OpenProgram) {
        fluent::FluentMenuItem notice;
        notice.text = L"先选择播放器，再选择点击封面时运行的程序";
        notice.enabled = false;
        items.push_back(std::move(notice));
        fluent::FluentMenuItem sep;
        sep.separator = true;
        items.push_back(std::move(sep));
    }

    {
        fluent::FluentMenuItem header;
        header.text = L"已开启的内置播放器";
        header.enabled = false;
        items.push_back(std::move(header));
    }
    size_t runningBuiltinCount = 0;
    for (size_t i = 0; i < _countof(kBuiltinPlayers); ++i) {
        const SmtcPlayerType player = kBuiltinPlayers[i];
        const auto* def = player_source::find(player);
        if (!def)
            continue;
        // 只列出正在运行的内置播放器：能从运行中的进程解析到程序路径才显示。
        std::wstring exePath;
        for (const wchar_t* proc : def->processNames) {
            exePath = platform_icon::resolveSourceExePath(proc);
            if (!exePath.empty())
                break;
        }
        if (exePath.empty())
            continue;
        const bool alreadyAdded = builtinAlreadyAdded(player);
        fluent::FluentMenuItem item;
        item.id = kCmdBuiltinBase + static_cast<int>(i);
        item.text = def->displayName;
        item.icon = settings_icon::Kind::MusicNote;
        item.nativeIcon = shellIconForPath(exePath);
        item.checked = alreadyAdded;
        item.enabled = !alreadyAdded;
        items.push_back(std::move(item));
        ++runningBuiltinCount;
    }
    if (runningBuiltinCount == 0) {
        fluent::FluentMenuItem empty;
        empty.text = L"暂未检测到已开启的内置播放器";
        empty.enabled = false;
        items.push_back(std::move(empty));
    }

    {
        fluent::FluentMenuItem sep;
        sep.separator = true;
        items.push_back(std::move(sep));
    }

    if (!detected.empty()) {
        fluent::FluentMenuItem header;
        header.text = L"已检测到的其他 SMTC 应用";
        header.enabled = false;
        items.push_back(std::move(header));

        for (size_t i = 0; i < detected.size(); ++i) {
            const std::wstring& sourceId = detected[i];
            const bool alreadyAdded = sourceMatchesRuleList(currentList, sourceId);
            std::wstring label = platform_icon::resolveSourceDisplayName(sourceId);
            if (label == L"未知应用")
                label += L" (" + sourceId + L")";
            fluent::FluentMenuItem item;
            item.id = kCmdDetectedBase + static_cast<int>(i);
            item.text = std::move(label);
            item.icon = settings_icon::Kind::MusicNote;
            const std::wstring exePath = platform_icon::resolveSourceExePath(sourceId);
            if (!exePath.empty())
                item.nativeIcon = shellIconForPath(exePath);
            item.checked = alreadyAdded;
            item.enabled = !alreadyAdded;
            items.push_back(std::move(item));
        }
    } else {
        fluent::FluentMenuItem empty;
        empty.text = L"暂未检测到其他 SMTC 应用（播放一下即可识别）";
        empty.enabled = false;
        items.push_back(std::move(empty));
    }

    {
        fluent::FluentMenuItem sep;
        sep.separator = true;
        items.push_back(std::move(sep));
    }

    fluent::FluentMenuItem pickExe;
    pickExe.id = kCmdPickExe;
    pickExe.text = L"选择本地 EXE 文件…";
    pickExe.icon = settings_icon::Kind::Folder;
    items.push_back(std::move(pickExe));

    POINT pt{};
    GetCursorPos(&pt);
    HWND owner = (settingsDialog && settingsDialog->isOpen()) ? settingsDialog->hwnd() : trayHwnd;
    fluent::FluentMenu::show(owner, pt, std::move(items), [this, list, detected](int cmd) {
        if (cmd == kCmdPickExe) {
            pickPlayerRuleExe(list);
            return;
        }
        constexpr SmtcPlayerType kBuiltins[] = {
            SmtcPlayerType::QQMusic, SmtcPlayerType::NetEase, SmtcPlayerType::Soda,
            SmtcPlayerType::Spotify, SmtcPlayerType::SaltPlayer, SmtcPlayerType::KuGou,
        };
        if (cmd >= kCmdBuiltinBase &&
            cmd < kCmdBuiltinBase + static_cast<int>(std::size(kBuiltins))) {
            addPlayerRuleBuiltin(list, kBuiltins[cmd - kCmdBuiltinBase]);
            return;
        }
        if (cmd >= kCmdDetectedBase) {
            const size_t idx = static_cast<size_t>(cmd - kCmdDetectedBase);
            if (idx < detected.size())
                addPlayerRuleFromSource(list, detected[idx]);
        }
    });
}

void App::pickPlayerRuleExe(PlayerRuleList list) {
    if (playerRuleExePickerOpen_)
        return;

    playerRuleExePickerOpen_ = true;
    playerRuleExePickerList_ = list;
    runtime_log::writef(L"[action][player-rules] choose-player-exe start list=%d",
                        static_cast<int>(list));
    startExePicker(kMsgPlayerRuleExeReady, L"选择要添加的播放器程序", L"choose-player-exe");
}

void App::pickPlayerOpenProgram(GenericSmtcAppRule player) {
    if (playerOpenProgramPickerOpen_)
        return;

    playerOpenProgramPickerOpen_ = true;
    pendingPlayerOpenRule_ = std::move(player);
    runtime_log::writef(L"[action][player-rules] choose-open-program start player=%s",
                        pendingPlayerOpenRule_->displayName.c_str());
    startExePicker(kMsgPlayerOpenProgramReady, L"选择点击专辑封面时运行的程序",
                   L"choose-open-program");
}

// 主线程由 C++/WinRT 初始化为 MTA；IFileDialog 的模态界面放到独立 STA，
// 结果以 IdleAppPayload 投递回主消息窗口。
void App::startExePicker(UINT message, const wchar_t* title, const wchar_t* logName) {
    const HWND messageWindow = appMessageHwnd_;

    std::thread([messageWindow, message, title, logName] {
        std::wstring selectedPath;
        const HRESULT init =
            CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (SUCCEEDED(init)) {
            IFileOpenDialog* dialog = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                           IID_PPV_ARGS(&dialog)))) {
                const COMDLG_FILTERSPEC filters[] = {{L"应用程序 (*.exe)", L"*.exe"}};
                DWORD options = 0;
                if (SUCCEEDED(dialog->GetOptions(&options)))
                    dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST |
                                       FOS_PATHMUSTEXIST);
                dialog->SetFileTypes(_countof(filters), filters);
                dialog->SetTitle(title);
                if (SUCCEEDED(dialog->Show(nullptr))) {
                    IShellItem* item = nullptr;
                    if (SUCCEEDED(dialog->GetResult(&item)) && item) {
                        PWSTR path = nullptr;
                        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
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

        runtime_log::writef(L"[action][player-rules] %s result=%s path=%s", logName,
                            selectedPath.empty() ? L"cancelled" : L"selected",
                            selectedPath.c_str());
        auto* payload = new IdleAppPayload{std::move(selectedPath)};
        if (!PostMessageW(messageWindow, message, 0, reinterpret_cast<LPARAM>(payload)))
            delete payload;
    }).detach();
}

void App::addPlayerOpenRule(const std::wstring& programPath) {
    auto pending = std::exchange(pendingPlayerOpenRule_, std::nullopt);
    if (!pending || programPath.empty() || !validExePath(programPath) ||
        settings_.playerOpenRules_.size() >= kMaxGenericSmtcRules)
        return;
    const auto players = playerRuleListPlayers(PlayerRuleList::OpenProgram);
    if (!players || ruleAlreadyExists(*players, *pending))
        return;

    runtime_log::writef(L"[action][player-rules] open-program-added player=%s program=%s",
                        pending->displayName.c_str(), programPath.c_str());
    settings_.playerOpenRules_.push_back(PlayerOpenRule{std::move(*pending), programPath});
    saveSettings();
    refreshSettingsDialog();
}

void App::removePlayerOpenRule(int index) {
    auto& rules = settings_.playerOpenRules_;
    if (index < 0 || static_cast<size_t>(index) >= rules.size())
        return;
    runtime_log::writef(L"[action][player-rules] open-program-removed player=%s",
                        rules[static_cast<size_t>(index)].player.displayName.c_str());
    rules.erase(rules.begin() + index);
    saveSettings();
    refreshSettingsDialog();
}

void App::openSourcePlayer(const std::wstring& source) {
    const SmtcPlayerType player = player_source::resolvePlayerType(source);
    const AudioSessionTarget target =
        platform_icon::resolveSourceAudioTarget(SmtcPlayerType::Generic, source);
    for (const auto& rule : settings_.playerOpenRules_) {
        if (!lyric_detail::matchesPlayerRule(player, source, target, rule.player))
            continue;
        const auto result = platform_icon::launchConfiguredExe(rule.programPath);
        runtime_log::writef(L"[action][player] open-source source=%s program=%s result=%s",
                            source.c_str(), rule.programPath.c_str(),
                            platform_icon::appLaunchResultName(result));
        return;
    }
    const auto result = platform_icon::launchSourceApp(source);
    runtime_log::writef(L"[action][player] open-source source=%s result=%s", source.c_str(),
                        platform_icon::appLaunchResultName(result));
}

void App::addPlayerRuleBuiltin(PlayerRuleList list, SmtcPlayerType player) {
    GenericSmtcAppRule rule = lyric_detail::makeBuiltinPlayerRule(player);
    if (rule.sourceId.empty())
        return;
    commitPlayerRule(list, std::move(rule));
}

void App::addPlayerRuleFromSource(PlayerRuleList list, const std::wstring& sourceId) {
    if (sourceId.empty())
        return;

    const AudioSessionTarget audioTarget =
        platform_icon::resolveSourceAudioTarget(SmtcPlayerType::Generic, sourceId);
    GenericSmtcAppRule rule;
    rule.sourceId = sourceId;
    if (!audioTarget.processNames.empty())
        rule.processName = audioTarget.processNames.front();
    rule.packageFamilyName = audioTarget.packageFamilyName;
    rule.displayName = platform_icon::resolveSourceDisplayName(sourceId);
    commitPlayerRule(list, std::move(rule));
}

void App::addPlayerRuleFromExe(PlayerRuleList list, const std::wstring& exePath) {
    if (exePath.empty() || !validExePath(exePath))
        return;

    const size_t slash = exePath.find_last_of(L"\\/");
    const std::wstring fileName =
        slash == std::wstring::npos ? exePath : exePath.substr(slash + 1);
    if (fileName.empty())
        return;

    GenericSmtcAppRule rule;
    rule.processName = fileName;
    if (!platform_icon::readExeDisplayName(exePath, rule.displayName) || rule.displayName.empty())
        rule.displayName = fallbackExeName(exePath);
    std::vector<BYTE> pixels;
    UINT width = 0;
    UINT height = 0;
    if (platform_icon::readExeIconPixels(exePath, pixels, width, height) && !pixels.empty()) {
        rule.iconPixels = std::make_shared<std::vector<uint8_t>>(pixels.begin(), pixels.end());
        rule.iconWidth = width;
        rule.iconHeight = height;
    }
    commitPlayerRule(list, std::move(rule));
}

void App::removePlayerRule(PlayerRuleList list, int index) {
    auto* targetList = editablePlayerRuleList(list);
    if (!targetList || index < 0 || static_cast<size_t>(index) >= targetList->size())
        return;

    const auto& removed = (*targetList)[static_cast<size_t>(index)];
    runtime_log::writef(L"[action][player-rules] player-removed list=%d name=%s",
                        static_cast<int>(list), removed.displayName.c_str());
    targetList->erase(targetList->begin() + index);
    onPlayerRuleListChanged(list);
}

void App::showManualSearch(HINSTANCE inst) {
    runtime_log::writef(L"[action][dialog] open=manual-search title=%s artist=%s",
                        playback_.state().currentTitle.c_str(),
                        playback_.state().currentArtist.c_str());
    if (manualSearchDialog && !manualSearchDialog->isOpen()) {
        manualSearchDialog.reset();
    }
    if (manualSearchDialog) {
        manualSearchDialog->show();
        return;
    }
    const SmtcSnapshot manualTarget = monitor.snapshot();
    const std::wstring targetNeteaseSongId =
        manualTarget.player == SmtcPlayerType::NetEase ? manualTarget.neteaseSongId : L"";
    manualSearchTrackKey = playback_.state().currentKey;
    manualSearchDialog = std::make_unique<ManualSearchDialog>();
    manualSearchDialog->setAiServices({
        .requestSecondary =
            [this](AiSecondaryRequest req, AiSecondaryLyricProvider::ResultCallback cb) {
                return playback_.requestManualAiSecondary(std::move(req), std::move(cb));
            },
        .cancelSecondary =
            [this](uint64_t token) { playback_.cancelManualAiSecondary(token); },
        .requestTrackMatch =
            [this](AiTrackMatchRequest req, AiTrackMatchProvider::ResultCallback cb) {
                return playback_.requestManualAiTrackMatch(std::move(req), std::move(cb));
            },
        .cancelTrackMatch =
            [this](uint64_t token) { playback_.cancelManualAiTrackMatch(token); },
        .settings = [this] { return manualSearchAiSettings(); },
        .loadService = [this] { return manualSearchAiService(); },
    });
    if (!manualSearchDialog->create(
            inst, trayHwnd, &playback_.lyricProvider(), playback_.state().currentTitle,
            playback_.state().currentArtist, playback_.state().currentDurationMs,
            manualTarget.player, targetNeteaseSongId, manualTarget.album,
            manualTarget.sourceAppUserModelId)) {
        manualSearchDialog.reset();
        return;
    }
    manualSearchDialog->setApplyCallback([this](LyricResult result) {
        SmtcSnapshot snap = monitor.snapshot();
        if (manualSearchTrackKey.empty() || !snap.sessionAlive || snap.title.empty() ||
            playback_.state().currentKey != manualSearchTrackKey ||
            !playback_.matchesCurrentTrack(snap))
            return;

        playback_.lyricProvider().setManualOverride(
            snap.title, snap.artist, snap.timelineStale ? 0 : snap.durationMs,
            result.lines, result.info, snap.player, snap.album);
        // 手动搜索的歌词默认使用接口辅助歌词，不受「始终使用 AI 翻译」影响；
        // AI 版本由右键菜单「辅助歌词」选择。
        playback_.applyManualLyrics(std::move(result), snap);
        syncAiSecondary();
        syncAiSyllables();
        syncAiSongAnalysis();
    });
    manualSearchDialog->show();
}

void App::disconnectTickTick() {
    tickTickEnableAfterTokenSave_ = false;
    idle_.disconnectTickTick();
}

void App::editTickTickApiToken(bool enableAfterSave) {
    if (tickTickApiTokenDialog && tickTickApiTokenDialog->isOpen()) {
        if (enableAfterSave)
            tickTickEnableAfterTokenSave_ = true;
        SetForegroundWindow(tickTickApiTokenDialog->hwnd());
        return;
    }
    tickTickApiTokenDialog.reset();
    tickTickEnableAfterTokenSave_ = enableAfterSave;

    auto dialog = std::make_unique<IdleAppNameDialog>();
    HWND parent = settingsDialog ? settingsDialog->hwnd() : trayHwnd;
    if (!dialog->create(
            GetModuleHandleW(nullptr), parent, std::wstring(), L"设置滴答清单 API 口令",
            L"在滴答清单网页版的「设置 → 账号与安全 → API 口令」中创建并复制；留空可清除",
            L"输入 API 口令", 256)) {
        tickTickEnableAfterTokenSave_ = false;
        return;
    }
    dialog->setApplyCallback([this](const std::wstring& text) {
        const bool enableAfterSave = tickTickEnableAfterTokenSave_;
        tickTickEnableAfterTokenSave_ = false;
        idle_.saveTickTickApiToken(text, enableAfterSave);
    });
    tickTickApiTokenDialog = std::move(dialog);
    tickTickApiTokenDialog->show();
}

void App::showSettingsError(const wchar_t* operation, const std::wstring& message) {
    runtime_log::writef(L"[settings] %s failed path=%s", operation, settingsPath_.c_str());
    message_dialog::showModal(GetModuleHandleW(nullptr), trayHwnd, L"设置文件提示", message,
                              L"确定");
}

void App::showRuntimeLog() {
    updateRuntimeLogState(monitor.snapshot());
    runtime_log::writef(L"[action][dialog] open=runtime-log");
    if (runtimeLogDialog && !runtimeLogDialog->isOpen())
        runtimeLogDialog.reset();
    if (!runtimeLogDialog) {
        const auto dumpInv = diagnostics::crash_dump::listDumps(
            std::filesystem::path(crashesDir_), diagnostics::crash_dump::kMaxRetainedDumps);
        runtimeLogDialog = std::make_unique<RuntimeLogDialog>();
        if (!runtimeLogDialog->create(
                GetModuleHandleW(nullptr), trayHwnd, &runtimeLogger_,
                [this] { pickLogDirectory(); },
                [this](int days) { setLogRetentionDays(days); },
                [this](bool includeCrashDumps) { exportDiagnosticBundle(includeCrashDumps); },
                diagnosticSavePickerOpen_ || diagnosticExporting_, dumpInv.count,
                dumpInv.totalBytes)) {
            runtimeLogDialog.reset();
            return;
        }
    } else {
        syncCrashDumpSummary();
    }
    runtimeLogDialog->show();
}

void App::pickQqLocalLyricsPath() {
    if (qqLocalLyricsPickerOpen_)
        return;

    runtime_log::writef(L"[action][qq-local-lyrics] choose-directory start current=%s",
                        settings_.qqLocalLyricsPath_.c_str());
    qqLocalLyricsPickerOpen_ = true;
    const HWND messageWindow = appMessageHwnd_;
    const std::wstring initialPath = settings_.qqLocalLyricsPath_;

    // IFileDialog 要求 STA；主线程由 C++/WinRT 初始化为 MTA，单独在线程 STA 中打开。
    std::thread([messageWindow, initialPath] {
        std::wstring selectedPath;
        const HRESULT init =
            CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (SUCCEEDED(init)) {
            IFileDialog* dialog = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                           IID_PPV_ARGS(&dialog)))) {
                DWORD options = 0;
                if (SUCCEEDED(dialog->GetOptions(&options)))
                    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
                dialog->SetTitle(L"选择 QQ 音乐本地歌词目录");

                if (!initialPath.empty()) {
                    IShellItem* folder = nullptr;
                    if (SUCCEEDED(SHCreateItemFromParsingName(initialPath.c_str(), nullptr,
                                                              IID_PPV_ARGS(&folder)))) {
                        dialog->SetFolder(folder);
                        folder->Release();
                    }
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

        runtime_log::writef(L"[action][qq-local-lyrics] choose-directory result=%s path=%s",
                            selectedPath.empty() ? L"cancelled" : L"selected",
                            selectedPath.c_str());
        auto* payload = new QqLocalFolderPayload{std::move(selectedPath)};
        if (!PostMessageW(messageWindow, kMsgQqLocalFolderReady, 0,
                          reinterpret_cast<LPARAM>(payload)))
            delete payload;
    }).detach();
}

void App::pickCustomLocalLyricsPath() {
    if (customLocalLyricsPickerOpen_)
        return;

    runtime_log::writef(L"[action][custom-local-lyrics] choose-directory start current=%s",
                        settings_.customLocalLyricsPath_.c_str());
    customLocalLyricsPickerOpen_ = true;
    const HWND messageWindow = appMessageHwnd_;
    const std::wstring initialPath = settings_.customLocalLyricsPath_;

    // IFileDialog 要求 STA；主线程由 C++/WinRT 初始化为 MTA，单独在线程 STA 中打开。
    std::thread([messageWindow, initialPath] {
        std::wstring selectedPath;
        const HRESULT init =
            CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (SUCCEEDED(init)) {
            IFileDialog* dialog = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                           IID_PPV_ARGS(&dialog)))) {
                DWORD options = 0;
                if (SUCCEEDED(dialog->GetOptions(&options)))
                    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
                dialog->SetTitle(L"选择自定义本地歌词目录");

                if (!initialPath.empty()) {
                    IShellItem* folder = nullptr;
                    if (SUCCEEDED(SHCreateItemFromParsingName(initialPath.c_str(), nullptr,
                                                              IID_PPV_ARGS(&folder)))) {
                        dialog->SetFolder(folder);
                        folder->Release();
                    }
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

        runtime_log::writef(L"[action][custom-local-lyrics] choose-directory result=%s path=%s",
                            selectedPath.empty() ? L"cancelled" : L"selected",
                            selectedPath.c_str());
        auto* payload = new QqLocalFolderPayload{std::move(selectedPath)};
        if (!PostMessageW(messageWindow, kMsgCustomLocalFolderReady, 0,
                          reinterpret_cast<LPARAM>(payload)))
            delete payload;
    }).detach();
}

void App::pickLogDirectory() {
    if (logDirectoryPickerOpen_)
        return;

    runtime_log::writef(L"[action][runtime-log] choose-directory start current=%s",
                        runtimeLogger_.directory().c_str());
    logDirectoryPickerOpen_ = true;
    const HWND messageWindow = appMessageHwnd_;
    const std::wstring initialPath = runtimeLogger_.directory();

    // IFileDialog 要求 STA；主线程由 C++/WinRT 初始化为 MTA，单独在线程 STA 中打开。
    // 结果投递到应用主消息窗，与运行日志窗口的生命周期无关。
    std::thread([messageWindow, initialPath] {
        std::wstring selectedPath;
        const HRESULT init =
            CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (SUCCEEDED(init)) {
            IFileDialog* dialog = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                           IID_PPV_ARGS(&dialog)))) {
                DWORD options = 0;
                if (SUCCEEDED(dialog->GetOptions(&options)))
                    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
                dialog->SetTitle(L"选择运行日志保存位置");

                if (!initialPath.empty()) {
                    IShellItem* folder = nullptr;
                    if (SUCCEEDED(SHCreateItemFromParsingName(initialPath.c_str(), nullptr,
                                                              IID_PPV_ARGS(&folder)))) {
                        dialog->SetFolder(folder);
                        folder->Release();
                    }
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

        runtime_log::writef(L"[action][runtime-log] choose-directory result=%s path=%s",
                            selectedPath.empty() ? L"cancelled" : L"selected",
                            selectedPath.c_str());
        auto* payload = new QqLocalFolderPayload{std::move(selectedPath)};
        if (!PostMessageW(messageWindow, kMsgLogDirectoryReady, 0,
                          reinterpret_cast<LPARAM>(payload)))
            delete payload;
    }).detach();
}

void App::notifyUpdateAvailable(const std::wstring& latestVersion) {
    if (latestVersion.empty())
        return;
    if (settings_.useSystemUpdateNotification_)
        showUpdateSystemNotification(latestVersion, false);
    else
        showUpdatePrompt(latestVersion, false);
}

void App::previewUpdateNotification(bool useSystemNotification) {
    std::wstring version = startupUpdateCheck_
                               ? startupUpdateCheck_->availableVersion(
                                     update_service::UpdateSource::GitHub)
                               : std::wstring{};
    if (version.empty()) {
        if (auto parsed = update_service::parseVersion(app_info::kVersion);
            parsed && !parsed->empty()) {
            parsed->back() += 1;
            for (size_t i = 0; i < parsed->size(); ++i) {
                if (i > 0)
                    version += L'.';
                version += std::to_wstring((*parsed)[i]);
            }
        } else {
            version = L"9.9.9";
        }
    }
    if (useSystemNotification)
        showUpdateSystemNotification(version, true);
    else
        showUpdatePrompt(version, true);
}

void App::openOrFocusAbout() {
    if (aboutDialog && aboutDialog->isOpen()) {
        aboutDialog->focusWindow();
        return;
    }
    showAbout(false);
}

void App::showUpdatePrompt(const std::wstring& latestVersion, bool preview) {
    if (latestVersion.empty())
        return;
    runtime_log::writef(L"[action][update] prompt version=%s source=%s preview=%d",
                        latestVersion.c_str(), L"github", preview ? 1 : 0);
    if (updatePromptHwnd_) {
        if (updatePromptPreview_ == preview && updatePromptLatestVersion_ == latestVersion) {
            SetForegroundWindow(updatePromptHwnd_);
            return;
        }
        closeUpdatePrompt();
    }

    updatePromptLatestVersion_ = latestVersion;
    updatePromptPreview_ = preview;
    updatePromptHoverId_ = 0;
    updatePromptPressedId_ = 0;
    updatePromptFocusedId_ = kUpdatePromptAbout;
    updatePromptFocusVisible_ = false;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = App::updatePromptWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"QQMusicLyricUpdatePrompt";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = app_icon::windowIcon();
    RegisterClassExW(&wc);

    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const UINT dpi = GetDpiForSystem();
    const float s = fluent::dipScale(dpi);
    RECT rc{0, 0, static_cast<LONG>(std::lround(560.0f * s)),
            static_cast<LONG>(std::lround(290.0f * s))};
    constexpr DWORD style = WS_CAPTION | WS_SYSMENU;
    constexpr DWORD exStyle = WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE;
    AdjustWindowRectExForDpi(&rc, style, FALSE, exStyle, dpi);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    const int x = work.left + ((work.right - work.left) - w) / 2;
    const int y = work.top + ((work.bottom - work.top) - h) / 2;
    HWND hwnd = CreateWindowExW(exStyle, wc.lpszClassName,
                                preview ? L"发现新版本（预览）" : L"发现新版本", style, x, y, w, h,
                                nullptr, nullptr, wc.hInstance, this);
    if (!hwnd) {
        updatePromptLatestVersion_.clear();
        updatePromptPreview_ = false;
        return;
    }
    fluent::ensureDialogMinimumSize(hwnd, style, exStyle, 500.0f, 280.0f);
    app_icon::applyWindowIcon(hwnd);

    ShowWindow(hwnd, SW_SHOWNORMAL);
    UpdateWindow(hwnd);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
}

void App::layoutUpdatePrompt() {
    if (!updatePromptHwnd_)
        return;

    RECT rc{};
    GetClientRect(updatePromptHwnd_, &rc);
    const float s = updatePromptSurface_.dipScale();
    const float w = std::max(0.0f, static_cast<float>(rc.right - rc.left) / s);
    const float h = std::max(0.0f, static_cast<float>(rc.bottom - rc.top) / s);
    const float pad = fluent::metrics::pagePadding;
    // 窗口名称显示在标题栏；内容首行为说明文案。
    const float top = updatePromptCaption_.contentTop(pad);
    const float subtitleH = 20.0f;
    updatePromptSubtitleRect_ =
        D2D1::RectF(pad, top, std::max(pad, w - pad), top + subtitleH);

    const float cardY = top + subtitleH + fluent::metrics::compactGap;
    const float cardH = 102.0f;
    updatePromptVersionCardRect_ = D2D1::RectF(pad, cardY, std::max(pad, w - pad), cardY + cardH);
    const float contentX = pad + 16.0f;
    const float contentW = std::max(20.0f, w - contentX - pad - 16.0f);
    updatePromptCurrentVersionRect_ =
        D2D1::RectF(contentX, cardY + 17.0f, contentX + contentW, cardY + 41.0f);
    updatePromptLatestVersionRect_ =
        D2D1::RectF(contentX, cardY + 57.0f, contentX + contentW, cardY + 81.0f);

    const float buttonH = fluent::metrics::controlHeight;
    const float buttonY = h - pad - buttonH;
    const float buttonGap = fluent::metrics::compactGap;
    const float skipW = 96.0f;
    const float releaseW = 112.0f;
    const float downloadW = 96.0f;
    const float aboutW = 112.0f;
    const float totalW = skipW + releaseW + downloadW + aboutW + buttonGap * 3.0f;
    const float buttonX = std::max(pad, (w - totalW) * 0.5f);
    updatePromptSkipRect_ = D2D1::RectF(buttonX, buttonY, buttonX + skipW, buttonY + buttonH);
    updatePromptReleasePageRect_ =
        D2D1::RectF(updatePromptSkipRect_.right + buttonGap, buttonY,
                    updatePromptSkipRect_.right + buttonGap + releaseW, buttonY + buttonH);
    updatePromptDownloadRect_ =
        D2D1::RectF(updatePromptReleasePageRect_.right + buttonGap, buttonY,
                    updatePromptReleasePageRect_.right + buttonGap + downloadW, buttonY + buttonH);
    updatePromptAboutRect_ =
        D2D1::RectF(updatePromptDownloadRect_.right + buttonGap, buttonY,
                    updatePromptDownloadRect_.right + buttonGap + aboutW, buttonY + buttonH);
}

void App::drawUpdatePromptButton(fluent::FluentDialogSurface::Painter& painter,
                                 const D2D1_RECT_F& rect, const wchar_t* text, bool accent,
                                 int id) {
    const D2D1_COLOR_F textColor = fluent::drawButtonFace(
        painter, rect, accent, true, updatePromptHoverId_ == id ? 1.0f : 0.0f,
        updatePromptPressedId_ == id, updatePromptFocusedId_ == id && updatePromptFocusVisible_);
    painter.drawText(std::wstring(text), painter.textFormat(14.0f, 400, true, true),
                     D2D1::RectF(rect.left + 4.0f, rect.top, rect.right - 4.0f, rect.bottom),
                     textColor);
}

void App::paintUpdatePrompt(fluent::FluentDialogSurface::Painter& painter, float, float) {
    const auto& p = fluent::palette();
    painter.drawTrimmedText(
        updatePromptPreview_ ? L"当前为软件弹窗预览，跳过操作不会保存为真实的忽略版本"
                             : L"检测到新的正式版本，可选择查看详情或立即更新",
        painter.textFormat(13.0f, 400, false, true), updatePromptSubtitleRect_, p.textSecondary);

    painter.fillRoundRect(p.cardFill, updatePromptVersionCardRect_, fluent::metrics::cardRadius);
    painter.strokeRoundRect(p.cardStroke, updatePromptVersionCardRect_, 1.0f,
                            fluent::metrics::cardRadius);
    painter.drawText(std::wstring(L"当前版本：") + app_info::kVersion,
                     painter.textFormat(14.0f, 400), updatePromptCurrentVersionRect_, p.text);
    painter.drawText(std::wstring(L"最新版本：") + updatePromptLatestVersion_,
                     painter.textFormat(14.0f, 600), updatePromptLatestVersionRect_, p.text);

    drawUpdatePromptButton(painter, updatePromptSkipRect_, L"跳过此版本", false,
                           kUpdatePromptSkipVersion);
    drawUpdatePromptButton(painter, updatePromptReleasePageRect_, L"跳转到发布页", false,
                           kUpdatePromptReleasePage);
    drawUpdatePromptButton(painter, updatePromptDownloadRect_, L"下载更新", true,
                           kUpdatePromptDownload);
    drawUpdatePromptButton(painter, updatePromptAboutRect_, L"进入关于页面", false,
                           kUpdatePromptAbout);
    updatePromptCaption_.paint(painter);
}

int App::hitTestUpdatePrompt(float x, float y) const {
    auto contains = [x, y](const D2D1_RECT_F& rect) {
        return x >= rect.left && x <= rect.right && y >= rect.top && y <= rect.bottom;
    };
    if (contains(updatePromptSkipRect_))
        return kUpdatePromptSkipVersion;
    if (contains(updatePromptReleasePageRect_))
        return kUpdatePromptReleasePage;
    if (contains(updatePromptDownloadRect_))
        return kUpdatePromptDownload;
    if (contains(updatePromptAboutRect_))
        return kUpdatePromptAbout;
    return 0;
}

void App::focusStepUpdatePrompt(int direction) {
    constexpr int ids[] = {kUpdatePromptSkipVersion, kUpdatePromptReleasePage,
                           kUpdatePromptDownload, kUpdatePromptAbout};
    int index = 0;
    for (int i = 0; i < static_cast<int>(std::size(ids)); ++i) {
        if (ids[i] == updatePromptFocusedId_) {
            index = i;
            break;
        }
    }
    index =
        (index + direction + static_cast<int>(std::size(ids))) % static_cast<int>(std::size(ids));
    updatePromptFocusedId_ = ids[index];
    updatePromptFocusVisible_ = true;
    updatePromptSurface_.invalidate();
}

void App::closeUpdatePrompt() {
    if (updatePromptHwnd_)
        DestroyWindow(updatePromptHwnd_);
}

void App::onUpdatePromptCommand(int command) {
    if (command != kUpdatePromptSkipVersion && command != kUpdatePromptReleasePage &&
        command != kUpdatePromptDownload && command != kUpdatePromptAbout)
        return;

    const wchar_t* action = command == kUpdatePromptSkipVersion  ? L"skip-version"
                            : command == kUpdatePromptReleasePage ? L"open-release-page"
                            : command == kUpdatePromptDownload    ? L"download"
                                                                  : L"open-about";
    const std::wstring latestVersion = updatePromptLatestVersion_;
    const bool isPreview = updatePromptPreview_;
    runtime_log::writef(L"[action][update-prompt] command=%s version=%s preview=%d", action,
                        latestVersion.c_str(), isPreview ? 1 : 0);
    closeUpdatePrompt();
    if (command == kUpdatePromptSkipVersion) {
        if (isPreview)
            return;
        if (startupUpdateCheck_) {
            startupUpdateCheck_->skipVersion(latestVersion);
        } else {
            settings_.skippedUpdateVersion_ = update_service::displayVersion(latestVersion);
            saveSettings();
        }
    } else if (command == kUpdatePromptReleasePage) {
        ShellExecuteW(nullptr, L"open", app_info::kLatestReleasePage, nullptr, nullptr,
                      SW_SHOWNORMAL);
    } else if (command == kUpdatePromptDownload) {
        if (isPreview)
            openOrFocusAbout();
        else
            showAbout(true);
    } else {
        if (isPreview)
            openOrFocusAbout();
        else
            showAbout();
    }
}

void App::pickFont() {
    runtime_log::writef(L"[action][dialog] open=font-picker current-family=%s size=%.1f weight=%d",
                        settings_.fontFamily_.c_str(), static_cast<double>(settings_.fontSize_),
                        settings_.fontWeight_);
    if (!taskbarHost)
        return;
    if (fontPickerDialog && fontPickerDialog->isOpen()) {
        SetForegroundWindow(fontPickerDialog->hwnd());
        return;
    }
    fontPickerDialog = std::make_unique<FontPickerDialog>();
    if (!fontPickerDialog->create(GetModuleHandleW(nullptr), trayHwnd, settings_.fontFamily_,
                                  settings_.fontSize_, settings_.fontStyle_,
                                  settings_.fontWeight_)) {
        fontPickerDialog.reset();
        return;
    }
    fontPickerDialog->setSizeContextCallback([this]() {
        std::vector<LyricFontSizeContext> contexts;
        forEachHost([&](TaskbarHost* host) {
            auto context = host->fontSizeContext();
            if (context.availableDip > 0.0f)
                contexts.push_back(context);
        });
        return contexts;
    });
    fontPickerDialog->setApplyCallback([this](const std::wstring& family, float size,
                                              LyricFontStyle style, int weight) {
        settings_.fontFamily_ = family;
        settings_.fontSize_ = std::clamp(size, 4.0f, 96.0f);
        settings_.fontStyle_ = style;
        settings_.fontWeight_ = clampFontWeight(weight);
        settings_.hasUserFont_ = true;
        if (settings_.uiFontSource_ == UiFontSource::FollowGeneral) {
            applyUiFont();
        }
        runtime_log::writef(L"[action][font] applied family=%s size=%.1f weight=%d style=%s",
                            settings_.fontFamily_.c_str(), static_cast<double>(settings_.fontSize_),
                            settings_.fontWeight_, fontStyleLabel(settings_.fontStyle_));
        forEachHost([&](TaskbarHost* host) {
            host->setFont(settings_.fontFamily_, settings_.fontSize_, settings_.fontStyle_,
                          settings_.fontWeight_);
        });
        saveSettings();
        if (settingsDialog)
            settingsDialog->updateFontDescription(currentSettingsState().fontDesc);
    });
    fontPickerDialog->show();
}

void App::pickUiFont() {
    if (settings_.uiFontSource_ != UiFontSource::Independent)
        return;
    if (uiFontPickerDialog && uiFontPickerDialog->isOpen()) {
        SetForegroundWindow(uiFontPickerDialog->hwnd());
        return;
    }
    auto dialog = std::make_unique<FontPickerDialog>();
    if (!dialog->create(GetModuleHandleW(nullptr), trayHwnd, settings_.uiFontFamily_,
                         14.0f, settings_.uiFontStyle_, kDefaultFontWeight, true))
        return;
    dialog->setApplyCallback([this](const std::wstring& family, float, LyricFontStyle style,
                                    int) {
        settings_.uiFontFamily_ = family;
        settings_.uiFontStyle_ = style;
        applyUiFont();
        runtime_log::writef(L"[action][ui-font] applied family=%s style=%s",
                            fluent::uiFontFamily(), fontStyleLabel(style));
        saveSettings();
    });
    uiFontPickerDialog = std::move(dialog);
    uiFontPickerDialog->show();
}

void App::showFontColorDialog() {
    runtime_log::writef(L"[action][dialog] open=font-color");
    if (!taskbarHost)
        return;
    if (fontColorDialog && fontColorDialog->isOpen()) {
        SetForegroundWindow(fontColorDialog->hwnd());
        return;
    }
    fontColorDialog = std::make_unique<FontColorDialog>();
    FontColorDialog::State st{};
    st.global = settings_.lyricAppearanceGlobal_;
    st.hasGlobalTheme = settings_.hasGlobalLyricAppearance_;
    st.light = settings_.lightLyricAppearance_;
    st.dark = settings_.darkLyricAppearance_;
    st.globalTheme = settings_.globalLyricAppearance_;
    st.fontFamily = settings_.fontFamily_;
    st.fontStyle = settings_.fontStyle_;
    st.fontWeight = settings_.fontWeight_;
    // 与任务栏实际渲染共用基准、范围和主歌词比例。
    float baseSize = settings_.hasUserFont_ ? settings_.fontSize_ : fluent::font_sizes::taskbar::base;
    st.lyricFontSize = std::clamp(baseSize, fluent::font_sizes::taskbar::minimum,
                                fluent::font_sizes::taskbar::maximum) *
                       fluent::font_sizes::taskbar::mainScale;
    if (!fontColorDialog->create(GetModuleHandleW(nullptr), trayHwnd, st)) {
        fontColorDialog.reset();
        return;
    }
    fontColorDialog->setApplyCallback([this](const FontColorDialog::Result& r) {
        settings_.lyricAppearanceGlobal_ = r.global;
        settings_.hasGlobalLyricAppearance_ = r.hasGlobalTheme;
        settings_.lightLyricAppearance_ = r.light;
        settings_.darkLyricAppearance_ = r.dark;
        settings_.globalLyricAppearance_ = r.globalTheme;
        runtime_log::writef(L"[action][font-color] applied global=%d has-global=%d",
                            r.global ? 1 : 0, r.hasGlobalTheme ? 1 : 0);
        applyFontAppearance();
        saveSettings();
    });
    fontColorDialog->show();
}

void App::showSettings() {
    runtime_log::writef(L"[action][dialog] open=settings");
    syncTaskbarOrientation();
    if (settingsDialog && !settingsDialog->isOpen())
        settingsDialog.reset();

    if (!settingsDialog) {
        settingsDialog = std::make_unique<SettingsDialog>();
        if (!settingsDialog->create(GetModuleHandleW(nullptr), trayHwnd, currentSettingsState(),
                                    buildSettingsActions())) {
            settingsDialog.reset();
            return;
        }
    } else if (IsWindowVisible(settingsDialog->hwnd())) {
        // 窗口已打开：仅激活到前台。再走 updateState 会触发全量 layout 重排，
        // 十几个分层子控件同时 SetWindowPos/Z-order 调整会造成可见闪烁。
        if (IsIconic(settingsDialog->hwnd()))
            ShowWindow(settingsDialog->hwnd(), SW_RESTORE);
        SetForegroundWindow(settingsDialog->hwnd());
        requestCacheUsage();
        return;
    }
    requestCacheUsage();
    settingsDialog->show();
}

void App::onDialogClosed(DialogKind kind) {
    runtime_log::writef(L"[action][dialog] closed kind=%d", static_cast<int>(kind));
    auto resetIfClosed = [](auto& dialog) {
        if (dialog && !dialog->isOpen())
            dialog.reset();
    };

    switch (kind) {
    case DialogKind::Settings:
        resetIfClosed(settingsDialog);
        break;
    case DialogKind::About:
        resetIfClosed(aboutDialog);
        break;
    case DialogKind::ManualSearch:
        resetIfClosed(manualSearchDialog);
        break;
    case DialogKind::FontPicker:
        resetIfClosed(fontPickerDialog);
        resetIfClosed(uiFontPickerDialog);
        break;
    case DialogKind::FontColor:
        resetIfClosed(fontColorDialog);
        break;
    case DialogKind::RuntimeLog:
        resetIfClosed(runtimeLogDialog);
        break;
    case DialogKind::Onboarding:
        resetIfClosed(onboardingDialog);
        // 首次安装时由此生成设置文件，下次启动不再自动弹出引导。
        saveSettings();
        break;
    }
}

void App::openDocsPage() const {
    ShellExecuteW(nullptr, L"open", app_info::kDocsPageUrl, nullptr, nullptr, SW_SHOWNORMAL);
}

OnboardingState App::onboardingState() const {
    OnboardingState value;
    const SmtcSnapshot snap = monitor.snapshot();
    if (snap.sessionAlive) {
        if (const auto* source = player_source::find(snap.player)) {
            value.playerName = source->displayName;
        } else {
            value.playerName = platform_icon::resolveSourceDisplayName(snap.sourceAppUserModelId);
            if (value.playerName == L"未知应用" && !snap.sourceAppUserModelId.empty())
                value.playerName = snap.sourceAppUserModelId;
        }
        value.trackTitle = snap.title;
    }
    const SettingsState settings = currentSettingsState();
    value.genericSmtcEnabled = settings_.genericSmtcEnabled_;
    value.taskbarViewMode = settings.taskbarViewMode;
    value.hasTaskbar = settings.editingMonitorHasTaskbar;
    value.verticalTaskbar = settings.editingMonitorVertical;
    if (settings.multiMonitorConnected)
        value.monitorLabel = settings.taskbarMonitorLabel;
    return value;
}

void App::refreshOnboarding() {
    if (onboardingDialog && onboardingDialog->isOpen())
        onboardingDialog->updateState(onboardingState());
}

void App::showOnboarding() {
    runtime_log::writef(L"[action][dialog] open=onboarding");
    if (onboardingDialog && onboardingDialog->isOpen()) {
        if (IsIconic(onboardingDialog->hwnd()))
            ShowWindow(onboardingDialog->hwnd(), SW_RESTORE);
        SetForegroundWindow(onboardingDialog->hwnd());
        return;
    }
    OnboardingActions actions;
    actions.onGenericSmtcEnabled = [this](bool on) {
        applyGenericSmtcEnabled(on);
        refreshOnboarding();
    };
    actions.onTaskbarViewMode = [this](int mode) {
        applyTaskbarViewMode(mode);
        refreshOnboarding();
    };
    actions.onPreset = [this](int preset) { applyOnboardingPreset(preset); };
    actions.onOpenDocs = [this] { openDocsPage(); };
    actions.onOpenSettings = [this] { showSettings(); };
    onboardingDialog = std::make_unique<OnboardingDialog>();
    if (!onboardingDialog->create(GetModuleHandleW(nullptr), trayHwnd, onboardingState(),
                                  std::move(actions))) {
        onboardingDialog.reset();
        return;
    }
    onboardingDialog->show();
}

void App::showAbout(bool downloadUpdate) {
    runtime_log::writef(L"[action][dialog] open=about download-update=%d", downloadUpdate ? 1 : 0);
    if (aboutDialog && aboutDialog->isOpen()) {
        syncCrashDumpSummary();
        aboutDialog->show(downloadUpdate);
        return;
    }
    const auto dumpInv = diagnostics::crash_dump::listDumps(
        std::filesystem::path(crashesDir_), diagnostics::crash_dump::kMaxRetainedDumps);
    aboutDialog = std::make_unique<AboutDialog>();
    if (!aboutDialog->create(
            GetModuleHandleW(nullptr), trayHwnd, settings_.autoCheckOnStartup_,
            false, settings_.useSystemUpdateNotification_,
            [this](bool enabled) { setAutoCheckOnStartup(enabled); },
            [](bool) {}, // 本分支不提供更新源切换
            [this](bool useSystem) { setUseSystemUpdateNotification(useSystem); },
            [this](bool useSystem) { previewUpdateNotification(useSystem); },
            [this](const std::wstring& path) { return launchUpdateInstaller(path); },
            startupUpdateCheck_.get(),
            [this](update_service::UpdateSource source,
                   const update_service::UpdateCheckResult& result) {
                if (startupUpdateCheck_)
                    startupUpdateCheck_->recordManualCheckResult(source, result);
            },
            [this](bool includeCrashDumps) { exportDiagnosticBundle(includeCrashDumps); },
            diagnosticSavePickerOpen_ || diagnosticExporting_, dumpInv.count,
            dumpInv.totalBytes)) {
        aboutDialog.reset();
        return;
    }
    aboutDialog->show(downloadUpdate);
}

bool App::launchUpdateInstaller(const std::wstring& path) {
    if (path.empty())
        return false;
    runtime_log::writef(L"[action][update] installer-start path=%s", path.c_str());
    // 软件内更新使用 Inno Setup 的标准参数，让安装器在安装阶段接管仍存活的旧进程；
    // 外部直接运行安装包不带该参数，仍保持手动退出策略。
    HINSTANCE result = ShellExecuteW(nullptr, L"open", path.c_str(), L"/CLOSEAPPLICATIONS", nullptr,
                                     SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(result) <= 32) {
        runtime_log::writef(L"[action][update] installer-start result=failed");
        return false;
    }
    runtime_log::writef(L"[action][update] installer-start result=ok");
    // 更新安装器已经接管后，不能再等待任务栏探测、网络请求等退出析构路径。
    // 这些同步清理在部分电脑上可能长时间阻塞，导致前台窗口和托盘已消失，
    // 但 QQMusicLyric.exe 仍存活，使 Restart Manager 无法再次关闭它。
    // ExitProcess 会立即释放本进程持有的文件句柄，交由已启动的安装器继续覆盖文件。
    ExitProcess(0);
    return true;
}
} // namespace lyrics_app
