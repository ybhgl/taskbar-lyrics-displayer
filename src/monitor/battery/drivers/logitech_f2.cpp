#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <optional>
#include <set>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned char kReport = 0xf2;
constexpr unsigned char kSoftwareId = 0x0b;
constexpr int kReplyMs = 1000;
constexpr unsigned char kBatteryFeature[] = {0x01, 0x04};

const HidChannel* channelOf(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xff03 && channel.usage == 0x01)
            return &channel;
    }
    return nullptr;
}

bool matches(const LogicalDevice& device) {
    const bool product = (device.vendorId == 0x046d && device.productId == 0x0ad8) ||
                         (device.vendorId == 0x9886 && device.productId == 0x0062);
    return product && channelOf(device);
}

const Bytes& header() {
    static const Bytes value = {0xf2, 0x01, 0x05, 0x1e, 0xfa, 0x82, 0x40, 0xce,
                                0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x00};
    return value;
}

Bytes request(unsigned char index, unsigned char fn, const Bytes& params = {}) {
    Bytes out = header();
    out.push_back(index);
    out.push_back(static_cast<unsigned char>((fn << 4) | kSoftwareId));
    out.insert(out.end(), params.begin(), params.end());
    return out;
}

struct Reply {
    bool error = false;
    Bytes data;
};

std::optional<Reply> replyTo(const Bytes& r, unsigned char index, unsigned char fn) {
    if (r.size() < header().size() + 4 || r[0] != kReport || r[1] != 0x00)
        return std::nullopt;
    const Bytes m(r.begin() + static_cast<std::ptrdiff_t>(header().size()), r.end());
    const unsigned char fnsw = static_cast<unsigned char>((fn << 4) | kSoftwareId);
    if (m.size() >= 2 && m[0] == index && m[1] == fnsw)
        return Reply{false, Bytes(m.begin() + 2, m.end())};
    if (m.size() >= 3 && m[0] == 0xff && m[1] == index && m[2] == fnsw)
        return Reply{true, {}};
    return std::nullopt;
}

std::optional<Reply> call(const HidChannel& channel, HidSession& session, unsigned char index,
                          unsigned char fn, const Bytes& params) {
    drainInput(session, channel.path);
    writeOrFail(session, channel.path, request(index, fn, params));
    const long long deadline = driverNowMs() + kReplyMs;
    while (driverNowMs() < deadline) {
        const Bytes frame = readOrFail(session, channel.path, 100);
        if (frame.empty())
            continue;
        const auto reply = replyTo(frame, index, fn);
        if (reply)
            return reply;
    }
    return std::nullopt;
}

std::optional<int> parseBatteryLevel(const Bytes& data) {
    if (data.empty() || data[0] < 1 || data[0] > 100)
        return std::nullopt;
    return static_cast<int>(data[0]);
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* channel = channelOf(device);
    if (!channel)
        failDriver(DriverErrorKind::Other, "no command channel");
    const auto feature = call(*channel, session, 0x00, 0, Bytes(kBatteryFeature, kBatteryFeature + 2));
    if (!feature)
        failDriver(DriverErrorKind::Other, "headset is not answering");
    if (feature->error || feature->data.empty() || feature->data[0] == 0)
        failDriver(DriverErrorKind::Other, "headset has no battery feature");
    const auto battery = call(*channel, session, feature->data[0], 0, {});
    if (!battery || battery->error)
        failDriver(DriverErrorKind::Offline, "headset is off");
    const auto level = parseBatteryLevel(battery->data);
    if (!level)
        failDriver(DriverErrorKind::Offline, "headset is off");
    BatteryReadResult result;
    result.status = ReadStatus::Ok;
    result.capacity = *level;
    result.charging = battery->data.size() > 2 && (battery->data[2] == 1 || battery->data[2] == 2);
    return result;
}

} // namespace

const Driver& driverLogitechF2() {
    static const Driver instance{
        L"logitech-f2", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
