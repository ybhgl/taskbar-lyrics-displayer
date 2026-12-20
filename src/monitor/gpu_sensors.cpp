#include "monitor/gpu_sensors.h"

#include "adlx/ADLX.h"
#include "adlx/IPerformanceMonitoring.h"
#include "igcl/igcl_api.h"

#include <dxcore_interface.h>
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <string>
#include <vector>

namespace system_monitor {
namespace {

constexpr uint32_t kVendorIntel = 0x8086;
constexpr uint32_t kVendorNvidia = 0x10DE;
constexpr uint32_t kVendorAmd = 0x1002;
constexpr uint32_t kMaxDxCoreEngines = 16;

using DXCoreCreateAdapterFactoryFn = HRESULT(WINAPI*)(REFIID, void**);

bool sameLuid(const LUID& a, const LUID& b) {
    return a.LowPart == b.LowPart && a.HighPart == b.HighPart;
}

// NVML 返回值：0 表示 NVML_SUCCESS。
struct NvmlApi {
    HMODULE module = nullptr;
    int (*init)() = nullptr;
    int (*shutdown)() = nullptr;
    int (*getCount)(unsigned int*) = nullptr;
    int (*getHandle)(unsigned int, void**) = nullptr;
    int (*getTemperature)(void*, int, unsigned int*) = nullptr;
    int (*getClockInfo)(void*, int, unsigned int*) = nullptr;
    int (*getPowerUsage)(void*, unsigned int*) = nullptr;
    int (*getPowerLimit)(void*, unsigned int*) = nullptr;
    int (*getEnforcedPowerLimit)(void*, unsigned int*) = nullptr;
    int (*getDefaultPowerLimit)(void*, unsigned int*) = nullptr;
    bool tried = false;
    bool initialized = false;
    unsigned int deviceCount = 0;

    template <typename T>
    static T resolve(HMODULE module, const char* name) {
        return reinterpret_cast<T>(GetProcAddress(module, name));
    }

    bool ensure() {
        if (tried)
            return initialized;
        tried = true;
        module = LoadLibraryW(L"nvml.dll");
        if (!module)
            return false;
        init = resolve<decltype(init)>(module, "nvmlInit_v2");
        shutdown = resolve<decltype(shutdown)>(module, "nvmlShutdown");
        getCount = resolve<decltype(getCount)>(module, "nvmlDeviceGetCount_v2");
        getHandle = resolve<decltype(getHandle)>(module, "nvmlDeviceGetHandleByIndex_v2");
        getTemperature = resolve<decltype(getTemperature)>(module, "nvmlDeviceGetTemperature");
        getClockInfo = resolve<decltype(getClockInfo)>(module, "nvmlDeviceGetClockInfo");
        getPowerUsage = resolve<decltype(getPowerUsage)>(module, "nvmlDeviceGetPowerUsage");
        getPowerLimit =
            resolve<decltype(getPowerLimit)>(module, "nvmlDeviceGetPowerManagementLimit");
        getEnforcedPowerLimit = resolve<decltype(getEnforcedPowerLimit)>(
            module, "nvmlDeviceGetEnforcedPowerLimit");
        getDefaultPowerLimit = resolve<decltype(getDefaultPowerLimit)>(
            module, "nvmlDeviceGetPowerManagementDefaultLimit");
        if (!init || !getCount || !getHandle || init() != 0) {
            release();
            return false;
        }
        initialized = true;
        if (getCount(&deviceCount) != 0)
            deviceCount = 0;
        return true;
    }

    void release() {
        if (initialized && shutdown)
            shutdown();
        initialized = false;
        if (module) {
            FreeLibrary(module);
            module = nullptr;
        }
        deviceCount = 0;
    }
};

// Intel IGCL（ControlLib.dll）：温度/频率/电压直接读遥测快照，功耗由能量计数器差分折算。
struct IgclApi {
    using InitFn = ctl_result_t(CTL_APICALL*)(ctl_init_args_t*, ctl_api_handle_t*);
    using CloseFn = ctl_result_t(CTL_APICALL*)(ctl_api_handle_t);
    using EnumerateFn = ctl_result_t(CTL_APICALL*)(ctl_api_handle_t, uint32_t*,
                                                   ctl_device_adapter_handle_t*);
    using PropertiesFn = ctl_result_t(CTL_APICALL*)(ctl_device_adapter_handle_t,
                                                    ctl_device_adapter_properties_t*);
    using TelemetryFn = ctl_result_t(CTL_APICALL*)(ctl_device_adapter_handle_t,
                                                   ctl_power_telemetry_t*);
    using PowerLimitFn = ctl_result_t(CTL_APICALL*)(ctl_device_adapter_handle_t, double*);

    struct Device {
        LUID luid{};
        ctl_device_adapter_handle_t handle = nullptr;
        double lastEnergy = -1.0;
        double lastTimestamp = -1.0;
        double lastWatts = -1.0;
    };

    HMODULE module = nullptr;
    InitFn init = nullptr;
    CloseFn close = nullptr;
    EnumerateFn enumerate = nullptr;
    PropertiesFn getProperties = nullptr;
    TelemetryFn powerTelemetryGet = nullptr;
    PowerLimitFn powerLimitGet = nullptr;
    ctl_api_handle_t apiHandle = nullptr;
    std::vector<Device> devices;
    bool tried = false;
    bool ready = false;

    bool ensure() {
        if (tried)
            return ready;
        tried = true;
        module = LoadLibraryW(L"ControlLib.dll");
        if (!module)
            return false;
        init = reinterpret_cast<InitFn>(
            reinterpret_cast<void*>(GetProcAddress(module, "ctlInit")));
        close = reinterpret_cast<CloseFn>(
            reinterpret_cast<void*>(GetProcAddress(module, "ctlClose")));
        enumerate = reinterpret_cast<EnumerateFn>(
            reinterpret_cast<void*>(GetProcAddress(module, "ctlEnumerateDevices")));
        getProperties = reinterpret_cast<PropertiesFn>(
            reinterpret_cast<void*>(GetProcAddress(module, "ctlGetDeviceProperties")));
        powerTelemetryGet = reinterpret_cast<TelemetryFn>(
            reinterpret_cast<void*>(GetProcAddress(module, "ctlPowerTelemetryGet")));
        powerLimitGet = reinterpret_cast<PowerLimitFn>(
            reinterpret_cast<void*>(GetProcAddress(module, "ctlOverclockPowerLimitGet")));
        if (!init || !enumerate || !getProperties || !powerTelemetryGet) {
            release();
            return false;
        }
        ctl_init_args_t args{};
        args.Size = sizeof(args);
        args.Version = 0;
        args.AppVersion = CTL_IMPL_VERSION;
        args.flags = CTL_INIT_FLAG_USE_LEVEL_ZERO;
        ctl_result_t rc = init(&args, &apiHandle);
        if (rc != CTL_RESULT_SUCCESS || !apiHandle) {
            // 遥测通常需要 Level Zero；缺少该组件时退回不带标志的初始化，
            // 仍尝试读取当前驱动暴露的基础遥测字段。
            apiHandle = nullptr;
            args.flags = 0;
            rc = init(&args, &apiHandle);
        }
        if (rc != CTL_RESULT_SUCCESS || !apiHandle) {
            release();
            return false;
        }
        uint32_t count = 0;
        if (enumerate(apiHandle, &count, nullptr) != CTL_RESULT_SUCCESS || count == 0) {
            release();
            return false;
        }
        std::vector<ctl_device_adapter_handle_t> handles(count);
        uint32_t actual = count;
        if (enumerate(apiHandle, &actual, handles.data()) != CTL_RESULT_SUCCESS) {
            release();
            return false;
        }
        for (uint32_t i = 0; i < std::min(actual, count); ++i) {
            ctl_device_adapter_properties_t props{};
            LUID luid{};
            props.Size = sizeof(props);
            props.Version = 2;
            props.pDeviceID = &luid;
            props.device_id_size = sizeof(LUID);
            ctl_result_t prc = getProperties(handles[i], &props);
            if (prc != CTL_RESULT_SUCCESS) {
                props = {};
                props.Size = sizeof(props);
                props.Version = 0;
                props.pDeviceID = &luid;
                props.device_id_size = sizeof(LUID);
                prc = getProperties(handles[i], &props);
            }
            if (prc != CTL_RESULT_SUCCESS)
                continue;
            if (props.pci_vendor_id != 0 && props.pci_vendor_id != kVendorIntel)
                continue;
            Device device;
            device.handle = handles[i];
            device.luid = luid;
            devices.push_back(device);
        }
        ready = !devices.empty();
        return ready;
    }

    void release() {
        if (apiHandle && close) {
            close(apiHandle);
            apiHandle = nullptr;
        }
        devices.clear();
        if (module) {
            FreeLibrary(module);
            module = nullptr;
        }
        ready = false;
    }

    void reset() {
        for (auto& device : devices) {
            device.lastEnergy = -1.0;
            device.lastTimestamp = -1.0;
            device.lastWatts = -1.0;
        }
    }
};

// AMD ADLX（amdadlx64.dll）：官方 MIT 头文件声明接口，按 AMD 适配器顺序匹配 DXGI 枚举。
struct AdlxApi {
    HMODULE module = nullptr;
    ADLXInitialize_Fn init = nullptr;
    ADLXTerminate_Fn terminate = nullptr;
    adlx::IADLXSystem* system = nullptr;
    adlx::IADLXPerformanceMonitoringServices* monitoring = nullptr;
    std::vector<adlx::IADLXGPU*> gpus;
    bool tried = false;
    bool ready = false;

    bool ensure() {
        if (tried)
            return ready;
        tried = true;
        module = LoadLibraryW(ADLX_DLL_NAMEW);
        if (!module)
            return false;
        init = reinterpret_cast<ADLXInitialize_Fn>(
            reinterpret_cast<void*>(GetProcAddress(module, ADLX_INIT_FUNCTION_NAME)));
        terminate = reinterpret_cast<ADLXTerminate_Fn>(
            reinterpret_cast<void*>(GetProcAddress(module, ADLX_TERMINATE_FUNCTION_NAME)));
        if (!init || !terminate) {
            release();
            return false;
        }
        if (init(ADLX_FULL_VERSION, &system) != ADLX_OK || !system) {
            release();
            return false;
        }
        if (ADLX_FAILED(system->GetPerformanceMonitoringServices(&monitoring)) || !monitoring) {
            release();
            return false;
        }
        adlx::IADLXGPUList* list = nullptr;
        if (ADLX_FAILED(system->GetGPUs(&list)) || !list) {
            release();
            return false;
        }
        for (adlx_uint i = list->Begin(); i < list->End(); ++i) {
            adlx::IADLXGPU* gpu = nullptr;
            if (ADLX_SUCCEEDED(list->At(i, &gpu)) && gpu)
                gpus.push_back(gpu);
        }
        list->Release();
        ready = !gpus.empty();
        return ready;
    }

    void release() {
        for (auto* gpu : gpus) {
            if (gpu)
                gpu->Release();
        }
        gpus.clear();
        if (monitoring) {
            monitoring->Release();
            monitoring = nullptr;
        }
        // IADLXSystem 无 Release，生命周期由 ADLXTerminate 统一回收。
        system = nullptr;
        if (terminate) {
            terminate();
            terminate = nullptr;
        }
        if (module) {
            FreeLibrary(module);
            module = nullptr;
        }
        ready = false;
    }
};

double hertzToMhz(uint64_t hertz) {
    if (hertz == 0)
        return -1.0;
    const double mhz = static_cast<double>(hertz) / 1.0e6;
    if (!std::isfinite(mhz) || mhz < 1.0 || mhz > 100000.0)
        return -1.0;
    return mhz;
}

double telemetryValue(const ctl_oc_telemetry_item_t& item, bool& ok) {
    ok = false;
    if (!item.bSupported)
        return 0.0;
    double value = 0.0;
    switch (item.type) {
    case CTL_DATA_TYPE_INT8:
        value = item.value.data8;
        break;
    case CTL_DATA_TYPE_UINT8:
        value = item.value.datau8;
        break;
    case CTL_DATA_TYPE_INT16:
        value = item.value.data16;
        break;
    case CTL_DATA_TYPE_UINT16:
        value = item.value.datau16;
        break;
    case CTL_DATA_TYPE_INT32:
        value = item.value.data32;
        break;
    case CTL_DATA_TYPE_UINT32:
        value = item.value.datau32;
        break;
    case CTL_DATA_TYPE_INT64:
        value = static_cast<double>(item.value.data64);
        break;
    case CTL_DATA_TYPE_UINT64:
        value = static_cast<double>(item.value.datau64);
        break;
    case CTL_DATA_TYPE_FLOAT:
        value = item.value.datafloat;
        break;
    case CTL_DATA_TYPE_DOUBLE:
        value = item.value.datadouble;
        break;
    default:
        return 0.0;
    }
    if (!std::isfinite(value))
        return 0.0;
    ok = true;
    return value;
}

} // namespace

struct GpuSensorProvider::Impl {
    HMODULE dxcoreModule = nullptr;
    DXCoreCreateAdapterFactoryFn createFactory = nullptr;
    IDXCoreAdapterFactory* factory = nullptr;
    bool dxcoreTried = false;
    NvmlApi nvml;
    IgclApi igcl;
    AdlxApi adlx;

    ~Impl() {
        if (factory) {
            factory->Release();
            factory = nullptr;
        }
        if (dxcoreModule) {
            FreeLibrary(dxcoreModule);
            dxcoreModule = nullptr;
        }
        nvml.release();
        igcl.release();
        adlx.release();
    }

    bool ensureDxCore() {
        if (dxcoreTried)
            return factory != nullptr;
        dxcoreTried = true;
        dxcoreModule = LoadLibraryW(L"dxcore.dll");
        if (!dxcoreModule)
            return false;
        createFactory = reinterpret_cast<DXCoreCreateAdapterFactoryFn>(
            reinterpret_cast<void*>(GetProcAddress(dxcoreModule, "DXCoreCreateAdapterFactory")));
        if (!createFactory)
            return false;
        const HRESULT hr =
            createFactory(__uuidof(IDXCoreAdapterFactory), reinterpret_cast<void**>(&factory));
        if (FAILED(hr) || !factory) {
            factory = nullptr;
            return false;
        }
        return true;
    }

    void readDxCore(const LUID& luid, GpuSensorReading& out) {
        if (!ensureDxCore() || !factory)
            return;
        IDXCoreAdapter* adapter = nullptr;
        if (FAILED(factory->GetAdapterByLuid(luid, __uuidof(IDXCoreAdapter),
                                             reinterpret_cast<void**>(&adapter))) ||
            !adapter)
            return;
        constexpr uint32_t physicalIndex = 0;
        // 温度：输入物理适配器索引，输出 float 摄氏度。
        if (out.temperatureCelsius < 0.0 &&
            adapter->IsQueryStateSupported(DXCoreAdapterState::AdapterTemperatureCelsius)) {
            float celsius = 0.0f;
            if (SUCCEEDED(adapter->QueryState(DXCoreAdapterState::AdapterTemperatureCelsius,
                                              sizeof(physicalIndex), &physicalIndex,
                                              sizeof(celsius), &celsius)) &&
                std::isfinite(celsius) && celsius > 0.0f && celsius < 150.0f) {
                out.temperatureCelsius = static_cast<double>(celsius);
            }
        }
        // 引擎频率：逐一查询引擎，取当前频率最大值作为核心频率。
        if (out.coreClockMHz < 0.0 &&
            adapter->IsQueryStateSupported(DXCoreAdapterState::AdapterEngineFrequencyHertz)) {
            uint32_t engineCount = 0;
            if (adapter->IsPropertySupported(DXCoreAdapterProperty::AdapterEngineCount))
                adapter->GetProperty(DXCoreAdapterProperty::AdapterEngineCount, sizeof(engineCount),
                                     &engineCount);
            engineCount = std::min<uint32_t>(std::max<uint32_t>(engineCount, 1),
                                             kMaxDxCoreEngines);
            uint64_t bestHertz = 0;
            for (uint32_t engine = 0; engine < engineCount; ++engine) {
                DXCoreAdapterEngineIndex input{physicalIndex, engine};
                DXCoreFrequencyQueryOutput frequency{};
                if (SUCCEEDED(adapter->QueryState(DXCoreAdapterState::AdapterEngineFrequencyHertz,
                                                  sizeof(input), &input, sizeof(frequency),
                                                  &frequency))) {
                    bestHertz = std::max(bestHertz, frequency.frequency);
                }
            }
            const double mhz = hertzToMhz(bestHertz);
            if (mhz > 0.0)
                out.coreClockMHz = mhz;
        }
        // 显存频率：输入物理适配器索引，输出 DXCoreFrequencyQueryOutput。
        if (out.memoryClockMHz < 0.0 &&
            adapter->IsQueryStateSupported(DXCoreAdapterState::AdapterMemoryFrequencyHertz)) {
            DXCoreFrequencyQueryOutput frequency{};
            if (SUCCEEDED(adapter->QueryState(DXCoreAdapterState::AdapterMemoryFrequencyHertz,
                                              sizeof(physicalIndex), &physicalIndex,
                                              sizeof(frequency), &frequency))) {
                const double mhz = hertzToMhz(frequency.frequency);
                if (mhz > 0.0)
                    out.memoryClockMHz = mhz;
            }
        }
        adapter->Release();
    }

    void readNvml(uint32_t ordinal, GpuSensorReading& out) {
        if (!nvml.ensure() || ordinal >= nvml.deviceCount)
            return;
        void* device = nullptr;
        if (nvml.getHandle(ordinal, &device) != 0 || !device)
            return;
        if (out.temperatureCelsius < 0.0 && nvml.getTemperature) {
            unsigned int celsius = 0;
            // NVML_TEMPERATURE_GPU = 0。
            if (nvml.getTemperature(device, 0, &celsius) == 0 && celsius > 0 && celsius < 150)
                out.temperatureCelsius = static_cast<double>(celsius);
        }
        if (nvml.getClockInfo) {
            unsigned int mhz = 0;
            // NVML_CLOCK_SM = 1（核心/着色器时钟），NVML_CLOCK_MEM = 2（显存时钟）。
            if (out.coreClockMHz < 0.0 && nvml.getClockInfo(device, 1, &mhz) == 0 && mhz > 0)
                out.coreClockMHz = static_cast<double>(mhz);
            mhz = 0;
            if (out.memoryClockMHz < 0.0 && nvml.getClockInfo(device, 2, &mhz) == 0 && mhz > 0)
                out.memoryClockMHz = static_cast<double>(mhz);
        }
        if (out.powerWatts < 0.0 && nvml.getPowerUsage) {
            unsigned int milliwatts = 0;
            if (nvml.getPowerUsage(device, &milliwatts) == 0 && milliwatts > 0)
                out.powerWatts = static_cast<double>(milliwatts) / 1000.0;
        }
        if (out.powerLimitWatts < 0.0) {
            // 笔记本等平台 PowerManagementLimit 常返回 NOT_SUPPORTED：
            // 优先取当前生效上限（enforced），再退回默认上限与静态上限。
            unsigned int milliwatts = 0;
            const bool read = (nvml.getEnforcedPowerLimit &&
                               nvml.getEnforcedPowerLimit(device, &milliwatts) == 0 &&
                               milliwatts > 0) ||
                              (nvml.getDefaultPowerLimit &&
                               nvml.getDefaultPowerLimit(device, &milliwatts) == 0 &&
                               milliwatts > 0) ||
                              (nvml.getPowerLimit &&
                               nvml.getPowerLimit(device, &milliwatts) == 0 &&
                               milliwatts > 0);
            if (read)
                out.powerLimitWatts = static_cast<double>(milliwatts) / 1000.0;
        }
    }

    void readIgcl(const LUID& luid, GpuSensorReading& out) {
        if (!igcl.ensure())
            return;
        IgclApi::Device* device = nullptr;
        for (auto& entry : igcl.devices) {
            if (sameLuid(entry.luid, luid)) {
                device = &entry;
                break;
            }
        }
        if (!device)
            return;
        ctl_power_telemetry_t telemetry{};
        telemetry.Size = sizeof(telemetry);
        telemetry.Version = 0;
        if (igcl.powerTelemetryGet(device->handle, &telemetry) == CTL_RESULT_SUCCESS) {
            bool ok = false;
            if (out.temperatureCelsius < 0.0 && telemetry.gpuCurrentTemperature.bSupported) {
                const double value = telemetryValue(telemetry.gpuCurrentTemperature, ok);
                if (ok && value > 0.0 && value < 150.0)
                    out.temperatureCelsius = value;
            }
            if (out.coreClockMHz < 0.0 && telemetry.gpuCurrentClockFrequency.bSupported) {
                const double value = telemetryValue(telemetry.gpuCurrentClockFrequency, ok);
                if (ok && value > 0.0 && value < 100000.0)
                    out.coreClockMHz = value;
            }
            if (out.memoryClockMHz < 0.0 &&
                telemetry.vramCurrentClockFrequency.bSupported) {
                const double value = telemetryValue(telemetry.vramCurrentClockFrequency, ok);
                if (ok && value > 0.0 && value < 100000.0)
                    out.memoryClockMHz = value;
            }
            if (out.voltageMillivolts < 0.0 && telemetry.gpuVoltage.bSupported) {
                const double value = telemetryValue(telemetry.gpuVoltage, ok);
                if (ok && value > 0.0) {
                    const double millivolts =
                        telemetry.gpuVoltage.units == CTL_UNITS_VOLTAGE_VOLTS ? value * 1000.0
                                                                             : value;
                    if (millivolts > 100.0 && millivolts < 5000.0)
                        out.voltageMillivolts = millivolts;
                }
            }
            // 功耗：能量计数器差分 / 时间差；单次采样不足以折算时沿用上一次结果。
            if (telemetry.gpuEnergyCounter.bSupported && telemetry.timeStamp.bSupported) {
                bool energyOk = false;
                bool timeOk = false;
                const double energy = telemetryValue(telemetry.gpuEnergyCounter, energyOk);
                const double stamp = telemetryValue(telemetry.timeStamp, timeOk);
                if (energyOk && timeOk && stamp > 0.0) {
                    if (device->lastEnergy >= 0.0 && stamp > device->lastTimestamp) {
                        const double dt = stamp - device->lastTimestamp;
                        const double delta = energy - device->lastEnergy;
                        if (dt >= 0.05 && delta >= 0.0) {
                            const double watts = delta / dt;
                            if (std::isfinite(watts) && watts >= 0.0 && watts < 2000.0)
                                device->lastWatts = watts;
                        }
                    }
                    device->lastEnergy = energy;
                    device->lastTimestamp = stamp;
                }
            }
            if (out.powerWatts < 0.0 && device->lastWatts >= 0.0)
                out.powerWatts = device->lastWatts;
        }
        if (out.powerLimitWatts < 0.0 && igcl.powerLimitGet) {
            double limitMw = 0.0;
            if (igcl.powerLimitGet(device->handle, &limitMw) == CTL_RESULT_SUCCESS &&
                limitMw > 0.0) {
                const double watts = limitMw / 1000.0;
                if (watts > 0.5 && watts < 2000.0)
                    out.powerLimitWatts = watts;
            }
        }
    }

    void readAdlx(uint32_t ordinal, GpuSensorReading& out) {
        if (!adlx.ensure() || ordinal >= adlx.gpus.size())
            return;
        adlx::IADLXGPU* gpu = adlx.gpus[ordinal];
        adlx::IADLXGPUMetricsSupport* support = nullptr;
        if (ADLX_FAILED(adlx.monitoring->GetSupportedGPUMetrics(gpu, &support)) || !support)
            return;
        adlx::IADLXGPUMetrics* metrics = nullptr;
        if (ADLX_SUCCEEDED(adlx.monitoring->GetCurrentGPUMetrics(gpu, &metrics)) && metrics) {
            adlx_bool supported = false;
            if (out.temperatureCelsius < 0.0 &&
                ADLX_SUCCEEDED(support->IsSupportedGPUTemperature(&supported)) && supported) {
                adlx_double value = 0.0;
                if (ADLX_SUCCEEDED(metrics->GPUTemperature(&value)) && value > 0.0 &&
                    value < 150.0)
                    out.temperatureCelsius = value;
            }
            if (out.coreClockMHz < 0.0 &&
                ADLX_SUCCEEDED(support->IsSupportedGPUClockSpeed(&supported)) && supported) {
                adlx_int value = 0;
                if (ADLX_SUCCEEDED(metrics->GPUClockSpeed(&value)) && value > 0)
                    out.coreClockMHz = static_cast<double>(value);
            }
            if (out.memoryClockMHz < 0.0 &&
                ADLX_SUCCEEDED(support->IsSupportedGPUVRAMClockSpeed(&supported)) && supported) {
                adlx_int value = 0;
                if (ADLX_SUCCEEDED(metrics->GPUVRAMClockSpeed(&value)) && value > 0)
                    out.memoryClockMHz = static_cast<double>(value);
            }
            if (out.powerWatts < 0.0) {
                adlx_bool chipSupported = false;
                adlx_bool boardSupported = false;
                support->IsSupportedGPUPower(&chipSupported);
                support->IsSupportedGPUTotalBoardPower(&boardSupported);
                adlx_double value = 0.0;
                if (chipSupported && ADLX_SUCCEEDED(metrics->GPUPower(&value)) && value > 0.0) {
                    out.powerWatts = value;
                } else if (boardSupported &&
                           ADLX_SUCCEEDED(metrics->GPUTotalBoardPower(&value)) && value > 0.0) {
                    out.powerWatts = value;
                }
            }
            if (out.voltageMillivolts < 0.0 &&
                ADLX_SUCCEEDED(support->IsSupportedGPUVoltage(&supported)) && supported) {
                adlx_int value = 0;
                if (ADLX_SUCCEEDED(metrics->GPUVoltage(&value)) && value > 0)
                    out.voltageMillivolts = static_cast<double>(value);
            }
        }
        if (metrics)
            metrics->Release();
        support->Release();
    }

    GpuSensorReading query(const LUID& luid, uint32_t vendorId, uint32_t vendorOrdinal) {
        GpuSensorReading reading;
        readDxCore(luid, reading);
        if (vendorId == kVendorNvidia) {
            readNvml(vendorOrdinal, reading);
        } else if (vendorId == kVendorIntel) {
            readIgcl(luid, reading);
        } else if (vendorId == kVendorAmd) {
            readAdlx(vendorOrdinal, reading);
        }
        return reading;
    }
};

GpuSensorProvider::GpuSensorProvider() : impl_(std::make_unique<Impl>()) {}
GpuSensorProvider::~GpuSensorProvider() = default;

void GpuSensorProvider::reset() {
    impl_->igcl.reset();
}

GpuSensorReading GpuSensorProvider::query(const LUID& luid, uint32_t vendorId,
                                          uint32_t vendorOrdinal) {
    return impl_->query(luid, vendorId, vendorOrdinal);
}

} // namespace system_monitor
