#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <optional>
#include <regex>
#include <string>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kTelink = 0x320f;
constexpr unsigned kCherry = 0x046a;
constexpr int kBurst = 12;
constexpr int kBurstStepMs = 150;
constexpr int kBurstGapMs = 2600;

const HidChannel* channelOf(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xff1c && channel.usage == 0x92)
            return &channel;
    }
    return nullptr;
}

bool isKeyboard(const LogicalDevice& device) {
    try {
        static const std::wregex pattern(L"keyboard|kbd", std::regex_constants::icase);
        return std::regex_search(device.product, pattern);
    } catch (...) {
        return false;
    }
}

bool matches(const LogicalDevice& device) { return channelOf(device) != nullptr; }

const Bytes& requestFrame() {
    static const Bytes request = pad({0x04, 0x00, 0x00, 0x1a, 0x06}, 8);
    return request;
}
const Bytes& requestSummed() {
    static const Bytes request = pad({0x04, 0x20, 0x00, 0x1a, 0x06}, 8);
    return request;
}
const Bytes& requestShort() {
    static const Bytes request = pad({0x04, 0x1c, 0x00, 0x1a, 0x02}, 8);
    return request;
}
const Bytes& requestCherry() {
    static const Bytes request = pad({0x04, 0x72, 0x00, 0x1a, 0x03, 0x00, 0x00, 0x55}, 8);
    return request;
}

struct AkkoReading {
    bool refused = false;
    bool offline = false;
    int capacity = 0;
    bool charging = false;
};

std::optional<AkkoReading> parseReply(const Bytes& frame) {
    if (frame.size() < 10 || frame[0] != 0x04 || frame[3] != 0x1a)
        return std::nullopt;
    if (frame[7] == 0xff || frame[7] == 0xfe)
        return AkkoReading{true, false, 0, false};
    if (frame[8] > 100)
        return std::nullopt;
    if (frame[8] == 0)
        return AkkoReading{false, true, 0, false};
    return AkkoReading{false, false, frame[8], frame[9] == 1};
}

AkkoReading keyboardBursts(HidSession& session, const HidChannel& channel) {
    for (int round = 0; round < 2; ++round) {
        if (round > 0)
            sleepDriverMs(kBurstGapMs);
        for (int i = 0; i < kBurst; ++i) {
            try {
                const AkkoReading reading = exchangeRead<AkkoReading>(
                    session, channel.path, requestFrame(), parseReply, kBurstStepMs);
                if (!reading.refused)
                    return reading;
            } catch (const DriverError& error) {
                if (!errorIsTimeout(error))
                    throw;
            }
        }
    }
    failDriver(DriverErrorKind::Timeout, "timeout waiting for battery response");
}

AkkoReading mouseRead(HidSession& session, const HidChannel& channel, const LogicalDevice& device) {
    std::vector<const Bytes*> forms;
    if (device.vendorId == kCherry)
        forms = {&requestCherry(), &requestSummed()};
    else if (device.vendorId == kTelink)
        forms = {&requestFrame(), &requestSummed(), &requestShort()};
    else
        forms = {&requestFrame(), &requestSummed()};

    std::optional<AkkoReading> off;
    for (const Bytes* request : forms) {
        AkkoReading reading;
        try {
            reading = exchangeRead<AkkoReading>(session, channel.path, *request, parseReply, 2000);
        } catch (const DriverError& error) {
            if (errorIsTimeout(error))
                continue;
            throw;
        }
        if (reading.capacity > 0)
            return reading;
        if (reading.offline) {
            off = reading;
            if (device.vendorId != kTelink)
                break;
        }
    }
    if (off)
        return *off;
    failDriver(DriverErrorKind::Timeout, "timeout waiting for battery response");
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* channel = channelOf(device);
    if (!channel)
        failDriver(DriverErrorKind::Other, "no command channel");
    const bool keyboard = isKeyboard(device);
    const std::string kind = keyboard ? "keyboard" : "mouse";
    AkkoReading reading;
    try {
        reading = keyboard ? keyboardBursts(session, *channel)
                           : mouseRead(session, *channel, device);
    } catch (const DriverError& error) {
        if (errorIsTimeout(error))
            failDriver(DriverErrorKind::Other, kind + " is not answering");
        throw;
    }
    if (reading.offline)
        failDriver(DriverErrorKind::Offline, kind + " is off");
    BatteryReadResult result;
    result.status = ReadStatus::Ok;
    result.capacity = reading.capacity;
    result.charging = reading.charging;
    return result;
}

} // namespace

const Driver& driverAkko() {
    static const Driver instance{
        L"akko", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
