#pragma once

#include "monitor/battery_sampler.h"
#include "monitor/cpu_memory_sampler.h"
#include "monitor/disk_sampler.h"
#include "monitor/gpu_sampler.h"
#include "monitor/net_info_sampler.h"
#include "monitor/network_sampler.h"
#include "monitor/process_gpu_sampler.h"
#include "monitor/process_net_sampler.h"
#include "monitor/process_sampler.h"
#include "monitor/resource_types.h"
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace system_monitor {

// 系统资源采样器。所有系统查询都在独立线程执行，UI 线程只读取最近一次快照。
// 支持多 CPU 分核、多 GPU、多物理网卡、多物理磁盘和多电池设备；全局硬件选择可热更新。
class ResourceMonitor {
public:
    ResourceMonitor();
    ~ResourceMonitor();

    ResourceMonitor(const ResourceMonitor&) = delete;
    ResourceMonitor& operator=(const ResourceMonitor&) = delete;

    void start();
    void stop();
    void setHardwareSelection(const ResourceHardwareSelection& selection);
    ResourceHardwareSelection hardwareSelection() const;
    void setPublicNetworkProbe(bool enabled);
    void requestNetworkWifiDetails();
    ResourceSnapshot snapshot() const;

private:
    void run();
    ResourceSnapshot sample(const ResourceHardwareSelection& selection);

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::thread worker_;
    bool running_ = false;
    bool stopRequested_ = false;
    bool selectionDirty_ = false;
    ResourceHardwareSelection hardwareSelection_;
    ResourceSnapshot snapshot_;

    CpuSampler cpuSampler_;
    GpuSampler gpuSampler_;
    NetworkSampler networkSampler_;
    DiskSampler diskSampler_;
    std::shared_ptr<BatterySampler> batterySampler_;
    ProcessSampler processSampler_;
    ProcessGpuSampler processGpuSampler_;
    ProcessNetSampler processNetSampler_;
    NetInfoSampler netInfoSampler_;
    std::atomic<bool> publicNetworkProbe_{false};

    // 仅采样线程访问。
    ResourceHardwareSelection appliedSelection_;
    bool haveAppliedSelection_ = false;
    ResourceHistory cpuHistory_;
    ResourceHistory memoryHistory_;
    ResourceHistory gpuHistory_;
    ResourceHistory diskHistory_;
    ResourceHistory downloadHistory_;
    ResourceHistory uploadHistory_;
    ResourceHistory batteryHistory_;
    std::map<std::wstring, ResourceHistory> batteryHistories_; // 每个已选电池选项的历史
    // 每个硬件各自的历史曲线：详情弹窗按页签切换数据源时使用，不受任务栏所选硬件影响。
    std::map<std::wstring, ResourceHistory> gpuHistories_;
    std::map<std::wstring, ResourceHistory> diskHistories_;
    std::map<std::wstring, ResourceHistory> downloadHistories_;
    std::map<std::wstring, ResourceHistory> uploadHistories_;
    // 进程图标路径缓存（按 PID，名称变化视为 PID 复用后重新查询）。
    struct ProcessImageCacheEntry {
        std::wstring name;
        std::wstring path;
    };
    std::unordered_map<uint32_t, ProcessImageCacheEntry> processImagePaths_;
};

} // namespace system_monitor
