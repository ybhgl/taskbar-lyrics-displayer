#include "monitor/battery_sampler.h"

#include "monitor/battery/battery_engine.h"
#include "monitor/battery/ble_batteries.h"
#include "monitor/battery/system_batteries.h"

#include <windows.h>
#include <winioctl.h>
#include <initguid.h>
#include <devguid.h>
#include <cfgmgr32.h>
#include <setupapi.h>
#include <batclass.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace system_monitor {
namespace {

bool isSystemBatteryInstance(const std::wstring& instanceId) {
    if (instanceId.empty())
        return false;
    if (instanceId.rfind(L"ACPI\\", 0) == 0 || instanceId.rfind(L"ROOT\\", 0) == 0 ||
        instanceId.rfind(L"MSBATTERY\\", 0) == 0 ||
        instanceId.rfind(L"COMPOSITE_BATTERY\\", 0) == 0)
        return true;
    return instanceId.find(L"PNP0C0A") != std::wstring::npos;
}

std::wstring queryRegistryString(HDEVINFO deviceSet, SP_DEVINFO_DATA& deviceInfo,
                                 DWORD property) {
    wchar_t buffer[256]{};
    DWORD type = 0;
    DWORD size = sizeof(buffer);
    if (SetupDiGetDeviceRegistryPropertyW(deviceSet, &deviceInfo, property, &type,
                                          reinterpret_cast<PBYTE>(buffer), size, nullptr) &&
        (type == REG_SZ || type == REG_MULTI_SZ) && buffer[0] != L'\0')
        return buffer;
    return {};
}

BatteryDeviceSample systemPowerStatusFallback() {
    BatteryDeviceSample sample;
    SYSTEM_POWER_STATUS status{};
    if (!GetSystemPowerStatus(&status) || status.BatteryFlag == 128 ||
        status.BatteryLifePercent > 100)
        return {};
    sample.id = L"system-power-status";
    sample.name = L"电脑电池";
    sample.kind = BatteryDeviceKind::System;
    sample.present = true;
    sample.percent = static_cast<int>(status.BatteryLifePercent);
    sample.acConnected = status.ACLineStatus == 1;
    sample.charging = sample.acConnected && sample.percent < 100;
    sample.chargingKnown = true;
    return sample;
}

void queryBatteryDevice(const std::wstring& devicePath, const std::wstring& instanceId,
                        const std::wstring& displayName,
                        std::vector<BatteryDeviceSample>& result) {
    HANDLE handle = CreateFileW(devicePath.c_str(), GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        handle = CreateFileW(devicePath.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE)
            return;
    }

    ULONG waitTimeout = 0;
    ULONG tag = 0;
    DWORD returned = 0;
    const BOOL tagOk =
        DeviceIoControl(handle, IOCTL_BATTERY_QUERY_TAG, &waitTimeout, sizeof(waitTimeout), &tag,
                        sizeof(tag), &returned, nullptr);
    if (!tagOk || tag == 0 || tag == BATTERY_TAG_INVALID) {
        CloseHandle(handle);
        return;
    }

    BatteryDeviceSample sample;
    sample.id = instanceId.empty() ? devicePath : instanceId;
    sample.kind = isSystemBatteryInstance(instanceId) ? BatteryDeviceKind::System
                                                      : BatteryDeviceKind::External;
    sample.name = displayName;

    BATTERY_QUERY_INFORMATION query{};
    query.BatteryTag = tag;
    query.InformationLevel = BatteryInformation;
    BATTERY_INFORMATION info{};
    if (DeviceIoControl(handle, IOCTL_BATTERY_QUERY_INFORMATION, &query, sizeof(query), &info,
                        sizeof(info), &returned, nullptr)) {
        sample.designedCapacityMWh =
            info.DesignedCapacity != UNKNOWN_CAPACITY ? info.DesignedCapacity : 0;
        sample.fullChargedCapacityMWh =
            info.FullChargedCapacity != UNKNOWN_CAPACITY ? info.FullChargedCapacity : 0;
        sample.cycleCount =
            info.CycleCount != UNKNOWN_CAPACITY ? info.CycleCount : 0;
    }

    wchar_t deviceName[MAX_BATTERY_STRING_SIZE / sizeof(wchar_t)]{};
    query.InformationLevel = BatteryDeviceName;
    if (DeviceIoControl(handle, IOCTL_BATTERY_QUERY_INFORMATION, &query, sizeof(query), deviceName,
                        sizeof(deviceName), &returned, nullptr) &&
        deviceName[0] != L'\0') {
        if (sample.name.empty())
            sample.name = deviceName;
    }

    BATTERY_WAIT_STATUS waitStatus{};
    waitStatus.BatteryTag = tag;
    BATTERY_STATUS status{};
    const BOOL statusOk =
        DeviceIoControl(handle, IOCTL_BATTERY_QUERY_STATUS, &waitStatus, sizeof(waitStatus),
                        &status, sizeof(status), &returned, nullptr);
    CloseHandle(handle);
    if (!statusOk)
        return;

    sample.present = true;
    sample.acConnected = (status.PowerState & BATTERY_POWER_ON_LINE) != 0;
    sample.charging = (status.PowerState & BATTERY_CHARGING) != 0;
    sample.chargingKnown = true;
    const uint64_t denominator = sample.fullChargedCapacityMWh > 0
                                     ? sample.fullChargedCapacityMWh
                                     : sample.designedCapacityMWh;
    if (status.Capacity != UNKNOWN_CAPACITY && denominator > 0) {
        const double percent =
            static_cast<double>(status.Capacity) * 100.0 / static_cast<double>(denominator);
        sample.percent = std::clamp(static_cast<int>(std::lround(percent)), 0, 100);
        sample.remainingCapacityMWh = status.Capacity;
    }

    if (sample.name.empty()) {
        sample.name = sample.kind == BatteryDeviceKind::System ? L"电脑电池" : L"电池设备";
    }
    result.push_back(std::move(sample));
}

std::vector<BatteryDeviceSample> enumerateBatteryClassDevices() {
    std::vector<BatteryDeviceSample> result;
    HDEVINFO deviceSet = SetupDiGetClassDevsW(&GUID_DEVCLASS_BATTERY, nullptr, nullptr,
                                              DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (deviceSet == INVALID_HANDLE_VALUE)
        return result;

    for (DWORD index = 0;; ++index) {
        SP_DEVICE_INTERFACE_DATA interfaceData{};
        interfaceData.cbSize = sizeof(interfaceData);
        if (!SetupDiEnumDeviceInterfaces(deviceSet, nullptr, &GUID_DEVICE_BATTERY, index,
                                         &interfaceData))
            break;

        DWORD requiredSize = 0;
        SetupDiGetDeviceInterfaceDetailW(deviceSet, &interfaceData, nullptr, 0, &requiredSize,
                                         nullptr);
        if (requiredSize < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W))
            continue;
        std::vector<std::uint8_t> buffer(requiredSize);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buffer.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(deviceSet, &interfaceData, detail, requiredSize,
                                              nullptr, nullptr))
            continue;

        std::wstring instanceId;
        std::wstring displayName;
        SP_DEVINFO_DATA deviceInfo{};
        deviceInfo.cbSize = sizeof(deviceInfo);
        if (SetupDiEnumDeviceInfo(deviceSet, index, &deviceInfo)) {
            wchar_t instanceBuffer[MAX_DEVICE_ID_LEN]{};
            if (SetupDiGetDeviceInstanceIdW(deviceSet, &deviceInfo, instanceBuffer,
                                            _countof(instanceBuffer), nullptr))
                instanceId = instanceBuffer;
            displayName = queryRegistryString(deviceSet, deviceInfo, SPDRP_FRIENDLYNAME);
            if (displayName.empty())
                displayName = queryRegistryString(deviceSet, deviceInfo, SPDRP_DEVICEDESC);
        }
        queryBatteryDevice(detail->DevicePath, instanceId, displayName, result);
    }
    SetupDiDestroyDeviceInfoList(deviceSet);
    return result;
}

bool isHex12(const std::wstring& text) {
    if (text.size() != 12)
        return false;
    for (wchar_t ch : text) {
        if (!((ch >= L'0' && ch <= L'9') || (ch >= L'a' && ch <= L'f') ||
              (ch >= L'A' && ch <= L'F')))
            return false;
    }
    return true;
}

std::wstring upperHex(std::wstring text) {
    for (auto& ch : text)
        ch = static_cast<wchar_t>(towupper(ch));
    return text;
}

// 提取蓝牙 MAC（大写 12 位十六进制）：hid:<vid>:<pid>:<serial 尾部>、bt:...DEV_<MAC>...、ble:<MAC>。
std::wstring bluetoothMacOf(const std::wstring& id) {
    if (id.rfind(L"ble:", 0) == 0) {
        const std::wstring mac = id.substr(4);
        return isHex12(mac) ? upperHex(mac) : std::wstring();
    }
    if (id.rfind(L"bt:", 0) == 0) {
        std::wstring lower = id;
        for (auto& ch : lower)
            ch = static_cast<wchar_t>(towlower(ch));
        const size_t at = lower.find(L"dev_");
        if (at == std::wstring::npos || at + 16 > id.size())
            return {};
        const std::wstring mac = id.substr(at + 4, 12);
        return isHex12(mac) ? upperHex(mac) : std::wstring();
    }
    if (id.rfind(L"hid:", 0) == 0) {
        const size_t last = id.find_last_of(L':');
        if (last == std::wstring::npos || last + 1 >= id.size())
            return {};
        const std::wstring mac = id.substr(last + 1);
        return isHex12(mac) ? upperHex(mac) : std::wstring();
    }
    return {};
}

// 同一蓝牙设备可能同时被 HID 直读与 Windows PnP/BLE 列出：优先保留 HID，其次先出现者。
std::vector<BatteryDeviceSample> dedupeBluetoothSamples(std::vector<BatteryDeviceSample> samples) {
    std::set<std::wstring> hidMacs;
    for (const auto& sample : samples) {
        if (sample.id.rfind(L"hid:", 0) == 0) {
            const std::wstring mac = bluetoothMacOf(sample.id);
            if (!mac.empty())
                hidMacs.insert(mac);
        }
    }
    if (hidMacs.empty() && samples.size() < 2)
        return samples;
    std::set<std::wstring> seen;
    std::vector<BatteryDeviceSample> kept;
    kept.reserve(samples.size());
    for (auto& sample : samples) {
        const bool bluetoothEntry =
            sample.id.rfind(L"bt:", 0) == 0 || sample.id.rfind(L"ble:", 0) == 0;
        if (bluetoothEntry) {
            const std::wstring mac = bluetoothMacOf(sample.id);
            if (!mac.empty()) {
                if (hidMacs.count(mac) > 0 || !seen.insert(mac).second)
                    continue;
            }
        }
        kept.push_back(std::move(sample));
    }
    return kept;
}

} // namespace

struct BatterySampler::Impl {
    HidBatteryService hidService;
    BleBatteryService bleService;
    std::mutex mutex;
};

BatterySampler::BatterySampler() : impl_(std::make_unique<Impl>()) {}
BatterySampler::~BatterySampler() = default;

std::shared_ptr<BatterySampler> acquireBatterySampler() {
    static std::mutex mutex;
    static std::weak_ptr<BatterySampler> weak;
    std::lock_guard lock(mutex);
    if (auto existing = weak.lock())
        return existing;
    auto created = std::make_shared<BatterySampler>();
    weak = created;
    return created;
}

void BatterySampler::setBatteryPollSeconds(const std::map<std::wstring, int>& pollSeconds) {
    std::lock_guard sampleLock(impl_->mutex);
    impl_->hidService.setBatteryPollSeconds(pollSeconds);
}

std::vector<BatteryDeviceSample> BatterySampler::sample() {
    std::lock_guard sampleLock(impl_->mutex);
    std::vector<BatteryDeviceSample> result = enumerateBatteryClassDevices();
    impl_->hidService.start();
    impl_->bleService.start();
    {
        std::vector<BatteryDeviceSample> hidDevices = impl_->hidService.snapshot();
        for (auto& device : hidDevices)
            result.push_back(std::move(device));
    }
    // 系统级电池：蓝牙经典 PnP 属性、Xbox 手柄（XInput）、Misiom 音频 IOCTL。
    for (auto& device : battery_system::sampleSystemBatteries())
        result.push_back(std::move(device));
    // 蓝牙 BLE：GATT 电池服务 / XP-Pen / Apple 广播（后台缓存，首次扫描异步填充）。
    for (auto& device : impl_->bleService.snapshot()) {
        if (device.present)
            result.push_back(std::move(device));
    }
    const bool hasSystemBattery = std::any_of(
        result.begin(), result.end(), [](const BatteryDeviceSample& item) {
            return item.kind == BatteryDeviceKind::System && item.present;
        });
    if (!hasSystemBattery) {
        BatteryDeviceSample fallback = systemPowerStatusFallback();
        if (fallback.present)
            result.push_back(std::move(fallback));
    }
    result = dedupeBluetoothSamples(std::move(result));
    // 未连接的蓝牙/外设（历史配对或缓存条目）不再展示，只保留当前连接的设备。
    std::erase_if(result, [](const BatteryDeviceSample& item) { return !item.present; });
    // 已连接设备按类型稳定排序，本体在前；用户多选顺序由资源监视层再按选择输出。
    std::stable_sort(result.begin(), result.end(),
                     [](const BatteryDeviceSample& a, const BatteryDeviceSample& b) {
                         if (a.kind != b.kind)
                             return static_cast<int>(a.kind) < static_cast<int>(b.kind);
                         return false;
                     });
    // 系统电池/PnP/XInput 等当次采集即视为刚刷新；HID 与 BLE 保留各自实际读取时间。
    const int64_t nowUnixMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count();
    for (auto& sample : result) {
        if (sample.lastUpdatedUnixMs <= 0)
            sample.lastUpdatedUnixMs = nowUnixMs;
    }
    return result;
}

} // namespace system_monitor
