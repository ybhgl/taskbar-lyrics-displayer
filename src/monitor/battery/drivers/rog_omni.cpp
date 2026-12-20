#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <optional>
#include <regex>
#include <string>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kAsus = 0x0b05;
constexpr unsigned kOmni = 0x1ace;

struct Slot {
    const wchar_t* pattern;
    Bytes request;
};

const Slot& mouseSlot() {
    static const Slot slot{L"mi_02&col03", pad({0x03, 0x12, 0x07}, 64)};
    return slot;
}
const Slot& keyboardSlot() {
    static const Slot slot{L"mi_02&col02", pad({0x02, 0x12, 0x01}, 64)};
    return slot;
}

std::vector<const HidChannel*> vendorChannels(const LogicalDevice& device) {
    std::vector<const HidChannel*> channels;
    for (const auto& channel : device.channels) {
        if (channel.usagePage >= 0xff00)
            channels.push_back(&channel);
    }
    return channels;
}

bool matches(const LogicalDevice& device) {
    return device.vendorId == kAsus && device.productId == kOmni &&
           !vendorChannels(device).empty();
}

struct RogReading {
    bool asleep = false;
    int capacity = 0;
    bool charging = false;
};

std::optional<RogReading> parseMouse(const Bytes& f) {
    if (f.size() < 3 || f[0] != 0x03)
        return std::nullopt;
    if (f[1] == 0xff && f[2] == 0xaa)
        return RogReading{true, 0, false};
    if (f.size() < 11 || f[1] != 0x12 || f[2] != 0x07)
        return std::nullopt;
    const bool charging = f[10] != 0;
    if (f[5] > 100 || (f[5] == 0 && !charging))
        return RogReading{true, 0, false};
    return RogReading{false, f[5], charging};
}

std::optional<RogReading> parseKeyboard(const Bytes& f) {
    if (f.size() < 3 || f[0] != 0x02)
        return std::nullopt;
    if (f[1] == 0xff && f[2] == 0xaa)
        return RogReading{true, 0, false};
    if (f.size() < 10 || f[1] != 0x12 || f[2] != 0x01)
        return std::nullopt;
    if (f[6] < 1 || f[6] > 100)
        return RogReading{true, 0, false};
    return RogReading{false, f[6], f[9] == 1};
}

std::vector<const HidChannel*> candidates(const LogicalDevice& device, const Slot& slot) {
    std::vector<const HidChannel*> named;
    try {
        const std::wregex pattern(slot.pattern, std::regex_constants::icase);
        for (const HidChannel* channel : vendorChannels(device)) {
            if (std::regex_search(channel->path, pattern))
                named.push_back(channel);
        }
    } catch (...) {
    }
    return named.empty() ? vendorChannels(device) : named;
}

using RogParse = std::optional<RogReading> (*)(const Bytes&);

RogReading ask(const LogicalDevice& device, const Slot& slot, RogParse parse, HidSession& session) {
    std::optional<DriverError> lastError;
    for (const HidChannel* channel : candidates(device, slot)) {
        try {
            return exchangeRead<RogReading>(session, channel->path, slot.request, parse, 1000);
        } catch (const DriverError& error) {
            lastError = error;
        }
    }
    if (lastError)
        throw *lastError;
    failDriver(DriverErrorKind::Other, "no command channel");
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    bool answered = false;
    for (int i = 0; i < 2; ++i) {
        const Slot& slot = i == 0 ? mouseSlot() : keyboardSlot();
        const RogParse parse = i == 0 ? parseMouse : parseKeyboard;
        try {
            const RogReading result = ask(device, slot, parse, session);
            answered = true;
            if (!result.asleep) {
                BatteryReadResult out;
                out.status = ReadStatus::Ok;
                out.capacity = result.capacity;
                out.charging = result.charging;
                return out;
            }
        } catch (const DriverError&) {
        }
    }
    if (answered)
        failDriver(DriverErrorKind::Offline, "device is off");
    failDriver(DriverErrorKind::Other, "receiver is not answering");
}

} // namespace

const Driver& driverRogOmni() {
    static const Driver instance{
        L"rog-omni", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
