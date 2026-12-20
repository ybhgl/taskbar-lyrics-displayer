#pragma once

#include <windows.h>

#include <cstdint>
#include <memory>

namespace system_monitor {

// 单个 GPU 的扩展传感器读数；-1 表示驱动不支持或接口不可用。
struct GpuSensorReading {
    double temperatureCelsius = -1.0;
    double coreClockMHz = -1.0;
    double memoryClockMHz = -1.0;
    double powerWatts = -1.0;
    double powerLimitWatts = -1.0;
    double voltageMillivolts = -1.0;
};

// 逐适配器读取 GPU 传感器：DXCore 提供跨厂商温度与引擎/显存频率（无需管理员），
// NVIDIA 经 NVML 补充温度、频率、功耗与功耗上限，Intel 经 IGCL（ControlLib.dll）
// 补充温度、频率、功耗、功耗上限与电压，AMD 经 ADLX（amdadlx64.dll）补充温度、频率、
// 功耗与电压。系统库均按需动态加载，任何接口缺失或单项查询失败只让对应字段保持不可用，
// 不影响 PDH/DXGI 主数据。
class GpuSensorProvider {
public:
    GpuSensorProvider();
    ~GpuSensorProvider();

    GpuSensorProvider(const GpuSensorProvider&) = delete;
    GpuSensorProvider& operator=(const GpuSensorProvider&) = delete;

    // 丢弃已加载的厂商设备句柄缓存（适配器列表重新枚举时调用）。
    void reset();

    // luid 为 DXGI 适配器 LUID；vendorId 为 DXGI_ADAPTER_DESC1::VendorId；
    // vendorOrdinal 为该厂商在 DXGI 枚举中的序号（NVML 按序匹配同厂商适配器）。
    GpuSensorReading query(const LUID& luid, uint32_t vendorId, uint32_t vendorOrdinal);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace system_monitor
