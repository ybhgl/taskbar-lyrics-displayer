#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <regex>
#include <string>
#include <utility>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kVendor = 0x1915;
constexpr unsigned kReceiver = 0x232a;
constexpr size_t kReportLength = 64;
constexpr int kReceiverChannel = 0xff;
constexpr int kMouseChannel = 0;
constexpr unsigned char kQuery = 0x01;
constexpr unsigned char kQueryResult = 0x02;
constexpr unsigned char kNotify = 0x0b;
constexpr unsigned char kNotifyMouseBattery = 0x17;
constexpr unsigned char kOsPc = 0x03;
constexpr int kReceiverMs = 1500;
constexpr int kAliveMs = 3000;
const Bytes kMagic = {0xff, 0xff, 0xff, 0xff};

const HidChannel* channelOf(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xff00 && channel.usage == 0x01)
            return &channel;
    }
    return nullptr;
}

bool matches(const LogicalDevice& device) {
    return device.vendorId == kVendor && device.productId == kReceiver && channelOf(device);
}

Bytes queryFrame(long long seconds) {
    Bytes time(8, 0);
    unsigned long long t = static_cast<unsigned long long>(std::max<long long>(0, seconds));
    for (int i = 0; i < 8; ++i) {
        time[static_cast<size_t>(i)] = static_cast<unsigned char>(t & 0xff);
        t >>= 8;
    }
    Bytes frame;
    frame.push_back(kQuery);
    frame.push_back(0);
    frame.push_back(kOsPc);
    frame.push_back(0x00);
    frame.push_back(0x00);
    frame.insert(frame.end(), time.begin(), time.end());
    frame[0] = static_cast<unsigned char>(frame[0] | ((frame.size() >> 4) & 0xf0));
    frame[1] = static_cast<unsigned char>(frame.size() & 0xff);
    return frame;
}

Bytes packet(int channel, const Bytes& frame) {
    Bytes bytes;
    bytes.reserve(frame.size() + 1);
    bytes.push_back(static_cast<unsigned char>(0x80 | (frame.size() & 0x7f)));
    bytes.insert(bytes.end(), frame.begin(), frame.end());
    Bytes body;
    if (channel == kReceiverChannel) {
        body = bytes;
    } else {
        body.push_back(static_cast<unsigned char>(0xc0 | (channel & 0x3f)));
        body.insert(body.end(), bytes.begin(), bytes.end());
    }
    Bytes out;
    out.reserve(kReportLength);
    out.push_back(0x00);
    out.insert(out.end(), body.begin(), body.end());
    if (out.size() < kReportLength)
        out.resize(kReportLength, 0);
    return out;
}

struct RawmFrame {
    int channel = kReceiverChannel;
    unsigned char command = 0;
    Bytes payload;
};

struct RawmReader {
    std::map<int, Bytes> streams;

    std::vector<RawmFrame> feed(const Bytes& report) {
        std::vector<RawmFrame> frames;
        if (report.empty())
            return frames;
        int channel = kReceiverChannel;
        size_t offset = 0;
        if ((report[0] & 0xc0) == 0xc0) {
            channel = report[0] & 0x3f;
            offset = 1;
        }
        if (offset >= report.size() || (report[offset] & 0xc0) == 0x40)
            return frames;
        const size_t count = report[offset] & 0x3f;
        Bytes stream = streams[channel];
        const size_t end = std::min(report.size(), offset + 1 + count);
        if (offset + 1 < end)
            stream.insert(stream.end(), report.begin() + static_cast<std::ptrdiff_t>(offset + 1),
                          report.begin() + static_cast<std::ptrdiff_t>(end));
        Bytes rest = std::move(stream);

        while (true) {
            const int at = indexOfMagic(rest);
            if (at < 0) {
                if (rest.size() > 3)
                    rest.erase(rest.begin(), rest.end() - 3);
                break;
            }
            const size_t start = static_cast<size_t>(at) + kMagic.size();
            if (rest.size() < start + 2) {
                rest.erase(rest.begin(), rest.begin() + at);
                break;
            }
            const size_t length = (static_cast<size_t>(rest[start] & 0xf0) << 4) | rest[start + 1];
            if (length < 2) {
                rest.erase(rest.begin(), rest.begin() + static_cast<std::ptrdiff_t>(start));
                continue;
            }
            if (rest.size() < start + length) {
                rest.erase(rest.begin(), rest.begin() + at);
                break;
            }
            RawmFrame frame;
            frame.channel = channel;
            frame.command = static_cast<unsigned char>(rest[start] & 0x0f);
            frame.payload.assign(rest.begin() + static_cast<std::ptrdiff_t>(start + 2),
                                 rest.begin() + static_cast<std::ptrdiff_t>(start + length));
            frames.push_back(std::move(frame));
            rest.erase(rest.begin(), rest.begin() + static_cast<std::ptrdiff_t>(start + length));
        }
        streams[channel] = std::move(rest);
        return frames;
    }

    static int indexOfMagic(const Bytes& bytes) {
        if (bytes.size() < kMagic.size())
            return -1;
        for (size_t i = 0; i + kMagic.size() <= bytes.size(); ++i) {
            bool matched = true;
            for (size_t k = 0; k < kMagic.size(); ++k) {
                if (bytes[i + k] != kMagic[k]) {
                    matched = false;
                    break;
                }
            }
            if (matched)
                return static_cast<int>(i);
        }
        return -1;
    }
};

struct RawmReading {
    int capacity = 0;
    bool charging = false;
};

std::string payloadText(const Bytes& payload) {
    std::string text(payload.begin(), payload.end());
    const size_t nul = text.find('\0');
    if (nul != std::string::npos)
        text.resize(nul);
    return text;
}

std::optional<RawmReading> readingOf(const RawmFrame& frame) {
    if (frame.command == kNotify && !frame.payload.empty() &&
        frame.payload[0] == kNotifyMouseBattery && frame.payload.size() >= 3) {
        const int level = frame.payload[1];
        if (level >= 1 && level <= 100)
            return RawmReading{level, frame.payload[2] == 1};
        return std::nullopt;
    }
    if (frame.command != kQueryResult)
        return std::nullopt;
    const std::string text = payloadText(frame.payload);
    try {
        static const std::regex batteryPattern("\"battery\"\\s*:\\s*(\\d+)");
        static const std::regex chrPattern("\"chr\"\\s*:\\s*(\\d+)");
        std::smatch battery;
        if (!std::regex_search(text, battery, batteryPattern))
            return std::nullopt;
        const int level = std::stoi(battery[1].str());
        if (level < 1 || level > 100)
            return std::nullopt;
        std::smatch chr;
        bool charging = false;
        if (std::regex_search(text, chr, chrPattern))
            charging = std::stoi(chr[1].str()) == 1;
        return RawmReading{level, charging};
    } catch (...) {
        return std::nullopt;
    }
}

template <typename Pick>
std::optional<RawmReading> waitFor(HidSession& session, const std::wstring& path,
                                   RawmReader& reader, int milliseconds, Pick&& pick) {
    const long long deadline = driverNowMs() + milliseconds;
    while (driverNowMs() < deadline) {
        const Bytes frame = readOrFail(session, path, 100);
        if (frame.empty())
            continue;
        for (const auto& parsed : reader.feed(frame)) {
            const auto result = pick(parsed);
            if (result)
                return result;
        }
    }
    return std::nullopt;
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* channel = channelOf(device);
    if (!channel)
        failDriver(DriverErrorKind::Other, "no battery channel");
    RawmReader reader;
    std::optional<RawmReading> pushed;
    std::vector<Bytes> queued;
    readQueuedOrFail(session, channel->path, queued);
    for (const auto& report : queued) {
        for (const auto& frame : reader.feed(report)) {
            if (frame.channel == kMouseChannel) {
                const auto reading = readingOf(frame);
                if (reading)
                    pushed = reading;
            }
        }
    }

    writeOrFail(session, channel->path, packet(kReceiverChannel, queryFrame(unixNowSeconds())));
    const auto receiver = waitFor(session, channel->path, reader, kReceiverMs,
                                  [&](const RawmFrame& frame) -> std::optional<RawmReading> {
                                      if (frame.channel == kMouseChannel) {
                                          if (const auto reading = readingOf(frame))
                                              pushed = reading;
                                          return std::nullopt;
                                      }
                                      if (frame.channel == kReceiverChannel &&
                                          frame.command == kQueryResult)
                                          return RawmReading{};
                                      return std::nullopt;
                                  });
    if (!receiver) {
        if (pushed) {
            BatteryReadResult result;
            result.status = ReadStatus::Ok;
            result.capacity = pushed->capacity;
            result.charging = pushed->charging;
            return result;
        }
        failDriver(DriverErrorKind::Other, "receiver is not answering");
    }

    writeOrFail(session, channel->path, packet(kMouseChannel, queryFrame(unixNowSeconds())));
    const auto reading = waitFor(session, channel->path, reader, kAliveMs,
                                 [](const RawmFrame& frame) -> std::optional<RawmReading> {
                                     return frame.channel == kMouseChannel ? readingOf(frame)
                                                                            : std::nullopt;
                                 });
    if (!reading && !pushed)
        failDriver(DriverErrorKind::Offline, "mouse is off");
    BatteryReadResult result;
    result.status = ReadStatus::Ok;
    const RawmReading& chosen = reading ? *reading : *pushed;
    result.capacity = chosen.capacity;
    result.charging = chosen.charging;
    return result;
}

} // namespace

const Driver& driverRawm() {
    static const Driver instance{
        L"rawm", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
