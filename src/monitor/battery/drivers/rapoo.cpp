#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <algorithm>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kVendor = 0x24ae;
constexpr int kTimeoutMs = 4000;
constexpr int kSlowTimeoutMs = 10500;
constexpr int kReadLimitMs = 17000;
constexpr int kRepokeMs = 1000;
constexpr int kAskReport = 0xba;
constexpr int kAskTries = 4;
constexpr int kAskBudgetMs = 5000;

const std::set<unsigned>& listenOnly() {
    static const std::set<unsigned> ids = {0x186a, 0x1205, 0x1905, 0x1906, 0x187b};
    return ids;
}

const std::set<unsigned>& productIds() {
    static const std::set<unsigned> ids = {0x1413, 0x1414, 0x1417, 0x14a1, 0x14a9,
                                           0x4613, 0x4614, 0x46a1, 0x186a, 0x1205,
                                           0x1905, 0x1906, 0x187b};
    return ids;
}

const std::set<unsigned>& slowPushers() {
    static const std::set<unsigned> ids = {0x1417, 0x1414, 0x186a, 0x1905, 0x1906, 0x187b};
    return ids;
}

const std::set<unsigned>& rarePushers() {
    static const std::set<unsigned> ids = {0x186a, 0x187b};
    return ids;
}

const std::set<unsigned>& statusOnControl() {
    static const std::set<unsigned> ids = {0x187b};
    return ids;
}

const HidChannel* statusChannel(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xff00 && channel.usage == 0x02)
            return &channel;
    }
    if (statusOnControl().count(device.productId) > 0) {
        for (const auto& channel : device.channels) {
            if (channel.usagePage == 0xff00 && channel.usage == 0x0e)
                return &channel;
        }
    }
    return nullptr;
}

const HidChannel* commandChannel(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xff00 && channel.usage == 0x0e)
            return &channel;
    }
    return nullptr;
}

bool matches(const LogicalDevice& device) {
    return device.vendorId == kVendor && productIds().count(device.productId) > 0 &&
           statusChannel(device);
}

struct RapooReading {
    int capacity = 0;
    bool charging = false;
};

std::optional<RapooReading> parseStatus(const Bytes& frame) {
    if (frame.size() >= 7 && frame[0] == 0xbb && frame[1] == 0xb0) {
        if (frame[5] == 1 && frame[6] >= 1 && frame[6] <= 100)
            return RapooReading{frame[6], false};
        return std::nullopt;
    }
    if (frame.size() >= 9 && frame[0] == 0xbd) {
        if ((frame[7] == 1 || frame[7] == 2) && frame[8] >= 1 && frame[8] <= 100)
            return RapooReading{frame[8], frame[7] == 2};
        return std::nullopt;
    }
    if (frame.size() < 9 || frame[0] != 0x07)
        return std::nullopt;
    const unsigned link = frame[1] & 0xf0;
    if (link != 0x10 && link != 0x20)
        return std::nullopt;
    if (frame[8] < 2 || frame[8] > 100)
        return std::nullopt;
    return RapooReading{frame[8], (frame[7] & 0x02) != 0};
}

std::optional<RapooReading> parseAnswer(const Bytes& report) {
    const size_t offset = (!report.empty() && report[0] == kAskReport) ? 1 : 0;
    const size_t available = report.size() > offset ? report.size() - offset : 0;
    if (available < 3)
        return std::nullopt;
    const unsigned char* f = report.data() + offset;
    if (f[0] != 1)
        return std::nullopt;
    if (f[1] < 1 || f[1] > 3 || f[2] < 1 || f[2] > 100)
        return std::nullopt;
    return RapooReading{f[2], f[1] >= 2};
}

} // namespace

// HidD_GetInputReport 的尝试长度：首次失败时换另一个长度并记住成功的那一个。
namespace {

int gAskSize = 32;

Bytes readAnswer(const std::wstring& path) {
    Bytes report;
    if (getInputReportNative(path, kAskReport, static_cast<unsigned>(gAskSize), report))
        return report;
    const unsigned other = gAskSize == 32 ? 33 : 32;
    if (!getInputReportNative(path, kAskReport, other, report))
        failDriver(DriverErrorKind::Other, "mouse is not answering");
    gAskSize = static_cast<int>(other);
    return report;
}

std::optional<RapooReading> ask(const LogicalDevice& device, HidSession& session,
                                const Bytes& request) {
    const HidChannel* command = commandChannel(device);
    if (!command)
        return std::nullopt;
    writeOrFail(session, command->path, request);
    const long long stop = driverNowMs() + kAskBudgetMs;
    for (int attempt = 0; attempt < kAskTries && driverNowMs() < stop; ++attempt) {
        sleepDriverMs(50);
        const auto reading = parseAnswer(readAnswer(command->path));
        if (reading)
            return reading;
    }
    return std::nullopt;
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const long long started = driverNowMs();
    const HidChannel* status = statusChannel(device);
    if (!status)
        failDriver(DriverErrorKind::Other, "no status channel");
    std::vector<Bytes> queued;
    readQueuedOrFail(session, status->path, queued);
    std::optional<RapooReading> last;
    for (const auto& frame : queued) {
        const auto reading = parseStatus(frame);
        if (reading)
            last = reading;
    }
    if (last) {
        BatteryReadResult result;
        result.status = ReadStatus::Ok;
        result.capacity = last->capacity;
        result.charging = last->charging;
        return result;
    }

    if (device.productId == 0x186a) {
        try {
            const Bytes request = concat({0xba, 0xf7, 0xf8});
            const auto answer = ask(device, session, request);
            if (answer) {
                BatteryReadResult result;
                result.status = ReadStatus::Ok;
                result.capacity = answer->capacity;
                result.charging = answer->charging;
                return result;
            }
        } catch (...) {
        }
    }

    const HidChannel* command =
        listenOnly().count(device.productId) > 0 ? nullptr : commandChannel(device);
    const long long deadline =
        std::min(started + (slowPushers().count(device.productId) > 0 ? kSlowTimeoutMs : kTimeoutMs),
                 started + kReadLimitMs);
    long long nextPoke = 0;
    while (driverNowMs() < deadline) {
        if (command && driverNowMs() >= nextPoke) {
            writeOrFail(session, command->path,
                        concat({0x06, 0xa5, 0xa3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}));
            nextPoke = driverNowMs() + kRepokeMs;
        }
        const Bytes frame = readOrFail(session, status->path, 100);
        if (frame.empty())
            continue;
        const auto reading = parseStatus(frame);
        if (reading) {
            BatteryReadResult result;
            result.status = ReadStatus::Ok;
            result.capacity = reading->capacity;
            result.charging = reading->charging;
            return result;
        }
    }
    if (rarePushers().count(device.productId) > 0)
        failDriver(DriverErrorKind::Other, "waiting for the mouse to send its level");
    failDriver(DriverErrorKind::Other, "mouse is not answering");
}

} // namespace

const Driver& driverRapoo() {
    static const Driver instance{
        L"rapoo", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
