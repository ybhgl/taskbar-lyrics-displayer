#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <optional>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kVendor = 0x054c;
constexpr unsigned kProduct = 0x0e53;
constexpr int kBaud = 460800;
constexpr int kAttempts = 2;
constexpr size_t kReplyLength = 14;
constexpr unsigned char kOffSentinel = 0xff;
const Bytes kReplyPrefix = {0x04, 0xff, 0x0b};

bool matches(const LogicalDevice& device) {
    return device.vendorId == kVendor && device.productId == kProduct;
}

unsigned char lowByte(const Bytes& bytes, size_t from) {
    unsigned sum = 0;
    for (size_t i = from; i < bytes.size(); ++i)
        sum += bytes[i];
    return static_cast<unsigned char>(sum & 0xff);
}

Bytes request(int tid = 1) {
    Bytes body = {0x01, 0x00, 0xfc, 0x08, 0x96, 0xc3, 0x41, 0x04, 0x01,
                  static_cast<unsigned char>(tid & 0xff),
                  static_cast<unsigned char>((tid >> 8) & 0xff)};
    body.push_back(lowByte(body, 4));
    return body;
}

struct Frame {
    int status = 0;
    int level = 0;
};

std::optional<Frame> parseFrame(const Bytes& bytes) {
    for (size_t at = 0; at + kReplyLength <= bytes.size(); ++at) {
        if (bytes[at] != 0x04 || bytes[at + 1] != 0xff || bytes[at + 2] != 0x0b)
            continue;
        Bytes packet(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                     bytes.begin() + static_cast<std::ptrdiff_t>(at + kReplyLength));
        unsigned sum = 0;
        for (size_t i = 3; i < 13; ++i)
            sum = (sum + packet[i]) & 0xff;
        if (sum != packet[13])
            continue;
        return Frame{packet[11], packet[12]};
    }
    return std::nullopt;
}

struct InzoneReading {
    bool off = false;
    int capacity = 0;
    bool charging = false;
};

std::optional<InzoneReading> toReading(const Frame& frame) {
    if (frame.level == kOffSentinel)
        return InzoneReading{true, 0, false};
    if (frame.level > 100) {
        const int capacity = frame.level - 100;
        if (capacity <= 100)
            return InzoneReading{false, capacity, true};
        return std::nullopt;
    }
    return InzoneReading{false, frame.level, frame.status != 0};
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    (void)device;
    (void)session;
    SerialConfig config;
    config.vendorHex = L"054C";
    config.productHex = L"0E53";
    config.baud = kBaud;
    const Bytes frame = request();
    config.frameLength = static_cast<int>(frame.size());
    config.replyPrefix = kReplyPrefix;
    config.replyLength = static_cast<int>(kReplyLength);
    config.dtr = true;
    config.timeoutMs = 1500;
    for (int attempt = 0; attempt < kAttempts; ++attempt) {
        std::vector<Bytes> responses;
        const SerialResult result = serialExchange(config, {frame}, responses);
        if (result == SerialResult::NoPort)
            failDriver(DriverErrorKind::Other, "INZONE dongle is not connected");
        if (result == SerialResult::Busy)
            failDriver(DriverErrorKind::Other, "serial port is busy - close INZONE Hub");
        if (result != SerialResult::Ok || responses.empty())
            continue;
        const auto parsed = parseFrame(responses[0]);
        if (!parsed)
            continue;
        const auto reading = toReading(*parsed);
        if (!reading)
            failDriver(DriverErrorKind::Other, "headset is not answering");
        if (reading->off)
            failDriver(DriverErrorKind::Offline, "headset is off");
        BatteryReadResult output;
        output.status = ReadStatus::Ok;
        output.capacity = reading->capacity;
        output.charging = reading->charging;
        return output;
    }
    failDriver(DriverErrorKind::Offline, "headset is off");
}

} // namespace

const Driver& driverInzoneSerial() {
    static const Driver instance{
        L"inzone-serial", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
