#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <algorithm>
#include <optional>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kVendor = 0x0db0;
constexpr unsigned kReceiver = 0x0d4c;
constexpr unsigned kCable = 0x0d4b;
constexpr long long kTimeoutMs = 4000;

const HidChannel* channelOf(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xff10 && channel.usage == 0x06)
            return &channel;
    }
    return nullptr;
}

bool matches(const LogicalDevice& device) {
    return device.vendorId == kVendor &&
           (device.productId == kReceiver || device.productId == kCable) && channelOf(device);
}

struct MsiReading {
    int capacity = 0;
    bool charging = false;
};

std::optional<MsiReading> parseFrame(const Bytes& frame, unsigned productId) {
    const int offset =
        frame.empty() ? -1 : (frame[0] == 0xa0 ? 0 : (frame.size() > 1 && frame[1] == 0xa0 ? 1 : -1));
    if (offset < 0 || frame.size() < static_cast<size_t>(offset + 4))
        return std::nullopt;
    const int raw = frame[offset + 1] | (frame[offset + 2] << 8);
    const int capacity =
        std::min(100, std::max(1, static_cast<int>(static_cast<double>(raw - 1693) / 3.14)));
    return MsiReading{capacity, productId == kCable || frame[offset + 3] > 0};
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* channel = channelOf(device);
    if (!channel)
        failDriver(DriverErrorKind::Other, "no status channel");
    std::vector<Bytes> queued;
    readQueuedOrFail(session, channel->path, queued);
    std::optional<MsiReading> last;
    for (const auto& frame : queued) {
        const auto reading = parseFrame(frame, device.productId);
        if (reading)
            last = reading;
    }
    if (last) {
        BatteryReadResult result;
        result.status = ReadStatus::Ok;
        result.capacity = last->capacity;
        result.charging = last->charging;
        return result;
    }
    const long long deadline = driverNowMs() + kTimeoutMs;
    while (driverNowMs() < deadline) {
        const Bytes frame = readOrFail(session, channel->path, 100);
        if (frame.empty())
            continue;
        const auto reading = parseFrame(frame, device.productId);
        if (reading) {
            BatteryReadResult result;
            result.status = ReadStatus::Ok;
            result.capacity = reading->capacity;
            result.charging = reading->charging;
            return result;
        }
    }
    failDriver(DriverErrorKind::Other, "waiting for the mouse to send its level");
}

} // namespace

const Driver& driverMsiGm41() {
    static const Driver instance{
        L"msi-gm41", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
