#include "monitor/resource_monitor.h"
#include "monitor/process_image_path.h"
#include "monitor/resource_selection.h"

#include <objbase.h>

#include <algorithm>
#include <chrono>
#include <iterator>
#include <cmath>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>

namespace system_monitor {
namespace {

void applyNetworkConnectionInfo(NetworkAdapterSample& adapter,
                                const NetworkConnectionInfo& info) {
    if (!info.available || info.adapterId != adapter.id)
        return;
    adapter.infoAvailable = true;
    adapter.connectionType = info.connectionType;
    adapter.wifi = info.wifi;
    adapter.ssid = info.ssid;
    adapter.wifiStandard = info.wifiStandard;
    adapter.wifiBand = info.wifiBand;
    adapter.wifiChannelWidth = info.wifiChannelWidth;
    adapter.linkRxBitsPerSecond = info.linkRxBitsPerSecond;
    adapter.linkTxBitsPerSecond = info.linkTxBitsPerSecond;
    adapter.ipv6 = info.ipv6;
    adapter.gateway = info.gateway;
    adapter.gatewayRttMs = info.gatewayRttMs;
    adapter.publicIp = info.publicIp;
    adapter.publicRttMs = info.publicRttMs;
    adapter.publicProbeEnabled = info.publicProbeEnabled;
}

const wchar_t* batteryCategoryShortName(const std::wstring& deviceType) {
    if (deviceType == L"mouse")
        return L"鼠标";
    if (deviceType == L"keyboard")
        return L"键盘";
    if (deviceType == L"headset")
        return L"耳机";
    if (deviceType == L"controller")
        return L"手柄";
    if (deviceType == L"bluetooth")
        return L"蓝牙";
    if (deviceType == L"audio")
        return L"音频";
    return L"";
}

} // namespace

ResourceMonitor::ResourceMonitor() = default;

ResourceMonitor::~ResourceMonitor() {
    stop();
}

void ResourceMonitor::start() {
    {
        std::lock_guard lock(mutex_);
        if (running_)
            return;
        stopRequested_ = false;
        selectionDirty_ = false;
        ResourceSnapshot empty;
        empty.revision = snapshot_.revision + 1;
        snapshot_ = std::move(empty);
        running_ = true;
    }

    cpuSampler_.reset();
    gpuSampler_.reset();
    networkSampler_.reset();
    diskSampler_.reset();
    batterySampler_ = acquireBatterySampler();
    processSampler_.reset();
    processGpuSampler_.reset();
    processNetSampler_.reset();
    netInfoSampler_.setPublicProbeEnabled(publicNetworkProbe_.load(std::memory_order_relaxed));
    netInfoSampler_.start();
    haveAppliedSelection_ = false;
    cpuHistory_.clear();
    memoryHistory_.clear();
    gpuHistory_.clear();
    diskHistory_.clear();
    downloadHistory_.clear();
    uploadHistory_.clear();
    batteryHistory_.clear();
    batteryHistories_.clear();
    gpuHistories_.clear();
    diskHistories_.clear();
    downloadHistories_.clear();
    uploadHistories_.clear();

    worker_ = std::thread([this] { run(); });
}

void ResourceMonitor::stop() {
    {
        std::lock_guard lock(mutex_);
        if (!running_)
            return;
        stopRequested_ = true;
    }
    wake_.notify_all();
    if (worker_.joinable())
        worker_.join();
    batterySampler_.reset();
    netInfoSampler_.stop();
    netInfoSampler_.setAdapter(L"");

    std::lock_guard lock(mutex_);
    running_ = false;
}

void ResourceMonitor::setHardwareSelection(const ResourceHardwareSelection& selection) {
    {
        std::lock_guard lock(mutex_);
        if (hardwareSelection_ == selection)
            return;
        hardwareSelection_ = selection;
        selectionDirty_ = true;
    }
    wake_.notify_all();
}

ResourceHardwareSelection ResourceMonitor::hardwareSelection() const {
    std::lock_guard lock(mutex_);
    return hardwareSelection_;
}

void ResourceMonitor::setPublicNetworkProbe(bool enabled) {
    publicNetworkProbe_.store(enabled, std::memory_order_relaxed);
    netInfoSampler_.setPublicProbeEnabled(enabled);
}

void ResourceMonitor::requestNetworkWifiDetails() {
    netInfoSampler_.requestWifiDetails();
}

ResourceSnapshot ResourceMonitor::snapshot() const {
    std::lock_guard lock(mutex_);
    return snapshot_;
}

void ResourceMonitor::run() {
    // SRUM 实时统计需要 COM；工作线程也承担注册失败后的重试。
    const HRESULT comInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    struct ComGuard {
        HRESULT hr;
        ~ComGuard() {
            if (SUCCEEDED(hr))
                CoUninitialize();
        }
    } comGuard{comInit};
    for (;;) {
        ResourceHardwareSelection selection;
        {
            std::lock_guard lock(mutex_);
            selection = hardwareSelection_;
            selectionDirty_ = false;
        }

        ResourceSnapshot next = sample(selection);
        {
            std::lock_guard lock(mutex_);
            next.revision = snapshot_.revision + 1;
            snapshot_ = std::move(next);
        }

        std::unique_lock lock(mutex_);
        if (wake_.wait_for(lock, std::chrono::seconds(1),
                           [this] { return stopRequested_ || selectionDirty_; })) {
            if (stopRequested_)
                break;
        }
    }
}

ResourceSnapshot ResourceMonitor::sample(const ResourceHardwareSelection& selection) {
    if (!haveAppliedSelection_ || !(appliedSelection_ == selection)) {
        // 切换监控硬件后历史曲线不再与旧硬件连续，清空避免图表混用两套数据。
        cpuHistory_.clear();
        memoryHistory_.clear();
        gpuHistory_.clear();
        diskHistory_.clear();
        downloadHistory_.clear();
        uploadHistory_.clear();
        batteryHistory_.clear();
        batteryHistories_.clear();
        appliedSelection_ = selection;
        haveAppliedSelection_ = true;
    }

    ResourceSnapshot result;

    double cpuPercent = 0.0;
    double frequencyGHz = 0.0;
    bool frequencyAvailable = false;
    result.cpuAvailable =
        cpuSampler_.sample(result.cpuDetails, cpuPercent, frequencyGHz, frequencyAvailable);
    result.cpuPercent = cpuPercent;
    result.cpuFrequencyGHz = frequencyGHz;
    result.cpuFrequencyAvailable = frequencyAvailable;

    unsigned memoryLoad = 0;
    bool memoryAvailable = false;
    sampleMemory(result.memoryDetails, memoryLoad, memoryAvailable);
    result.memoryAvailable = memoryAvailable;
    result.memoryPercent = memoryAvailable ? memoryLoad : 0;

    result.gpus = gpuSampler_.sample();
    for (auto& gpu : result.gpus) {
        auto& history = gpuHistories_[gpu.id];
        history.push(gpu.utilizationAvailable
                         ? static_cast<float>(std::clamp(gpu.utilizationPercent, 0.0, 100.0))
                         : 0.0f);
        gpu.utilizationHistory = history;
    }
    for (auto it = gpuHistories_.begin(); it != gpuHistories_.end();) {
        const bool present = std::any_of(result.gpus.begin(), result.gpus.end(),
                                         [&](const GpuAdapterSample& gpu) {
                                             return gpu.id == it->first;
                                         });
        it = present ? std::next(it) : gpuHistories_.erase(it);
    }
    const size_t gpuIndex = selectGpuAdapterIndex(result.gpus, selection.gpu);
    if (gpuIndex != kNoResourceSelection) {
        const auto& gpu = result.gpus[gpuIndex];
        result.selectedGpuId = gpu.id;
        if (gpu.utilizationAvailable) {
            result.gpuAvailable = true;
            result.gpuPercent = std::clamp(gpu.utilizationPercent, 0.0, 100.0);
        }
    }

    // 进程级 Top8：一次系统进程遍历同时喂给 CPU/内存/磁盘列表与 GPU/网络名称映射。
    std::unordered_map<uint32_t, std::wstring> pidNames;
    uint64_t compressedBytes = 0;
    if (processSampler_.sample(result.cpuProcesses, result.memoryProcesses,
                               result.diskProcesses, compressedBytes, pidNames)) {
        result.memoryDetails.compressedBytes = compressedBytes;
    }
    std::unordered_map<std::wstring, std::vector<ProcessUsageSample>> gpuProcessesByAdapter;
    result.gpuProcesses = processGpuSampler_.sample(pidNames, &gpuProcessesByAdapter);
    result.gpuProcessesByAdapter.resize(result.gpus.size());
    for (size_t i = 0; i < result.gpus.size(); ++i) {
        const auto found = gpuProcessesByAdapter.find(result.gpus[i].id);
        if (found != gpuProcessesByAdapter.end())
            result.gpuProcessesByAdapter[i] = found->second;
    }
    result.networkProcesses = processNetSampler_.sample(pidNames);

    // 为五类 Top8 进程解析可执行文件路径（详情页显示进程真实图标），按 PID + 名称缓存，
    // 名称变化视为 PID 复用重新查询，已从列表消失的 PID 清理掉。
    std::set<uint32_t> activeProcessPids;
    const auto attachProcessImages = [&](std::vector<ProcessUsageSample>& processes) {
        for (auto& process : processes) {
            activeProcessPids.insert(process.pid);
            auto found = processImagePaths_.find(process.pid);
            if (found == processImagePaths_.end() || found->second.name != process.name) {
                ProcessImageCacheEntry entry;
                entry.name = process.name;
                entry.path = queryProcessImagePath(process.pid);
                found = processImagePaths_.insert_or_assign(process.pid, std::move(entry)).first;
            }
            process.imagePath = found->second.path;
        }
    };
    attachProcessImages(result.cpuProcesses);
    attachProcessImages(result.memoryProcesses);
    attachProcessImages(result.diskProcesses);
    attachProcessImages(result.gpuProcesses);
    for (auto& processes : result.gpuProcessesByAdapter)
        attachProcessImages(processes);
    attachProcessImages(result.networkProcesses);
    for (auto it = processImagePaths_.begin(); it != processImagePaths_.end();) {
        if (activeProcessPids.count(it->first) == 0)
            it = processImagePaths_.erase(it);
        else
            ++it;
    }

    result.networks = networkSampler_.sample();
    for (auto& adapter : result.networks) {
        auto& down = downloadHistories_[adapter.id];
        auto& up = uploadHistories_[adapter.id];
        down.push(static_cast<float>(static_cast<double>(adapter.downloadBytesPerSecond) /
                                     (1024.0 * 1024.0)));
        up.push(static_cast<float>(static_cast<double>(adapter.uploadBytesPerSecond) /
                                   (1024.0 * 1024.0)));
        adapter.downloadHistory = down;
        adapter.uploadHistory = up;
    }
    for (auto it = downloadHistories_.begin(); it != downloadHistories_.end();) {
        const bool present = std::any_of(result.networks.begin(), result.networks.end(),
                                         [&](const NetworkAdapterSample& adapter) {
                                             return adapter.id == it->first;
                                         });
        if (!present) {
            uploadHistories_.erase(it->first);
            it = downloadHistories_.erase(it);
        } else {
            ++it;
        }
    }
    const size_t networkIndex =
        selectNetworkAdapterIndex(result.networks, selection.network);
    if (networkIndex != kNoResourceSelection) {
        auto& adapter = result.networks[networkIndex];
        result.selectedNetworkId = adapter.id;
        netInfoSampler_.setAdapter(adapter.id);
        applyNetworkConnectionInfo(adapter, netInfoSampler_.latest());
        if (networkSampler_.baselineReady()) {
            result.networkAvailable = true;
            result.downloadBytesPerSecond = adapter.downloadBytesPerSecond;
            result.uploadBytesPerSecond = adapter.uploadBytesPerSecond;
        }
    } else {
        netInfoSampler_.setAdapter(L"");
    }

    result.disks = diskSampler_.sample();
    for (auto& disk : result.disks) {
        auto& history = diskHistories_[disk.id];
        history.push(disk.metricsAvailable
                         ? static_cast<float>(std::clamp(disk.utilizationPercent, 0.0, 100.0))
                         : 0.0f);
        disk.utilizationHistory = history;
    }
    for (auto it = diskHistories_.begin(); it != diskHistories_.end();) {
        const bool present = std::any_of(result.disks.begin(), result.disks.end(),
                                         [&](const DiskDeviceSample& disk) {
                                             return disk.id == it->first;
                                         });
        it = present ? std::next(it) : diskHistories_.erase(it);
    }
    const DiskHeadline disk = computeDiskHeadline(result.disks, selection.disk);
    if (disk.index != kNoResourceSelection) {
        // 无论手动选择还是自动汇总，都记录当前用于任务栏展示的磁盘（自动时为参与汇总的首块盘），
        // 详情页打开时据此自动选中对应页签。
        result.selectedDiskId = result.disks[disk.index].id;
        if (disk.metricsAvailable) {
            result.diskAvailable = true;
            result.diskPercent = std::clamp(disk.utilizationPercent, 0.0, 100.0);
            result.diskReadBytesPerSecond = disk.readBytesPerSecond;
            result.diskWriteBytesPerSecond = disk.writeBytesPerSecond;
        }
    }

    if (batterySampler_) {
        batterySampler_->setBatteryPollSeconds(selection.batteryPollSeconds);
        result.batteries = batterySampler_->sample();
    }
    // 电池按用户多选顺序输出；每个已选项独立维护历史，断开的设备暂不输出。
    result.batterySelected = !selection.batteries.empty();
    for (const auto& optionId : selection.batteries) {
        const size_t batteryIndex = selectBatterySampleIndex(result.batteries, optionId);
        if (batteryIndex == kNoResourceSelection)
            continue;
        const auto& battery = result.batteries[batteryIndex];
        BatteryMetricSample reading;
        reading.id = optionId;
        reading.name = optionId == kSystemBatteryOptionId
                           ? std::wstring(L"电脑电池")
                           : (batteryDeviceDisplayName(battery).empty()
                                  ? battery.id
                                  : batteryDeviceDisplayName(battery));
        // 任务栏短标签只显示设备类型；未知类型用“外设”，不把完整产品名塞进任务栏。
        if (optionId == kSystemBatteryOptionId)
            reading.label = L"电脑";
        else {
            const wchar_t* category = batteryCategoryShortName(battery.deviceType);
            reading.label = category && category[0] != L'\0' ? std::wstring(category)
                                                             : std::wstring(L"外设");
        }
        reading.sample = battery;
        auto& history = batteryHistories_[optionId];
        history.push(battery.percent >= 0 ? static_cast<float>(battery.percent) : 0.0f);
        reading.history = history;
        result.batteryReadings.push_back(std::move(reading));
    }
    if (!result.batteryReadings.empty()) {
        const auto& first = result.batteryReadings.front();
        result.selectedBatteryId = first.id;
        if (first.sample.present && first.sample.percent >= 0) {
            result.batteryAvailable = true;
            result.batteryPercent =
                static_cast<unsigned>(std::clamp(first.sample.percent, 0, 100));
            result.batteryCharging = first.sample.charging;
        }
    }
    // 清理已取消选择的电池历史，避免重新勾选后混入旧曲线。
    for (auto it = batteryHistories_.begin(); it != batteryHistories_.end();) {
        const bool selected = resourceSelectionContains(selection.batteries, it->first);
        it = selected ? std::next(it) : batteryHistories_.erase(it);
    }

    cpuHistory_.push(result.cpuAvailable ? static_cast<float>(result.cpuPercent) : 0.0f);
    memoryHistory_.push(result.memoryAvailable
                            ? static_cast<float>(result.memoryPercent)
                            : 0.0f);
    gpuHistory_.push(result.gpuAvailable ? static_cast<float>(result.gpuPercent) : 0.0f);
    diskHistory_.push(result.diskAvailable ? static_cast<float>(result.diskPercent) : 0.0f);
    downloadHistory_.push(static_cast<float>(
        static_cast<double>(result.downloadBytesPerSecond) / (1024.0 * 1024.0)));
    uploadHistory_.push(static_cast<float>(
        static_cast<double>(result.uploadBytesPerSecond) / (1024.0 * 1024.0)));
    if (!result.batteryReadings.empty())
        batteryHistory_ = result.batteryReadings.front().history;
    else
        batteryHistory_.push(0.0f);
    result.cpuHistory = cpuHistory_;
    result.memoryHistory = memoryHistory_;
    result.gpuHistory = gpuHistory_;
    result.diskHistory = diskHistory_;
    result.downloadHistory = downloadHistory_;
    result.uploadHistory = uploadHistory_;
    result.batteryHistory = batteryHistory_;
    return result;
}

} // namespace system_monitor
