#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <algorithm>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kMchose = 0x3837;
constexpr unsigned kMchoseAlt = 0x5253;
constexpr unsigned kReportId = 0x11;
constexpr unsigned kReadDevice = 0x06;
constexpr size_t kDataLength = 20;
constexpr int kAnswerAttempts = 6;
constexpr int kAnswerWaitMs = 30;

const std::set<unsigned>& productIds() {
    static const std::set<unsigned> ids = {0x1001, 0x4150, 0x4022, 0x100a, 0x100b, 0x100c, 0x1009};
    return ids;
}

const std::set<std::string>& otherIds() {
    static const std::set<std::string> ids = {"41e4:1101", "41e4:1102", "0bda:4762"};
    return ids;
}

std::vector<const HidChannel*> channelsOf(const LogicalDevice& device) {
    std::vector<const HidChannel*> channels;
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xff01 || channel.usagePage == 0xff0b)
            channels.push_back(&channel);
    }
    return channels;
}

bool matches(const LogicalDevice& device) {
    const bool known = (device.vendorId == kMchose && productIds().count(device.productId) > 0) ||
                       device.vendorId == kMchoseAlt ||
                       otherIds().count(hexKey(device.vendorId, device.productId)) > 0;
    return known && !channelsOf(device).empty();
}

Bytes requestFrame() {
    std::vector<unsigned char> data(kDataLength, 0);
    data[0] = static_cast<unsigned char>(kReadDevice);
    Bytes out;
    out.reserve(kDataLength + 1);
    out.push_back(static_cast<unsigned char>(kReportId));
    for (unsigned char value : data)
        out.push_back(static_cast<unsigned char>(value ^ 0xff));
    return out;
}

struct MchoseMouseReading {
    bool offline = false;
    int capacity = 0;
    bool charging = false;
};

std::optional<MchoseMouseReading> parseReply(const Bytes& raw) {
    if (raw.size() < 13 || raw[0] != kReportId || (raw[1] ^ 0xff) != kReadDevice)
        return std::nullopt;
    unsigned char data[11]{};
    for (size_t i = 0; i < 11; ++i)
        data[i] = static_cast<unsigned char>(raw[i + 2] ^ 0xff);
    const int level = data[9];
    if (level == 0)
        return MchoseMouseReading{true, 0, false};
    if (level > 100)
        return std::nullopt;
    return MchoseMouseReading{false, level, data[10] == 1};
}

MchoseMouseReading readFrom(HidSession& session, const HidChannel& channel) {
    sendFeatureOrFail(session, channel.path, requestFrame());
    for (int attempt = 0; attempt < kAnswerAttempts; ++attempt) {
        sleepDriverMs(kAnswerWaitMs);
        const Bytes answer =
            getFeatureOrFail(session, channel.path, kReportId, static_cast<unsigned>(kDataLength + 1));
        const auto reading = parseReply(answer);
        if (reading && reading->offline)
            failDriver(DriverErrorKind::Offline, "mouse is off");
        if (reading)
            return *reading;
    }
    failDriver(DriverErrorKind::Timeout, "timeout waiting for battery response");
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const auto channels = channelsOf(device);
    if (channels.empty())
        failDriver(DriverErrorKind::Other, "no command channel");
    DriverError lastError(DriverErrorKind::Other, "no command channel");
    bool hasError = false;
    for (const HidChannel* channel : channels) {
        try {
            const MchoseMouseReading reading = readFrom(session, *channel);
            BatteryReadResult result;
            result.status = ReadStatus::Ok;
            result.capacity = reading.capacity;
            result.charging = reading.charging;
            return result;
        } catch (const DriverError& error) {
            lastError = error;
            hasError = true;
            if (errorIsOff(error))
                break;
        }
    }
    if (hasError)
        throw lastError;
    failDriver(DriverErrorKind::Timeout, "timeout waiting for battery response");
}

} // namespace

const Driver& driverMchoseMouse() {
    static const Driver instance{
        L"mchose-mouse", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
