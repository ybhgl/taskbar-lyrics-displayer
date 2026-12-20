#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"
#include "monitor/battery/lightspeed.h"

#include <algorithm>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kLogitech = 0x046d;
constexpr unsigned char kLong = 0x11;
constexpr size_t kLongLength = 20;
constexpr unsigned char kSoftwareId = 0x0b;
constexpr unsigned char kRootIndex = 0x00;
constexpr unsigned char kErrorIndex = 0xff;
constexpr unsigned char kOldErrorIndex = 0x8f;
constexpr unsigned char kDirect = 0xff;
constexpr int kReceiverSlots[] = {1, 2, 3, 4, 5, 6};
constexpr int kReplyMs = 400;
constexpr unsigned kUnifiedBattery = 0x1004;
constexpr unsigned kBatteryStatus = 0x1000;
constexpr unsigned kBatteryVoltage = 0x1001;
constexpr unsigned char kShort = 0x10;
constexpr size_t kShortLength = 7;
constexpr unsigned char kReadShortRegister = 0x81;
constexpr unsigned char kInvalidAddress = 0x02;

const std::vector<std::pair<int, int>>& cellCurve() {
    static const std::vector<std::pair<int, int>> curve = {
        {4190, 100}, {4060, 90}, {3980, 80}, {3920, 70}, {3870, 60}, {3830, 50},
        {3790, 40},  {3760, 30}, {3730, 20}, {3690, 10}, {3500, 0},
    };
    return curve;
}

bool isUnreachable(unsigned char value) {
    return value == 0x04 || value == 0x08 || value == 0x09;
}

const HidChannel* findChannelOn(const LogicalDevice& device, unsigned page, int usage) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == page && static_cast<int>(channel.usage) == usage)
            return &channel;
    }
    return nullptr;
}

const HidChannel* channelOf(const LogicalDevice& device) {
    if (const HidChannel* c = findChannelOn(device, 0xff00, 0x02))
        return c;
    if (const HidChannel* c = findChannelOn(device, 0xff43, 0x0202))
        return c;
    return findChannelOn(device, 0xff43, 0x0302);
}

const HidChannel* shortChannelOf(const LogicalDevice& device) {
    return findChannelOn(device, 0xff00, 0x01);
}

bool matches(const LogicalDevice& device) {
    return device.vendorId == kLogitech && channelOf(device) != nullptr;
}

struct HidppReading {
    int capacity = 0;
    bool charging = false;
    int voltageMv = -1;
};

Bytes request(unsigned char device, unsigned char index, unsigned char fn, const Bytes& params = {},
              unsigned char sw = kSoftwareId) {
    Bytes out;
    out.push_back(kLong);
    out.push_back(device);
    out.push_back(index);
    out.push_back(static_cast<unsigned char>((fn << 4) | sw));
    out.insert(out.end(), params.begin(), params.end());
    return pad(out, kLongLength);
}

std::string endsWithNumber(const char* prefix, unsigned char value) {
    return std::string(prefix) + std::to_string(static_cast<int>(value));
}

std::optional<Bytes> replyTo(const Bytes& frame, unsigned char device, unsigned char index,
                             unsigned char fn, unsigned char sw = kSoftwareId) {
    if (frame.size() < 6 || frame[1] != device)
        return std::nullopt;
    if (frame[2] == kErrorIndex || frame[2] == kOldErrorIndex) {
        if (frame[3] != index || frame[4] != static_cast<unsigned char>((fn << 4) | sw))
            return std::nullopt;
        if (frame[2] == kOldErrorIndex && isUnreachable(frame[5]))
            failDriver(DriverErrorKind::Offline, "device is off");
        failDriver(DriverErrorKind::Other,
                   endsWithNumber("device refused the request (error ", frame[5]) + ")");
    }
    if (frame[2] != index || frame[3] != static_cast<unsigned char>((fn << 4) | sw))
        return std::nullopt;
    return Bytes(frame.begin() + 4, frame.end());
}

Bytes call(HidSession& session, const HidChannel& channel, unsigned char device,
           unsigned char index, unsigned char fn, const Bytes& params = {},
           unsigned char sw = kSoftwareId) {
    return exchangeRead<Bytes>(
        session, channel.path, request(device, index, fn, params, sw),
        [device, index, fn, sw](const Bytes& frame) { return replyTo(frame, device, index, fn, sw); },
        kReplyMs);
}

unsigned char featureIndex(HidSession& session, const HidChannel& channel, unsigned char device,
                           unsigned feature, unsigned char sw = kSoftwareId) {
    Bytes params = call(session, channel, device, kRootIndex, 0,
                        Bytes{static_cast<unsigned char>(feature >> 8),
                              static_cast<unsigned char>(feature & 0xff)},
                        sw);
    return params.empty() ? 0 : params[0];
}

HidppReading parseUnified(const Bytes& p) {
    if (p.size() < 3)
        return {};
    int capacity = p[0];
    if (capacity == 0) {
        static const std::pair<unsigned char, int> levels[] = {
            {8, 100}, {4, 50}, {2, 20}, {1, 5},
        };
        capacity = 0;
        for (const auto& [bit, level] : levels) {
            if (p[1] & bit) {
                capacity = level;
                break;
            }
        }
    }
    const bool full = p[2] == 3;
    return HidppReading{full ? 100 : capacity, p[2] == 1 || p[2] == 2 || full, -1};
}

HidppReading parseStatus(const Bytes& p) {
    if (p.size() < 3)
        return {};
    const bool full = p[2] == 3;
    return HidppReading{full ? 100 : static_cast<int>(p[0]),
                        p[2] == 1 || p[2] == 2 || p[2] == 4 || full, -1};
}

HidppReading parseVoltage(const Bytes& p) {
    if (p.size() < 3)
        return {};
    const int voltageMv = (static_cast<int>(p[0]) << 8) | p[1];
    const bool charging = (p[2] & 0x80) != 0 && (p[2] & 0x07) < 2;
    int capacity = 100;
    if (!(charging && (p[2] & 0x07) == 1))
        capacity = static_cast<int>(fromVoltage(voltageMv, cellCurve()));
    return HidppReading{capacity, charging, voltageMv};
}

HidppReading parseCharge(const Bytes& p) {
    if (p.empty())
        return {};
    const int status = p.size() > 2 ? (p[2] & 0xf0) : 0;
    const bool full = status == 0x90;
    return HidppReading{full ? 100 : static_cast<int>(p[0]), status == 0x50 || full, -1};
}

HidppReading parseLevel(const Bytes& p) {
    if (p.size() < 2)
        return {};
    const bool full = (p[1] & 0x22) == 0x22;
    int capacity = 0;
    if (!full) {
        switch (p[0]) {
        case 7: capacity = 90; break;
        case 5: capacity = 50; break;
        case 3: capacity = 20; break;
        case 1: capacity = 5; break;
        default: capacity = 0; break;
        }
    } else {
        capacity = 100;
    }
    return HidppReading{capacity, (p[1] & 0x21) == 0x21 || full, -1};
}

std::optional<Bytes> registerReply(const Bytes& frame, unsigned char device, unsigned char reg) {
    if (frame.size() < 7 || frame[0] != kShort || frame[1] != device)
        return std::nullopt;
    if (frame[2] == kOldErrorIndex && frame[3] == kReadShortRegister && frame[4] == reg) {
        if (isUnreachable(frame[5]))
            failDriver(DriverErrorKind::Offline, "device is off");
        if (frame[5] == kInvalidAddress)
            failDriver(DriverErrorKind::Other, "device refused the request (no such register)");
        failDriver(DriverErrorKind::Other,
                   endsWithNumber("device refused the request (error ", frame[5]) + ")");
    }
    if (frame[2] != kReadShortRegister || frame[3] != reg)
        return std::nullopt;
    return Bytes(frame.begin() + 4, frame.begin() + 7);
}

Bytes readRegister(HidSession& session, const HidChannel& channel, unsigned char device,
                   unsigned char reg) {
    const Bytes req = pad(Bytes{kShort, device, kReadShortRegister, reg}, kShortLength);
    return exchangeRead<Bytes>(
        session, channel.path, req,
        [device, reg](const Bytes& frame) { return registerReply(frame, device, reg); }, kReplyMs);
}

struct FeatureDef {
    unsigned feature;
    unsigned char fn;
    HidppReading (*parse)(const Bytes&);
};

const FeatureDef kFeatures[] = {
    {kUnifiedBattery, 1, parseUnified},
    {kBatteryStatus, 0, parseStatus},
    {kBatteryVoltage, 0, parseVoltage},
};

struct LegacyDef {
    unsigned char reg;
    HidppReading (*parse)(const Bytes&);
};
const LegacyDef kRegisters[] = {
    {0x0d, parseCharge},
    {0x07, parseLevel},
};

struct Route {
    int device = 0;
    int index = 0;
    const FeatureDef* feature = nullptr;
    const HidChannel* via = nullptr;
    unsigned char reg = 0;
    HidppReading (*legacyParse)(const Bytes&) = nullptr;
};

std::map<std::wstring, Route>& routes() {
    static std::map<std::wstring, Route> value;
    return value;
}

bool isOutcome(const DriverError& error) {
    const std::string message(error.what());
    const auto starts = [&](const char* prefix) { return message.rfind(prefix, 0) == 0; };
    return starts("timeout waiting") || starts("device is off") || starts("device refused");
}

int errorWeight(const DriverError& error) {
    const std::string message(error.what());
    if (message.rfind("device refused", 0) == 0)
        return 3;
    if (message.size() >= 7 &&
        message.compare(message.size() - 7, 7, "is off") == 0)
        return 2;
    return 1;
}

struct OldRoute {
    std::optional<Route> route;
    std::optional<DriverError> failure;
};

OldRoute findOldRoute(HidSession& session, const HidChannel& shortChannel,
                      const std::vector<unsigned char>& slots) {
    OldRoute result;
    for (unsigned char device : slots) {
        for (const auto& entry : kRegisters) {
            try {
                readRegister(session, shortChannel, device, entry.reg);
                Route route;
                route.device = device;
                route.via = &shortChannel;
                route.reg = entry.reg;
                route.legacyParse = entry.parse;
                result.route = route;
                return result;
            } catch (const DriverError& error) {
                if (!isOutcome(error))
                    throw;
                if (std::string(error.what()).find("no such register") != std::string::npos)
                    continue;
                if (!result.failure || errorWeight(error) > errorWeight(*result.failure))
                    result.failure = error;
                break;
            }
        }
    }
    return result;
}

std::vector<unsigned char> slotsOf(const LogicalDevice& device) {
    if (device.receiver)
        return {static_cast<unsigned char>(device.receiver->slot)};
    bool receiverName = false;
    try {
        static const std::wregex pattern(L"receiver", std::regex_constants::icase);
        receiverName = std::regex_search(device.product, pattern);
    } catch (...) {
    }
    if (receiverName)
        return {1, 2, 3, 4, 5, 6};
    return {kDirect, 1, 2, 3, 4, 5, 6};
}

Route findRoute(HidSession& session, const HidChannel& channel, const LogicalDevice& device) {
    const std::vector<unsigned char> slots = slotsOf(device);
    std::optional<DriverError> failure;
    std::vector<unsigned char> silent;
    for (unsigned char target : slots) {
        for (const auto& entry : kFeatures) {
            try {
                const unsigned char index =
                    featureIndex(session, channel, target, entry.feature);
                if (index) {
                    Route route;
                    route.device = target;
                    route.index = index;
                    route.feature = &entry;
                    return route;
                }
            } catch (const DriverError& error) {
                if (!isOutcome(error))
                    throw;
                if (!failure || errorWeight(error) > errorWeight(*failure))
                    failure = error;
                if (errorWeight(error) == 1 && target != kDirect)
                    silent.push_back(target);
                break;
            }
        }
    }
    const HidChannel* shortChannel = shortChannelOf(device);
    if (shortChannel && !silent.empty()) {
        OldRoute old = findOldRoute(session, *shortChannel, silent);
        if (old.route)
            return *old.route;
        if (old.failure && (!failure || errorWeight(*old.failure) > errorWeight(*failure)))
            failure = old.failure;
    }
    if (!failure)
        failDriver(DriverErrorKind::Other, "no battery feature found");
    if (errorWeight(*failure) == 1)
        failDriver(DriverErrorKind::Other, "device is not answering");
    throw *failure;
}

HidppReading readRoute(HidSession& session, const HidChannel& channel, const Route& route) {
    Bytes params;
    HidppReading reading;
    if (route.via) {
        params = readRegister(session, *route.via,
                              static_cast<unsigned char>(route.device), route.reg);
        reading = route.legacyParse(params);
    } else {
        params = call(session, channel, static_cast<unsigned char>(route.device),
                      static_cast<unsigned char>(route.index), route.feature->fn);
        reading = route.feature->parse(params);
    }
    if (!reading.capacity)
        failDriver(DriverErrorKind::Other, "waiting for device to report");
    return reading;
}

HidppReading readOn(HidSession& session, const HidChannel& channel, const LogicalDevice& device) {
    const auto receiver = device.receiver;
    const std::wstring key =
        receiver ? channel.path + L"|" + std::to_wstring(receiver->wpid) : channel.path;
    std::optional<Route> known;
    const auto found = routes().find(key);
    if (found != routes().end())
        known = found->second;
    if (known && receiver && known->device != receiver->slot) {
        routes().erase(key);
        known.reset();
    }
    if (known) {
        try {
            return readRoute(session, channel, *known);
        } catch (const DriverError& error) {
            routes().erase(key);
            if (!isOutcome(error))
                throw;
        }
    }
    const Route route = findRoute(session, channel, device);
    routes()[key] = route;
    try {
        return readRoute(session, channel, route);
    } catch (...) {
        routes().erase(key);
        throw;
    }
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* channel = channelOf(device);
    if (!channel)
        failDriver(DriverErrorKind::Other, "no command channel");
    const HidppReading reading = readOn(session, *channel, device);
    BatteryReadResult result;
    result.status = ReadStatus::Ok;
    result.capacity = reading.capacity;
    result.charging = reading.charging;
    if (reading.voltageMv > 0)
        result.voltageMv = reading.voltageMv;
    return result;
}

} // namespace

const Driver& driverHidpp() {
    static const Driver instance{
        L"hidpp", matches, readBattery, true, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
