#include "monitor/battery/hid_catalog.h"
#include "monitor/battery/razer_devices.h"

#include <algorithm>

namespace system_monitor::battery_hid {

std::wstring batteryFallbackProductName(unsigned vendorId, unsigned productId) {
    if (vendorId == 0x1532) {
        if (const RazerDeviceInfo* info = findRazerDevice(productId))
            return L"Razer " + capitalizeWords(info->name);
    }
    return L"Unknown device";
}

void shareSerialless(std::vector<LogicalDevice>& devices) {
    const size_t count = devices.size();
    for (size_t i = 0; i < count; ++i) {
        if (!devices[i].serial.empty())
            continue;
        size_t namedIndex = count;
        size_t namedCount = 0;
        for (size_t j = 0; j < count; ++j) {
            if (i == j || devices[j].serial.empty())
                continue;
            if (devices[j].vendorId == devices[i].vendorId &&
                devices[j].productId == devices[i].productId) {
                namedIndex = j;
                ++namedCount;
            }
        }
        if (namedCount != 1)
            continue;
        auto& into = devices[namedIndex];
        for (const auto& channel : devices[i].channels) {
            const bool exists = std::any_of(into.channels.begin(), into.channels.end(),
                                            [&](const HidChannel& existing) {
                                                return existing.path == channel.path ||
                                                       (existing.usagePage == channel.usagePage &&
                                                        existing.usage == channel.usage &&
                                                        existing.interfaceNumber ==
                                                            channel.interfaceNumber);
                                            });
            if (!exists)
                into.channels.push_back(channel);
        }
    }
}

const HidChannel* findChannel(const LogicalDevice& device, unsigned usagePage, int usage) {
    const HidChannel* firstOnPage = nullptr;
    for (const auto& channel : device.channels) {
        if (channel.usagePage != usagePage)
            continue;
        if (usage < 0 || static_cast<int>(channel.usage) == usage)
            return &channel;
        if (!firstOnPage)
            firstOnPage = &channel;
    }
    return usage < 0 ? firstOnPage : firstOnPage;
}

} // namespace system_monitor::battery_hid
