#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <optional>
#include <set>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kVendor = 0x057e;
constexpr int kLevels[] = {10, 25, 50, 75, 100};
constexpr unsigned char kDeviceInfo = 0x02;
constexpr size_t kLength = 11;

const std::set<unsigned>& productIds() {
    static const std::set<unsigned> ids = {0x2009, 0x2006, 0x2007};
    return ids;
}

const HidChannel* channelOf(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0x01 && (channel.usage == 0x05 || channel.usage == 0x04))
            return &channel;
    }
    return nullptr;
}

bool matches(const LogicalDevice& device) {
    return device.vendorId == kVendor && productIds().count(device.productId) > 0 &&
           channelOf(device);
}

Bytes requestFrame() {
    static unsigned counter = 0;
    counter = (counter + 1) & 0x0f;
    return pad({0x01, static_cast<int>(counter), 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40,
                kDeviceInfo},
               kLength);
}

struct NintendoReading {
    int capacity = 0;
    bool charging = false;
};

std::optional<NintendoReading> parseReport(const Bytes& f) {
    if (f.size() < 3 || (f[0] != 0x21 && f[0] != 0x30))
        return std::nullopt;
    const int level = f[2] >> 5;
    if (level > 4)
        return std::nullopt;
    return NintendoReading{kLevels[level], (f[2] & 0x10) != 0};
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* channel = channelOf(device);
    if (!channel)
        failDriver(DriverErrorKind::Other, "no gamepad channel");
    try {
        const NintendoReading reading =
            exchangeRead<NintendoReading>(session, channel->path, requestFrame(), parseReport, 2000);
        BatteryReadResult result;
        result.status = ReadStatus::Ok;
        result.capacity = reading.capacity;
        result.charging = reading.charging;
        return result;
    } catch (const DriverError& error) {
        if (errorIsTimeout(error))
            failDriver(DriverErrorKind::Other, "controller is not answering");
        throw;
    }
}

} // namespace

const Driver& driverNintendo() {
    static const Driver instance{
        L"nintendo", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
