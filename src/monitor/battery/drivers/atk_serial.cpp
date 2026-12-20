#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"
#include <cwchar>
#include <cstdio>

#include <optional>
#include <set>
#include <string>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kVendor = 0x373b;
constexpr size_t kFrame = 64;
const Bytes kLink = {0x00, 0x04};
const Bytes kBattery = {0x00, 0x03};

const std::set<unsigned>& productIds() {
    static const std::set<unsigned> ids = {0x11cb, 0x11ca, 0x1204, 0x1203};
    return ids;
}

bool matches(const LogicalDevice& device) {
    return device.vendorId == kVendor && productIds().count(device.productId) > 0;
}

std::optional<Bytes> findReply(const Bytes& bytes, const Bytes& command) {
    for (size_t at = 0; at + kFrame <= bytes.size(); at += kFrame) {
        if (bytes[at + 1] == command[0] && bytes[at + 2] == command[1])
            return Bytes(bytes.begin() + static_cast<std::ptrdiff_t>(at + 3),
                         bytes.begin() + static_cast<std::ptrdiff_t>(at + kFrame));
    }
    return std::nullopt;
}

struct AtkSerialReading {
    int capacity = 0;
    bool charging = false;
};

std::optional<AtkSerialReading> parseBattery(const std::optional<Bytes>& data) {
    if (!data || data->size() < 2)
        return std::nullopt;
    const int level = (*data)[1] & 0x7f;
    if (level < 1 || level > 100)
        return std::nullopt;
    return AtkSerialReading{level, ((*data)[1] & 0x80) != 0};
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    (void)session;
    SerialConfig config;
    config.vendorHex = L"373B";
    config.productHex = [&] {
        wchar_t buffer[8]{};
        std::swprintf(buffer, 8, L"%04X", device.productId & 0xffffu);
        return std::wstring(buffer);
    }();
    const std::vector<Bytes> requests = {
        Bytes{0x02, kLink[0], kLink[1]},
        Bytes{0x02, kBattery[0], kBattery[1]},
    };
    std::vector<Bytes> responses;
    const SerialResult result = serialExchange(config, requests, responses);
    if (result == SerialResult::NoPort)
        failDriver(DriverErrorKind::Other, "no serial port for the headset");
    if (result == SerialResult::Busy)
        failDriver(DriverErrorKind::Other, "serial port is busy (is ATK HUB open?)");
    if (result != SerialResult::Ok || responses.size() < 2)
        failDriver(DriverErrorKind::Other, "headset is not answering");

    const auto linkData = findReply(responses[0], kLink);
    if (linkData && linkData->size() > 1 && (*linkData)[1] != 1)
        failDriver(DriverErrorKind::Offline, "headset is off");
    const auto reading = parseBattery(findReply(responses[1], kBattery));
    if (!reading)
        failDriver(DriverErrorKind::Other, "headset is not answering");
    BatteryReadResult output;
    output.status = ReadStatus::Ok;
    output.capacity = reading->capacity;
    output.charging = reading->charging;
    return output;
}

} // namespace

const Driver& driverAtkSerial() {
    static const Driver instance{
        L"atk-serial", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
