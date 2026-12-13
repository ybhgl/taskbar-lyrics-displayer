#include "app_volume.h"

#include <windows.h>
#include <appmodel.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <cwctype>
#include <mutex>
#include <utility>
#include <vector>

namespace {

// 会话所属进程的可执行文件完整路径与 UWP/MSIX PackageFamilyName（无法读取时为空）。
struct ProcessIdentity {
    std::wstring path;
    std::wstring packageFamilyName;
};

ProcessIdentity readProcessIdentity(DWORD pid) {
    ProcessIdentity identity;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return identity;
    wchar_t path[MAX_PATH]{};
    DWORD pathLength = static_cast<DWORD>(_countof(path));
    if (QueryFullProcessImageNameW(process, 0, path, &pathLength) != FALSE)
        identity.path.assign(path, pathLength);
    wchar_t family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1]{};
    UINT32 familyLength = static_cast<UINT32>(_countof(family));
    if (GetPackageFamilyName(process, &familyLength, family) == ERROR_SUCCESS)
        identity.packageFamilyName = family;
    CloseHandle(process);
    return identity;
}

// 判断进程是否匹配目标可执行文件名列表或 UWP/MSIX PackageFamilyName（均不区分大小写）。
bool matchesTarget(const ProcessIdentity& identity, const AudioSessionTarget& target) {
    if (target.empty())
        return false;
    if (!identity.path.empty()) {
        const size_t slash = identity.path.find_last_of(L'\\');
        const wchar_t* baseName =
            identity.path.c_str() + (slash == std::wstring::npos ? 0 : slash + 1);
        for (const auto& candidate : target.processNames) {
            if (_wcsicmp(baseName, candidate.c_str()) == 0)
                return true;
        }
    }
    return !target.packageFamilyName.empty() && !identity.packageFamilyName.empty() &&
           _wcsicmp(identity.packageFamilyName.c_str(), target.packageFamilyName.c_str()) == 0;
}

// 其他应用的分组键：打包应用按包族合并，桌面应用按可执行文件完整路径合并（不区分大小写）。
std::wstring otherGroupKey(const ProcessIdentity& identity, DWORD pid) {
    std::wstring key;
    if (!identity.packageFamilyName.empty())
        key = L"package:" + identity.packageFamilyName;
    else if (!identity.path.empty())
        key = identity.path;
    else
        key = L"pid:" + std::to_wstring(pid);
    for (auto& ch : key)
        ch = static_cast<wchar_t>(std::towlower(ch));
    return key;
}

// 会话自报的展示名；以 @ 开头的资源引用（通常属于系统组件）不作为展示名。
std::wstring sessionDisplayName(IAudioSessionControl* control) {
    std::wstring name;
    LPWSTR raw = nullptr;
    if (SUCCEEDED(control->GetDisplayName(&raw)) && raw) {
        if (raw[0] != L'\0' && raw[0] != L'@')
            name = raw;
        CoTaskMemFree(raw);
    }
    return name;
}

// 音频会话事件：音量/静音、活跃状态变化与会话断开都通知上层刷新。
class SessionEventsSink : public IAudioSessionEvents {
public:
    explicit SessionEventsSink(std::function<void()> onChanged)
        : onChanged_(std::move(onChanged)) {}

    STDMETHODIMP QueryInterface(REFIID riid, void** out) override {
        if (!out)
            return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IAudioSessionEvents)) {
            *out = static_cast<IAudioSessionEvents*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ref_.fetch_add(1) + 1; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG remaining = ref_.fetch_sub(1) - 1;
        if (remaining == 0)
            delete this;
        return remaining;
    }

    STDMETHODIMP OnDisplayNameChanged(LPCWSTR, LPCGUID) override { return S_OK; }
    STDMETHODIMP OnIconPathChanged(LPCWSTR, LPCGUID) override { return S_OK; }
    STDMETHODIMP OnChannelVolumeChanged(DWORD, float[], DWORD, LPCGUID) override {
        return S_OK;
    }
    STDMETHODIMP OnGroupingParamChanged(LPCGUID, LPCGUID) override { return S_OK; }
    // 活跃/非活跃切换用于其他应用的发声状态，过期用于移除会话。
    STDMETHODIMP OnStateChanged(AudioSessionState) override {
        if (onChanged_)
            onChanged_();
        return S_OK;
    }
    STDMETHODIMP OnSessionDisconnected(AudioSessionDisconnectReason) override {
        if (onChanged_)
            onChanged_();
        return S_OK;
    }
    STDMETHODIMP OnSimpleVolumeChanged(float, BOOL, LPCGUID) override {
        if (onChanged_)
            onChanged_();
        return S_OK;
    }

private:
    std::atomic<ULONG> ref_{1};
    std::function<void()> onChanged_;
};

// 新会话创建通知：播放器启动/重启后第一次发声时出现，用于从“不可用”恢复。
class SessionNotificationSink : public IAudioSessionNotification {
public:
    using CreatedCallback = std::function<void(IAudioSessionControl*)>;

    explicit SessionNotificationSink(CreatedCallback onCreated)
        : onCreated_(std::move(onCreated)) {}

    STDMETHODIMP QueryInterface(REFIID riid, void** out) override {
        if (!out)
            return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IAudioSessionNotification)) {
            *out = static_cast<IAudioSessionNotification*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ref_.fetch_add(1) + 1; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG remaining = ref_.fetch_sub(1) - 1;
        if (remaining == 0)
            delete this;
        return remaining;
    }

    STDMETHODIMP OnSessionCreated(IAudioSessionControl* session) override {
        if (onCreated_) {
            try {
                onCreated_(session);
            } catch (...) {
            }
        }
        return S_OK;
    }

private:
    std::atomic<ULONG> ref_{1};
    CreatedCallback onCreated_;
};

// 默认输出设备变化通知。回调线程只标记需要重绑并通知 UI，实际 COM 对象重建仍在
// UI 线程完成，避免与 query/applyToAll 并发访问会话列表。
class EndpointNotificationSink : public IMMNotificationClient {
public:
    explicit EndpointNotificationSink(std::function<void()> onChanged)
        : onChanged_(std::move(onChanged)) {}

    STDMETHODIMP QueryInterface(REFIID riid, void** out) override {
        if (!out)
            return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMMNotificationClient)) {
            *out = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ref_.fetch_add(1) + 1; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG remaining = ref_.fetch_sub(1) - 1;
        if (remaining == 0)
            delete this;
        return remaining;
    }

    STDMETHODIMP OnDeviceStateChanged(LPCWSTR, DWORD) override {
        notify();
        return S_OK;
    }
    STDMETHODIMP OnDeviceAdded(LPCWSTR) override {
        notify();
        return S_OK;
    }
    STDMETHODIMP OnDeviceRemoved(LPCWSTR) override {
        notify();
        return S_OK;
    }
    STDMETHODIMP OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (flow == eRender && role == eConsole)
            notify();
        return S_OK;
    }
    STDMETHODIMP OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override {
        notify();
        return S_OK;
    }

private:
    void notify() {
        if (onChanged_)
            onChanged_();
    }

    std::atomic<ULONG> ref_{1};
    std::function<void()> onChanged_;
};

} // namespace

struct AppVolumeController::Impl {
    struct SessionEntry {
        IAudioSessionControl* control = nullptr; // 持有引用，注销事件时要用
        ISimpleAudioVolume* volume = nullptr;
        SessionEventsSink* sink = nullptr;       // 我们持有 1 个引用
        std::wstring instanceId;
        // 以下仅其他应用的会话使用
        std::wstring key;
        std::wstring exePath;
        std::wstring displayName;
    };

    struct PendingSession {
        IAudioSessionControl* control = nullptr; // 我们持有 1 个引用
        uint64_t generation = 0;
    };

    AudioSessionTarget target;
    bool trackOthers = false;
    ChangedCallback onChanged;

    IMMDeviceEnumerator* devices = nullptr;
    IAudioSessionManager2* manager = nullptr;
    SessionNotificationSink* sessionSink = nullptr; // 我们持有 1 个引用
    bool sessionNotifyRegistered = false;
    EndpointNotificationSink* endpointSink = nullptr; // 我们持有 1 个引用
    bool endpointNotifyRegistered = false;
    std::wstring endpointId;
    std::atomic_bool endpointChanged{false};
    std::atomic<uint64_t> endpointGeneration{1};
    std::mutex pendingMutex;
    std::vector<PendingSession> pendingSessions;
    std::vector<SessionEntry> sessions; // 目标应用的会话
    std::vector<SessionEntry> others;   // 其他应用的会话（仅 trackOthers 时维护）
    bool sessionsEnumerated = false;    // sessions 与 others 已按当前 manager 枚举

    ~Impl() {
        endpointGeneration.fetch_add(1, std::memory_order_acq_rel);
        clearPendingSessions();
        clearSessions();
        unregisterSessionNotification();
        unregisterEndpointNotification();
        if (manager)
            manager->Release();
        if (devices)
            devices->Release();
    }

    void notifyEndpointChanged() {
        endpointChanged.store(true, std::memory_order_release);
        if (onChanged)
            onChanged();
    }

    void queueCreatedSession(IAudioSessionControl* control, uint64_t generation) {
        if (!control || generation != endpointGeneration.load(std::memory_order_acquire))
            return;
        control->AddRef();
        try {
            std::lock_guard<std::mutex> lock(pendingMutex);
            if (generation != endpointGeneration.load(std::memory_order_acquire)) {
                control->Release();
                return;
            }
            pendingSessions.push_back({control, generation});
        } catch (...) {
            control->Release();
            return;
        }
        if (onChanged)
            onChanged();
    }

    void clearPendingSessions() {
        std::vector<PendingSession> pending;
        {
            std::lock_guard<std::mutex> lock(pendingMutex);
            pending.swap(pendingSessions);
        }
        for (auto& entry : pending) {
            if (entry.control)
                entry.control->Release();
        }
    }

    bool hasPendingSessions() {
        std::lock_guard<std::mutex> lock(pendingMutex);
        return !pendingSessions.empty();
    }

    std::vector<PendingSession> takePendingSessions() {
        std::vector<PendingSession> pending;
        {
            std::lock_guard<std::mutex> lock(pendingMutex);
            pending.swap(pendingSessions);
        }
        return pending;
    }

    void resetManager() {
        endpointGeneration.fetch_add(1, std::memory_order_acq_rel);
        clearPendingSessions();
        clearSessions();
        sessionsEnumerated = false;
        unregisterSessionNotification();
        if (manager) {
            manager->Release();
            manager = nullptr;
        }
        endpointId.clear();
    }

    void registerEndpointNotification() {
        if (endpointNotifyRegistered || !devices || !onChanged)
            return;
        if (!endpointSink)
            endpointSink = new EndpointNotificationSink([this] { notifyEndpointChanged(); });
        endpointNotifyRegistered =
            SUCCEEDED(devices->RegisterEndpointNotificationCallback(endpointSink));
    }

    void unregisterEndpointNotification() {
        if (endpointNotifyRegistered && devices && endpointSink)
            devices->UnregisterEndpointNotificationCallback(endpointSink);
        endpointNotifyRegistered = false;
        if (endpointSink) {
            endpointSink->Release();
            endpointSink = nullptr;
        }
    }

    bool ensureManager() {
        if (!devices && FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
                                                CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                                reinterpret_cast<void**>(&devices))))
            return false;
        registerEndpointNotification();

        IMMDevice* device = nullptr;
        HRESULT hr = devices->GetDefaultAudioEndpoint(eRender, eConsole, &device);
        if (FAILED(hr) || !device) {
            if (manager)
                resetManager();
            return false;
        }

        LPWSTR rawId = nullptr;
        std::wstring currentId;
        if (SUCCEEDED(device->GetId(&rawId)) && rawId) {
            currentId = rawId;
            CoTaskMemFree(rawId);
        }
        const bool changed = endpointChanged.exchange(false, std::memory_order_acq_rel);
        const bool sameEndpoint = currentId.empty() ? endpointId.empty()
                                                     : currentId == endpointId;
        if (manager && !changed && sameEndpoint) {
            device->Release();
            return true;
        }
        if (manager)
            resetManager();

        hr = device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr,
                              reinterpret_cast<void**>(&manager));
        device->Release();
        if (FAILED(hr) || !manager)
            return false;
        endpointId = std::move(currentId);
        registerSessionNotification();
        return true;
    }

    void registerSessionNotification() {
        if (sessionNotifyRegistered || !manager || !onChanged)
            return;
        if (!sessionSink)
            sessionSink = new SessionNotificationSink(
                [this, generation = endpointGeneration.load(std::memory_order_acquire)](
                    IAudioSessionControl* control) { queueCreatedSession(control, generation); });
        sessionNotifyRegistered =
            SUCCEEDED(manager->RegisterSessionNotification(sessionSink));
    }

    void unregisterSessionNotification() {
        if (sessionNotifyRegistered && manager)
            manager->UnregisterSessionNotification(sessionSink);
        sessionNotifyRegistered = false;
        if (sessionSink) {
            sessionSink->Release();
            sessionSink = nullptr;
        }
    }

    static void releaseEntries(std::vector<SessionEntry>& entries) {
        for (auto& entry : entries) {
            if (entry.control && entry.sink)
                entry.control->UnregisterAudioSessionNotification(entry.sink);
            if (entry.sink)
                entry.sink->Release();
            if (entry.volume)
                entry.volume->Release();
            if (entry.control)
                entry.control->Release();
        }
        entries.clear();
    }

    void clearSessions() {
        releaseEntries(sessions);
        releaseEntries(others);
    }

    bool hasSessionInstance(const std::wstring& instanceId) const {
        if (instanceId.empty())
            return false;
        const auto sameInstance = [&](const SessionEntry& entry) {
            return entry.instanceId == instanceId;
        };
        return std::any_of(sessions.begin(), sessions.end(), sameInstance) ||
               std::any_of(others.begin(), others.end(), sameInstance);
    }

    // 接管一个由枚举器或 OnSessionCreated 转交的会话引用；不需要或重复时释放它。
    // 目标应用的会话进入 sessions；开启 trackOthers 时，其余非系统声音、非本进程的会话进入 others。
    void addSession(IAudioSessionControl* control) {
        if (!control)
            return;

        AudioSessionState state = AudioSessionStateExpired;
        IAudioSessionControl2* control2 = nullptr;
        DWORD pid = 0;
        ISimpleAudioVolume* volume = nullptr;
        std::wstring instanceId;
        LPWSTR rawInstanceId = nullptr;
        ProcessIdentity identity;
        bool isTarget = false;
        bool usable =
            SUCCEEDED(control->GetState(&state)) && state != AudioSessionStateExpired &&
            SUCCEEDED(control->QueryInterface(__uuidof(IAudioSessionControl2),
                                              reinterpret_cast<void**>(&control2))) &&
            control2 && SUCCEEDED(control2->GetProcessId(&pid)) && pid != 0;
        if (usable) {
            identity = readProcessIdentity(pid);
            isTarget = matchesTarget(identity, target);
            usable = isTarget || (trackOthers && pid != GetCurrentProcessId() &&
                                  control2->IsSystemSoundsSession() != S_OK);
        }
        if (usable)
            usable = SUCCEEDED(control->QueryInterface(__uuidof(ISimpleAudioVolume),
                                                       reinterpret_cast<void**>(&volume))) &&
                     volume;

        if (usable && control2 &&
            SUCCEEDED(control2->GetSessionInstanceIdentifier(&rawInstanceId)) &&
            rawInstanceId) {
            instanceId = rawInstanceId;
            CoTaskMemFree(rawInstanceId);
            rawInstanceId = nullptr;
        }

        if (usable && !hasSessionInstance(instanceId)) {
            SessionEntry entry;
            entry.control = control;
            entry.volume = volume;
            entry.instanceId = std::move(instanceId);
            if (!isTarget) {
                entry.key = otherGroupKey(identity, pid);
                entry.exePath = identity.path;
                entry.displayName = sessionDisplayName(control);
            }
            if (onChanged) {
                entry.sink = new SessionEventsSink(onChanged);
                if (FAILED(control->RegisterAudioSessionNotification(entry.sink))) {
                    entry.sink->Release();
                    entry.sink = nullptr;
                }
            }
            (isTarget ? sessions : others).push_back(std::move(entry));
        } else {
            if (volume)
                volume->Release();
            control->Release();
        }
        if (control2)
            control2->Release();
    }

    // 重新枚举默认输出设备上与目标进程名或包族匹配的未过期会话（可跨多个进程），
    // 开启 trackOthers 时一并重建其他应用的会话。
    void refreshSessions() {
        clearSessions();
        sessionsEnumerated = false;
        if (target.empty() && !trackOthers) {
            clearPendingSessions();
            return;
        }
        if (!ensureManager())
            return;

        IAudioSessionEnumerator* enumerator = nullptr;
        if (FAILED(manager->GetSessionEnumerator(&enumerator)) || !enumerator) {
            // 设备可能在端点通知到达前已经失效；主动丢弃旧管理器，下一次查询时重建。
            resetManager();
            if (!ensureManager() || FAILED(manager->GetSessionEnumerator(&enumerator)) ||
                !enumerator)
                return;
        }
        int count = 0;
        if (FAILED(enumerator->GetCount(&count))) {
            enumerator->Release();
            return;
        }
        for (int i = 0; i < count; ++i) {
            IAudioSessionControl* control = nullptr;
            if (SUCCEEDED(enumerator->GetSession(i, &control)))
                addSession(control);
        }
        enumerator->Release();
        sessionsEnumerated = true;

        auto pending = takePendingSessions();
        const uint64_t generation = endpointGeneration.load(std::memory_order_acquire);
        for (auto& entry : pending) {
            if (entry.control && entry.generation == generation)
                addSession(entry.control);
            else if (entry.control)
                entry.control->Release();
            entry.control = nullptr;
        }
    }

    static bool hasExpiredEntry(const std::vector<SessionEntry>& entries) {
        for (const auto& entry : entries) {
            AudioSessionState state = AudioSessionStateExpired;
            if (!entry.control || FAILED(entry.control->GetState(&state)) ||
                state == AudioSessionStateExpired)
                return true;
        }
        return false;
    }

    // 默认设备、待接管会话变化，缓存尚未按当前设备枚举，或缓存中有会话已过期时重建。
    void ensureSessionsFresh() {
        if (!ensureManager() || !sessionsEnumerated || sessions.empty() ||
            hasPendingSessions() || hasExpiredEntry(sessions) || hasExpiredEntry(others))
            refreshSessions();
    }

    // 其他应用不要求目标会话存在，只在设备、待接管会话、未枚举或过期会话变化时重建。
    void ensureOthersFresh() {
        if (!ensureManager() || !sessionsEnumerated || hasPendingSessions() ||
            hasExpiredEntry(sessions) || hasExpiredEntry(others))
            refreshSessions();
    }

    bool query(int& percent, bool& muted) {
        percent = 0;
        muted = false;
        if (target.empty()) {
            if (!trackOthers)
                clearPendingSessions();
            return false;
        }
        ensureSessionsFresh();
        if (sessions.empty())
            return false;

        auto readFirstValidSession = [&](float& level, BOOL& muteFlag) {
            for (auto& entry : sessions) {
                if (entry.volume && SUCCEEDED(entry.volume->GetMasterVolume(&level)) &&
                    SUCCEEDED(entry.volume->GetMute(&muteFlag)))
                    return true;
            }
            return false;
        };

        float level = 0.0f;
        BOOL muteFlag = FALSE;
        if (!readFirstValidSession(level, muteFlag)) {
            refreshSessions();
            if (sessions.empty() || !readFirstValidSession(level, muteFlag))
                return false;
        }
        percent = std::clamp(static_cast<int>(std::lround(level * 100.0f)), 0, 100);
        muted = muteFlag != FALSE;
        return true;
    }

    bool applyToAll(float level, const bool* mute) {
        ensureSessionsFresh();
        if (sessions.empty())
            return false;
        bool any = false;
        for (auto& entry : sessions) {
            if (SUCCEEDED(entry.volume->SetMasterVolume(level, nullptr)))
                any = true;
            if (mute)
                entry.volume->SetMute(*mute, nullptr);
        }
        if (!any) {
            refreshSessions();
            for (auto& entry : sessions) {
                if (SUCCEEDED(entry.volume->SetMasterVolume(level, nullptr)))
                    any = true;
                if (mute)
                    entry.volume->SetMute(*mute, nullptr);
            }
        }
        return any;
    }

    std::vector<OtherSessionGroup> queryOthers() {
        std::vector<OtherSessionGroup> groups;
        if (!trackOthers)
            return groups;
        ensureOthersFresh();
        for (auto& entry : others) {
            AudioSessionState state = AudioSessionStateExpired;
            float level = 0.0f;
            BOOL muteFlag = FALSE;
            if (!entry.control || !entry.volume || FAILED(entry.control->GetState(&state)) ||
                state == AudioSessionStateExpired ||
                FAILED(entry.volume->GetMasterVolume(&level)) ||
                FAILED(entry.volume->GetMute(&muteFlag)))
                continue;
            const bool active = state == AudioSessionStateActive;
            auto group = std::find_if(groups.begin(), groups.end(),
                                      [&](const OtherSessionGroup& item) {
                                          return item.key == entry.key;
                                      });
            if (group == groups.end()) {
                OtherSessionGroup next;
                next.key = entry.key;
                next.exePath = entry.exePath;
                next.displayName = entry.displayName;
                next.active = active;
                next.percent =
                    std::clamp(static_cast<int>(std::lround(level * 100.0f)), 0, 100);
                next.muted = muteFlag != FALSE;
                groups.push_back(std::move(next));
            } else {
                group->active = group->active || active;
                if (group->displayName.empty())
                    group->displayName = entry.displayName;
            }
        }
        return groups;
    }

    bool setOtherVolume(const std::wstring& key, float level, bool mute) {
        if (!trackOthers || key.empty())
            return false;
        ensureOthersFresh();
        bool any = false;
        for (auto& entry : others) {
            if (entry.key != key || !entry.volume)
                continue;
            if (SUCCEEDED(entry.volume->SetMasterVolume(level, nullptr)))
                any = true;
            if (SUCCEEDED(entry.volume->SetMute(mute, nullptr)))
                any = true;
        }
        return any;
    }
};

AppVolumeController::AppVolumeController() : impl_(std::make_unique<Impl>()) {}
AppVolumeController::~AppVolumeController() = default;

void AppVolumeController::setTarget(AudioSessionTarget target) {
    if (impl_->target == target)
        return;
    impl_->target = std::move(target);
    impl_->refreshSessions();
}

void AppVolumeController::setTargetProcessNames(std::vector<std::wstring> processNames) {
    AudioSessionTarget target;
    target.processNames = std::move(processNames);
    setTarget(std::move(target));
}

void AppVolumeController::setChangedCallback(ChangedCallback cb) {
    impl_->onChanged = std::move(cb);
    impl_->registerEndpointNotification();
    impl_->registerSessionNotification();
}

void AppVolumeController::setTrackOthers(bool on) {
    if (impl_->trackOthers == on)
        return;
    impl_->trackOthers = on;
    impl_->refreshSessions();
}

bool AppVolumeController::query(int& percent, bool& muted) {
    return impl_->query(percent, muted);
}

bool AppVolumeController::setVolumePercent(int percent) {
    if (impl_->target.empty())
        return false;
    const float level = std::clamp(percent, 0, 100) / 100.0f;
    const bool unmute = false; // 调整音量同时解除静音
    return impl_->applyToAll(level, &unmute);
}

bool AppVolumeController::setMuted(bool muted) {
    if (impl_->target.empty())
        return false;
    int percent = 0;
    bool currentMuted = false;
    if (!impl_->query(percent, currentMuted))
        return false;
    return impl_->applyToAll(percent / 100.0f, &muted);
}

std::vector<AppVolumeController::OtherSessionGroup> AppVolumeController::queryOthers() {
    return impl_->queryOthers();
}

bool AppVolumeController::setOtherVolume(const std::wstring& key, int percent, bool muted) {
    return impl_->setOtherVolume(key, std::clamp(percent, 0, 100) / 100.0f, muted);
}
