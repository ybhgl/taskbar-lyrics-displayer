#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <optional>
#include <regex>
#include <set>
#include <string>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kVendor = 0x3151;

const std::set<std::string>& otherDongles() {
    static const std::set<std::string> ids = {
        "0db0:197e", "0db0:8e9a", "145f:0376", "145f:038d", "25aa:2008", "25aa:4008", "25aa:4018",
        "342d:e3e0", "342d:e3e1", "342d:e3e2", "342d:e3e6", "342d:e3e7", "342d:e3e8", "342d:e3f5",
        "342d:e3f6", "342d:e3f7", "342d:e3fb", "342d:e3fc", "342d:e3fd", "347a:a302", "347a:a305",
        "379a:1804", "379a:1807", "38a9:0002", "374a:a205", "374a:a217", "374a:a220", "374a:a223",
        "374a:a226", "374a:a229", "374a:a234", "374a:a237", "374a:a251", "374a:a263", "374a:a268",
        "374a:a311", "374a:a314", "374a:a319", "374a:a322", "374a:a329", "391d:1a04", "391d:1a08",
        "391d:1a0e", "391d:1a13", "391d:1a25", "391d:1a2b", "391d:1a41", "391d:1a4e", "391d:2a05",
        "391d:2a07", "391d:2a0f",
    };
    return ids;
}

const HidChannel* channelOf(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xffff && channel.usage == 0x02)
            return &channel;
    }
    return nullptr;
}

bool hasLayout(const LogicalDevice& device) {
    bool usage1 = false;
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xffff && channel.usage == 0x01)
            usage1 = true;
    }
    return usage1 && channelOf(device);
}

bool matches(const LogicalDevice& device) {
    if (otherDongles().count(hexKey(device.vendorId, device.productId)) > 0)
        return channelOf(device) != nullptr;
    return device.vendorId == kVendor && hasLayout(device);
}

struct GearhubReading {
    bool offline = false;
    int capacity = 0;
    bool charging = false;
};

std::optional<GearhubReading> parseReply(const Bytes& frame, const std::wstring& kind) {
    if (frame.size() < 6 || frame[1] == 0xf7)
        return std::nullopt;
    bool allZero = true;
    for (size_t i = 1; i < 6; ++i) {
        if (frame[i] != 0)
            allZero = false;
    }
    if (allZero)
        return std::nullopt;
    const std::wstring paired =
        frame.size() > 7 && frame[7] == 1 ? L"keyboard"
        : (frame.size() > 7 && frame[7] == 2 ? L"mouse" : kind);
    const int level = paired == L"keyboard" ? frame[2] : frame[3];
    const int link = paired == L"keyboard" ? frame[4] : frame[5];
    if (link != 0)
        return GearhubReading{true, 0, false};
    if (level < 1 || level > 100)
        return std::nullopt;
    return GearhubReading{false, level, false};
}

std::wstring kindOf(const LogicalDevice& device) {
    try {
        static const std::wregex pattern(L"keyboard|kb\\b", std::regex_constants::icase);
        if (std::regex_search(device.product, pattern))
            return L"keyboard";
    } catch (...) {
    }
    return L"mouse";
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* channel = channelOf(device);
    if (!channel)
        failDriver(DriverErrorKind::Other, "no command channel");
    static const Bytes request =
        concat({0x00, 0xf7, 0, 0, 0, 0, 0, 0, 0x08, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    const std::wstring kind = kindOf(device);
    for (int attempt = 0; attempt < 5; ++attempt) {
        sendFeatureOrFail(session, channel->path, request);
        sleepDriverMs(15);
        const Bytes frame = getFeatureOrFail(session, channel->path, 0, 65);
        const auto reading = parseReply(frame, kind);
        if (reading && reading->offline)
            failDriver(DriverErrorKind::Offline, "mouse is off");
        if (reading) {
            BatteryReadResult result;
            result.status = ReadStatus::Ok;
            result.capacity = reading->capacity;
            result.charging.reset();
            return result;
        }
        sleepDriverMs(40);
    }
    failDriver(DriverErrorKind::Other, "receiver is not answering");
}

} // namespace

const Driver& driverGearhub() {
    static const Driver instance{
        L"gearhub", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
