#include "monitor/battery/battery_engine.h"

#include "monitor/battery/charging_trend.h"
#include "monitor/battery/driver.h"
#include "monitor/battery/device_table.h"
#include "monitor/battery/hid_catalog.h"
#include "monitor/battery/hid_io.h"
#include "monitor/battery/lightspeed.h"
#include "monitor/battery/table_driver.h"

#include "logging/runtime_logger.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <ctime>
#include <cmath>
#include <map>
#include <mutex>
#include <string>
#include <thread>

namespace system_monitor {
namespace {

using battery_hid::BatteryReadResult;
using battery_hid::HidSession;
using battery_hid::LogicalDevice;
using battery_hid::ReadStatus;

constexpr int kOkIntervalSeconds = 6;
constexpr int kRetryIntervalSeconds = 15;
constexpr int kRescanCycles = 4; // 每 4 个 1 秒循环重新枚举一次设备

} // namespace

struct HidBatteryService::Impl {
    struct DeviceState {
        LogicalDevice device;
        BatteryReadResult last;
        std::wstring driverId;
        std::wstring lastLoggedFailure;
        std::chrono::steady_clock::time_point nextRead{};
    };

    std::thread worker;
    std::atomic<bool> running{false};
    std::atomic<bool> stopRequested{false};
    mutable std::mutex mutex;
    std::vector<BatteryDeviceSample> snapshot;
    battery_hid::ChargingTrend trend;

    void publishLocked(std::vector<BatteryDeviceSample>& out,
                       const std::map<std::wstring, DeviceState>& states) {
        std::vector<BatteryDeviceSample> next;
        const long long nowWallMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch())
                .count();
        for (const auto& [id, state] : states) {
            if (state.last.status != ReadStatus::Ok || !std::isfinite(state.last.capacity)) {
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
                std::clamp(static_cast<int>(std::lround(state.last.capacity)), 0, 100);
            sample.chargingKnown = state.last.charging.has_value();
            if (sample.chargingKnown)
                sample.charging = *state.last.charging;
            else
                sample.charging = trend.infer(id, sample.percent, nowWallMs);
            sample.brand = battery_hid::batteryDeviceBrand(state.device, entry);
            sample.deviceType =
                battery_hid::batteryDeviceType(state.device, entry, state.driverId);
            sample.voltageMv = state.last.voltageMv > 0 ? state.last.voltageMv : 0;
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

    void run() {
        HidSession session;
        std::map<std::wstring, DeviceState> states;
        int rescanCounter = 0;
        int enumerationCount = 0;
        while (!stopRequested.load(std::memory_order_relaxed)) {
            if (rescanCounter <= 0) {
                rescanCounter = kRescanCycles;
                std::map<std::wstring, DeviceState> refreshed;
                std::vector<LogicalDevice> enumerated = battery_hid::enumerateHidDevices();
                // 每 30 次枚举（约 2 分钟）强制重扫一次 Lightspeed 接收器配对信息。
                const bool freshReceivers = (enumerationCount++ % 30) == 0;
                battery_hid::lightspeedExpandReceivers(enumerated, freshReceivers);
                for (auto& device : enumerated) {
                    DeviceState state;
                    state.device = device;
                    const auto old = states.find(device.id);
                    if (old != states.end()) {
                        state.last = old->second.last;
                        state.lastLoggedFailure = old->second.lastLoggedFailure;
                        state.nextRead = old->second.nextRead;
                    }
                    refreshed.emplace(device.id, std::move(state));
                }
                states = std::move(refreshed);
            }
            --rescanCounter;

            const auto now = std::chrono::steady_clock::now();
            for (auto& [id, state] : states) {
                if (stopRequested.load(std::memory_order_relaxed))
                    break;
                if (now < state.nextRead)
                    continue;
                const battery_hid::Driver* driver = battery_hid::detectDriver(state.device);
                if (!driver) {
                    state.nextRead = now + std::chrono::seconds(kRetryIntervalSeconds);
                    continue;
                }
                state.driverId = driver->id;
                state.last = battery_hid::runDriverRead(*driver, state.device, session);
                if (state.last.status != ReadStatus::Ok) {
                    const std::wstring failure =
                        std::to_wstring(static_cast<int>(state.last.status)) + L" " +
                        state.last.detail;
                    if (failure != state.lastLoggedFailure) {
                        state.lastLoggedFailure = failure;
                        runtime_log::writef(L"[battery] %s %s read failed: %s",
                                            state.driverId.c_str(), state.device.id.c_str(),
                                            failure.c_str());
                    }
                } else if (!state.lastLoggedFailure.empty()) {
                    runtime_log::writef(L"[battery] %s %s recovered: %d%%", state.driverId.c_str(),
                                        state.device.id.c_str(),
                                        static_cast<int>(std::lround(state.last.capacity)));
                    state.lastLoggedFailure.clear();
                }
                const int interval = state.last.status == ReadStatus::Ok ? kOkIntervalSeconds
                                                                          : kRetryIntervalSeconds;
                state.nextRead = std::chrono::steady_clock::now() + std::chrono::seconds(interval);
                publish(states);
            }
            publish(states);
            for (int i = 0; i < 10 && !stopRequested.load(std::memory_order_relaxed); ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        session.reset();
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

std::vector<BatteryDeviceSample> HidBatteryService::snapshot() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->snapshot;
}

} // namespace system_monitor
