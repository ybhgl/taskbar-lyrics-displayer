#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cwctype>
#include <optional>
#include <string>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kVendor = 0x1532;
constexpr unsigned kProduct = 0x052c;
constexpr int kReplyLength = 31;
const Bytes kRequest = {0x01, 0xf3, 0xff, 0x18, 0x02, 0x20, 0x24};
const Bytes kReply = {0x04, 0x0e, 0x1c, 0x01, 0xf3, 0xff, 0x00, 0x02};

bool matches(const LogicalDevice& device) {
    return device.vendorId == kVendor && device.productId == kProduct;
}

bool synapseRunning() {
    bool found = false;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            std::wstring name = entry.szExeFile;
            for (auto& ch : name)
                ch = static_cast<wchar_t>(towlower(ch));
            if (name.rfind(L"razersynapse", 0) == 0) {
                found = true;
                break;
            }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return found;
}

struct KrakenReading {
    int capacity = 0;
    bool charging = false;
};

std::optional<KrakenReading> parseStatus(const Bytes& bytes) {
    for (size_t at = 0; at + static_cast<size_t>(kReplyLength) <= bytes.size(); ++at) {
        if (!std::equal(kReply.begin(), kReply.end(), bytes.begin() + static_cast<std::ptrdiff_t>(at)))
            continue;
        if (bytes[at + 9] != 0x24)
            continue;
        const unsigned char flags = bytes[at + 10];
        const int level = bytes[at + 13];
        if (level > 100)
            continue;
        return KrakenReading{level, (flags & 0x04) != 0};
    }
    return std::nullopt;
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    (void)device;
    (void)session;
    if (synapseRunning())
        failDriver(DriverErrorKind::Other, "Razer Synapse is using the headset");
    SerialConfig config;
    config.vendorHex = L"1532";
    config.productHex = L"052C";
    config.frameLength = 28;
    config.timeoutMs = 700;
    config.replyPrefix = kReply;
    config.replyPrefix.push_back(0x20);
    config.replyPrefix.push_back(0x24);
    config.replyLength = kReplyLength;
    config.dtr = true;
    std::vector<Bytes> responses;
    const SerialResult result = serialExchange(config, {kRequest}, responses);
    if (result == SerialResult::NoPort)
        failDriver(DriverErrorKind::Other, "no serial port for the headset");
    if (result == SerialResult::Busy)
        failDriver(DriverErrorKind::Other, "serial port is busy (is Razer Synapse open?)");
    if (result != SerialResult::Ok || responses.empty())
        failDriver(DriverErrorKind::Other, "headset is not answering");
    const auto reading = parseStatus(responses[0]);
    if (!reading)
        failDriver(DriverErrorKind::Offline, "headset is off");
    BatteryReadResult output;
    output.status = ReadStatus::Ok;
    output.capacity = reading->capacity;
    output.charging = reading->charging;
    return output;
}

} // namespace

const Driver& driverKrakenSerial() {
    static const Driver instance{
        L"kraken-serial", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
