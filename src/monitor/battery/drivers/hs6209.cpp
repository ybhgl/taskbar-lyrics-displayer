#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <map>
#include <optional>
#include <set>

namespace system_monitor::battery_hid {
namespace {

constexpr int kPlainMs = 1500;
constexpr int kControlMs = 2000;
constexpr int kLinkMs = 800;
constexpr int kRepokeMs = 500;

const std::map<unsigned, std::set<unsigned>>& products() {
    static const std::map<unsigned, std::set<unsigned>> table = {
        {0x1ea7, {0x0064, 0x0066, 0x0169}},
        {0x32c2, {0x0012, 0x0018, 0x0064, 0x0066}},
        {0x145f, {0x0326}},
        {0x2b89, {0x0043}},
    };
    return table;
}

const HidChannel* channelOf(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xffb5 && (channel.usage == 0 || channel.usage == 0x01))
            return &channel;
    }
    return nullptr;
}

bool matches(const LogicalDevice& device) {
    const auto found = products().find(device.vendorId);
    return found != products().end() && found->second.count(device.productId) > 0 &&
           channelOf(device);
}

const Bytes& statusRequest() {
    static const Bytes request = {0xb5, 0x01, 0, 0, 0, 0, 0, 0};
    return request;
}
const Bytes& registersRequest() {
    static const Bytes request = {0xb5, 0x05, 0, 0, 0, 0, 0, 0};
    return request;
}

struct HsFrame {
    bool hasCapacity = false;
    int capacity = 0;
    bool charging = false;
    bool hasLink = false;
    int link = 0;
};

std::optional<HsFrame> parseFrame(const Bytes& f) {
    if (f.size() < 4 || f[0] != 0xb5)
        return std::nullopt;
    if (f[1] == 0x01) {
        const int level = f[3] & 0x7f;
        if (level >= 1 && level <= 100)
            return HsFrame{true, level, false, false, 0};
        return std::nullopt;
    }
    if (f.size() >= 8 && f[1] == 0x67)
        return HsFrame{false, 0, false, true, f[7]};
    if (f.size() >= 7 && f[1] == 0x05 && f[2] == 0x94)
        return HsFrame{false, 0, false, true, f[6]};
    return std::nullopt;
}

BatteryReadResult toResult(const HsFrame& frame) {
    BatteryReadResult result;
    result.status = ReadStatus::Ok;
    result.capacity = frame.capacity;
    result.charging = frame.charging;
    return result;
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* channel = channelOf(device);
    if (!channel)
        failDriver(DriverErrorKind::Other, "no command channel");
    std::vector<Bytes> queued;
    readQueuedOrFail(session, channel->path, queued);

    std::optional<int> link;
    std::optional<DriverError> writeError;
    const auto listen = [&](auto&& until, const Bytes* request) -> std::optional<HsFrame> {
        long long nextPoke = 0;
        while (until()) {
            if (request && driverNowMs() >= nextPoke) {
                if (!session.write(channel->path, *request))
                    writeError.emplace(DriverErrorKind::CannotWrite, "cannot write to hid device");
                nextPoke = driverNowMs() + kRepokeMs;
            }
            const Bytes frame = readOrFail(session, channel->path, 100);
            if (frame.empty())
                continue;
            const auto parsed = parseFrame(frame);
            if (parsed && parsed->hasCapacity)
                return parsed;
            if (parsed && parsed->hasLink)
                link = parsed->link;
        }
        return std::nullopt;
    };

    const long long plainUntil = driverNowMs() + kPlainMs;
    const auto plain = listen([&] { return driverNowMs() < plainUntil; }, &statusRequest());
    if (plain)
        return toResult(*plain);

    setOutputReportNative(channel->path, statusRequest()); // 对应 output-report.ps1，失败忽略
    const long long sentAt = driverNowMs();
    const auto control = listen([&] { return driverNowMs() < sentAt + kControlMs; }, nullptr);
    if (control)
        return toResult(*control);

    if (!link.has_value()) {
        const long long linkUntil = driverNowMs() + kLinkMs;
        listen([&] { return driverNowMs() < linkUntil && !link.has_value(); }, &registersRequest());
    }
    if (link.has_value() && *link == 0)
        failDriver(DriverErrorKind::Offline, "mouse is off");
    if (!link.has_value() && writeError)
        throw *writeError;
    failDriver(DriverErrorKind::Other, "mouse is not answering");
}

} // namespace

const Driver& driverHs6209() {
    static const Driver instance{
        L"hs6209", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
