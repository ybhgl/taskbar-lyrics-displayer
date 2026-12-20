#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <algorithm>
#include <exception>
#include <optional>
#include <set>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kVendor = 0x10f5;
constexpr size_t kLength = 64;

const std::set<unsigned>& receivers() {
    static const std::set<unsigned> ids = {0x5004, 0x5012};
    return ids;
}
const std::set<unsigned>& cables() {
    static const std::set<unsigned> ids = {0x5002, 0x5010};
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
    return device.vendorId == kVendor &&
           (receivers().count(device.productId) > 0 || cables().count(device.productId) > 0) &&
           channelOf(device);
}

Bytes packet(unsigned char command, const Bytes& payload, unsigned char target) {
    Bytes bytes(kLength, 0);
    bytes[0] = 3;
    bytes[2] = command;
    bytes[3] = static_cast<unsigned char>(payload.size() & 0xff);
    bytes[5] = target;
    for (size_t i = 0; i < payload.size() && 6 + i < kLength; ++i)
        bytes[6 + i] = payload[i];
    unsigned sum = 0;
    for (size_t i = 2; i < bytes.size(); ++i)
        sum += bytes[i];
    bytes[1] = static_cast<unsigned char>(sum & 0xff);
    return bytes;
}

Bytes bodyOf(const Bytes& reply, unsigned char command) {
    if (reply.size() < 5 || reply[0] != 3 || reply[1] != command || reply[2] != 0 ||
        reply.size() < 5 + static_cast<size_t>(reply[3]))
        failDriver(DriverErrorKind::Other, "mouse is not answering");
    const size_t length = reply[3];
    Bytes body(reply.begin() + 5, reply.begin() + 5 + static_cast<std::ptrdiff_t>(length));
    if (body.size() == 2 && body[0] == 0xc0 && body[1] == 0x02)
        failDriver(DriverErrorKind::Other, "mouse is not answering");
    return body;
}

struct TurtleReading {
    int capacity = 0;
    bool charging = false;
};

std::optional<TurtleReading> parseBattery(const Bytes& chunk) {
    if (chunk.size() < 11 || chunk[0] != 0x81)
        return std::nullopt;
    const int level = chunk[6];
    if (level > 100)
        return std::nullopt;
    return TurtleReading{level, chunk[8] != 0};
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* channel = channelOf(device);
    if (!channel)
        failDriver(DriverErrorKind::Other, "no command channel");
    const unsigned char target = cables().count(device.productId) > 0 ? 0 : 1;

    const auto exchange = [&](unsigned char command, const Bytes& payload) {
        sendFeatureOrFail(session, channel->path, packet(command, payload, target));
        sleepDriverMs(50);
        return bodyOf(getFeatureOrFail(session, channel->path, 3, kLength), command);
    };
    const auto work = [&]() -> BatteryReadResult {
        const Bytes header = {0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 10, 0x00, 0x00};
        const Bytes answer = exchange(0x82, header);
        if (answer.size() < 9)
            failDriver(DriverErrorKind::Other, "mouse is not answering");
        for (size_t i = 0; i < 9; ++i) {
            if (answer[i] != header[i])
                failDriver(DriverErrorKind::Other, "mouse is not answering");
        }
        Bytes payload(58, 0);
        payload[0] = 0x81;
        const auto reading = parseBattery(exchange(0x82, payload));
        if (!reading)
            failDriver(DriverErrorKind::Other, "mouse is not answering");
        BatteryReadResult result;
        result.status = ReadStatus::Ok;
        result.capacity = reading->capacity;
        result.charging = reading->charging;
        return result;
    };

    if (target == 0)
        return work();
    exchange(0x80, {});
    std::optional<BatteryReadResult> result;
    std::exception_ptr failure;
    try {
        result = work();
    } catch (...) {
        failure = std::current_exception();
    }
    try {
        exchange(0x81, {});
    } catch (...) {
    }
    if (failure)
        std::rethrow_exception(failure);
    return *result;
}

} // namespace

const Driver& driverTurtleBeach() {
    static const Driver instance{
        L"turtle-beach", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
