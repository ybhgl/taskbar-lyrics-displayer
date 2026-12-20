#pragma once

#include <string>

namespace system_monitor::battery_hid {

struct RazerDeviceInfo {
    unsigned productId;
    unsigned transactionId;
    const wchar_t* name;
};

const RazerDeviceInfo* findRazerDevice(unsigned productId);

// 对应 JS 的 .replace(/\b\w/g, c => c.toUpperCase())。
std::wstring capitalizeWords(const std::wstring& text);

} // namespace system_monitor::battery_hid
