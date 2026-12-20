#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <algorithm>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kVendor = 0x1d57;
constexpr unsigned kReceiver = 0xfa60;
constexpr unsigned kReceiverR1 = 0xfa61;
constexpr unsigned kReceiver8k = 0xfa65;
constexpr int kListenMs = 4500;
constexpr unsigned char kTensModel = 0x10;
constexpr unsigned char kFuryModel = 0x00;

const std::set<unsigned>& productIds() {
    static const std::set<unsigned> ids = {0xfa60, 0xfa61, 0xfa55, 0xfa65, 0x2015};
    return ids;
}

const std::set<unsigned char>& furyTiers() {
    static const std::set<unsigned char> tiers = {0x13, 0x33, 0x73, 0xf3, 0x17, 0x37, 0x77, 0xf7};
    return tiers;
}

bool isVendorChannel(const HidChannel& channel) {
    return channel.usagePage != 0x01 && channel.usagePage != 0x0c;
}

std::vector<const HidChannel*> vendorChannels(const LogicalDevice& device) {
    std::vector<const HidChannel*> channels;
    for (const auto& channel : device.channels) {
        if (isVendorChannel(channel))
            channels.push_back(&channel);
    }
    return channels;
}

bool matches(const LogicalDevice& device) {
    return device.vendorId == kVendor && productIds().count(device.productId) > 0 &&
           !vendorChannels(device).empty();
}

struct BekenReading {
    int capacity = 0;
    bool charging = false;
};

std::optional<BekenReading> parseFrame(const Bytes& frame, unsigned productId) {
    if (frame.size() < 5 || frame[0] != 0x03)
        return std::nullopt;
    if (frame[1] == kFuryModel && frame[2] == 0x40 && furyTiers().count(frame[3]) > 0) {
        const int tier = frame[3] >> 4;
        const int capacity = tier == 1 ? 25 : tier == 3 ? 50 : tier == 7 ? 75 : 100;
        return BekenReading{capacity, false};
    }
    if ((frame[2] != 0x40 && frame[2] != 0x41) || frame[4] > 100)
        return std::nullopt;
    int level = frame[4];
    if ((productId == kReceiver || productId == kReceiverR1) && frame[1] == kTensModel &&
        level <= 10)
        level *= 10;
    if (productId == kReceiver8k && frame[3] == 0x02)
        return BekenReading{100, false};
    if (level < 1)
        return std::nullopt;
    return BekenReading{level, frame[3] == 0x03};
}

std::optional<BekenReading> pick(const std::vector<BekenReading>& frames) {
    if (frames.empty())
        return std::nullopt;
    for (size_t i = 1; i < frames.size(); ++i) {
        if (frames[i].capacity == frames[i - 1].capacity &&
            frames[i].charging == frames[i - 1].charging)
            return frames[i];
    }
    const BekenReading& last = frames.back();
    if (frames.size() == 1 && last.capacity == 100 && !last.charging)
        return std::nullopt;
    return last;
}

std::optional<BekenReading> listen(HidSession& session, const HidChannel& channel,
                                   unsigned productId) {
    std::vector<Bytes> queued;
    readQueuedOrFail(session, channel.path, queued);
    std::vector<BekenReading> parsed;
    for (const auto& frame : queued) {
        const auto reading = parseFrame(frame, productId);
        if (reading)
            parsed.push_back(*reading);
    }
    if (!parsed.empty())
        return parsed.back();

    std::vector<BekenReading> frames;
    const long long deadline = driverNowMs() + kListenMs;
    while (driverNowMs() < deadline) {
        const Bytes frame = readOrFail(session, channel.path, 100);
        if (frame.empty())
            continue;
        const auto reading = parseFrame(frame, productId);
        if (!reading)
            continue;
        frames.push_back(*reading);
        const auto confirmed = pick(frames);
        if (confirmed && frames.size() > 1)
            return confirmed;
    }
    return pick(frames);
}

std::optional<BekenReading> listenReadOnlyChannel(const HidChannel& channel, unsigned productId) {
    const std::vector<Bytes> rawFrames = listenReadOnly(channel.path, kListenMs);
    std::vector<BekenReading> frames;
    for (const auto& frame : rawFrames) {
        const auto reading = parseFrame(frame, productId);
        if (reading)
            frames.push_back(*reading);
    }
    return pick(frames);
}

bool containsAny(const std::string& message, std::initializer_list<const char*> parts) {
    for (const char* part : parts) {
        if (message.find(part) != std::string::npos)
            return true;
    }
    return false;
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    std::vector<const HidChannel*> channels = vendorChannels(device);
    std::stable_sort(channels.begin(), channels.end(),
                     [](const HidChannel* a, const HidChannel* b) {
                         return a->usagePage == 0x0a && b->usagePage != 0x0a;
                     });
    std::optional<DriverError> lastError;
    for (const HidChannel* channel : channels) {
        try {
            const auto reading = listen(session, *channel, device.productId);
            if (reading) {
                BatteryReadResult result;
                result.status = ReadStatus::Ok;
                result.capacity = reading->capacity;
                result.charging = reading->charging;
                return result;
            }
        } catch (const DriverError& error) {
            lastError = error;
            const std::string message(error.what());
            if (errorIsReadFailure(error) ||
                containsAny(message, {"could not read", "cannot open"})) {
                const auto reading = listenReadOnlyChannel(*channel, device.productId);
                if (reading) {
                    BatteryReadResult result;
                    result.status = ReadStatus::Ok;
                    result.capacity = reading->capacity;
                    result.charging = reading->charging;
                    return result;
                }
            }
        }
    }
    if (lastError && !(errorIsTimeout(*lastError) ||
                       containsAny(std::string(lastError->what()),
                                   {"timeout", "could not read", "cannot open"})))
        throw *lastError;
    failDriver(DriverErrorKind::Other, "mouse is not answering");
}

} // namespace

const Driver& driverBeken() {
    static const Driver instance{
        L"beken", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
