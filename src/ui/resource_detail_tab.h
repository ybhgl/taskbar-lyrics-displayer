#pragma once

#include "model/display_types.h"
#include "monitor/resource_types.h"

#include <cstddef>
#include <limits>
#include <string>
#include <vector>

// 资源监视详情弹窗的页签类型与初始页签解析（纯逻辑，便于单测）。
namespace resource_detail_ui {

enum class DetailKind {
    Cpu,
    Memory,
    Gpu,
    Disk,
    Network,
    Battery,
};

inline DetailKind detailKindForMetric(DockResourceMetric metric) {
    switch (metric) {
    case DockResourceMetric::Cpu:
    case DockResourceMetric::CpuFrequency:
        return DetailKind::Cpu;
    case DockResourceMetric::Memory:
        return DetailKind::Memory;
    case DockResourceMetric::Gpu:
        return DetailKind::Gpu;
    case DockResourceMetric::Disk:
        return DetailKind::Disk;
    case DockResourceMetric::Upload:
    case DockResourceMetric::Download:
        return DetailKind::Network;
    case DockResourceMetric::Battery:
        return DetailKind::Battery;
    }
    return DetailKind::Cpu;
}

namespace detail {

inline constexpr size_t kNoTab = std::numeric_limits<size_t>::max();

inline size_t resolveIndex(const std::vector<std::wstring>& ids,
                           const std::wstring& preferredId, const std::wstring& manualId,
                           const std::wstring& displayedId) {
    for (const std::wstring* candidate : {&preferredId, &manualId, &displayedId}) {
        if (candidate->empty())
            continue;
        for (size_t i = 0; i < ids.size(); ++i) {
            if (ids[i] == *candidate)
                return i;
        }
    }
    return kNoTab;
}

} // namespace detail

// 打开详情页时的初始页签：优先选中用户在任务栏点击的那一格对应的设备（preferredId），
// 其次手动选择的设备，再到快照中实际展示的设备，最后回退第一个页签。
inline size_t initialTabFor(DetailKind kind, const system_monitor::ResourceSnapshot& snapshot,
                            const ResourceHardwareSelection& selection,
                            const std::wstring& preferredId) {
    switch (kind) {
    case DetailKind::Gpu: {
        std::vector<std::wstring> ids;
        ids.reserve(snapshot.gpus.size());
        for (const auto& gpu : snapshot.gpus)
            ids.push_back(gpu.id);
        const size_t index =
            detail::resolveIndex(ids, preferredId, selection.gpu, snapshot.selectedGpuId);
        return index == detail::kNoTab ? 0 : index;
    }
    case DetailKind::Disk: {
        std::vector<std::wstring> ids;
        ids.reserve(snapshot.disks.size());
        for (const auto& disk : snapshot.disks)
            ids.push_back(disk.id);
        const size_t index =
            detail::resolveIndex(ids, preferredId, selection.disk, snapshot.selectedDiskId);
        return index == detail::kNoTab ? 0 : index;
    }
    case DetailKind::Network: {
        std::vector<std::wstring> ids;
        ids.reserve(snapshot.networks.size());
        for (const auto& adapter : snapshot.networks)
            ids.push_back(adapter.id);
        const size_t index = detail::resolveIndex(ids, preferredId, selection.network,
                                                  snapshot.selectedNetworkId);
        return index == detail::kNoTab ? 0 : index;
    }
    case DetailKind::Battery: {
        // 电池页签与 snapshot.batteryReadings 一一对应；点击任务栏某电池格时 preferredId 为其选项 ID。
        std::vector<std::wstring> ids;
        ids.reserve(snapshot.batteryReadings.size());
        for (const auto& reading : snapshot.batteryReadings)
            ids.push_back(reading.id);
        const std::wstring manualId =
            selection.batteries.empty() ? std::wstring() : selection.batteries.front();
        const size_t index =
            detail::resolveIndex(ids, preferredId, manualId, snapshot.selectedBatteryId);
        return index == detail::kNoTab ? 0 : index;
    }
    default:
        return 0;
    }
}

} // namespace resource_detail_ui
