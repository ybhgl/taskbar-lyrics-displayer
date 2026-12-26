#include "monitor/battery/battery_engine.h"

#include "monitor/battery/charging_trend.h"
#include "monitor/battery/driver.h"
#include "monitor/battery/device_table.h"
#include "monitor/battery/hid_catalog.h"
#include "monitor/battery/hid_io.h"
#include "monitor/battery/lightspeed.h"
#include "monitor/battery/table_driver.h"

#include "logging/runtime_logger.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cwchar>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace system_monitor {
namespace {

using battery_hid::BatteryReadResult;
using battery_hid::HidSession;
using battery_hid::LogicalDevice;
using battery_hid::ReadStatus;

constexpr int kDefaultPollSeconds = kDefaultBatteryPollSeconds;
// 断联/无结果设备的复查间隔封顶，便于快速显示回连设备。
constexpr int kDisconnectedRetryMaxSeconds = 15;
// 设备列表每 6 秒刷新一次，及时反映新连接与断开的设备。
constexpr int kRescanIntervalSeconds = 6;
// 约每 2 分钟强制重扫一次 Lightspeed 接收器配对信息。
constexpr int kReceiverRefreshSeconds = 120;
// 不轮询模式：无新数据 60 秒后隐藏；使用期间按 30 秒节流刷新。
constexpr int kNoPollHideSeconds = 60;
constexpr int kNoPollRefreshSeconds = 30;
// 新发现设备时回看最近的输入活动，覆盖枚举间隔（6 秒）内的首次按键。
constexpr int kDiscoveryActivityWindowSeconds = 10;
constexpr wchar_t kRawWindowClass[] = L"QQMusicLyricBatteryRawInputWindow";

long long nowUnixMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::wstring lowerCopy(std::wstring text) {
    for (auto& ch : text) {
        if (ch >= L'A' && ch <= L'Z')
            ch = static_cast<wchar_t>(ch - L'A' + L'a');
    }
    return text;
}

// 把设备接口路径规范化为可比较形式：小写、去掉 #{GUID} 及其后的集合后缀（如 \kbd）。
std::wstring normalizeHidInterfacePath(const std::wstring& path) {
    std::wstring out = lowerCopy(path);
    const size_t guid = out.find(L"#{");
    if (guid != std::wstring::npos)
        out.resize(guid);
    if (out.size() > 4 && out.compare(out.size() - 4, 4, L"\\kbd") == 0)
        out.resize(out.size() - 4);
    return out;
}

bool parseHexAfter(const std::wstring& text, const wchar_t* marker, unsigned& value) {
    const size_t at = text.find(marker);
    if (at == std::wstring::npos)
        return false;
    size_t pos = at + std::wcslen(marker);
    unsigned result = 0;
    int digits = 0;
    while (pos < text.size() && digits < 4) {
        const wchar_t ch = text[pos++];
        unsigned nibble = 0;
        if (ch >= L'0' && ch <= L'9')
            nibble = static_cast<unsigned>(ch - L'0');
        else if (ch >= L'a' && ch <= L'f')
            nibble = static_cast<unsigned>(ch - L'a' + 10);
        else
            break;
        result = (result << 4) | nibble;
        ++digits;
    }
    if (digits == 0)
        return false;
    value = result;
    return true;
}

} // namespace

struct HidBatteryService::Impl {
    struct DeviceState {
        LogicalDevice device;
        BatteryReadResult lastOk;
        std::wstring driverId;
        std::wstring lastLoggedFailure;
        bool hasOk = false;
        int consecutiveFailures = 0;
        bool queryPending = false;
        std::chrono::steady_clock::time_point nextRead{};
        std::chrono::steady_clock::time_point lastOkAt{};
        long long lastUpdatedUnixMs = 0;
        // 当前生效的轮询间隔（秒）：0=不轮询；-1 表示尚未按配置初始化。
        int appliedPollSeconds = -1;
    };

    std::thread worker;
    std::atomic<bool> running{false};
    std::atomic<bool> stopRequested{false};
    mutable std::mutex pollMutex;
    std::map<std::wstring, int> pollSeconds;
    mutable std::mutex mutex;
    std::vector<BatteryDeviceSample> snapshot;
    battery_hid::ChargingTrend trend;

    std::map<std::wstring, int> pollSnapshot() const {
        std::lock_guard lock(pollMutex);
        return pollSeconds;
    }

    // 设备配置按电池选项 ID（hid:<设备 ID>）保存；兼容直接以设备 ID 为键。
    static int configuredPollSeconds(const LogicalDevice& device,
                                     const std::map<std::wstring, int>& configured) {
        const auto byOption = configured.find(L"hid:" + device.id);
        if (byOption != configured.end())
            return clampBatteryPollSeconds(byOption->second);
        const auto byDevice = configured.find(device.id);
        if (byDevice != configured.end())
            return clampBatteryPollSeconds(byDevice->second);
        return kDefaultBatteryPollSeconds;
    }

    static int effectivePollSeconds(const LogicalDevice& device,
                                    const std::map<std::wstring, int>& configured,
                                    bool rawInputReady) {
        const int seconds = configuredPollSeconds(device, configured);
        if (seconds == 0 && !rawInputReady)
            return kDefaultBatteryPollSeconds;
        return seconds;
    }

    // Raw Input 只被动接收系统分发的输入事件，不打开设备句柄、不发送查询。
    HWND rawWnd = nullptr;
    bool rawInputReady = false;
    std::set<HANDLE> recentInputHandles;
    std::map<HANDLE, std::wstring> rawHandlePaths;
    std::map<std::wstring, std::chrono::steady_clock::time_point> recentInputPaths;

    static LRESULT CALLBACK rawWndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        Impl* self = nullptr;
        if (msg == WM_NCCREATE) {
            self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            self->rawWnd = h;
        } else {
            self = reinterpret_cast<Impl*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        }
        if (msg == WM_INPUT && self) {
            self->onRawInput(lp);
            return 0;
        }
        return DefWindowProcW(h, msg, wp, lp);
    }

    bool createRawInputWindow() {
        const HINSTANCE inst = GetModuleHandleW(nullptr);
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = &Impl::rawWndProc;
        wc.hInstance = inst;
        wc.lpszClassName = kRawWindowClass;
        RegisterClassExW(&wc);
        rawWnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kRawWindowClass, L"",
                                 WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, this);
        if (!rawWnd)
            return false;
        RAWINPUTDEVICE devices[3]{};
        devices[0].usUsagePage = 0x01; // 键盘
        devices[0].usUsage = 0x06;
        devices[1].usUsagePage = 0x01; // 鼠标
        devices[1].usUsage = 0x02;
        devices[2].usUsagePage = 0x0C; // 多媒体/消费控制
        devices[2].usUsage = 0x01;
        for (auto& device : devices) {
            device.dwFlags = RIDEV_INPUTSINK;
            device.hwndTarget = rawWnd;
        }
        if (!RegisterRawInputDevices(devices, 3, sizeof(RAWINPUTDEVICE))) {
            runtime_log::writef(L"[battery] raw input registration failed: %lu",
                                static_cast<unsigned long>(GetLastError()));
            DestroyWindow(rawWnd);
            rawWnd = nullptr;
            return false;
        }
        return true;
    }

    void destroyRawInputWindow() {
        if (rawWnd) {
            DestroyWindow(rawWnd);
            rawWnd = nullptr;
        }
    }

    void onRawInput(LPARAM lp) {
        UINT size = 0;
        GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, nullptr, &size,
                        sizeof(RAWINPUTHEADER));
        if (size < sizeof(RAWINPUTHEADER))
            return;
        std::vector<unsigned char> buffer(size);
        if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, buffer.data(), &size,
                            sizeof(RAWINPUTHEADER)) != size)
            return;
        const auto* raw = reinterpret_cast<const RAWINPUT*>(buffer.data());
        if (raw->header.hDevice)
            recentInputHandles.insert(raw->header.hDevice);
    }

    void pumpRawMessages() {
        if (!rawWnd)
            return;
        MSG msg{};
        for (int i = 0; i < 256 && PeekMessageW(&msg, rawWnd, 0, 0, PM_REMOVE); ++i)
            DispatchMessageW(&msg);
    }

    std::wstring rawDevicePath(HANDLE handle) {
        const auto cached = rawHandlePaths.find(handle);
        if (cached != rawHandlePaths.end())
            return cached->second;
        UINT chars = 0;
        GetRawInputDeviceInfoW(handle, RIDI_DEVICENAME, nullptr, &chars);
        if (chars == 0)
            return {};
        std::wstring name(chars, L'\0');
        UINT capacity = chars;
        if (GetRawInputDeviceInfoW(handle, RIDI_DEVICENAME, name.data(), &capacity) ==
            static_cast<UINT>(-1))
            return {};
        if (const size_t nul = name.find(L'\0'); nul != std::wstring::npos)
            name.resize(nul);
        const std::wstring normalized = normalizeHidInterfacePath(name);
        rawHandlePaths.emplace(handle, normalized);
        return normalized;
    }

    void publishLocked(std::vector<BatteryDeviceSample>& out,
                       const std::map<std::wstring, DeviceState>& states) {
        std::vector<BatteryDeviceSample> next;
        const long long nowWallMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch())
                .count();
        for (const auto& [id, state] : states) {
            if (!state.hasOk || state.lastOk.status != ReadStatus::Ok ||
                !std::isfinite(state.lastOk.capacity)) {
                // 设备离线/无应答/刚唤醒或被重连时清空趋势，避免把恢复误判为充电。
                trend.clear(id);
                continue;
            }
            const battery_hid::TableEntry* entry = battery_hid::findTableEntry(state.device);
            BatteryDeviceSample sample;
            sample.id = L"hid:" + state.device.id;
            std::wstring name = state.device.product;
            if ((name.empty() || name == L"Unknown device") && entry)
                name = entry->name;
            if (name.empty())
                name = state.device.id;
            sample.name = std::move(name);
            sample.kind = BatteryDeviceKind::External;
            sample.present = true;
            sample.percent =
                std::clamp(static_cast<int>(std::lround(state.lastOk.capacity)), 0, 100);
            sample.chargingKnown = state.lastOk.charging.has_value();
            if (sample.chargingKnown)
                sample.charging = *state.lastOk.charging;
            else
                sample.charging = trend.infer(id, sample.percent, nowWallMs);
            sample.brand = battery_hid::batteryDeviceBrand(state.device, entry);
            sample.deviceType =
                battery_hid::batteryDeviceType(state.device, entry, state.driverId);
            sample.voltageMv = state.lastOk.voltageMv > 0 ? state.lastOk.voltageMv : 0;
            sample.lastUpdatedUnixMs = state.lastUpdatedUnixMs;
            next.push_back(std::move(sample));
        }
        out = std::move(next);
    }

    void publish(const std::map<std::wstring, DeviceState>& states) {
        std::vector<BatteryDeviceSample> next;
        publishLocked(next, states);
        std::lock_guard lock(mutex);
        snapshot = std::move(next);
    }

    static bool hasRecentInputForDevice(
        const LogicalDevice& device,
        const std::map<std::wstring, std::chrono::steady_clock::time_point>& recent,
        std::chrono::steady_clock::time_point now, int windowSeconds) {
        for (const auto& channel : device.channels) {
            const auto found = recent.find(normalizeHidInterfacePath(channel.path));
            if (found != recent.end() && now - found->second <= std::chrono::seconds(windowSeconds))
                return true;
        }
        return false;
    }

    static void markActivity(DeviceState& state, std::chrono::steady_clock::time_point now) {
        // 仅不轮询设备由输入活动触发查询；轮询设备保持自身节奏。
        if (state.appliedPollSeconds != 0)
            return;
        if (!state.hasOk ||
            now - state.lastOkAt >= std::chrono::seconds(kNoPollRefreshSeconds)) {
            if (!state.queryPending) {
                state.queryPending = true;
                state.nextRead = now;
            }
        }
    }

    void processRawActivity(std::map<std::wstring, DeviceState>& states,
                            std::chrono::steady_clock::time_point now) {
        std::set<std::wstring> activePaths;
        for (HANDLE handle : recentInputHandles) {
            const std::wstring path = rawDevicePath(handle);
            if (path.empty())
                continue;
            recentInputPaths[path] = now;
            activePaths.insert(path);
        }
        recentInputHandles.clear();
        for (auto it = recentInputPaths.begin(); it != recentInputPaths.end();) {
            if (now - it->second > std::chrono::seconds(120))
                it = recentInputPaths.erase(it);
            else
                ++it;
        }
        if (activePaths.empty())
            return;

        std::vector<DeviceState*> ordered;
        ordered.reserve(states.size());
        for (auto& [id, state] : states)
            ordered.push_back(&state);

        for (const auto& path : activePaths) {
            bool exact = false;
            for (DeviceState* state : ordered) {
                for (const auto& channel : state->device.channels) {
                    if (normalizeHidInterfacePath(channel.path) == path) {
                        markActivity(*state, now);
                        exact = true;
                        break;
                    }
                }
            }
            if (exact)
                continue;
            // 路径未精确匹配时，按 VID/PID 回退；同一 VID/PID 多设备时再以序列号区分。
            unsigned vid = 0;
            unsigned pid = 0;
            if (!parseHexAfter(path, L"vid_", vid) || !parseHexAfter(path, L"pid_", pid))
                continue;
            std::vector<DeviceState*> candidates;
            for (DeviceState* state : ordered) {
                if (state->device.vendorId == vid && state->device.productId == pid)
                    candidates.push_back(state);
            }
            if (candidates.size() > 1) {
                std::vector<DeviceState*> bySerial;
                for (DeviceState* state : candidates) {
                    if (!state->device.serial.empty() &&
                        path.find(lowerCopy(state->device.serial)) != std::wstring::npos)
                        bySerial.push_back(state);
                }
                candidates = std::move(bySerial);
            }
            if (candidates.size() == 1)
                markActivity(*candidates.front(), now);
        }
    }

    void queryDevice(DeviceState& state, const std::wstring& id,
                     std::chrono::steady_clock::time_point now) {
        state.queryPending = false;
        const int pollSeconds = state.appliedPollSeconds;
        const battery_hid::Driver* driver = battery_hid::detectDriver(state.device);
        if (!driver) {
            state.hasOk = false;
            state.consecutiveFailures = 2;
            if (pollSeconds > 0) {
                state.queryPending = true;
                state.nextRead =
                    now + std::chrono::seconds(std::min(pollSeconds, kDisconnectedRetryMaxSeconds));
            }
            return;
        }
        state.driverId = driver->id;
        BatteryReadResult result;
        {
            // 单次读取使用独立会话：读完立即关闭 HID 句柄，间隔期间不保持设备连接。
            HidSession session;
            result = battery_hid::runDriverRead(*driver, state.device, session);
        }
        const auto after = std::chrono::steady_clock::now();
        if (result.status == ReadStatus::Ok && std::isfinite(result.capacity)) {
            state.lastOk = std::move(result);
            state.hasOk = true;
            state.consecutiveFailures = 0;
            state.lastOkAt = after;
            state.lastUpdatedUnixMs = nowUnixMs();
            if (!state.lastLoggedFailure.empty()) {
                runtime_log::writef(L"[battery] %s %s recovered: %d%%", state.driverId.c_str(),
                                    state.device.id.c_str(),
                                    static_cast<int>(std::lround(state.lastOk.capacity)));
                state.lastLoggedFailure.clear();
            }
            if (pollSeconds > 0) {
                state.queryPending = true;
                state.nextRead = after + std::chrono::seconds(pollSeconds);
                runtime_log::writef(L"[battery] %s %s read ok: %d%% next in %ds",
                                    state.driverId.c_str(), state.device.id.c_str(),
                                    static_cast<int>(std::lround(state.lastOk.capacity)),
                                    pollSeconds);
            } else {
                runtime_log::writef(L"[battery] %s %s read ok: %d%% (no-poll)", state.driverId.c_str(),
                                    state.device.id.c_str(),
                                    static_cast<int>(std::lround(state.lastOk.capacity)));
            }
            return;
        }
        const std::wstring failure =
            std::to_wstring(static_cast<int>(result.status)) + L" " + result.detail;
        if (failure != state.lastLoggedFailure) {
            state.lastLoggedFailure = failure;
            runtime_log::writef(L"[battery] %s %s read failed: %s", state.driverId.c_str(),
                                id.c_str(), failure.c_str());
        }
        if (pollSeconds > 0) {
            // 轮询模式：明确离线立即隐藏；普通失败容忍一次，连续两次无结果隐藏。
            if (result.status == ReadStatus::Offline) {
                state.hasOk = false;
                state.consecutiveFailures = 2;
            } else {
                if (state.consecutiveFailures < 2)
                    ++state.consecutiveFailures;
                if (state.consecutiveFailures >= 2)
                    state.hasOk = false;
            }
            state.queryPending = true;
            state.nextRead =
                after + std::chrono::seconds(std::min(pollSeconds, kDisconnectedRetryMaxSeconds));
        } else {
            // 不轮询模式：不主动重试；无数据满 60 秒后统一隐藏。
            state.queryPending = false;
        }
    }

    void run() {
        rawInputReady = createRawInputWindow();
        if (!rawInputReady) {
            runtime_log::writef(L"[battery] raw input unavailable, no-poll devices fall back to %ds polling",
                                kDefaultPollSeconds);
        }
        std::map<std::wstring, DeviceState> states;
        auto nextRescan = std::chrono::steady_clock::time_point{};
        auto nextReceiverRefresh = std::chrono::steady_clock::time_point{};
        while (!stopRequested.load(std::memory_order_relaxed)) {
            pumpRawMessages();
            auto now = std::chrono::steady_clock::now();
            const std::map<std::wstring, int> configuredPoll = pollSnapshot();

            if (now >= nextRescan) {
                nextRescan = now + std::chrono::seconds(kRescanIntervalSeconds);
                std::map<std::wstring, DeviceState> refreshed;
                std::vector<LogicalDevice> enumerated = battery_hid::enumerateHidDevices();
                const bool freshReceivers = now >= nextReceiverRefresh;
                if (freshReceivers)
                    nextReceiverRefresh = now + std::chrono::seconds(kReceiverRefreshSeconds);
                battery_hid::lightspeedExpandReceivers(enumerated, freshReceivers);
                for (auto& device : enumerated) {
                    const std::wstring id = device.id;
                    const auto old = states.find(id);
                    if (old != states.end()) {
                        DeviceState state = old->second;
                        state.device = std::move(device);
                        refreshed.emplace(id, std::move(state));
                        continue;
                    }
                    DeviceState state;
                    state.device = std::move(device);
                    runtime_log::writef(L"[battery] %s discovered in device list", id.c_str());
                    refreshed.emplace(id, std::move(state));
                }
                for (const auto& [id, old] : states) {
                    if (refreshed.count(id) == 0) {
                        runtime_log::writef(L"[battery] %s disappeared from device list", id.c_str());
                    }
                }
                states = std::move(refreshed);
            }

            // 原始输入只用于不轮询设备：更新最近活动路径，并在有输入时触发查询。
            if (rawInputReady)
                processRawActivity(states, now);
            else {
                recentInputHandles.clear();
                recentInputPaths.clear();
            }

            // 每台设备独立按自己的轮询配置调度；配置变化时立即重排。
            for (auto& [id, state] : states) {
                const int configured = effectivePollSeconds(state.device, configuredPoll,
                                                            rawInputReady);
                if (state.appliedPollSeconds == configured)
                    continue;
                const bool initial = state.appliedPollSeconds < 0;
                state.appliedPollSeconds = configured;
                if (configured > 0) {
                    state.queryPending = true;
                    state.nextRead = now;
                } else {
                    state.queryPending = false;
                    if (initial && hasRecentInputForDevice(
                                       state.device, recentInputPaths, now,
                                       kDiscoveryActivityWindowSeconds)) {
                        state.queryPending = true;
                        state.nextRead = now;
                    }
                }
            }

            now = std::chrono::steady_clock::now();
            for (auto& [id, state] : states) {
                if (stopRequested.load(std::memory_order_relaxed))
                    break;
                if (state.queryPending && now >= state.nextRead) {
                    queryDevice(state, id, now);
                    now = std::chrono::steady_clock::now();
                }
            }

            // 不轮询设备：无数据满 60 秒统一隐藏（不主动查询、不重试）。
            for (auto& [id, state] : states) {
                if (state.appliedPollSeconds == 0 && state.hasOk &&
                    now - state.lastOkAt >= std::chrono::seconds(kNoPollHideSeconds)) {
                    state.hasOk = false;
                    state.consecutiveFailures = 0;
                    state.queryPending = false;
                    runtime_log::writef(
                        L"[battery] %s no data for %ds, hidden (no-poll)", id.c_str(),
                        kNoPollHideSeconds);
                }
            }
            publish(states);
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        destroyRawInputWindow();
    }
};

HidBatteryService::HidBatteryService() : impl_(std::make_unique<Impl>()) {}
HidBatteryService::~HidBatteryService() { stop(); }

void HidBatteryService::start() {
    if (impl_->running.load(std::memory_order_acquire))
        return;
    impl_->stopRequested.store(false, std::memory_order_relaxed);
    impl_->running.store(true, std::memory_order_release);
    impl_->worker = std::thread([this] {
        impl_->run();
        impl_->running.store(false, std::memory_order_release);
    });
}

void HidBatteryService::stop() {
    if (!impl_->worker.joinable()) {
        impl_->running.store(false, std::memory_order_release);
        return;
    }
    impl_->stopRequested.store(true, std::memory_order_relaxed);
    impl_->worker.join();
    impl_->worker = std::thread(); // 允许下次 start() 重新创建线程
    impl_->running.store(false, std::memory_order_release);
}

void HidBatteryService::setBatteryPollSeconds(const std::map<std::wstring, int>& pollSeconds) {
    std::map<std::wstring, int> normalized;
    for (const auto& [id, seconds] : pollSeconds) {
        if (!id.empty())
            normalized[id] = clampBatteryPollSeconds(seconds);
    }
    std::lock_guard lock(impl_->pollMutex);
    impl_->pollSeconds = std::move(normalized);
}

std::vector<BatteryDeviceSample> HidBatteryService::snapshot() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->snapshot;
}

} // namespace system_monitor
