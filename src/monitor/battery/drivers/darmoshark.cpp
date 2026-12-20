#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <optional>
#include <set>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kVendor = 0x248a;
constexpr int kTimeoutMs = 1500;
constexpr unsigned kReadSliceMs = 100;

const std::set<unsigned>& productIds() {
    static const std::set<unsigned> ids = {0xff10, 0xff12, 0xff18, 0xff30, 0xff31};
    return ids;
}

const std::set<unsigned>& receivers() {
    static const std::set<unsigned> ids = {0xff30, 0xff31};
    return ids;
}

const HidChannel* channelOf(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0x008c && channel.usage == 0x01)
            return &channel;
    }
    return nullptr;
}

bool matches(const LogicalDevice& device) {
    return device.vendorId == kVendor && productIds().count(device.productId) > 0 &&
           channelOf(device);
}

struct DarmosharkReading {
    int capacity = 0;
    bool charging = false;
};

std::optional<DarmosharkReading> parseReply(const Bytes& frame) {
    if (frame.size() < 12 || frame[0] != 0x51 || frame[1] != 0x06 || frame[2] != 1)
        return std::nullopt;
    if (frame[11] < 1 || frame[11] > 100)
        return std::nullopt;
    return DarmosharkReading{frame[11], false};
}

Bytes answer(const HidChannel& channel, HidSession& session, int command) {
    Bytes request(21, 0);
    request[0] = 0x51;
    request[1] = static_cast<unsigned char>(command);
    sendFeatureOrFail(session, channel.path, request);
    sleepDriverMs(80);
    return getFeatureOrFail(session, channel.path, 0x51, 21);
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* channel = channelOf(device);
    if (!channel)
        failDriver(DriverErrorKind::Other, "no command channel");
    if (receivers().count(device.productId) > 0)
        answer(*channel, session, 0x03);
    for (int attempt = 0; attempt < 3; ++attempt) {
        const auto reading = parseReply(answer(*channel, session, 0x06));
        if (reading) {
            BatteryReadResult result;
            result.status = ReadStatus::Ok;
            result.capacity = reading->capacity;
            result.charging.reset();
            return result;
        }
    }
    failDriver(DriverErrorKind::Other, "mouse is not answering");
}

} // namespace

const Driver& driverDarmoshark() {
    static const Driver instance{
        L"darmoshark", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
