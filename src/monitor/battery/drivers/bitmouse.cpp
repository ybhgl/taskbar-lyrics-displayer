#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <optional>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kAtkVendor = 0x373b;
constexpr unsigned kPage = 0xff05;
constexpr unsigned kReportId = 0x08;
constexpr size_t kLength = 63;
constexpr int kTargetMouse = 1;
constexpr int kCommandLevel = 7;
constexpr int kCommandCharging = 15;
constexpr int kReplyMs = 800;
constexpr unsigned kReadSliceMs = 50;

const HidChannel* channelOf(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == kPage && channel.usage == 1)
            return &channel;
    }
    return nullptr;
}

bool matches(const LogicalDevice& device) {
    return device.vendorId == kAtkVendor && channelOf(device);
}

Bytes request(int command) {
    Bytes data(kLength, 0);
    data[1] = 0x72;
    data[2] = 0x02;
    data[4] = kTargetMouse;
    data[5] = static_cast<unsigned char>(command);
    data[6] = 0x01;
    unsigned sum = 0;
    for (size_t i = 1; i < data.size(); ++i)
        sum += data[i];
    data[0] = static_cast<unsigned char>(sum & 0xff);
    Bytes frame;
    frame.reserve(kLength + 1);
    frame.push_back(kReportId);
    frame.insert(frame.end(), data.begin(), data.end());
    return frame;
}

std::optional<int> parseReply(const Bytes& frame, int command) {
    if (frame.size() < 8 || frame[5] != command || frame[2] == 0xff || frame[2] == 0x02)
        return std::nullopt;
    return static_cast<int>(frame[7]);
}

int ask(const HidChannel& channel, HidSession& session, int command) {
    drainInput(session, channel.path);
    writeOrFail(session, channel.path, request(command));
    const long long deadline = driverNowMs() + kReplyMs;
    while (driverNowMs() < deadline) {
        const Bytes frame = readOrFail(session, channel.path, kReadSliceMs);
        if (frame.empty())
            continue;
        const auto value = parseReply(frame, command);
        if (value)
            return *value;
    }
    failDriver(DriverErrorKind::Timeout, "timeout waiting for battery response");
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* channel = channelOf(device);
    if (!channel)
        failDriver(DriverErrorKind::Other, "no command channel");
    int level = 0;
    try {
        level = ask(*channel, session, kCommandLevel);
    } catch (const DriverError& error) {
        if (errorIsTimeout(error))
            failDriver(DriverErrorKind::Other, "mouse is not answering");
        throw;
    }
    if (level == 0 || level > 100)
        failDriver(DriverErrorKind::Offline, "mouse is off");
    std::optional<bool> charging;
    try {
        charging = ask(*channel, session, kCommandCharging) == 1;
    } catch (const DriverError&) {
        charging.reset();
    }
    BatteryReadResult result;
    result.status = ReadStatus::Ok;
    result.capacity = level;
    result.charging = charging;
    return result;
}

} // namespace

const Driver& driverBitmouse() {
    static const Driver instance{
        L"bitmouse", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
