#pragma once

#include "model/display_types.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace system_monitor {

inline constexpr size_t kResourceHistoryCapacity = 60;

// 最近若干个采样点的历史值，按时间从旧到新保存，供详情弹窗图表使用。
struct ResourceHistory {
    std::array<float, kResourceHistoryCapacity> values{};
    size_t count = 0;

    void clear() {
        values.fill(0.0f);
        count = 0;
    }
    void push(float value) {
        if (count < kResourceHistoryCapacity) {
            values[count++] = value;
            return;
        }
        for (size_t i = 1; i < kResourceHistoryCapacity; ++i)
            values[i - 1] = values[i];
        values[kResourceHistoryCapacity - 1] = value;
    }
};

struct CpuDetails {
    uint32_t logicalProcessors = 0;
    uint32_t physicalCores = 0;
    double baseFrequencyGHz = 0.0;
    double frequencyGHz = 0.0;
    bool frequencyAvailable = false;
    uint32_t processCount = 0;
    uint32_t threadCount = 0;
    uint32_t handleCount = 0;
    uint64_t uptimeSeconds = 0;
    std::vector<double> corePercent;
};

struct MemoryDetails {
    uint32_t loadPercent = 0;
    uint64_t totalBytes = 0;
    uint64_t availableBytes = 0;
    uint64_t usedBytes = 0;
    uint64_t committedBytes = 0;
    uint64_t commitLimitBytes = 0;
    uint64_t cachedBytes = 0;
    uint64_t pagedPoolBytes = 0;
    uint64_t nonPagedBytes = 0;
    uint64_t compressedBytes = 0; // Memory Compression 进程私有工作集
    uint64_t modifiedBytes = 0;   // 已修改页面链表
    uint64_t standbyBytes = 0;    // 备用（待命）缓存
};

struct GpuAdapterSample {
    std::wstring id;   // 基于适配器 LUID 的稳定 ID
    std::wstring name; // 适配器描述
    double utilizationPercent = 0.0;
    bool utilizationAvailable = false;
    uint64_t dedicatedUsedBytes = 0;
    uint64_t dedicatedTotalBytes = 0;
    uint64_t sharedUsedBytes = 0;
    uint64_t sharedTotalBytes = 0;
    double temperatureCelsius = -1.0; // < 0 表示驱动不支持
    double coreClockMHz = -1.0;       // < 0 表示驱动不支持
    double memoryClockMHz = -1.0;     // < 0 表示驱动不支持
    double powerWatts = -1.0;         // < 0 表示驱动不支持
    double powerLimitWatts = -1.0;    // < 0 表示驱动不支持
    double voltageMillivolts = -1.0;  // < 0 表示驱动不支持
    ResourceHistory utilizationHistory; // 该适配器自己的利用率曲线（详情页按页签切换）
};

struct NetworkAdapterSample {
    std::wstring id; // 接口 GUID 字符串
    std::wstring name;
    std::wstring description;
    std::wstring ipv4;
    bool connected = false;
    bool physical = false;
    bool isDefaultRoute = false;
    uint64_t downloadBytesPerSecond = 0;
    uint64_t uploadBytesPerSecond = 0;
    uint64_t linkSpeedBitsPerSecond = 0;
    uint64_t totalReceivedBytes = 0;
    uint64_t totalSentBytes = 0;

    // 连接详情：仅当前选中的网卡填充；Wi-Fi 信息在打开网络详情时按需查询。
    std::wstring ipv6;
    std::wstring gateway;
    std::wstring connectionType; // “WLAN” / “有线”等
    bool infoAvailable = false;
    bool wifi = false;
    std::wstring ssid;
    std::wstring wifiStandard;
    std::wstring wifiBand;
    std::wstring wifiChannelWidth;
    uint64_t linkRxBitsPerSecond = 0;
    uint64_t linkTxBitsPerSecond = 0;
    long long gatewayRttMs = -1; // < 0 无结果
    std::wstring publicIp;
    long long publicRttMs = -1; // < 0 无结果
    bool publicProbeEnabled = false;
    // 该网卡自己的吞吐曲线（MB/s），供详情页切换网卡页签时使用。
    ResourceHistory downloadHistory;
    ResourceHistory uploadHistory;
};

// 进程占用条目：五个详情列表各取所需的字段。
struct ProcessUsageSample {
    std::wstring name;
    std::wstring imagePath; // 进程可执行文件路径，用于详情列表显示真实图标（无权限时为空）
    uint32_t pid = 0;
    double cpuPercent = 0.0;
    uint64_t privateWorkingSetBytes = 0;
    uint64_t diskReadBytesPerSecond = 0;
    uint64_t diskWriteBytesPerSecond = 0;
    double gpuPercent = 0.0;
    std::wstring gpuEngineName;
    uint64_t networkUpBytesPerSecond = 0;
    uint64_t networkDownBytesPerSecond = 0;
};

enum class DiskMediaKind {
    Unknown,
    Ssd,
    Hdd,
    Usb,
    Sd,
    Scm,
};

struct DiskDeviceSample {
    std::wstring id; // "disk0"
    std::wstring name;
    std::wstring driveLetters; // "C: D:"
    uint32_t index = 0;
    DiskMediaKind kind = DiskMediaKind::Unknown;
    uint64_t sizeBytes = 0;
    double utilizationPercent = 0.0;
    uint64_t readBytesPerSecond = 0;
    uint64_t writeBytesPerSecond = 0;
    double responseTimeMs = 0.0;
    bool metricsAvailable = false;
    ResourceHistory utilizationHistory; // 该磁盘自己的利用率曲线（详情页按页签切换）
};

enum class BatteryDeviceKind {
    System,
    External,
    Unknown,
};

struct BatteryDeviceSample {
    std::wstring id;
    std::wstring name;
    std::wstring brand; // 制造商/品牌（如 VGN、Logitech）；未知为空
    BatteryDeviceKind kind = BatteryDeviceKind::Unknown;
    bool present = true;
    int percent = -1; // -1 未知
    bool charging = false;
    bool acConnected = false;
    uint64_t designedCapacityMWh = 0;
    uint64_t fullChargedCapacityMWh = 0;
    uint64_t remainingCapacityMWh = 0;
    uint32_t cycleCount = 0;
    std::wstring deviceType; // 设备表分类：mouse/keyboard/headset/controller 等，空为未知
    int voltageMv = 0;       // 设备上报电压（毫伏），0 为未知
    bool chargingKnown = false; // 设备是否明确提供充电状态
    int64_t lastUpdatedUnixMs = 0; // 最近一次成功刷新电量数据的 UTC 毫秒时间戳
    bool operator==(const BatteryDeviceSample&) const = default;
};

// 设备展示名：品牌 + 型号（型号已以品牌开头时不重复），用于详情/悬停/设置列表。
inline std::wstring batteryDeviceDisplayName(const BatteryDeviceSample& battery) {
    if (battery.name.empty())
        return battery.brand;
    if (battery.brand.empty())
        return battery.name;
    if (battery.name.size() >= battery.brand.size()) {
        bool prefixed = true;
        for (size_t i = 0; i < battery.brand.size(); ++i) {
            wchar_t a = battery.name[i];
            wchar_t b = battery.brand[i];
            if (a >= L'A' && a <= L'Z')
                a = static_cast<wchar_t>(a - L'A' + L'a');
            if (b >= L'A' && b <= L'Z')
                b = static_cast<wchar_t>(b - L'A' + L'a');
            if (a != b) {
                prefixed = false;
                break;
            }
        }
        if (prefixed)
            return battery.name;
    }
    return battery.brand + L" " + battery.name;
}

// 按用户多选顺序输出的单个电池监控项（电脑电池用固定选项 ID，外设用设备稳定 ID）。
struct BatteryMetricSample {
    std::wstring id;    // 选项 ID（kSystemBatteryOptionId 或外设 ID）
    std::wstring name;  // 显示名称（电脑电池固定为“电脑电池”）
    std::wstring label; // 任务栏/悬停使用的短标签
    BatteryDeviceSample sample;
    ResourceHistory history;
};

struct ResourceSnapshot {
    // 任务栏资源区使用的汇总量，选择硬件后取所选硬件的值；自动规则见 resource_selection.h。
    bool cpuAvailable = false;
    bool memoryAvailable = false;
    bool networkAvailable = false;
    bool gpuAvailable = false;
    bool diskAvailable = false;
    bool batteryAvailable = false;
    bool batterySelected = false; // 用户是否勾选了至少一个电池选项（全不选时整项隐藏）
    bool cpuFrequencyAvailable = false;
    double cpuPercent = 0.0;
    double gpuPercent = 0.0;
    double diskPercent = 0.0;
    unsigned memoryPercent = 0;
    uint64_t downloadBytesPerSecond = 0;
    uint64_t uploadBytesPerSecond = 0;
    uint64_t diskReadBytesPerSecond = 0;
    uint64_t diskWriteBytesPerSecond = 0;
    unsigned batteryPercent = 0;
    bool batteryCharging = false;
    double cpuFrequencyGHz = 0.0;
    uint64_t revision = 0;

    // 详情与悬停全信息面板使用的多硬件数据。
    CpuDetails cpuDetails;
    MemoryDetails memoryDetails;
    std::vector<GpuAdapterSample> gpus;
    std::vector<NetworkAdapterSample> networks;
    std::vector<DiskDeviceSample> disks;
    std::vector<BatteryDeviceSample> batteries;
    std::vector<BatteryMetricSample> batteryReadings; // 按多选顺序过滤并附带历史
    std::vector<ProcessUsageSample> cpuProcesses;
    std::vector<ProcessUsageSample> memoryProcesses;
    std::vector<ProcessUsageSample> diskProcesses;
    std::vector<ProcessUsageSample> gpuProcesses;
    // 与 gpus 一一对应的按适配器 GPU 进程 Top8，详情页切换显卡页签时使用。
    std::vector<std::vector<ProcessUsageSample>> gpuProcessesByAdapter;
    std::vector<ProcessUsageSample> networkProcesses;
    std::wstring selectedGpuId;
    std::wstring selectedNetworkId;
    std::wstring selectedDiskId;
    std::wstring selectedBatteryId;

    // 历史曲线：CPU/内存/GPU/磁盘为利用率百分比，网络为 MB/s。
    ResourceHistory cpuHistory;
    ResourceHistory memoryHistory;
    ResourceHistory gpuHistory;
    ResourceHistory diskHistory;
    ResourceHistory downloadHistory;
    ResourceHistory uploadHistory;
    ResourceHistory batteryHistory; // 所选电池电量百分比
};

} // namespace system_monitor
