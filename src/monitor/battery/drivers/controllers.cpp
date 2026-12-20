#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kFlydigi = 0x37d7;
constexpr unsigned kFlydigiDock = 0x6001;
constexpr unsigned kEightBitDo = 0x2dc8;
constexpr unsigned kUltimate2OnDongle = 0x6013;
constexpr unsigned kGameSir = 0x3537;

const std::set<unsigned>& flydigiIds() {
    static const std::set<unsigned> ids = {0x2401, 0x2501, 0x2502};
    return ids;
}
const std::set<unsigned>& eightBitDoIds() {
    static const std::set<unsigned> ids = {0x6012, 0x6011, 0x202f};
    return ids;
}
const std::set<unsigned>& eightBitDoConfig() {
    static const std::set<unsigned> ids = {0x310b};
    return ids;
}
const std::set<std::string>& sInputIds() {
    static const std::set<std::string> ids = {"2e8a:10c6", "2e8a:10df", "2e8a:10dd",
                                              "2e8a:10e0", "2e8a:10e5", "38d2:1014"};
    return ids;
}
const std::set<unsigned>& gameSirC2Ids() {
    static const std::set<unsigned> ids = {0x0575, 0x101d, 0x102a, 0x1053, 0x100b};
    return ids;
}
const std::set<unsigned>& gameSirG7Ids() {
    static const std::set<unsigned> ids = {
        0x10b7, 0x10b9, 0x10cd, 0x10ce, 0x10c5, 0x10c6, 0x10fd, 0x10fe, 0x10c7, 0x10c8,
        0x10c9, 0x10ca, 0x10cb, 0x10cc, 0x1032, 0x1033, 0x1034, 0x1035, 0x1036, 0x1037,
        0x0913, 0x0914, 0x0929, 0x092a, 0x0927, 0x0928, 0x10fb, 0x10fc, 0x10b8,
    };
    return ids;
}

const HidChannel* hasChannel(const LogicalDevice& device, unsigned page, int usage = -1) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage != page)
            continue;
        if (usage < 0 || static_cast<int>(channel.usage) == usage)
            return &channel;
    }
    return nullptr;
}

struct PadReading {
    bool offline = false;
    std::optional<int> capacity;
    std::optional<bool> charging;
};

PadReading capacityReading(int capacity, bool charging) {
    return PadReading{false, capacity, charging};
}

struct ListenOptions {
    int ms = 2000;
    int repoke = 700;
    std::function<std::vector<Bytes>()> request;
};

template <typename Parse>
auto listen(const HidChannel& channel, HidSession& session, Parse&& parse, ListenOptions options = {})
    -> decltype(parse(Bytes{})) {
    using Reading = typename std::decay<decltype(*parse(Bytes{}))>::type;
    std::vector<Bytes> queued;
    readQueuedOrFail(session, channel.path, queued);
    std::optional<Reading> last;
    for (const auto& frame : queued) {
        auto reading = parse(frame);
        if (reading)
            last = std::move(reading);
    }
    if (last && !options.request)
        return last;
    const long long deadline = driverNowMs() + options.ms;
    long long next = 0;
    while (driverNowMs() < deadline) {
        if (options.request && driverNowMs() >= next) {
            for (const auto& request : options.request())
                writeOrFail(session, channel.path, request);
            next = driverNowMs() + options.repoke;
        }
        const Bytes frame = readOrFail(session, channel.path, 100);
        auto reading = parse(frame);
        if (reading)
            return reading;
    }
    return std::optional<Reading>();
}

// ---- 解析器 ----

std::optional<PadReading> parseFlydigi(const Bytes& f, unsigned productId) {
    const bool shifted = f.size() > 2 && f[1] == 0x5a && f[2] == 0xa5;
    const size_t start = shifted ? 1 : 0;
    const Bytes r(f.begin() + static_cast<std::ptrdiff_t>(start), f.end());
    if (r.size() < 12 || r[0] != 0x5a || r[1] != 0xa5 || r[2] != 0x01)
        return std::nullopt;
    const int status = r[11] >> 4;
    if (status > 2)
        return std::nullopt;
    if (status == 2)
        return PadReading{false, 100, false};
    const int level = (r[11] & 0x0f) * (productId == 0x2502 ? 10 : 20);
    if (level >= 1 && level <= 100)
        return PadReading{false, level, status == 1};
    return std::nullopt;
}

std::optional<PadReading> parseFlydigiDock(const Bytes& f) {
    const bool shifted = f.size() > 1 && f[0] != 0x5a && f[1] == 0x5a;
    const Bytes r(f.begin() + (shifted ? 1 : 0), f.end());
    if (r.size() < 9 || r[0] != 0x5a || r[1] != 0xa5 || r[2] != 0xef)
        return std::nullopt;
    if (r[7] != 1)
        return PadReading{true, std::nullopt, std::nullopt};
    if (r[8] >= 1 && r[8] <= 5)
        return PadReading{false, r[8] * 20, false};
    if (r[8] == 6)
        return PadReading{false, std::nullopt, true};
    return std::nullopt;
}

std::optional<PadReading> parse8BitDo(const Bytes& f) {
    if (f.size() < 15 || (f[0] != 0x01 && f[0] != 0x03 && f[0] != 0x04))
        return std::nullopt;
    const int level = f[14] & 0x7f;
    if (level < 1 || level > 100)
        return std::nullopt;
    return PadReading{false, level, level < 100 && (f[14] & 0x80) != 0};
}

struct DeviceType {
    int type = 0;
};

std::optional<DeviceType> parseDeviceType(const Bytes& f) {
    if (f.size() < 24 || f[0] != 0x02 || f[1] != 0x04 || f[4] == 0x21 || f[5] != 0x01)
        return std::nullopt;
    return DeviceType{f[22] | (f[23] << 8)};
}

std::optional<PadReading> parseUltimate2(const Bytes& f) {
    if (f.size() < 19 || f[0] != 0x02 || f[1] != 0x04 || f[4] != 0x21 || f[5] != 0x01)
        return std::nullopt;
    const int level = f[18] & 0x7f;
    if (level < 1 || level > 100)
        return std::nullopt;
    return PadReading{false, level, level < 100 && (f[18] & 0x80) != 0};
}

std::optional<PadReading> parseSteam2015(const Bytes& f) {
    if (f.size() < 15 || f[0] != 0x01 || f[1] != 0x00)
        return std::nullopt;
    if (f[2] == 0x03 && f[4] == 0x01)
        return PadReading{true, std::nullopt, std::nullopt};
    if (f[2] != 0x04 || f[14] < 1 || f[14] > 100)
        return std::nullopt;
    return PadReading{false, f[14], std::nullopt};
}

std::optional<PadReading> parseSteam2026(const Bytes& f) {
    if (f.size() < 3 || f[0] != 0x43 || f[2] < 1 || f[2] > 100)
        return std::nullopt;
    if (f[1] != 1 && f[1] != 2 && f[1] != 4)
        return std::nullopt;
    return PadReading{false, f[2], f[1] == 2};
}

std::optional<PadReading> parseShield(const Bytes& f) {
    if (f.size() < 6 || f[0] != 0x03 || f[1] != 0x07 || f[5] > 5)
        return std::nullopt;
    return PadReading{false, f[5] * 20, std::nullopt};
}

std::optional<PadReading> parseLuna(const Bytes& f) {
    if (f.size() < 2 || f[0] != 0x04 || f[1] == 0)
        return std::nullopt;
    return PadReading{false, static_cast<int>(std::lround(static_cast<double>(f[1]) / 255.0 * 100.0)),
                      std::nullopt};
}

std::optional<PadReading> parseSInput(const Bytes& f) {
    if (f.size() < 3 || f[0] != 0x01 || (f[1] != 2 && f[1] != 3 && f[1] != 4))
        return std::nullopt;
    if (f[1] == 3)
        return PadReading{false, 100, false};
    if (f[2] < 1 || f[2] > 100)
        return std::nullopt;
    return PadReading{false, f[2], f[1] == 2};
}

std::optional<PadReading> parseGameSirC2(const Bytes& f) {
    if (f.size() < 37 || f[0] != 0x12 || f[36] < 1 || f[36] > 100)
        return std::nullopt;
    return PadReading{false, f[36], f[35] == 1};
}

std::optional<PadReading> parseGameSirG7(const Bytes& f) {
    if (f.size() < 37 || f[0] != 0x12 || f[36] < 1 || f[36] > 100)
        return std::nullopt;
    return PadReading{false, f[36], (f[35] & 1) == 1};
}

bool isEmptyGameSir(const Bytes& f) {
    return f.size() >= 37 && f[0] == 0x12 && !f[1] && !f[2] && !f[3] && !f[4] && !f[36];
}

// ---- 计划检测 ----

std::vector<Bytes> flydigiRequests(unsigned productId) {
    const unsigned char id = productId == 0x2501 ? 0x03 : 0x00;
    return {Bytes{id, 0x5a, 0xa5, 0x01, 0x02, 0x03}, Bytes{id, 0x5a, 0xa5, 0x01, 0x02, 0x00}};
}

bool isCyclone2(const LogicalDevice& device) {
    if (gameSirC2Ids().count(device.productId) == 0)
        return false;
    if (device.productId != 0x0575)
        return true;
    try {
        static const std::wregex pattern(L"cyclone", std::regex_constants::icase);
        return std::regex_search(device.product, pattern);
    } catch (...) {
        return false;
    }
}

bool matches(const LogicalDevice& device) {
    const bool pad = hasChannel(device, 0x01, 0x05) || hasChannel(device, 0x01, 0x04);
    if (device.vendorId == kFlydigi && flydigiIds().count(device.productId) > 0)
        return hasChannel(device, 0xffa0, 0x01) != nullptr;
    if (device.vendorId == kFlydigi && device.productId == kFlydigiDock)
        return hasChannel(device, 0xffa0, 0x01) != nullptr;
    if (device.vendorId == kEightBitDo &&
        (eightBitDoIds().count(device.productId) > 0 ||
         eightBitDoConfig().count(device.productId) > 0)) {
        const bool config =
            eightBitDoConfig().count(device.productId) > 0 && hasChannel(device, 0xff7a, 0x01);
        const bool usePad = eightBitDoIds().count(device.productId) > 0 && pad;
        return usePad || config;
    }
    if (device.vendorId == 0x28de && device.productId == 0x1142)
        return hasChannel(device, 0xff00) != nullptr;
    if (device.vendorId == 0x28de && device.productId >= 0x1302 && device.productId <= 0x1305) {
        const HidChannel* channel = nullptr;
        for (const auto& c : device.channels) {
            if (c.usagePage >= 0xff00) {
                channel = &c;
                break;
            }
        }
        if (!channel && pad) {
            for (const auto& c : device.channels) {
                if (c.usagePage == 0x01 && (c.usage == 0x05 || c.usage == 0x04)) {
                    channel = &c;
                    break;
                }
            }
        }
        return channel != nullptr;
    }
    if (device.vendorId == 0x0955 && (device.productId == 0x7210 || device.productId == 0x7214))
        return pad || !device.channels.empty();
    if (device.vendorId == 0x0171 && device.productId == 0x0419)
        return pad;
    if (device.vendorId == kGameSir && isCyclone2(device))
        return hasChannel(device, 0xfff0) != nullptr;
    if (device.vendorId == kGameSir && gameSirG7Ids().count(device.productId) > 0)
        return hasChannel(device, 0xfff0) != nullptr;
    if (sInputIds().count(hexKey(device.vendorId, device.productId)) > 0)
        return pad;
    return false;
}

const HidChannel* padChannel(const LogicalDevice& device) {
    if (const HidChannel* channel = hasChannel(device, 0x01, 0x05))
        return channel;
    if (const HidChannel* channel = hasChannel(device, 0x01, 0x04))
        return channel;
    return nullptr;
}

std::optional<PadReading> readGameSir(const LogicalDevice& device, HidSession& session, bool g7) {
    bool empty = false;
    std::optional<DriverError> refused;
    std::vector<const HidChannel*> channels;
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xfff0)
            channels.push_back(&channel);
    }
    std::stable_sort(channels.begin(), channels.end(),
                     [](const HidChannel* a, const HidChannel* b) {
                         return (a->usage == 0x40) && (b->usage != 0x40);
                     });
    const std::vector<Bytes> requests = {Bytes{0x0f, 0xf2, 0x00}};
    for (const HidChannel* channel : channels) {
        std::optional<PadReading> reading;
        try {
            ListenOptions options;
            options.ms = 2000;
            options.repoke = 700;
            options.request = [&] { return requests; };
            reading = listen(
                *channel, session,
                [&](const Bytes& frame) -> std::optional<PadReading> {
                    if (!frame.empty() && isEmptyGameSir(frame))
                        empty = true;
                    if (frame.empty())
                        return std::nullopt;
                    return g7 ? parseGameSirG7(frame) : parseGameSirC2(frame);
                },
                options);
        } catch (const DriverError& error) {
            refused = error;
            continue;
        }
        if (reading)
            return reading;
    }
    if (empty)
        return PadReading{true, std::nullopt, std::nullopt};
    if (refused && channels.size() == 1)
        throw *refused;
    return std::nullopt;
}

std::optional<PadReading> readUltimate2(const HidChannel& channel, HidSession& session) {
    const std::vector<Bytes> typeRequest = {Bytes{0x81, 0x04, 0x00, 0x01}};
    ListenOptions typeOptions;
    typeOptions.ms = 1500;
    typeOptions.repoke = 500;
    typeOptions.request = [&] { return typeRequest; };
    const auto behind = listen(channel, session, parseDeviceType, typeOptions);
    if (!behind || behind->type != static_cast<int>(kUltimate2OnDongle))
        return std::nullopt;
    const std::vector<Bytes> batteryRequest = {Bytes{0x81, 0x04, 0x21, 0x01, 0x00, 0x00, 0x06}};
    ListenOptions batteryOptions;
    batteryOptions.ms = 1500;
    batteryOptions.repoke = 500;
    batteryOptions.request = [&] { return batteryRequest; };
    return listen(channel, session, parseUltimate2, batteryOptions);
}

PadReading finishReading(const std::optional<PadReading>& reading) {
    if (!reading)
        failDriver(DriverErrorKind::Other, "controller is not answering");
    if (reading->offline)
        failDriver(DriverErrorKind::Offline, "controller is off");
    return *reading;
}

BatteryReadResult toResult(const PadReading& reading) {
    BatteryReadResult result;
    result.status = ReadStatus::Ok;
    if (reading.capacity)
        result.capacity = *reading.capacity;
    result.charging = reading.charging;
    return result;
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* pad = padChannel(device);

    if (device.vendorId == kFlydigi && flydigiIds().count(device.productId) > 0) {
        const HidChannel* channel = hasChannel(device, 0xffa0, 0x01);
        if (!channel)
            failDriver(DriverErrorKind::Other, "controller is not answering");
        const std::vector<Bytes> requests = flydigiRequests(device.productId);
        size_t turn = 0;
        ListenOptions options;
        options.ms = 1500;
        options.repoke = 500;
        options.request = [&] { return std::vector<Bytes>{requests[turn++ % requests.size()]}; };
        const auto reading = listen(
            *channel, session,
            [&](const Bytes& frame) { return parseFlydigi(frame, device.productId); }, options);
        return toResult(finishReading(reading));
    }

    if (device.vendorId == kFlydigi && device.productId == kFlydigiDock) {
        const HidChannel* channel = hasChannel(device, 0xffa0, 0x01);
        if (!channel)
            failDriver(DriverErrorKind::Other, "controller is not answering");
        static std::map<std::wstring, int> dockLevels;
        ListenOptions options;
        options.ms = 3000;
        const auto reading = finishReading(
            listen(*channel, session, parseFlydigiDock, options));
        if (reading.capacity) {
            dockLevels[device.id] = *reading.capacity;
            return toResult(reading);
        }
        const auto found = dockLevels.find(device.id);
        if (found == dockLevels.end())
            failDriver(DriverErrorKind::Other,
                       "waiting for the controller level (it is charging on the dock)");
        PadReading charged;
        charged.capacity = found->second;
        charged.charging = true;
        return toResult(charged);
    }

    if (device.vendorId == kEightBitDo &&
        (eightBitDoIds().count(device.productId) > 0 ||
         eightBitDoConfig().count(device.productId) > 0)) {
        const bool configEnabled = eightBitDoConfig().count(device.productId) > 0;
        const HidChannel* config =
            configEnabled ? hasChannel(device, 0xff7a, 0x01) : nullptr;
        const bool usePad = eightBitDoIds().count(device.productId) > 0 && pad;
        std::optional<PadReading> reading;
        if (usePad) {
            ListenOptions options;
            options.ms = 1500;
            reading = listen(*pad, session, parse8BitDo, options);
        }
        if (!reading && config)
            reading = readUltimate2(*config, session);
        return toResult(finishReading(reading));
    }

    if (device.vendorId == 0x28de && device.productId == 0x1142) {
        const HidChannel* channel = hasChannel(device, 0xff00);
        if (!channel)
            failDriver(DriverErrorKind::Other, "controller is not answering");
        ListenOptions options;
        options.ms = 3000;
        return toResult(finishReading(listen(*channel, session, parseSteam2015, options)));
    }

    if (device.vendorId == 0x28de && device.productId >= 0x1302 && device.productId <= 0x1305) {
        const HidChannel* channel = nullptr;
        for (const auto& c : device.channels) {
            if (c.usagePage >= 0xff00) {
                channel = &c;
                break;
            }
        }
        if (!channel)
            channel = pad;
        if (!channel)
            failDriver(DriverErrorKind::Other, "controller is not answering");
        ListenOptions options;
        options.ms = 3000;
        return toResult(finishReading(listen(*channel, session, parseSteam2026, options)));
    }

    if (device.vendorId == 0x0955 && (device.productId == 0x7210 || device.productId == 0x7214)) {
        const HidChannel* channel = pad ? pad : (device.channels.empty() ? nullptr : &device.channels.front());
        if (!channel)
            failDriver(DriverErrorKind::Other, "controller is not answering");
        ListenOptions options;
        options.ms = 1500;
        options.request = [] {
            static unsigned char seq = 0;
            seq = static_cast<unsigned char>((seq + 1) & 0xff);
            return std::vector<Bytes>{Bytes{0x04, 0x07, seq}};
        };
        return toResult(finishReading(listen(*channel, session, parseShield, options)));
    }

    if (device.vendorId == 0x0171 && device.productId == 0x0419) {
        if (!pad)
            failDriver(DriverErrorKind::Other, "controller is not answering");
        ListenOptions options;
        options.ms = 2000;
        return toResult(finishReading(listen(*pad, session, parseLuna, options)));
    }

    if (device.vendorId == kGameSir && isCyclone2(device)) {
        if (!hasChannel(device, 0xfff0))
            failDriver(DriverErrorKind::Other, "controller is not answering");
        return toResult(finishReading(readGameSir(device, session, false)));
    }

    if (device.vendorId == kGameSir && gameSirG7Ids().count(device.productId) > 0) {
        if (!hasChannel(device, 0xfff0))
            failDriver(DriverErrorKind::Other, "controller is not answering");
        return toResult(finishReading(readGameSir(device, session, true)));
    }

    if (sInputIds().count(hexKey(device.vendorId, device.productId)) > 0) {
        if (!pad)
            failDriver(DriverErrorKind::Other, "controller is not answering");
        ListenOptions options;
        options.ms = 1500;
        return toResult(finishReading(listen(*pad, session, parseSInput, options)));
    }

    failDriver(DriverErrorKind::Other, "no controller channel");
}

} // namespace

const Driver& driverControllers() {
    static const Driver instance{
        L"controllers", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
