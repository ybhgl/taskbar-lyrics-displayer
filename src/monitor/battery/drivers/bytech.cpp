#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <optional>
#include <set>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kVendor = 0x372e;
constexpr unsigned kMchosePix = 0x41e4;

const std::set<unsigned>& mchoseProductIds() {
    static const std::set<unsigned> ids = {0x1001, 0x1003, 0x1204};
    return ids;
}

const HidChannel* channelOf(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xff00 && channel.usage == 0x01)
            return &channel;
    }
    return nullptr;
}

bool matches(const LogicalDevice& device) {
    if (device.vendorId == kMchosePix)
        return mchoseProductIds().count(device.productId) > 0 && channelOf(device);
    if (device.vendorId != kVendor || !channelOf(device))
        return false;
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xff06)
            return true;
    }
    return false;
}

const Bytes& requestFrame() {
    static const Bytes request =
        concat({0x03, 0x22, 0x50, 0x00, 0x02, 0x4f, 0x81, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    return request;
}

struct BytechReading {
    int capacity = 0;
    bool charging = false;
};

std::optional<BytechReading> parseReply(const Bytes& frame) {
    if (frame.size() < 7 || frame[0] != 0x03 || frame[4] != 0x02)
        return std::nullopt;
    const int level = frame[6] & 0x7f;
    if (level < 1 || level > 100)
        return std::nullopt;
    return BytechReading{level, (frame[6] & 0x80) != 0 && level < 100};
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* channel = channelOf(device);
    if (!channel)
        failDriver(DriverErrorKind::Other, "no command channel");
    sendFeatureOrFail(session, channel->path, requestFrame());
    static const int waits[] = {20, 40, 40, 40, 40, 300, 300, 300};
    for (int wait : waits) {
        sleepDriverMs(wait);
        const Bytes frame = getFeatureOrFail(session, channel->path, 3, 64);
        const auto reading = parseReply(frame);
        if (reading) {
            BatteryReadResult result;
            result.status = ReadStatus::Ok;
            result.capacity = reading->capacity;
            result.charging = reading->charging;
            return result;
        }
    }
    failDriver(DriverErrorKind::Other, "mouse is not answering");
}

} // namespace

const Driver& driverBytech() {
    static const Driver instance{
        L"bytech", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
