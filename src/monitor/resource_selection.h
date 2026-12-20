#pragma once

#include "monitor/resource_types.h"
#include <algorithm>
#include <limits>

namespace system_monitor {

inline constexpr size_t kNoResourceSelection = std::numeric_limits<size_t>::max();

// 以下索引函数返回 kNoResourceSelection 表示列表为空；传入 ID 为空表示自动，
// 指定的硬件不存在时回退自动结果，配置本身保留以便设备重新出现后恢复。

inline size_t selectGpuAdapterIndex(const std::vector<GpuAdapterSample>& gpus,
                                    const std::wstring& selectedId) {
    if (gpus.empty())
        return kNoResourceSelection;
    if (!selectedId.empty()) {
        for (size_t i = 0; i < gpus.size(); ++i) {
            if (gpus[i].id == selectedId)
                return i;
        }
    }
    size_t best = 0;
    for (size_t i = 1; i < gpus.size(); ++i) {
        if (gpus[i].utilizationPercent > gpus[best].utilizationPercent)
            best = i;
    }
    return best;
}

inline size_t selectNetworkAdapterIndex(const std::vector<NetworkAdapterSample>& adapters,
                                        const std::wstring& selectedId) {
    if (adapters.empty())
        return kNoResourceSelection;
    if (!selectedId.empty()) {
        for (size_t i = 0; i < adapters.size(); ++i) {
            if (adapters[i].id == selectedId && adapters[i].connected)
                return i;
        }
    }
    // 自动：默认出口为已连接物理网卡时优先，否则取累计流量最大的物理网卡，再退回首个可用接口。
    for (size_t i = 0; i < adapters.size(); ++i) {
        if (adapters[i].connected && adapters[i].physical && adapters[i].isDefaultRoute)
            return i;
    }
    size_t bestPhysical = kNoResourceSelection;
    uint64_t bestTraffic = 0;
    for (size_t i = 0; i < adapters.size(); ++i) {
        if (!adapters[i].connected || !adapters[i].physical)
            continue;
        const uint64_t traffic = adapters[i].totalReceivedBytes + adapters[i].totalSentBytes;
        if (bestPhysical == kNoResourceSelection || traffic > bestTraffic) {
            bestPhysical = i;
            bestTraffic = traffic;
        }
    }
    if (bestPhysical != kNoResourceSelection)
        return bestPhysical;
    for (size_t i = 0; i < adapters.size(); ++i) {
        if (adapters[i].connected)
            return i;
    }
    return 0;
}

struct DiskHeadline {
    double utilizationPercent = 0.0;
    uint64_t readBytesPerSecond = 0;
    uint64_t writeBytesPerSecond = 0;
    size_t index = kNoResourceSelection;
    bool metricsAvailable = false;
};

// 自动（selectedId 为空）取全部物理磁盘的平均利用率与平均读写速度；
// 指定磁盘存在时取该盘，缺失时回退自动平均。
inline DiskHeadline computeDiskHeadline(const std::vector<DiskDeviceSample>& disks,
                                        const std::wstring& selectedId) {
    DiskHeadline result;
    if (disks.empty())
        return result;
    if (!selectedId.empty()) {
        for (size_t i = 0; i < disks.size(); ++i) {
            if (disks[i].id == selectedId) {
                result.index = i;
                result.utilizationPercent = std::clamp(disks[i].utilizationPercent, 0.0, 100.0);
                result.readBytesPerSecond = disks[i].readBytesPerSecond;
                result.writeBytesPerSecond = disks[i].writeBytesPerSecond;
                result.metricsAvailable = disks[i].metricsAvailable;
                return result;
            }
        }
    }
    double utilSum = 0.0;
    long double readSum = 0.0L;
    long double writeSum = 0.0L;
    size_t counted = 0;
    for (size_t i = 0; i < disks.size(); ++i) {
        if (!disks[i].metricsAvailable)
            continue;
        utilSum += std::clamp(disks[i].utilizationPercent, 0.0, 100.0);
        readSum += static_cast<long double>(disks[i].readBytesPerSecond);
        writeSum += static_cast<long double>(disks[i].writeBytesPerSecond);
        ++counted;
        if (result.index == kNoResourceSelection)
            result.index = i;
    }
    if (counted == 0)
        return result;
    result.utilizationPercent = utilSum / static_cast<double>(counted);
    result.readBytesPerSecond = static_cast<uint64_t>(readSum / static_cast<long double>(counted));
    result.writeBytesPerSecond = static_cast<uint64_t>(writeSum / static_cast<long double>(counted));
    result.metricsAvailable = true;
    return result;
}

// 电池选项 ID → 当前电池样本索引：固定选项“电脑电池”优先匹配带有效电量的本体电池，
// 外设选项按设备稳定 ID 精确匹配。未连接/不存在返回 kNoResourceSelection。
inline size_t selectBatterySampleIndex(const std::vector<BatteryDeviceSample>& batteries,
                                       const std::wstring& optionId) {
    if (batteries.empty() || optionId.empty())
        return kNoResourceSelection;
    if (optionId == kSystemBatteryOptionId) {
        for (size_t i = 0; i < batteries.size(); ++i) {
            if (batteries[i].present && batteries[i].kind == BatteryDeviceKind::System &&
                batteries[i].percent >= 0)
                return i;
        }
        for (size_t i = 0; i < batteries.size(); ++i) {
            if (batteries[i].present && batteries[i].kind == BatteryDeviceKind::System)
                return i;
        }
        return kNoResourceSelection;
    }
    for (size_t i = 0; i < batteries.size(); ++i) {
        if (batteries[i].id == optionId && batteries[i].present)
            return i;
    }
    return kNoResourceSelection;
}

// 兼容旧单选用例：空 ID 等价于选择“电脑电池”。
inline size_t selectBatteryIndex(const std::vector<BatteryDeviceSample>& batteries,
                                 const std::wstring& selectedId) {
    return selectBatterySampleIndex(batteries, selectedId.empty() ? kSystemBatteryOptionId
                                                                  : selectedId);
}

} // namespace system_monitor
