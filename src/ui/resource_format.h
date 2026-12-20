#pragma once

#include "monitor/resource_types.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cwchar>
#include <iterator>
#include <string>
#include <string_view>

namespace resource_ui {

inline std::wstring formatPercent(double percent) {
    wchar_t text[16]{};
    swprintf_s(text, L"%.0f%%", std::clamp(percent, 0.0, 100.0));
    return text;
}

inline std::wstring formatRate(uint64_t bytesPerSecond) {
    static constexpr const wchar_t* units[] = {L"B/s", L"KB/s", L"MB/s", L"GB/s", L"TB/s"};
    double value = static_cast<double>(bytesPerSecond);
    size_t unit = 0;
    while (std::round(value) >= 1000.0 && unit + 1 < std::size(units)) {
        value /= 1024.0;
        ++unit;
    }
    if (unit + 1 == std::size(units))
        value = std::min(value, 999.0);
    const double roundedTenths = std::round(value * 10.0) / 10.0;
    wchar_t text[32]{};
    if (unit == 0 || roundedTenths >= 100.0)
        swprintf_s(text, L"%.0f%ls", std::round(value), units[unit]);
    else
        swprintf_s(text, L"%.1f%ls", roundedTenths, units[unit]);
    return text;
}

inline std::wstring formatBytes(uint64_t bytes) {
    static constexpr const wchar_t* units[] = {L"B", L"KB", L"MB", L"GB", L"TB"};
    double value = static_cast<double>(bytes);
    size_t unit = 0;
    while (value >= 1024.0 && unit + 1 < std::size(units)) {
        value /= 1024.0;
        ++unit;
    }
    wchar_t text[32]{};
    if (unit == 0)
        swprintf_s(text, L"%.0f %ls", value, units[unit]);
    else if (value >= 100.0)
        swprintf_s(text, L"%.0f %ls", value, units[unit]);
    else
        swprintf_s(text, L"%.1f %ls", value, units[unit]);
    return text;
}

inline std::wstring formatFrequency(bool available, double gigahertz) {
    if (!available || gigahertz <= 0.0)
        return L"—";
    wchar_t text[24]{};
    swprintf_s(text, L"%.1f GHz", std::clamp(gigahertz, 0.0, 99.0));
    return text;
}

inline std::wstring formatTemperature(double celsius) {
    if (!(celsius > 0.0) || !std::isfinite(celsius))
        return L"—";
    wchar_t text[24]{};
    swprintf_s(text, L"%.0f°C", celsius);
    return text;
}

inline std::wstring formatClockMHz(double megahertz) {
    if (!(megahertz > 0.0) || !std::isfinite(megahertz))
        return L"—";
    wchar_t text[24]{};
    swprintf_s(text, L"%.0f MHz", megahertz);
    return text;
}

// 功耗：有上限时显示 “当前 / 上限 W”，否则只显示当前值；不可用返回 “—”。
inline std::wstring formatPower(double watts, double limitWatts) {
    if (!(watts > 0.0) || !std::isfinite(watts))
        return L"—";
    wchar_t text[40]{};
    if (limitWatts > 0.0 && std::isfinite(limitWatts))
        swprintf_s(text, L"%.1f / %.0f W", watts, limitWatts);
    else
        swprintf_s(text, L"%.1f W", watts);
    return text;
}

inline std::wstring formatVoltage(double millivolts) {
    if (!(millivolts > 0.0) || !std::isfinite(millivolts))
        return L"—";
    wchar_t text[24]{};
    swprintf_s(text, L"%.2f V", std::clamp(millivolts, 0.0, 10000.0) / 1000.0);
    return text;
}

inline std::wstring formatUptime(uint64_t seconds) {
    const uint64_t days = seconds / 86400;
    const uint64_t hours = (seconds % 86400) / 3600;
    const uint64_t minutes = (seconds % 3600) / 60;
    wchar_t text[64]{};
    if (days > 0)
        swprintf_s(text, L"%llu 天 %llu 小时 %llu 分", static_cast<unsigned long long>(days),
                   static_cast<unsigned long long>(hours),
                   static_cast<unsigned long long>(minutes));
    else
        swprintf_s(text, L"%llu 小时 %llu 分", static_cast<unsigned long long>(hours),
                   static_cast<unsigned long long>(minutes));
    return text;
}

inline std::wstring formatLinkSpeed(uint64_t bitsPerSecond) {
    if (bitsPerSecond == 0)
        return L"—";
    if (bitsPerSecond >= 1000000000ULL) {
        wchar_t text[32]{};
        swprintf_s(text, L"%.1f Gbps", static_cast<double>(bitsPerSecond) / 1.0e9);
        return text;
    }
    wchar_t text[32]{};
    swprintf_s(text, L"%.0f Mbps", static_cast<double>(bitsPerSecond) / 1.0e6);
    return text;
}

inline const wchar_t* diskKindName(system_monitor::DiskMediaKind kind) {
    switch (kind) {
    case system_monitor::DiskMediaKind::Ssd:
        return L"SSD";
    case system_monitor::DiskMediaKind::Hdd:
        return L"HDD";
    case system_monitor::DiskMediaKind::Usb:
        return L"USB";
    case system_monitor::DiskMediaKind::Sd:
        return L"SD";
    case system_monitor::DiskMediaKind::Scm:
        return L"SCM";
    default:
        return L"磁盘";
    }
}

inline std::wstring diskDisplayName(const system_monitor::DiskDeviceSample& disk) {
    std::wstring name = disk.name.empty() ? L"磁盘 " + std::to_wstring(disk.index) : disk.name;
    if (disk.kind != system_monitor::DiskMediaKind::Unknown) {
        name += L" · ";
        name += diskKindName(disk.kind);
    }
    if (!disk.driveLetters.empty()) {
        name += L" (";
        name += disk.driveLetters;
        name += L")";
    }
    return name;
}

inline const wchar_t* batteryKindName(system_monitor::BatteryDeviceKind kind) {
    switch (kind) {
    case system_monitor::BatteryDeviceKind::System:
        return L"电脑";
    case system_monitor::BatteryDeviceKind::External:
        return L"外设";
    default:
        return L"设备";
    }
}

inline const wchar_t* batteryCategoryName(const std::wstring& deviceType) {
    if (deviceType == L"mouse")
        return L"鼠标";
    if (deviceType == L"keyboard")
        return L"键盘";
    if (deviceType == L"headset")
        return L"耳机";
    if (deviceType == L"controller")
        return L"手柄";
    if (deviceType == L"bluetooth")
        return L"蓝牙设备";
    if (deviceType == L"audio")
        return L"音频设备";
    return L"";
}

// 任务栏只显示类型（鼠标/键盘等），不显示完整产品名；未知类型回退为“外设/电脑”。
inline std::wstring batteryMetricShortLabel(const system_monitor::BatteryDeviceSample& battery) {
    if (battery.kind == system_monitor::BatteryDeviceKind::System)
        return L"电脑";
    const wchar_t* category = batteryCategoryName(battery.deviceType);
    if (category[0] != L'\0')
        return category;
    return batteryKindName(battery.kind);
}

inline std::wstring batteryTypeLabel(const system_monitor::BatteryDeviceSample& battery) {
    const wchar_t* category = batteryCategoryName(battery.deviceType);
    if (category[0] != L'\0')
        return category;
    return batteryKindName(battery.kind);
}

// 设备完整展示名：品牌 + 型号（如 “VGN Dragonfly Y2 Master”）。
inline std::wstring batteryDisplayName(const system_monitor::BatteryDeviceSample& battery) {
    return system_monitor::batteryDeviceDisplayName(battery);
}

// 设置页电池菜单/摘要文案：类型 · 品牌 型号，例如 “鼠标 · VGN Dragonfly Y2 Master”。
inline std::wstring batteryOptionLabel(const system_monitor::BatteryDeviceSample& battery) {
    const std::wstring display = batteryDisplayName(battery);
    const std::wstring type = batteryTypeLabel(battery);
    if (battery.kind == system_monitor::BatteryDeviceKind::System || display.empty())
        return display.empty() ? type : display;
    if (type.empty())
        return display;
    return type + L" · " + display;
}

inline std::wstring batteryStateLabel(const system_monitor::BatteryDeviceSample& battery) {
    if (!battery.present)
        return L"未连接";
    if (battery.charging)
        return L"充电中";
    if (battery.acConnected)
        return L"已接通电源";
    if (battery.chargingKnown)
        return L"放电中";
    return L"已连接";
}

} // namespace resource_ui
