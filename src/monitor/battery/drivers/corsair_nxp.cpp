#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kVendor = 0x1b1c;
constexpr unsigned char kGet = 0x0e;
constexpr unsigned char kBattery = 0x50;
constexpr int kAnswerWaitMs = 2000;
constexpr int kLevels[] = {0, 15, 30, 50, 100};

const std::set<unsigned>& productIds() {
    static const std::set<unsigned> ids = {0x1b50};
    return ids;
}

const HidChannel* listenChannel(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xffc2 && channel.usage == 0x03)
            return &channel;
    }
    return nullptr;
}

std::vector<const HidChannel*> askChannels(const LogicalDevice& device) {
    std::vector<const HidChannel*> channels;
    for (unsigned usage : {0x04u, 0x03u}) {
        for (const auto& channel : device.channels) {
            if (channel.usagePage == 0xffc2 && channel.usage == usage) {
                channels.push_back(&channel);
                break;
            }
        }
    }
    return channels;
}

bool matches(const LogicalDevice& device) {
    return device.vendorId == kVendor && productIds().count(device.productId) > 0 &&
           listenChannel(device);
}

struct CorsairReading {
    int capacity = 0;
    bool charging = false;
};

std::optional<CorsairReading> parseBattery(const Bytes& frame) {
    if (frame.size() < 6 || frame[0] != kGet || frame[1] != kBattery)
        return std::nullopt;
    const int level = frame[4];
    const int status = frame[5];
    if (level < 1 || level > 4 || status < 1 || status > 3)
        return std::nullopt;
    return CorsairReading{kLevels[level], status == 2};
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* channel = listenChannel(device);
    if (!channel)
        failDriver(DriverErrorKind::Other, "no command channel");
    std::vector<Bytes> queued;
    readQueuedOrFail(session, channel->path, queued);
    std::optional<CorsairReading> heard;
    for (const auto& frame : queued) {
        const auto reading = parseBattery(frame);
        if (reading)
            heard = reading;
    }
    if (heard) {
        BatteryReadResult result;
        result.status = ReadStatus::Ok;
        result.capacity = heard->capacity;
        result.charging = heard->charging;
        return result;
    }

    Bytes longRequest(65, 0);
    longRequest[0] = 0x00;
    longRequest[1] = kGet;
    longRequest[2] = kBattery;
    const Bytes shortRequest = {kGet, kBattery};
    const std::vector<Bytes> requests = {longRequest, shortRequest};

    std::optional<DriverError> lastError;
    for (const auto& request : requests) {
        bool written = false;
        for (const HidChannel* target : askChannels(device)) {
            if (session.write(target->path, request)) {
                written = true;
                break;
            }
            lastError.emplace(DriverErrorKind::CannotWrite, "cannot write to hid device");
        }
        if (!written)
            continue;
        const long long deadline = driverNowMs() + kAnswerWaitMs;
        while (driverNowMs() < deadline) {
            const Bytes frame = readOrFail(session, channel->path, 100);
            if (frame.empty())
                continue;
            const auto reading = parseBattery(frame);
            if (reading) {
                BatteryReadResult result;
                result.status = ReadStatus::Ok;
                result.capacity = reading->capacity;
                result.charging = reading->charging;
                return result;
            }
        }
        lastError.reset();
    }
    if (lastError)
        throw *lastError;
    failDriver(DriverErrorKind::Other, "keyboard is not answering");
}

} // namespace

const Driver& driverCorsairNxp() {
    static const Driver instance{
        L"corsair-nxp", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
