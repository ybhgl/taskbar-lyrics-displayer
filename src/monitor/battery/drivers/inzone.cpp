#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <algorithm>
#include <optional>
#include <set>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned char kReportId = 0x02;
constexpr size_t kRequestLength = 64;
constexpr unsigned char kBatteryEvent = 0x04;
constexpr unsigned char kGetAnswer = 0x10;
constexpr size_t kReplyLength = 20;
constexpr unsigned kFirstTid = 0x4000;
constexpr unsigned kSony = 0x054c;
constexpr unsigned kDongle = 0x0ec2;
constexpr int kReplyMs = 1000;
constexpr int kAttempts = 2;
const Bytes kRequestHead = {0x02, 0x0c, 0x01, 0x00, 0xfc, 0x08, 0x96,
                            0xc3, 0x41, 0x04, 0x01};

const std::set<unsigned>& headsetIds() {
    static const std::set<unsigned> ids = {0x0ebf, 0x0fa8};
    return ids;
}

unsigned lowByte(const Bytes& bytes, size_t begin, size_t end) {
    unsigned sum = 0;
    for (size_t i = begin; i < end && i < bytes.size(); ++i)
        sum += bytes[i];
    return sum & 0xff;
}

unsigned nextTid() {
    static unsigned tidNext = kFirstTid;
    const unsigned tid = tidNext;
    tidNext = tid >= 0xffff ? 1 : tid + 1;
    return tid;
}

Bytes request(unsigned tid) {
    Bytes body = kRequestHead;
    body.push_back(static_cast<unsigned char>(tid & 0xff));
    body.push_back(static_cast<unsigned char>((tid >> 8) & 0xff));
    body.push_back(static_cast<unsigned char>(lowByte(body, 6, body.size())));
    return pad(body, kRequestLength);
}

std::optional<int> levelOf(int value) {
    return value <= 100 ? std::optional<int>(value) : std::nullopt;
}

struct InzoneParts {
    std::optional<int> left;
    std::optional<int> right;
    std::optional<int> caseLevel;
};

std::optional<InzoneParts> parseReply(const Bytes& frame, unsigned tid) {
    if (frame.size() < kReplyLength || frame[0] != kReportId)
        return std::nullopt;
    if (frame[9] != kBatteryEvent || frame[10] != kGetAnswer)
        return std::nullopt;
    if (frame[11] != (tid & 0xff) || frame[12] != ((tid >> 8) & 0xff))
        return std::nullopt;
    if (frame[19] != lowByte(frame, 5, 19))
        return std::nullopt;
    return InzoneParts{levelOf(frame[14]), levelOf(frame[16]), levelOf(frame[18])};
}

const HidChannel* commandChannel(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xff04 && channel.usage == 0x0001)
            return &channel;
    }
    return nullptr;
}

std::vector<const HidChannel*> headsetChannels(const LogicalDevice& device) {
    std::vector<const HidChannel*> channels;
    for (unsigned usage : {0x0001u, 0x0002u}) {
        for (const auto& channel : device.channels) {
            if (channel.usagePage == 0xff04 && channel.usage == usage) {
                channels.push_back(&channel);
                break;
            }
        }
    }
    return channels;
}

bool isHeadset(const LogicalDevice& device) {
    return device.vendorId == kSony && headsetIds().count(device.productId) > 0;
}

bool matches(const LogicalDevice& device) {
    if (isHeadset(device))
        return !headsetChannels(device).empty();
    return device.vendorId == kSony && device.productId == kDongle && commandChannel(device);
}

struct HeadsetReading {
    bool off = false;
    int capacity = 0;
    bool charging = false;
};

std::optional<HeadsetReading> parseHeadset(const Bytes& frame, unsigned tid) {
    if (frame.size() < 16 || frame[0] != kReportId)
        return std::nullopt;
    const size_t length = frame[1];
    if (length + 1 >= frame.size())
        return std::nullopt;
    if (frame[9] != kBatteryEvent || frame[10] != kGetAnswer)
        return std::nullopt;
    if (frame[11] != (tid & 0xff) || frame[12] != ((tid >> 8) & 0xff))
        return std::nullopt;
    if (frame[length + 1] != lowByte(frame, 5, length + 1))
        return std::nullopt;
    if (frame[14] == 0xff)
        return HeadsetReading{true, 0, false};
    if (frame[14] <= 100)
        return HeadsetReading{false, frame[14], frame[13] != 0};
    return std::nullopt;
}

BatteryReadResult readHeadset(const LogicalDevice& device, HidSession& session) {
    bool silent = false;
    std::optional<DriverError> refused;
    for (const HidChannel* channel : headsetChannels(device)) {
        for (int attempt = 0; attempt < kAttempts; ++attempt) {
            const unsigned tid = nextTid();
            HeadsetReading reading;
            try {
                reading = exchangeRead<HeadsetReading>(
                    session, channel->path, request(tid),
                    [tid](const Bytes& frame) { return parseHeadset(frame, tid); }, kReplyMs);
            } catch (const DriverError& error) {
                if (errorIsTimeout(error)) {
                    silent = true;
                    continue;
                }
                refused = error;
                break;
            }
            if (reading.off)
                failDriver(DriverErrorKind::Offline, "headset is off");
            BatteryReadResult result;
            result.status = ReadStatus::Ok;
            result.capacity = reading.capacity;
            result.charging = reading.charging;
            return result;
        }
        if (refused)
            break;
    }
    if (silent || !refused)
        failDriver(DriverErrorKind::Offline, "headset is off");
    throw *refused;
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    if (isHeadset(device))
        return readHeadset(device, session);
    const HidChannel* channel = commandChannel(device);
    if (!channel)
        failDriver(DriverErrorKind::Other, "no command channel");
    for (int attempt = 0; attempt < kAttempts; ++attempt) {
        const unsigned tid = nextTid();
        InzoneParts parts;
        try {
            parts = exchangeRead<InzoneParts>(
                session, channel->path, request(tid),
                [tid](const Bytes& frame) { return parseReply(frame, tid); }, kReplyMs);
        } catch (const DriverError& error) {
            if (errorIsTimeout(error))
                continue;
            throw;
        }
        std::vector<int> earbuds;
        if (parts.left)
            earbuds.push_back(*parts.left);
        if (parts.right)
            earbuds.push_back(*parts.right);
        if (earbuds.empty())
            failDriver(DriverErrorKind::Offline, "headset is off");
        BatteryReadResult result;
        result.status = ReadStatus::Ok;
        result.capacity = *std::min_element(earbuds.begin(), earbuds.end());
        result.charging = false;
        return result;
    }
    failDriver(DriverErrorKind::Offline, "headset is off");
}

} // namespace

const Driver& driverInzone() {
    static const Driver instance{
        L"inzone", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
