#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kRazer = 0x1532;
constexpr unsigned kMacronix = 0x0552;
constexpr unsigned kYstech = 0x0550;
constexpr unsigned kBlackshark = 0x0555;
constexpr size_t kReportSize = 64;
constexpr int kSamples = 5;
constexpr int kSampleGapMs = 300;
constexpr int kReplyTimeoutMs = 800;
constexpr int kSends = 3;
constexpr int kChargeJitterMv = 12;
constexpr int kChargeVoltageMv = 4180;
constexpr int kCurve[] = {3300, 3680, 3750, 3790, 3830, 3870, 3910, 3960, 4020, 4080, 4150};
constexpr unsigned char kPercent = 0x21;
constexpr unsigned char kCable = 0x2a;

const HidChannel* channelOf(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xff00)
            return &channel;
    }
    return nullptr;
}

bool matches(const LogicalDevice& device) {
    return device.vendorId == kRazer &&
           (device.productId == kMacronix || device.productId == kYstech ||
            device.productId == kBlackshark) &&
           channelOf(device);
}

unsigned short crc16Xmodem(const Bytes& bytes) {
    unsigned int crc = 0;
    for (unsigned char value : bytes) {
        crc ^= static_cast<unsigned int>(value) << 8;
        for (int i = 0; i < 8; ++i) {
            if (crc & 0x8000)
                crc = ((crc << 1) ^ 0x1021) & 0xffff;
            else
                crc = (crc << 1) & 0xffff;
        }
    }
    return static_cast<unsigned short>(crc);
}

int nextSequence() {
    static int sequence = 0;
    sequence = (sequence % 127) + 1;
    return sequence;
}

Bytes frameFor(unsigned productId, const Bytes& race) {
    if (productId == kMacronix) {
        Bytes frame;
        frame.push_back(0x01);
        frame.push_back(0x80);
        frame.push_back(static_cast<unsigned char>(race.size() & 0xff));
        frame.insert(frame.end(), race.begin(), race.end());
        return frame;
    }
    Bytes frame(kReportSize, 0);
    frame[0] = 0x02;
    frame[1] = 0x80;
    frame[2] = static_cast<unsigned char>(race.size() & 0xff);
    for (size_t i = 0; i < race.size() && 5 + i < kReportSize; ++i)
        frame[5 + i] = race[i];
    if (productId == kBlackshark)
        return frame;
    const unsigned short crc = crc16Xmodem(frame);
    frame[3] = static_cast<unsigned char>(crc & 0xff);
    frame[4] = static_cast<unsigned char>(crc >> 8);
    return frame;
}

using FrameMatch = std::function<bool(const Bytes&)>;

FrameMatch answers(unsigned char group, int seq) {
    return [group, seq](const Bytes& f) {
        return f.size() > 11 && f[10] == group && f[11] == (0x80 | seq);
    };
}

FrameMatch customAnswer(unsigned char command) {
    return [command](const Bytes& f) {
        return f.size() > 11 && f[2] == 0x08 && f[10] == command && f[11] == 0x01;
    };
}

std::optional<Bytes> findFrame(const Bytes& report, int offset, int length, const FrameMatch& match) {
    if (offset < 0 || length < 0)
        return std::nullopt;
    const size_t end = std::min(static_cast<size_t>(offset) + static_cast<size_t>(length),
                                report.size());
    for (size_t pos = static_cast<size_t>(offset); pos + 10 <= end;) {
        if (report[pos] != 0x50 || report[pos + 1] != 0x49)
            return std::nullopt;
        const size_t frameEnd =
            pos + 10 + (static_cast<size_t>(report[pos + 8]) |
                        (static_cast<size_t>(report[pos + 9]) << 8));
        if (frameEnd > end)
            return std::nullopt;
        Bytes frame(report.begin() + static_cast<std::ptrdiff_t>(pos),
                    report.begin() + static_cast<std::ptrdiff_t>(frameEnd));
        if (frame.size() >= 13 && match(frame))
            return frame;
        pos = frameEnd;
    }
    return std::nullopt;
}

std::optional<Bytes> replyIn(unsigned productId, const Bytes& r, unsigned char group, int seq,
                             const FrameMatch& match) {
    if (productId == kMacronix) {
        if (r.size() < 3 || r[0] != 0x01 || r[1] != 0x80)
            return std::nullopt;
        return findFrame(r, 3, r[2], match);
    }
    if (r.size() < 2 || r[0] != 0x02)
        return std::nullopt;
    return findFrame(r, 2, r[1], match);
}

struct Mode {
    unsigned char group = 0;
    Bytes body;
};

Mode remoteMode() { return Mode{0x0e, {0x02, 0xe1, 0x01}}; }
Mode localMode() { return Mode{0x0e, {0x02, 0xe1, 0x00}}; }
Mode getBattery() { return Mode{0x06, {0x01, 0x00, 0x31}}; }
Mode customGet(unsigned char command) { return Mode{0x08, {0x03, command, 0x00, 0x00}}; }

std::optional<Bytes> race(HidSession& session, const HidChannel& channel, unsigned productId,
                          const Mode& mode, const std::function<FrameMatch(int)>& matchFor) {
    const int seq = productId == kBlackshark ? 0 : nextSequence();
    const FrameMatch match = matchFor(seq);
    Bytes raceBytes = {0x50, 0x41, mode.group, static_cast<unsigned char>(seq)};
    raceBytes.insert(raceBytes.end(), mode.body.begin(), mode.body.end());
    const Bytes out = frameFor(productId, raceBytes);
    for (int send = 0; send < kSends; ++send) {
        writeOrFail(session, channel.path, out);
        const long long deadline = driverNowMs() + kReplyTimeoutMs;
        while (driverNowMs() < deadline) {
            const unsigned left =
                static_cast<unsigned>(std::max<long long>(1, deadline - driverNowMs()));
            const Bytes frame = readOrFail(session, channel.path, left);
            if (frame.empty())
                break;
            const auto reply = replyIn(productId, frame, mode.group, seq, match);
            if (reply)
                return reply;
        }
    }
    return std::nullopt;
}

std::optional<Bytes> raceDefault(HidSession& session, const HidChannel& channel,
                                 unsigned productId, const Mode& mode) {
    return race(session, channel, productId, mode,
                [group = mode.group](int seq) { return answers(group, seq); });
}

std::optional<Bytes> raceCustom(HidSession& session, const HidChannel& channel,
                                unsigned productId, const Mode& mode, unsigned char command) {
    return race(session, channel, productId, mode,
                [command](int) { return customAnswer(command); });
}

bool enterAppMode(HidSession& session, const HidChannel& channel) {
    writeOrFail(session, channel.path, Bytes{0x01, 0x40});
    const long long deadline = driverNowMs() + kReplyTimeoutMs;
    while (driverNowMs() < deadline) {
        const unsigned left = static_cast<unsigned>(std::max<long long>(1, deadline - driverNowMs()));
        const Bytes r = readOrFail(session, channel.path, left);
        if (r.empty())
            return false;
        if (r.size() >= 4 && r[0] == 0x01 && r[1] == 0x40)
            return r[2] == 0x01 && r[3] == 0x01;
    }
    return false;
}

std::optional<int> millivolts(const std::optional<Bytes>& reply) {
    if (!reply || reply->size() < 15 || (*reply)[12] != 0x00)
        return std::nullopt;
    const int mv = (*reply)[13] | ((*reply)[14] << 8);
    if (mv < 2500 || mv > 4500)
        return std::nullopt;
    return mv;
}

std::optional<int> customValue(const std::optional<Bytes>& reply) {
    if (!reply || reply->size() < 14 || (*reply)[12] < 1 ||
        reply->size() < 13 + static_cast<size_t>((*reply)[12]))
        return std::nullopt;
    return static_cast<int>((*reply)[13]);
}

int toPercent(int millivoltsValue) {
    constexpr int count = static_cast<int>(sizeof(kCurve) / sizeof(kCurve[0]));
    if (millivoltsValue <= kCurve[0])
        return 0;
    for (int i = 1; i < count; ++i) {
        if (millivoltsValue < kCurve[i]) {
            return (i - 1) * 10 +
                   static_cast<int>(std::floor(static_cast<double>((millivoltsValue - kCurve[i - 1]) * 10) /
                                               (kCurve[i] - kCurve[i - 1])));
        }
    }
    return 100;
}

struct BxReading {
    int capacity = 0;
    bool charging = false;
    int voltageMv = -1;
};

BxReading fromSamples(const std::vector<int>& samples) {
    const int mv = *std::min_element(samples.begin(), samples.end());
    const int maxMv = *std::max_element(samples.begin(), samples.end());
    const bool charging = maxMv - mv >= kChargeJitterMv || mv >= kChargeVoltageMv;
    return BxReading{std::max(1, toPercent(mv)), charging, mv};
}

BatteryReadResult toResult(const BxReading& reading) {
    BatteryReadResult result;
    result.status = ReadStatus::Ok;
    result.capacity = reading.capacity;
    result.charging = reading.charging;
    if (reading.voltageMv > 0)
        result.voltageMv = reading.voltageMv;
    return result;
}

BatteryReadResult readBlackShark(HidSession& session, const HidChannel& channel) {
    const auto send = [&](const Mode& mode) {
        Bytes data = {0x50, 0x41, mode.group, 0x00};
        data.insert(data.end(), mode.body.begin(), mode.body.end());
        writeOrFail(session, channel.path, frameFor(kBlackshark, data));
    };
    std::optional<BatteryReadResult> result;
    std::exception_ptr failure;
    try {
        for (int i = 0; i < 2; ++i) {
            send(remoteMode());
            sleepDriverMs(35);
        }
        const auto percent =
            customValue(raceCustom(session, channel, kBlackshark, customGet(kPercent), kPercent));
        if (!percent || *percent > 100)
            failDriver(DriverErrorKind::Offline, "headset is off");
        const auto cable =
            customValue(raceCustom(session, channel, kBlackshark, customGet(kCable), kCable));
        BatteryReadResult out;
        out.status = ReadStatus::Ok;
        out.capacity = std::max(1, *percent);
        out.charging = cable.has_value() && *cable == 1;
        result = out;
    } catch (...) {
        failure = std::current_exception();
    }
    try {
        send(localMode());
    } catch (...) {
    }
    if (failure)
        std::rethrow_exception(failure);
    return *result;
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* channel = channelOf(device);
    if (!channel)
        failDriver(DriverErrorKind::Other, "no command channel");
    const unsigned productId = device.productId;
    std::vector<Bytes> queued;
    readQueuedOrFail(session, channel->path, queued);
    if (productId == kBlackshark)
        return readBlackShark(session, *channel);
    if (productId == kMacronix && !enterAppMode(session, *channel))
        failDriver(DriverErrorKind::Other, "headset is not answering");

    std::vector<int> samples;
    std::optional<BxReading> direct;
    std::exception_ptr failure;
    try {
        const auto remote = raceDefault(session, *channel, productId, remoteMode());
        if (!remote)
            failDriver(DriverErrorKind::Other, "headset is not answering");
        if (remote->size() < 13 || (*remote)[12] != 0x00)
            failDriver(DriverErrorKind::Offline, "headset is off");
        const auto percent =
            customValue(raceCustom(session, *channel, productId, customGet(kPercent), kPercent));
        if (percent && *percent <= 100) {
            const auto cable =
                customValue(raceCustom(session, *channel, productId, customGet(kCable), kCable));
            direct = BxReading{std::max(1, *percent), cable.has_value() && *cable == 1, -1};
        }
        for (int i = 0; !direct && i < kSamples; ++i) {
            if (i)
                sleepDriverMs(kSampleGapMs);
            const auto mv =
                millivolts(raceDefault(session, *channel, productId, getBattery()));
            if (mv)
                samples.push_back(*mv);
        }
    } catch (...) {
        failure = std::current_exception();
    }
    try {
        raceDefault(session, *channel, productId, localMode());
    } catch (...) {
    }
    if (failure)
        std::rethrow_exception(failure);
    if (direct)
        return toResult(*direct);
    if (samples.empty())
        failDriver(DriverErrorKind::Offline, "headset is off");
    return toResult(fromSamples(samples));
}

} // namespace

const Driver& driverBarracudaX() {
    static const Driver instance{
        L"barracuda-x", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
