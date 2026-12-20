#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include "monitor/battery/drivers/kysona.h"

#include <optional>
#include <set>
#include <string>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kVendor = 0x3554;
constexpr unsigned kProduct = 0xfa09;
constexpr size_t kLength = 20;
constexpr int kPlainMs = 1500;
constexpr int kControlMs = 2000;
constexpr int kRepokeMs = 500;

const std::set<unsigned>& mchoseKbProducts() {
    static const std::set<unsigned> ids = {0x2001, 0x2004};
    return ids;
}

const std::set<std::string>& vgnKbIds() {
    static const std::set<std::string> ids = {
        "391d:2a01", "391d:2a02", "258a:027b", "258a:024f", "258a:027f",
        "379a:a006", "258a:0150",
    };
    return ids;
}

const HidChannel* channelOf(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        // Windows 未给 usage 时按 undefined 宽容匹配（参考 channelOf）。
        if (channel.usagePage == 0xff02 && (channel.usage == 2 || channel.usage == 0))
            return &channel;
    }
    return nullptr;
}

bool matches(const LogicalDevice& device) {
    const bool known =
        (device.vendorId == kVendor && device.productId == kProduct) ||
        (device.vendorId == 0x41e4 && mchoseKbProducts().count(device.productId) > 0) ||
        vgnKbIds().count(hexKey(device.vendorId, device.productId)) > 0;
    return known && channelOf(device) != nullptr;
}

Bytes frame(unsigned char command, unsigned char argument) {
    Bytes out(kLength, 0);
    out[0] = 0x13;
    out[1] = command;
    out[2] = argument;
    unsigned sum = 0;
    for (size_t i = 0; i < kLength - 1; ++i)
        sum += out[i];
    out[kLength - 1] = static_cast<unsigned char>(sum & 0xff);
    return out;
}

const std::vector<Bytes>& requests() {
    static const std::vector<Bytes> list = {
        frame(0x05, 0x01), frame(0x4a, 0x01), frame(0x4a, 0x00),
    };
    return list;
}

struct CompxReading {
    bool ack = false;
    bool offline = false;
    int capacity = 0;
    bool charging = false;
};

std::optional<CompxReading> parseFrame(const Bytes& f) {
    if (f.size() < kLength || f[0] != 0x13)
        return std::nullopt;
    unsigned sum = 0;
    for (size_t i = 0; i < kLength - 1; ++i)
        sum += f[i];
    if ((sum & 0xff) != f[kLength - 1])
        return std::nullopt;
    int level = -1;
    int flags = 0;
    if ((f[1] & 0x7f) == 0x4a && f[2] == 0x01 && f[3] == 0x00 && f[4] == 0x02) {
        level = f[5];
        flags = f[6];
    } else if (f[1] == 0x0a && f[2] == 0x01 && f[4] == 0x04 && f[5] == 0x05) {
        level = f[6];
        flags = f[7];
    } else if (f[1] == 0x0a && f[2] == 0x01 && f[4] == 0x04 && f[5] == 0x02 && f[6] == 0x00) {
        return CompxReading{false, true, 0, false};
    } else if ((f[1] & 0x7f) == 0x05 && f[2] == 0x01 && (f[4] & 0x0f) > 0) {
        return CompxReading{true, false, 0, false};
    }
    if (level < 1 || level > 100)
        return std::nullopt;
    return CompxReading{false, false, level, (flags & 0xf0) != 0 && (flags & 0x0f) == 0};
}

std::set<std::wstring>& mouseReceivers() {
    static std::set<std::wstring> paths;
    return paths;
}

BatteryReadResult toResult(const CompxReading& reading) {
    if (reading.offline)
        failDriver(DriverErrorKind::Offline, "keyboard is off");
    BatteryReadResult result;
    result.status = ReadStatus::Ok;
    result.capacity = reading.capacity;
    result.charging = reading.charging;
    return result;
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* channel = channelOf(device);
    if (!channel)
        failDriver(DriverErrorKind::Other, "no command channel");
    if (mouseReceivers().count(channel->path) > 0) {
        try {
            return kysonaReadMouse(device, session);
        } catch (const DriverError& error) {
            if (!errorIsOff(error))
                mouseReceivers().erase(channel->path);
            throw;
        }
    }

    std::vector<Bytes> stale;
    session.readQueued(channel->path, stale);

    bool answered = false;
    std::optional<DriverError> writeError;
    const auto listen =
        [&](auto&& more, bool poke) -> std::optional<CompxReading> {
        long long nextPoke = 0;
        while (more()) {
            if (poke && driverNowMs() >= nextPoke) {
                for (const auto& request : requests()) {
                    if (!session.write(channel->path, request))
                        writeError.emplace(DriverErrorKind::CannotWrite,
                                           "cannot write to hid device");
                }
                nextPoke = driverNowMs() + kRepokeMs;
            }
            const Bytes frame = readOrFail(session, channel->path, 100);
            if (frame.empty())
                continue;
            const auto parsed = parseFrame(frame);
            if (parsed && parsed->ack)
                answered = true;
            else if (parsed)
                return parsed;
        }
        return std::nullopt;
    };

    const long long plainUntil = driverNowMs() + kPlainMs;
    const auto plain = listen([&] { return driverNowMs() < plainUntil; }, true);
    if (plain)
        return toResult(*plain);

    // 控制传输后备：HidD_SetOutputReport 发送同一组请求，期间继续监听应答。
    int sent = 0;
    for (const auto& request : requests()) {
        if (setOutputReportNative(channel->path, request))
            ++sent;
        sleepDriverMs(60);
    }
    const bool controlError = sent == 0;
    const long long sentAt = driverNowMs();
    const auto control = listen([&] { return driverNowMs() < sentAt + kControlMs; }, false);
    if (control)
        return toResult(*control);
    if (answered)
        failDriver(DriverErrorKind::Other, "keyboard is not answering");

    if (device.vendorId == kVendor) {
        BatteryReadResult reading = kysonaReadMouse(device, session);
        mouseReceivers().insert(channel->path);
        return reading;
    }
    if (writeError)
        throw *writeError;
    if (controlError)
        failDriver(DriverErrorKind::Other, "could not send to device");
    failDriver(DriverErrorKind::Timeout, "timeout waiting for battery response");
}

} // namespace

const Driver& driverCompx() {
    static const Driver instance{
        L"compx", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
