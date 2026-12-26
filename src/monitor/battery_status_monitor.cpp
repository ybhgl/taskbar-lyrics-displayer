#include "monitor/battery_status_monitor.h"

#include "monitor/battery_sampler.h"

#include <algorithm>
#include <chrono>
#include <utility>

namespace system_monitor {

BatteryStatusMonitor::BatteryStatusMonitor(int intervalSeconds)
    : intervalSeconds_(std::clamp(intervalSeconds, 1, 60)) {}

BatteryStatusMonitor::~BatteryStatusMonitor() {
    stop();
}

void BatteryStatusMonitor::start(Callback callback) {
    if (!callback)
        return;
    {
        std::lock_guard lock(mutex_);
        if (running_)
            return;
        stopRequested_ = false;
        running_ = true;
    }
    worker_ = std::thread([this, cb = std::move(callback)]() mutable { run(std::move(cb)); });
}

void BatteryStatusMonitor::setBatteryPollSeconds(const std::map<std::wstring, int>& pollSeconds) {
    std::lock_guard lock(mutex_);
    batteryPollSecondsMap_ = pollSeconds;
}

void BatteryStatusMonitor::stop() {
    {
        std::lock_guard lock(mutex_);
        if (!running_)
            return;
        stopRequested_ = true;
    }
    wake_.notify_all();
    if (worker_.joinable())
        worker_.join();
    std::lock_guard lock(mutex_);
    running_ = false;
}

bool BatteryStatusMonitor::stopRequested() const {
    std::lock_guard lock(mutex_);
    return stopRequested_;
}

void BatteryStatusMonitor::run(Callback callback) {
    // 与资源监视共享同一个电池采样器；本线程只负责按间隔转发最新样本。
    auto sampler = acquireBatterySampler();
    for (;;) {
        if (stopRequested())
            break;
        std::map<std::wstring, int> pollSeconds;
        {
            std::lock_guard lock(mutex_);
            pollSeconds = batteryPollSecondsMap_;
        }
        sampler->setBatteryPollSeconds(pollSeconds);
        std::vector<BatteryDeviceSample> samples = sampler->sample();
        if (stopRequested())
            break;
        callback(std::move(samples));
        std::unique_lock lock(mutex_);
        if (wake_.wait_for(lock, std::chrono::seconds(intervalSeconds_),
                           [this] { return stopRequested_; }))
            break;
    }
}

} // namespace system_monitor
