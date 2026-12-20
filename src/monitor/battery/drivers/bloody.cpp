#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <optional>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kVendor = 0x1956;
constexpr int kTimeoutMs = 3000;
constexpr int kRepokeMs = 700;

const HidChannel* commandChannel(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xff02 && channel.usage == 0x01)
            return &channel;
    }
    return nullptr;
}

const HidChannel* statusChannel(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xff01 && channel.usage == 0x01)
            return &channel;
    }
    return nullptr;
}

bool matches(const LogicalDevice& device) {
    return device.vendorId == kVendor && commandChannel(device) && statusChannel(device);
}

struct BloodyReading {
    bool offline = false;
    int capacity = 0;
    bool charging = false;
};

std::optional<BloodyReading> parseStatus(const Bytes& frame) {
    if (frame.size() < 4 || frame[0] != 0x06 || frame[1] != 0x56)
        return std::nullopt;
    if (frame[2] == 0xff)
        return BloodyReading{true, 0, false};
    if (frame[2] < 1 || frame[2] > 100)
        return std::nullopt;
    return BloodyReading{false, frame[2], frame[3] == 1 && frame[2] < 100};
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* command = commandChannel(device);
    const HidChannel* status = statusChannel(device);
    if (!command || !status)
        failDriver(DriverErrorKind::Other, "no command channel");

    static const Bytes requests[2] = {
        concat({0x00, 0x80, 0, 0, 0, 0, 0, 0, 0x7f}),
        concat({0x00, 0x80, 0xff, 0, 0, 0, 0, 0, 0x80}),
    };

    drainInput(session, status->path);
    const long long deadline = driverNowMs() + kTimeoutMs;
    long long nextPoke = 0;
    while (driverNowMs() < deadline) {
        if (driverNowMs() >= nextPoke) {
            for (const auto& request : requests)
                sendFeatureOrFail(session, command->path, request);
            nextPoke = driverNowMs() + kRepokeMs;
        }
        const Bytes frame = readOrFail(session, status->path, 100);
        if (frame.empty())
            continue;
        const auto reading = parseStatus(frame);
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

const Driver& driverBloody() {
    static const Driver instance{
        L"bloody", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
