#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kVendor = 0x04a5;
constexpr unsigned kReceiver = 0x800a;
constexpr unsigned kCable = 0x800d;
constexpr int kChargingMv = 4250;
constexpr int kTimeoutMs = 1500;

const std::vector<std::pair<int, int>>& curve() {
    static const std::vector<std::pair<int, int>> points = {
        {3500, 0}, {3680, 10}, {3760, 25}, {3890, 50}, {4000, 75}, {4200, 100},
    };
    return points;
}

const HidChannel* commandChannel(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xff03)
            return &channel;
    }
    return nullptr;
}

const HidChannel* replyChannel(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xff04)
            return &channel;
    }
    return nullptr;
}

bool matches(const LogicalDevice& device) {
    return device.vendorId == kVendor &&
           (device.productId == kReceiver || device.productId == kCable) && commandChannel(device) &&
           replyChannel(device);
}

int percentOf(int millivolts) {
    const auto& points = curve();
    if (millivolts <= points[0].first)
        return 0;
    for (size_t i = 1; i < points.size(); ++i) {
        const int value = points[i].first;
        const int percent = points[i].second;
        if (millivolts <= value) {
            const int prevValue = points[i - 1].first;
            const int prevPercent = points[i - 1].second;
            return static_cast<int>(std::lround(
                prevPercent + static_cast<double>((percent - prevPercent) * (millivolts - prevValue)) /
                                  (value - prevValue)));
        }
    }
    return 100;
}

std::optional<int> millivoltsOf(const Bytes& frame) {
    if (frame.size() < 5 || frame[0] != 0x09 || frame[1] == 0xe6 || frame[4] != 0xc8)
        return std::nullopt;
    return (static_cast<int>(frame[1]) * 256 + frame[2]) * 10;
}

struct ZowieReading {
    int capacity = 0;
    bool charging = false;
};

ZowieReading readingOf(int millivolts, bool onCable) {
    if (millivolts == 0)
        failDriver(DriverErrorKind::Offline, "mouse is off");
    return ZowieReading{percentOf(millivolts), onCable || millivolts >= kChargingMv};
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* command = commandChannel(device);
    const HidChannel* reply = replyChannel(device);
    if (!command || !reply)
        failDriver(DriverErrorKind::Other, "no command channel");
    drainInput(session, reply->path);
    static const Bytes request = pad({0x08, 0xb4, 0x15}, 16);
    writeOrFail(session, command->path, request);
    const long long deadline = driverNowMs() + kTimeoutMs;
    while (driverNowMs() < deadline) {
        const long long left = std::max<long long>(1, deadline - driverNowMs());
        const Bytes frame = readOrFail(session, reply->path, static_cast<unsigned>(left));
        if (frame.empty())
            break;
        const auto millivolts = millivoltsOf(frame);
        if (millivolts) {
            const ZowieReading reading = readingOf(*millivolts, device.productId == kCable);
            BatteryReadResult result;
            result.status = ReadStatus::Ok;
            result.capacity = reading.capacity;
            result.charging = reading.charging;
            return result;
        }
    }
    failDriver(DriverErrorKind::Other, "mouse is not answering");
}

} // namespace

const Driver& driverZowie() {
    static const Driver instance{
        L"zowie", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
