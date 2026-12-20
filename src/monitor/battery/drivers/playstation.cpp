#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <algorithm>
#include <optional>
#include <regex>
#include <set>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kSony = 0x054c;
constexpr unsigned kAdapter = 0x0ba0;
constexpr int kListenMs = 1500;
constexpr unsigned char kFullReportId = 0x05;
constexpr unsigned kFullReportSize = 41;

const std::set<unsigned>& dualSenseIds() {
    static const std::set<unsigned> ids = {0x0ce6, 0x0df2};
    return ids;
}
const std::set<unsigned>& dualShockIds() {
    static const std::set<unsigned> ids = {0x05c4, 0x09cc, 0x0ba0};
    return ids;
}

const HidChannel* channelOf(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0x01 && channel.usage == 0x05)
            return &channel;
    }
    return nullptr;
}

bool matches(const LogicalDevice& device) {
    return device.vendorId == kSony &&
           (dualSenseIds().count(device.productId) > 0 ||
            dualShockIds().count(device.productId) > 0) &&
           channelOf(device);
}

bool isBluetooth(const HidChannel& channel) {
    try {
        static const std::wregex pattern(L"00001124-0000-1000-8000-00805f9b34fb",
                                         std::regex_constants::icase);
        return std::regex_search(channel.path, pattern);
    } catch (...) {
        return false;
    }
}

int levelOf(int units) { return std::min(100, units * 10 + 5); }

struct PsReading {
    bool off = false;
    int capacity = 0;
    bool charging = false;
};

std::optional<PsReading> parseDualSense(const Bytes& frame, bool bluetooth) {
    if (frame.empty() || frame[0] != (bluetooth ? 0x31 : 0x01))
        return std::nullopt;
    const size_t statusIndex = bluetooth ? 54 : 53;
    if (frame.size() <= statusIndex)
        return std::nullopt;
    const unsigned char status = frame[statusIndex];
    const int units = status & 0x0f;
    const int state = status >> 4;
    if (state == 0x0)
        return PsReading{false, levelOf(units), false};
    if (state == 0x1)
        return PsReading{false, levelOf(units), true};
    if (state == 0x2)
        return PsReading{false, 100, true};
    return std::nullopt;
}

std::optional<PsReading> parseDualShock4(const Bytes& frame, bool bluetooth, bool adapter) {
    if (frame.empty() || frame[0] != (bluetooth ? 0x11 : 0x01))
        return std::nullopt;
    if (adapter && !bluetooth && frame.size() > 31 && (frame[31] & 0x04))
        return PsReading{true, 0, false};
    const size_t statusIndex = bluetooth ? 32 : 30;
    if (frame.size() <= statusIndex)
        return std::nullopt;
    const unsigned char status = frame[statusIndex];
    const int units = status & 0x0f;
    const bool cable = (status & 0x10) != 0;
    if (!cable)
        return PsReading{false, levelOf(std::min(units, 10)), false};
    if (units <= 10)
        return PsReading{false, levelOf(units), true};
    if (units == 11)
        return PsReading{false, 100, true};
    return std::nullopt;
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* channel = channelOf(device);
    if (!channel)
        failDriver(DriverErrorKind::Other, "no command channel");
    const bool dualSense = dualSenseIds().count(device.productId) > 0;
    const bool bluetooth = isBluetooth(*channel);
    std::vector<Bytes> queued;
    readQueuedOrFail(session, channel->path, queued);
    const long long deadline = driverNowMs() + kListenMs;
    bool askedForFullReport = false;
    while (driverNowMs() < deadline) {
        const Bytes frame = readOrFail(session, channel->path, 100);
        if (frame.empty())
            continue;
        const auto reading =
            dualSense ? parseDualSense(frame, bluetooth)
                      : parseDualShock4(frame, bluetooth, device.productId == kAdapter);
        if (reading && reading->off)
            failDriver(DriverErrorKind::Offline, "device is off");
        if (reading) {
            BatteryReadResult result;
            result.status = ReadStatus::Ok;
            result.capacity = reading->capacity;
            result.charging = reading->charging;
            return result;
        }
        if (bluetooth && frame[0] == 0x01 && !askedForFullReport) {
            askedForFullReport = true;
            Bytes report;
            if (!session.getFeature(channel->path, kFullReportId, kFullReportSize, report))
                failDriver(DriverErrorKind::CannotRead, "could not read from hid device");
        }
    }
    failDriver(DriverErrorKind::Offline, "device is off");
}

} // namespace

const Driver& driverPlaystation() {
    static const Driver instance{
        L"playstation", matches, readBattery, true, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
