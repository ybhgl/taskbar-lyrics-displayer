#include "monitor/gpu_sampler.h"
#include "monitor/gpu_instance_name.h"
#include "monitor/gpu_sensors.h"

#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <dxgi.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace system_monitor {
namespace {

constexpr int kGpuReenumerateEveryTicks = 30;

struct CounterItem {
    std::wstring name;
    double value = 0.0;
    bool valid = false;
};

bool readCounterArray(HCOUNTER counter, DWORD format, std::vector<CounterItem>& out) {
    out.clear();
    if (!counter)
        return false;
    DWORD bufferSize = 0;
    DWORD itemCount = 0;
    PDH_STATUS status =
        PdhGetFormattedCounterArrayW(counter, format, &bufferSize, &itemCount, nullptr);
    if (status != PDH_MORE_DATA || bufferSize == 0 || itemCount == 0)
        return false;
    std::vector<std::uint8_t> buffer(bufferSize);
    auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
    status = PdhGetFormattedCounterArrayW(counter, format, &bufferSize, &itemCount, items);
    if (status != ERROR_SUCCESS)
        return false;
    out.reserve(itemCount);
    for (DWORD i = 0; i < itemCount; ++i) {
        CounterItem item;
        item.name = items[i].szName ? items[i].szName : L"";
        const auto& value = items[i].FmtValue;
        // PDH 的 VALID_DATA(0) 与 NEW_DATA(1) 都是有效状态；只认其一会导致
        // 不同权限/采样阶段下计数器整组被丢弃。
        const PDH_STATUS cstatus = value.CStatus;
        if (cstatus == PDH_CSTATUS_VALID_DATA || cstatus == PDH_CSTATUS_NEW_DATA) {
            if (format == PDH_FMT_LARGE) {
                item.value = static_cast<double>(value.largeValue);
                item.valid = true;
            } else if (std::isfinite(value.doubleValue)) {
                item.value = value.doubleValue;
                item.valid = true;
            }
        }
        out.push_back(std::move(item));
    }
    return true;
}

struct Adapter {
    GpuAdapterSample info;
    LUID luid{};
    uint32_t vendorId = 0;
    uint32_t vendorOrdinal = 0;
};

} // namespace

struct GpuSampler::Impl {
    std::vector<Adapter> adapters;
    int ticksSinceEnumerate = kGpuReenumerateEveryTicks;

    HQUERY query = nullptr;
    HCOUNTER engineUsage = nullptr;
    HCOUNTER dedicatedUsage = nullptr;
    HCOUNTER sharedUsage = nullptr;
    bool queryOpened = false;
    bool queryPrimed = false;
    std::set<std::wstring> matchedAdapterIds;
    GpuSensorProvider sensors;

    void closeQuery() {
        if (query) {
            PdhCloseQuery(query);
            query = nullptr;
            engineUsage = nullptr;
            dedicatedUsage = nullptr;
            sharedUsage = nullptr;
        }
        queryOpened = false;
        queryPrimed = false;
    }

    void openQuery() {
        if (queryOpened)
            return;
        queryOpened = true;
        if (PdhOpenQueryW(nullptr, 0, &query) != ERROR_SUCCESS) {
            query = nullptr;
            return;
        }
        PdhAddEnglishCounterW(query, L"\\GPU Engine(*)\\Utilization Percentage", 0, &engineUsage);
        PdhAddEnglishCounterW(query, L"\\GPU Adapter Memory(*)\\Dedicated Usage", 0,
                              &dedicatedUsage);
        PdhAddEnglishCounterW(query, L"\\GPU Adapter Memory(*)\\Shared Usage", 0, &sharedUsage);
        PdhCollectQueryData(query);
    }

    void enumerate() {
        adapters.clear();
        sensors.reset();
        IDXGIFactory1* factory = nullptr;
        if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1),
                                      reinterpret_cast<void**>(&factory))) ||
            !factory)
            return;
        for (UINT index = 0;; ++index) {
            IDXGIAdapter1* adapter = nullptr;
            if (FAILED(factory->EnumAdapters1(index, &adapter)) || !adapter)
                break;
            DXGI_ADAPTER_DESC1 desc{};
            const HRESULT descResult = adapter->GetDesc1(&desc);
            adapter->Release();
            if (FAILED(descResult))
                continue;
            if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0 || desc.Description[0] == L'\0')
                continue;
            Adapter entry;
            entry.info.id = formatGpuLuidId(desc.AdapterLuid.LowPart, desc.AdapterLuid.HighPart);
            const bool duplicate = std::any_of(
                adapters.begin(), adapters.end(),
                [&](const Adapter& existing) { return existing.info.id == entry.info.id; });
            if (duplicate)
                continue;
            entry.info.name = desc.Description;
            entry.info.dedicatedTotalBytes = desc.DedicatedVideoMemory;
            entry.info.sharedTotalBytes = desc.SharedSystemMemory;
            entry.luid = desc.AdapterLuid;
            entry.vendorId = desc.VendorId;
            entry.vendorOrdinal = static_cast<uint32_t>(std::count_if(
                adapters.begin(), adapters.end(),
                [&](const Adapter& existing) { return existing.vendorId == desc.VendorId; }));
            adapters.push_back(std::move(entry));
        }
        factory->Release();
    }

    void readMemory() {
        for (auto& adapter : adapters) {
            adapter.info.dedicatedUsedBytes = 0;
            adapter.info.sharedUsedBytes = 0;
        }
        if (!query)
            return;
        std::vector<CounterItem> items;
        const auto apply = [&](HCOUNTER counter, bool dedicated) {
            if (!counter || !readCounterArray(counter, PDH_FMT_LARGE, items))
                return;
            for (const auto& item : items) {
                if (!item.valid)
                    continue;
                // 显存实例名没有 eng 字段，使用通用 LUID 解析。
                uint32_t luidLow = 0;
                uint32_t luidHigh = 0;
                unsigned physicalIndex = 0;
                if (!parseGpuLuidInstance(item.name, luidLow, luidHigh, physicalIndex))
                    continue;
                const std::wstring id = formatGpuLuidId(luidLow, luidHigh);
                const auto found = std::find_if(
                    adapters.begin(), adapters.end(),
                    [&](const Adapter& adapter) { return adapter.info.id == id; });
                if (found == adapters.end())
                    continue;
                matchedAdapterIds.insert(id);
                const uint64_t bytes =
                    item.value > 0.0 ? static_cast<uint64_t>(item.value) : 0;
                if (dedicated)
                    found->info.dedicatedUsedBytes += bytes;
                else
                    found->info.sharedUsedBytes += bytes;
            }
        };
        apply(dedicatedUsage, true);
        apply(sharedUsage, false);
    }

    void readUtilization(bool canRead) {
        for (auto& adapter : adapters)
            adapter.info.utilizationAvailable = false;
        if (!canRead || !engineUsage)
            return;
        std::vector<CounterItem> items;
        if (!readCounterArray(engineUsage, PDH_FMT_DOUBLE, items))
            return;

        // 同一引擎的多个进程条目求和，适配器取所有引擎中的最大值（任务管理器口径）。
        std::map<std::wstring, double> engineTotals;
        for (const auto& item : items) {
            if (!item.valid)
                continue;
            ParsedGpuEngineInstance parsed;
            if (!parseGpuEngineInstance(item.name, parsed))
                continue;
            const std::wstring adapterId = formatGpuLuidId(parsed.luidLow, parsed.luidHigh);
            if (std::none_of(adapters.begin(), adapters.end(), [&](const Adapter& adapter) {
                    return adapter.info.id == adapterId;
                }))
                continue;
            matchedAdapterIds.insert(adapterId);
            engineTotals[adapterId + L"|" + parsed.engineKey] += std::max(0.0, item.value);
        }
        for (auto& adapter : adapters) {
            double maximum = 0.0;
            bool found = false;
            const std::wstring prefix = adapter.info.id + L"|";
            for (const auto& [key, value] : engineTotals) {
                if (key.rfind(prefix, 0) != 0)
                    continue;
                maximum = found ? std::max(maximum, value) : value;
                found = true;
            }
            if (found) {
                adapter.info.utilizationPercent = std::clamp(maximum, 0.0, 100.0);
                adapter.info.utilizationAvailable = true;
            }
        }
    }
};

GpuSampler::GpuSampler() : impl_(std::make_unique<Impl>()) {}
GpuSampler::~GpuSampler() {
    if (impl_)
        impl_->closeQuery();
}

void GpuSampler::reset() {
    impl_->adapters.clear();
    impl_->ticksSinceEnumerate = kGpuReenumerateEveryTicks;
    impl_->queryPrimed = false;
    impl_->matchedAdapterIds.clear();
    if (impl_->query)
        PdhCollectQueryData(impl_->query);
}

std::vector<GpuAdapterSample> GpuSampler::sample() {
    if (++impl_->ticksSinceEnumerate >= kGpuReenumerateEveryTicks) {
        impl_->enumerate();
        impl_->ticksSinceEnumerate = 0;
    }

    impl_->openQuery();
    bool canRead = false;
    if (impl_->query) {
        if (PdhCollectQueryData(impl_->query) == ERROR_SUCCESS) {
            if (!impl_->queryPrimed)
                impl_->queryPrimed = true;
            else
                canRead = true;
        }
    }
    impl_->readUtilization(canRead);
    if (canRead)
        impl_->readMemory();
    // DXGI 在部分笔记本/混合显卡环境会枚举出同一硬件的重复幽灵适配器；
    // PDH 有可用 GPU 数据时仅保留 LUID 实际匹配的适配器，避免重复条目与错误选择。
    if (!impl_->matchedAdapterIds.empty()) {
        impl_->adapters.erase(
            std::remove_if(impl_->adapters.begin(), impl_->adapters.end(),
                           [&](const Adapter& adapter) {
                               return impl_->matchedAdapterIds.count(adapter.info.id) == 0;
                           }),
            impl_->adapters.end());
    }

    // 驱动传感器（温度/频率/功耗）：DXCore 覆盖全部厂商，NVIDIA 另经 NVML 补齐功耗。
    for (auto& adapter : impl_->adapters) {
        const GpuSensorReading reading =
            impl_->sensors.query(adapter.luid, adapter.vendorId, adapter.vendorOrdinal);
        adapter.info.temperatureCelsius = reading.temperatureCelsius;
        adapter.info.coreClockMHz = reading.coreClockMHz;
        adapter.info.memoryClockMHz = reading.memoryClockMHz;
        adapter.info.powerWatts = reading.powerWatts;
        adapter.info.powerLimitWatts = reading.powerLimitWatts;
        adapter.info.voltageMillivolts = reading.voltageMillivolts;
    }

    std::vector<GpuAdapterSample> result;
    result.reserve(impl_->adapters.size());
    for (const auto& adapter : impl_->adapters)
        result.push_back(adapter.info);
    return result;
}

} // namespace system_monitor
