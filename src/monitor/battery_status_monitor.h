#pragma once

#include "monitor/resource_types.h"

#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace system_monitor {

// 低电量提醒专用的后台电池轮询：独立于资源监视与任务栏宿主，
// 固定间隔采样全部已连接电池，回调在采样线程执行，由调用方投递到主线程。
class BatteryStatusMonitor {
public:
    using Callback = std::function<void(std::vector<BatteryDeviceSample>)>;

    explicit BatteryStatusMonitor(int intervalSeconds = 3);
    ~BatteryStatusMonitor();

    BatteryStatusMonitor(const BatteryStatusMonitor&) = delete;
    BatteryStatusMonitor& operator=(const BatteryStatusMonitor&) = delete;

    void start(Callback callback);
    void stop();

private:
    void run(Callback callback);
    bool stopRequested() const;

    int intervalSeconds_ = 3;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::thread worker_;
    bool running_ = false;
    bool stopRequested_ = false;
};

} // namespace system_monitor
