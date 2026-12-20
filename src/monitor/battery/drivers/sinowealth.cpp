#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <algorithm>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kGlorious = 0x258a;
constexpr unsigned kLenth = 65;
constexpr int kAnswerAttempts = 6;
constexpr int kAnswerWaitMs = 50;
constexpr unsigned kWlmouse = 0x36a7;
constexpr unsigned kMchoseA5 = 0x2023;

const std::vector<std::pair<unsigned, unsigned>>& gloriousModels() {
    static const std::vector<std::pair<unsigned, unsigned>> models = {
        {0x2011, 0x2022}, {0x2013, 0x2024}, {0x2012, 0x2023}, {0x2014, 0x2025},
        {0x201b, 0x2035}, {0x201c, 0x2036}, {0x2019, 0x2033}, {0x201a, 0x2034},
        {0x201d, 0x2039}, {0x2018, 0x2031}, {0x2015, 0x2027}, {0x2017, 0x2029},
    };
    return models;
}

const std::set<unsigned>& layoutVendors() {
    static const std::set<unsigned> vendors = {0x373e, 0x37b0, 0x2023};
    return vendors;
}

const std::set<unsigned>& ffffOnlyVendors() {
    static const std::set<unsigned> vendors = {0x36a7};
    return vendors;
}

bool isWired(const LogicalDevice& device) {
    if (device.vendorId != kGlorious)
        return false;
    for (const auto& pair : gloriousModels()) {
        if (pair.first == device.productId)
            return true;
    }
    return false;
}

bool isGlorious(const LogicalDevice& device) {
    if (device.vendorId != kGlorious)
        return false;
    for (const auto& pair : gloriousModels()) {
        if (pair.first == device.productId || pair.second == device.productId)
            return true;
    }
    return false;
}

bool hasLayout(const LogicalDevice& device) {
    bool pageA = false;
    bool pageF = false;
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xffa0)
            pageA = true;
        if (channel.usagePage == 0xffff)
            pageF = true;
    }
    return pageA && pageF;
}

std::vector<const HidChannel*> channelsOf(const LogicalDevice& device) {
    std::vector<const HidChannel*> main;
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xffff || (isGlorious(device) && channel.interfaceNumber == 2))
            main.push_back(&channel);
    }
    std::stable_sort(main.begin(), main.end(), [](const HidChannel* a, const HidChannel* b) {
        return static_cast<int>(b->interfaceNumber == 2) - static_cast<int>(a->interfaceNumber == 2) < 0;
    });
    if (hexKey(device.vendorId, device.productId) != "373e:0047")
        return main;

    std::vector<const HidChannel*> others;
    for (const auto& channel : device.channels) {
        if (channel.usagePage < 0xff00)
            continue;
        if (std::find(main.begin(), main.end(), &channel) != main.end())
            continue;
        others.push_back(&channel);
    }
    std::stable_sort(others.begin(), others.end(), [](const HidChannel* a, const HidChannel* b) {
        return static_cast<int>(b->usage == 1) - static_cast<int>(a->usage == 1) < 0;
    });
    main.insert(main.end(), others.begin(), others.end());
    return main;
}

bool ffffOnly(const LogicalDevice& device) {
    return ffffOnlyVendors().count(device.vendorId) > 0 ||
           hexKey(device.vendorId, device.productId) == "373e:0047";
}

bool matches(const LogicalDevice& device) {
    if (isGlorious(device))
        return !channelsOf(device).empty();
    if (ffffOnly(device)) {
        for (const auto& channel : device.channels) {
            if (channel.usagePage == 0xffff)
                return true;
        }
        return false;
    }
    return layoutVendors().count(device.vendorId) > 0 && hasLayout(device);
}

Bytes requestFrame() {
    Bytes frame(kLenth, 0);
    frame[3] = 0x02;
    frame[4] = 0x02;
    frame[6] = 0x83;
    return frame;
}

struct SinowealthReading {
    bool offline = false;
    int capacity = 0;
    bool charging = false;
};

std::optional<SinowealthReading> parseReply(const Bytes& raw, bool wired, unsigned vendorId) {
    if (raw.size() < 9 || raw[6] != 0x83)
        return std::nullopt;
    if (raw[1] == 0xa4)
        return SinowealthReading{true, 0, false};
    const bool mchose = vendorId == kMchoseA5 && raw[8] >= 1 && raw[8] <= 100;
    if (raw[1] != 0xa1 && !(raw[1] == 0xa2 && vendorId == kWlmouse) && !mchose)
        return std::nullopt;
    const int capacity = std::min(100, std::max(1, static_cast<int>(raw[8])));
    return SinowealthReading{false, capacity, raw[7] == 1 || (wired && raw[8] < 100)};
}

SinowealthReading readFrom(HidSession& session, const HidChannel& channel, bool wired,
                           unsigned vendorId) {
    sendFeatureOrFail(session, channel.path, requestFrame());
    for (int attempt = 0; attempt < kAnswerAttempts; ++attempt) {
        sleepDriverMs(kAnswerWaitMs);
        const Bytes answer = getFeatureOrFail(session, channel.path, 0x00, kLenth);
        const auto reading = parseReply(answer, wired, vendorId);
        if (reading && reading->offline)
            failDriver(DriverErrorKind::Offline, "mouse is off");
        if (reading)
            return *reading;
    }
    failDriver(DriverErrorKind::Timeout, "timeout waiting for battery response");
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    DriverError lastError(DriverErrorKind::Other, "no command channel");
    bool hasError = false;
    for (const HidChannel* channel : channelsOf(device)) {
        try {
            const SinowealthReading reading =
                readFrom(session, *channel, isWired(device), device.vendorId);
            BatteryReadResult result;
            result.status = ReadStatus::Ok;
            result.capacity = reading.capacity;
            result.charging = reading.charging;
            return result;
        } catch (const DriverError& error) {
            lastError = error;
            hasError = true;
            if (errorIsOff(error))
                break;
        }
    }
    if (hasError)
        throw lastError;
    failDriver(DriverErrorKind::Timeout, "timeout waiting for battery response");
}

} // namespace

const Driver& driverSinowealth() {
    static const Driver instance{
        L"sinowealth", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
