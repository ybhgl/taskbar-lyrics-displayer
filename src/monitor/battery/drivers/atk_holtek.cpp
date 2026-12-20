#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <set>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kAtkVendor = 0x373b;
constexpr int kReplyMs = 1500;

const std::set<unsigned>& productIds() {
    static const std::set<unsigned> ids = {0x10f0, 0x10f1, 0x1178, 0x100f, 0x1010};
    return ids;
}

const HidChannel* channelOf(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xff10 && channel.usage == 1)
            return &channel;
    }
    return nullptr;
}

bool matches(const LogicalDevice& device) {
    return device.vendorId == kAtkVendor && productIds().count(device.productId) > 0 &&
           channelOf(device);
}

const Bytes& requestFrame() {
    static const Bytes request = concat({0x00, 0x82, 0, 0, 0, 0, 0, 0, 0});
    return request;
}

struct AtkReply {
    bool offline = false;
    int capacity = 0;
    bool charging = false;
};

std::optional<AtkReply> parseReply(const Bytes& frame) {
    if (frame.size() < 9 || frame[0] != 0x82)
        return std::nullopt;
    if (frame.size() >= 10 && frame[9] == 0)
        return AtkReply{true, 0, false};
    const int level = frame[8] & 0x7f;
    if (level == 0 || level > 100)
        return AtkReply{true, 0, false};
    return AtkReply{false, level, frame[8] >= 0x80};
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* channel = channelOf(device);
    if (!channel)
        failDriver(DriverErrorKind::Other, "no command channel");
    drainInput(session, channel->path);
    sendFeatureOrFail(session, channel->path, requestFrame());
    const long long deadline = driverNowMs() + kReplyMs;
    while (driverNowMs() < deadline) {
        const Bytes frame = readOrFail(session, channel->path, 100);
        if (frame.empty())
            continue;
        const auto reading = parseReply(frame);
        if (reading && reading->offline)
            failDriver(DriverErrorKind::Offline, "mouse is off");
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

const Driver& driverAtkHoltek() {
    static const Driver instance{
        L"atkHoltek", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
