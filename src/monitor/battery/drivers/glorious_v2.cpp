#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <algorithm>
#include <optional>
#include <set>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kVendor = 0x093a;
constexpr int kListenMs = 1500;

const std::set<unsigned>& productIds() {
    static const std::set<unsigned> ids = {0x822d, 0x824d, 0x826d, 0x822a, 0x824a, 0x826a};
    return ids;
}

const HidChannel* channelOf(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xff00 && channel.usage == 0xff00)
            return &channel;
    }
    return nullptr;
}

bool matches(const LogicalDevice& device) {
    return device.vendorId == kVendor && productIds().count(device.productId) > 0 &&
           channelOf(device);
}

struct GloriousReading {
    int capacity = 0;
    bool charging = false;
};

std::optional<GloriousReading> parsePush(const Bytes& frame) {
    if (frame.size() < 4 || frame[0] != 0x06 || frame[1] != 0xfb || frame[2] > 100)
        return std::nullopt;
    return GloriousReading{frame[2], frame[3] != 0};
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* channel = channelOf(device);
    if (!channel)
        failDriver(DriverErrorKind::Other, "no battery channel");
    std::vector<Bytes> queued;
    readQueuedOrFail(session, channel->path, queued);
    std::optional<GloriousReading> last;
    for (const auto& frame : queued) {
        const auto reading = parsePush(frame);
        if (reading)
            last = reading;
    }
    if (last) {
        BatteryReadResult result;
        result.status = ReadStatus::Ok;
        result.capacity = last->capacity;
        result.charging = last->charging;
        return result;
    }
    const long long deadline = driverNowMs() + kListenMs;
    while (driverNowMs() < deadline) {
        const Bytes frame = readOrFail(session, channel->path, 100);
        if (frame.empty())
            continue;
        const auto reading = parsePush(frame);
        if (reading) {
            BatteryReadResult result;
            result.status = ReadStatus::Ok;
            result.capacity = reading->capacity;
            result.charging = reading->charging;
            return result;
        }
    }
    failDriver(DriverErrorKind::Other, "waiting for the mouse to send its level");
}

} // namespace

const Driver& driverGloriousV2() {
    static const Driver instance{
        L"glorious-v2", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
