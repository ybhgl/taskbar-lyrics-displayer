#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned char kReportOut = 0x06;
constexpr unsigned kReportSize = 62;
constexpr unsigned char kRouteHeadset = 0x80;
constexpr size_t kFragmentOffset = 3;
constexpr unsigned char kMarker = 0x05;
constexpr unsigned char kTypeResponse = 0x5b;
constexpr unsigned char kTypeResult = 0x5d;
constexpr int kScriptTimeoutMs = 6000;
constexpr unsigned char kCommand[2] = {0xd6, 0x0c};

const std::map<unsigned, std::set<unsigned>>& products() {
    static const std::map<unsigned, std::set<unsigned>> table = {
        {0x3329, {0x4b19, 0x4b18, 0x4b29, 0x4b28, 0x4b1e, 0x4ba9}},
        {0x34f0, {0x3210, 0x5310}},
        {0x10f5, {0x2280, 0x223c, 0x2232, 0x2275, 0x224c, 0x225a, 0x2238, 0x2242}},
    };
    return table;
}

bool matches(const LogicalDevice& device) {
    const auto found = products().find(device.vendorId);
    return found != products().end() && found->second.count(device.productId) > 0;
}

int preference(const HidChannel& channel) {
    if (channel.usagePage == 0xff13 && channel.usage == 0x01)
        return 2;
    return channel.usagePage >= 0xff00 ? 1 : 0;
}

std::vector<const HidChannel*> candidates(const LogicalDevice& device) {
    std::vector<const HidChannel*> channels;
    for (const auto& channel : device.channels)
        channels.push_back(&channel);
    std::stable_sort(channels.begin(), channels.end(),
                     [](const HidChannel* a, const HidChannel* b) {
                         return preference(*b) < preference(*a);
                     });
    return channels;
}

Bytes buildRequest() {
    Bytes body = {kCommand[0], kCommand[1], 0x00};
    Bytes message = {kMarker, 0x5a, static_cast<unsigned char>(body.size()), 0x00};
    message.insert(message.end(), body.begin(), body.end());
    Bytes out;
    out.push_back(kReportOut);
    out.push_back(static_cast<unsigned char>(message.size()));
    out.push_back(kRouteHeadset);
    out.insert(out.end(), message.begin(), message.end());
    return pad(out, kReportSize);
}

struct AudezeReading {
    bool off = false;
    int capacity = 0;
    bool charging = false;
};

std::optional<AudezeReading> parseReports(const std::vector<Bytes>& reports) {
    std::vector<unsigned char> stream;
    for (const auto& report : reports) {
        if (report.size() < 2)
            continue;
        const size_t length = report[1];
        const size_t end = std::min(report.size(), kFragmentOffset + length);
        if (length > 0 && kFragmentOffset < end)
            stream.insert(stream.end(), report.begin() + kFragmentOffset, report.begin() + end);
    }
    size_t i = 0;
    while (i + 4 <= stream.size()) {
        if (stream[i] != kMarker) {
            ++i;
            continue;
        }
        const unsigned char type = stream[i + 1];
        const size_t size = static_cast<size_t>(stream[i + 2]) |
                            (static_cast<size_t>(stream[i + 3]) << 8);
        const size_t bodyEnd = std::min(stream.size(), i + 4 + size);
        Bytes body(stream.begin() + static_cast<std::ptrdiff_t>(i + 4),
                   stream.begin() + static_cast<std::ptrdiff_t>(bodyEnd));
        if (body.size() >= 2 && body[0] == kCommand[0] && body[1] == kCommand[1]) {
            if (type == kTypeResult && body.size() >= 5 && body[2] == 0x00)
                return AudezeReading{false, std::min(static_cast<int>(body[4]), 100), false};
            if (type == kTypeResponse && body[2] != 0x00)
                return AudezeReading{true, 0, false};
        }
        i += 4 + size;
    }
    return std::nullopt;
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    DriverError lastError(DriverErrorKind::Other, "no command channel");
    bool hasError = false;
    (void)session;
    for (const HidChannel* channel : candidates(device)) {
        std::vector<Bytes> reports;
        if (!inputReportExchange(channel->path, buildRequest(), kReportSize, 7, 2500, reports)) {
            lastError = DriverError(DriverErrorKind::Other, "could not read device");
            hasError = true;
            continue;
        }
        const auto reading = parseReports(reports);
        if (reading && !reading->off) {
            BatteryReadResult result;
            result.status = ReadStatus::Ok;
            result.capacity = reading->capacity;
            result.charging.reset();
            return result;
        }
        failDriver(DriverErrorKind::Offline, "headset is off");
    }
    if (hasError)
        throw lastError;
    failDriver(DriverErrorKind::Other, "no command channel");
}

} // namespace

const Driver& driverAudeze() {
    static const Driver instance{
        L"audeze", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
