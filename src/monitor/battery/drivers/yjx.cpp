#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <algorithm>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

const std::set<unsigned>& vendorIds() {
    static const std::set<unsigned> ids = {0xa8a4, 0xa8a5, 0xa8a6, 0x249a};
    return ids;
}

const std::set<unsigned>& mchoseG3v2() {
    static const std::set<unsigned> ids = {0x4245, 0x418c};
    return ids;
}

const std::set<unsigned>& vgnYjxIds() {
    static const std::set<unsigned> ids = {0x1001, 0x1a01, 0x1003, 0x1a03, 0x100a, 0x1a09,
                                           0x100b, 0x1a0a, 0x1017, 0x1a14, 0x1019, 0x1a16};
    return ids;
}

const HidChannel* channelOf(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xff01 && channel.usage == 0x10)
            return &channel;
    }
    return nullptr;
}

bool isG3v2(const LogicalDevice& device) {
    return device.vendorId == 0x3837 && mchoseG3v2().count(device.productId) > 0;
}

bool isG3a(const LogicalDevice& device) {
    const bool mchose = device.vendorId == 0x3837 || device.vendorId == 0xa8a4 ||
                        device.vendorId == 0xa8a5;
    if (!mchose)
        return false;
    try {
        static const std::wregex g3a(L"\\bg3\\s*a\\b", std::regex_constants::icase);
        return std::regex_search(device.product, g3a);
    } catch (...) {
        return false;
    }
}

bool isVgnYjx(const LogicalDevice& device) {
    return (device.vendorId == 0x391d && vgnYjxIds().count(device.productId) > 0) ||
           (device.vendorId == 0x3837 && device.productId == 0x4042);
}

bool matches(const LogicalDevice& device) {
    return (vendorIds().count(device.vendorId) > 0 || isG3a(device) || isG3v2(device) ||
            isVgnYjx(device)) &&
           channelOf(device);
}

const Bytes& requestFrame() {
    static const Bytes request = pad({0x00, 0x55, 0x30, 0xa5, 0x0b, 0x2e, 0x01, 0x01, 0x01}, 65);
    return request;
}

const Bytes& vgnRequestFrame() {
    static const Bytes request = pad({0x00, 0x55, 0x30}, 65);
    return request;
}

const Bytes& f0RequestFrame() {
    static const Bytes request = pad({0xf0, 0x30, 0x01}, 64);
    return request;
}

std::set<std::wstring>& f0Paths() {
    static std::set<std::wstring> paths;
    return paths;
}

std::optional<bool> parseStatus(const Bytes& frame) {
    if (frame.size() < 9 || frame[0] != 0xaa || frame[1] != 0xed ||
        (frame[8] != 1 && frame[8] != 2))
        return std::nullopt;
    return frame[8] == 2;
}

struct YjxReply {
    bool offline = false;
    int capacity = 0;
    bool charging = false;
};

std::optional<YjxReply> parseReply(const Bytes& frame) {
    if (frame.size() < 10 || (frame[0] != 0xaa && frame[0] != 0xf0) || frame[1] != 0x30)
        return std::nullopt;
    if (frame[8] == 0 || frame[8] > 100)
        return YjxReply{true, 0, false};
    return YjxReply{false, frame[8], frame[9] == 1};
}

Bytes trimmed(const Bytes& request) {
    size_t length = request.size();
    while (length > 0 && request[length - 1] == 0)
        --length;
    return Bytes(request.begin(), request.begin() + static_cast<std::ptrdiff_t>(length));
}

YjxReply ask(HidSession& session, const HidChannel& channel, const Bytes& request) {
    if (f0Paths().count(channel.path) > 0)
        return exchangeRead<YjxReply>(session, channel.path, f0RequestFrame(), parseReply);
    try {
        return exchangeRead<YjxReply>(session, channel.path, request, parseReply);
    } catch (const DriverError& error) {
        if (!errorIsRefused(error))
            throw;
    }
    try {
        YjxReply reading =
            exchangeRead<YjxReply>(session, channel.path, f0RequestFrame(), parseReply);
        f0Paths().insert(channel.path);
        return reading;
    } catch (const DriverError& f0Error) {
        if (!errorIsRefused(f0Error)) {
            f0Paths().insert(channel.path);
            throw;
        }
        return exchangeRead<YjxReply>(session, channel.path, trimmed(request), parseReply);
    }
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* channel = channelOf(device);
    if (!channel)
        failDriver(DriverErrorKind::Other, "no command channel");

    YjxReply reading;
    try {
        if (isG3a(device) || isG3v2(device)) {
            const Bytes onlineRequest = pad({0x00, 0x55, 0xed}, 65);
            std::optional<bool> online;
            try {
                online = exchangeRead<bool>(session, channel->path, onlineRequest, parseStatus);
            } catch (const DriverError& error) {
                if (!errorIsTimeout(error))
                    throw;
            }
            if (online.has_value() && !*online)
                failDriver(DriverErrorKind::Offline, "mouse is off");
        }
        try {
            reading = ask(session, *channel, requestFrame());
        } catch (const DriverError& error) {
            if (!errorIsTimeout(error) || !isVgnYjx(device))
                throw;
            reading = ask(session, *channel, vgnRequestFrame());
        }
    } catch (const DriverError& error) {
        if (errorIsTimeout(error))
            failDriver(DriverErrorKind::Other, "mouse is not answering");
        throw;
    }
    if (reading.offline)
        failDriver(DriverErrorKind::Offline, "mouse is off");

    BatteryReadResult result;
    result.status = ReadStatus::Ok;
    result.capacity = reading.capacity;
    result.charging = reading.charging;
    return result;
}

} // namespace

const Driver& driverYjx() {
    static const Driver instance{
        L"yjx", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
