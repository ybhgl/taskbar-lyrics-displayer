#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <optional>
#include <set>
#include <string>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kCherry = 0x046a;

const std::set<unsigned>& productIds() {
    static const std::set<unsigned> ids = {0x0144};
    return ids;
}

const HidChannel* channelOf(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xff1c && channel.usage == 0x92)
            return &channel;
    }
    return nullptr;
}

bool matches(const LogicalDevice& device) {
    return device.vendorId == kCherry && productIds().count(device.productId) > 0 &&
           channelOf(device);
}

const Bytes& onlineRequest() {
    static const Bytes request = pad({0x04, 0xaa, 0x00, 0xaa}, 64);
    return request;
}
const Bytes& battery9aRequest() {
    static const Bytes request = pad({0x04, 0xa0, 0x00, 0x9a, 0x06}, 64);
    return request;
}
const Bytes& battery1aRequest() {
    static const Bytes request = pad({0x04, 0x20, 0x00, 0x1a, 0x06}, 64);
    return request;
}

struct OnlineReply {
    bool online = false;
};

std::optional<OnlineReply> parseOnline(const Bytes& frame) {
    if (frame.size() < 9 || frame[0] != 0x04 || frame[3] != 0xaa)
        return std::nullopt;
    return OnlineReply{frame[7] == 0x00 && frame[8] == 0xff};
}

struct CherryReading {
    bool unsupported = false;
    bool offline = false;
    int capacity = 0;
    bool charging = false;
};

std::optional<CherryReading> parseBattery(const Bytes& frame, unsigned char command) {
    if (frame.size() < 10 || frame[0] != 0x04 || frame[3] != command)
        return std::nullopt;
    if (frame[7] == 0xff || frame[7] == 0xfe)
        return CherryReading{true, false, 0, false};
    if (frame[7] != 0x00 || frame[8] == 0 || frame[8] > 100)
        return CherryReading{false, true, 0, false};
    return CherryReading{false, false, frame[8], frame[9] == 1};
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* channel = channelOf(device);
    if (!channel)
        failDriver(DriverErrorKind::Other, "no command channel");
    try {
        const OnlineReply link =
            exchangeRead<OnlineReply>(session, channel->path, onlineRequest(), parseOnline, 1500);
        if (!link.online)
            failDriver(DriverErrorKind::Other, "keyboard is off");
    } catch (const DriverError& error) {
        if (std::string(error.what()) == "keyboard is off")
            throw;
    }
    CherryReading reading;
    try {
        reading = exchangeRead<CherryReading>(
            session, channel->path, battery9aRequest(),
            [](const Bytes& frame) { return parseBattery(frame, 0x9a); }, 2000);
        if (reading.unsupported) {
            reading = exchangeRead<CherryReading>(
                session, channel->path, battery1aRequest(),
                [](const Bytes& frame) { return parseBattery(frame, 0x1a); }, 2000);
        }
    } catch (const DriverError& error) {
        if (errorIsTimeout(error))
            failDriver(DriverErrorKind::Other, "keyboard is not answering");
        throw;
    }
    if (reading.unsupported || reading.offline)
        failDriver(DriverErrorKind::Other, "keyboard is off");
    BatteryReadResult result;
    result.status = ReadStatus::Ok;
    result.capacity = reading.capacity;
    result.charging = reading.charging;
    return result;
}

} // namespace

const Driver& driverCherry() {
    static const Driver instance{
        L"cherry", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
