#pragma once

#include "monitor/resource_types.h"

#include <algorithm>
#include <set>
#include <string>
#include <vector>

// 低电量提醒的持久规则、设备采样映射和“每次运行每设备只提醒一次”的判定逻辑。
namespace battery_alert {

inline constexpr int kDefaultThresholdPercent = 20;
inline constexpr int kMinThresholdPercent = 1;
inline constexpr int kMaxThresholdPercent = 100;

struct DeviceRule {
    std::wstring deviceId; // kSystemBatteryOptionId 或外设设备 ID
    bool enabled = true;
    int thresholdPercent = kDefaultThresholdPercent;
    bool operator==(const DeviceRule&) const = default;
};

// 当前连接的电池设备：系统电池统一映射为 kSystemBatteryOptionId，与配置键保持一致。
struct DeviceStatus {
    std::wstring optionId;
    system_monitor::BatteryDeviceSample sample;
    bool operator==(const DeviceStatus&) const = default;
};

struct AlertEvent {
    std::wstring deviceId;
    int percent = 0;
    int thresholdPercent = kDefaultThresholdPercent;
};

enum class AlertLevel {
    Normal,   // >= 60
    Warning,  // 20 ~ 59
    Critical, // < 20
};

inline AlertLevel levelForPercent(int percent) {
    if (percent < 20)
        return AlertLevel::Critical;
    if (percent < 60)
        return AlertLevel::Warning;
    return AlertLevel::Normal;
}

enum class DeviceIcon {
    Computer,
    Mouse,
    Keyboard,
    Headset,
    Controller,
    Audio,
    Other,
};

inline DeviceIcon iconForDevice(const system_monitor::BatteryDeviceSample& device) {
    if (device.kind == system_monitor::BatteryDeviceKind::System)
        return DeviceIcon::Computer;
    if (device.deviceType == L"mouse")
        return DeviceIcon::Mouse;
    if (device.deviceType == L"keyboard")
        return DeviceIcon::Keyboard;
    if (device.deviceType == L"headset")
        return DeviceIcon::Headset;
    if (device.deviceType == L"controller")
        return DeviceIcon::Controller;
    if (device.deviceType == L"audio")
        return DeviceIcon::Audio;
    return DeviceIcon::Other;
}

inline std::wstring optionIdForBattery(const system_monitor::BatteryDeviceSample& device) {
    if (device.kind == system_monitor::BatteryDeviceKind::System)
        return kSystemBatteryOptionId;
    return device.id;
}

inline const DeviceRule* findRule(const std::vector<DeviceRule>& rules, const std::wstring& id) {
    for (const auto& rule : rules) {
        if (rule.deviceId == id)
            return &rule;
    }
    return nullptr;
}

inline DeviceRule& ensureRule(std::vector<DeviceRule>& rules, const std::wstring& id) {
    for (auto& rule : rules) {
        if (rule.deviceId == id)
            return rule;
    }
    rules.push_back(DeviceRule{id, true, kDefaultThresholdPercent});
    return rules.back();
}

// 追踪每个设备本次运行是否已提醒：充电跳过并清除记录，修改该设备设置时单独清除。
class Tracker {
public:
    std::vector<AlertEvent> update(const std::vector<DeviceRule>& rules,
                                   const std::vector<DeviceStatus>& devices) {
        std::vector<AlertEvent> events;
        for (const auto& device : devices) {
            if (device.optionId.empty())
                continue;
            const auto& sample = device.sample;
            // 检测到充电即清除该设备的提醒记录；充电中不提醒，拔电后仍低于阈值可再次提醒。
            if (sample.charging) {
                alerted_.erase(device.optionId);
                continue;
            }
            if (!sample.present || sample.percent < 0)
                continue;
            const DeviceRule* rule = findRule(rules, device.optionId);
            if (!rule || !rule->enabled)
                continue;
            const int threshold =
                std::clamp(rule->thresholdPercent, kMinThresholdPercent, kMaxThresholdPercent);
            if (sample.percent >= threshold)
                continue;
            if (!alerted_.insert(device.optionId).second)
                continue;
            events.push_back(AlertEvent{device.optionId, sample.percent, threshold});
        }
        return events;
    }

    void resetDevice(const std::wstring& deviceId) { alerted_.erase(deviceId); }
    void clear() { alerted_.clear(); }

private:
    std::set<std::wstring> alerted_;
};

} // namespace battery_alert
