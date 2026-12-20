#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <optional>
#include <set>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kVendor = 0x372e;
constexpr unsigned kReport = 0x09;
constexpr size_t kSize = 20;
constexpr int kAckWaitMs = 150;
constexpr int kReplyWaitMs = 1500;

const std::set<unsigned>& productIds() {
    static const std::set<unsigned> ids = {0x106c};
    return ids;
}

const std::set<unsigned>& atk8kIds() {
    static const std::set<unsigned> ids = {0x1242, 0x1244, 0x1255};
    return ids;
}

const HidChannel* channelOf(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xff60 && channel.usage == 0x61)
            return &channel;
    }
    return nullptr;
}

bool matches(const LogicalDevice& device) {
    const bool vendorMatched = (device.vendorId == kVendor &&
                                productIds().count(device.productId) > 0) ||
                               (device.vendorId == 0x373b &&
                                atk8kIds().count(device.productId) > 0);
    return vendorMatched && channelOf(device);
}

unsigned lowBytes(const unsigned char* data, size_t count) {
    unsigned sum = 0;
    for (size_t i = 0; i < count; ++i)
        sum += data[i];
    return sum & 0xff;
}

Bytes padded(const Bytes& bytes) {
    Bytes out = bytes;
    if (out.size() < kSize)
        out.resize(kSize, 0);
    return out;
}

Bytes packet(unsigned total, unsigned index, const Bytes& payload, unsigned sync) {
    Bytes body;
    body.reserve(4 + payload.size());
    body.push_back(0x66);
    body.push_back(static_cast<unsigned char>(total | ((sync & 4) << 5)));
    body.push_back(static_cast<unsigned char>(index | ((sync & 2) << 6)));
    body.push_back(static_cast<unsigned char>(payload.size() | ((sync & 1) << 7)));
    body.insert(body.end(), payload.begin(), payload.end());
    Bytes out;
    out.reserve(kSize);
    out.push_back(static_cast<unsigned char>(kReport));
    out.insert(out.end(), body.begin(), body.end());
    out.push_back(static_cast<unsigned char>(lowBytes(body.data(), body.size())));
    return padded(out);
}

std::vector<Bytes> batteryRequest(unsigned sync = 1) {
    Bytes command(63, 0);
    command[0] = 0x87;
    command[3] = 0x01;
    command[62] = static_cast<unsigned char>(
        0xff - ((kReport + lowBytes(command.data(), 62)) % 256));
    Bytes data;
    data.reserve(64);
    data.push_back(static_cast<unsigned char>(kReport));
    data.insert(data.end(), command.begin(), command.end());
    std::vector<Bytes> packets;
    for (int i = 0; i < 5; ++i) {
        const size_t start = static_cast<size_t>(i * 14);
        const size_t end = std::min(start + 14, data.size());
        Bytes payload;
        if (start < data.size())
            payload.assign(data.begin() + static_cast<std::ptrdiff_t>(start),
                           data.begin() + static_cast<std::ptrdiff_t>(end));
        packets.push_back(packet(5, static_cast<unsigned>(i + 1), payload,
                                 (sync + static_cast<unsigned>(i)) & 7));
    }
    return packets;
}

int payloadLength(const Bytes& frame) { return frame[4] & 0x7f; }

bool valid(const Bytes& frame) {
    if (frame.size() < 6 || frame[0] != kReport || frame[1] != 0x66)
        return false;
    const size_t length = static_cast<size_t>(payloadLength(frame));
    return length <= 14 && frame.size() > 5 + length &&
           frame[5 + length] == lowBytes(frame.data() + 1, 4 + length);
}

Bytes ackFor(const Bytes& frame) {
    Bytes out;
    out.push_back(static_cast<unsigned char>(kReport));
    out.push_back(frame[1]);
    out.push_back(frame[2]);
    out.push_back(frame[3]);
    out.push_back(static_cast<unsigned char>(frame[4] & 0x80));
    out.push_back(static_cast<unsigned char>(
        (frame[1] + frame[2] + frame[3] + (frame[4] & 0x80)) & 0xff));
    return padded(out);
}

struct Bytech8kReading {
    int capacity = 0;
    bool charging = false;
};

std::optional<Bytech8kReading> levelOf(int value, int flags) {
    if (value < 1 || value > 100)
        return std::nullopt;
    if (flags & 0x0f)
        return Bytech8kReading{100, false};
    return Bytech8kReading{value, (flags & 0xf0) != 0};
}

std::optional<Bytech8kReading> parseFrame(const Bytes& frame) {
    if (!valid(frame) || payloadLength(frame) < 4 || (frame[3] & 0x7f) != 1)
        return std::nullopt;
    if (frame[5] == 0xfe && frame[6] == 0x05)
        return levelOf(frame[7], frame[8]);
    const size_t p = (frame[5] == kReport && frame[6] == 0x87) ? 6 : 5;
    if (frame[p] != 0x87 || frame[p + 1] != 0x00 ||
        payloadLength(frame) < static_cast<int>(p + 8 - 5))
        return std::nullopt;
    return levelOf(frame[p + 6], frame[p + 7]);
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* channel = channelOf(device);
    if (!channel)
        failDriver(DriverErrorKind::Other, "no command channel");
    static unsigned sync = 1;
    std::optional<Bytech8kReading> reading;

    const auto take = [&](const Bytes& frame) -> bool {
        if (!valid(frame))
            return false;
        if (payloadLength(frame) > 0)
            writeOrFail(session, channel->path, ackFor(frame));
        const auto parsed = parseFrame(frame);
        if (parsed)
            reading = parsed;
        return payloadLength(frame) == 0;
    };

    std::vector<Bytes> queued;
    readQueuedOrFail(session, channel->path, queued);
    for (const auto& frame : queued)
        take(frame);
    if (reading) {
        BatteryReadResult result;
        result.status = ReadStatus::Ok;
        result.capacity = reading->capacity;
        result.charging = reading->charging;
        return result;
    }

    for (int attempt = 0; attempt < 2 && !reading; ++attempt) {
        const std::vector<Bytes> packets = batteryRequest(sync);
        sync = (sync + static_cast<unsigned>(packets.size())) & 7;
        for (const auto& p : packets) {
            for (int tries = 0; tries < 3; ++tries) {
                writeOrFail(session, channel->path, p);
                const long long end = driverNowMs() + kAckWaitMs;
                bool acked = false;
                while (!acked && driverNowMs() < end) {
                    const unsigned slice =
                        static_cast<unsigned>(std::max<long long>(1, end - driverNowMs()));
                    const Bytes frame = readOrFail(session, channel->path, slice);
                    if (!frame.empty())
                        acked = take(frame);
                }
                if (acked)
                    break;
            }
        }
        const long long end = driverNowMs() + kReplyWaitMs;
        while (!reading && driverNowMs() < end) {
            const unsigned slice = static_cast<unsigned>(std::max<long long>(1, end - driverNowMs()));
            const Bytes frame = readOrFail(session, channel->path, slice);
            if (!frame.empty())
                take(frame);
        }
        const long long restEnd = driverNowMs() + 300;
        while (reading && driverNowMs() < restEnd) {
            const unsigned slice =
                static_cast<unsigned>(std::max<long long>(1, restEnd - driverNowMs()));
            const Bytes frame = readOrFail(session, channel->path, slice);
            if (frame.empty())
                break;
            take(frame);
        }
    }
    if (!reading)
        failDriver(DriverErrorKind::Other, "keyboard is not answering");
    BatteryReadResult result;
    result.status = ReadStatus::Ok;
    result.capacity = reading->capacity;
    result.charging = reading->charging;
    return result;
}

} // namespace

const Driver& driverBytech8k() {
    static const Driver instance{
        L"bytech-8k", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
