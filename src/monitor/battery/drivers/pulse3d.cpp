#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <map>
#include <optional>
#include <set>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned char kStatus = 0xb0;
constexpr unsigned char kCharging = 0x80;
constexpr unsigned char kConnectedBit = 0x08;
constexpr unsigned kReportSize = 8;

const HidChannel* channelOf(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xff01 && channel.usage == 0x20)
            return &channel;
    }
    return nullptr;
}

bool matches(const LogicalDevice& device) {
    const bool product = (device.vendorId == 0x054c && device.productId == 0x0d5e) ||
                         (device.vendorId == 0x12ba &&
                          (device.productId == 0x0035 || device.productId == 0x0050));
    return product && channelOf(device);
}

struct PulseState {
    bool hasCapacity = false;
    int capacity = 0;
    bool charging = false;
    bool connected = false;
};

std::optional<PulseState> remember(const std::optional<PulseState>& last, const Bytes& frame) {
    if (frame.size() < kReportSize || frame[0] != kStatus)
        return last;
    const int level = frame[3];
    const bool connected = (frame[4] & kConnectedBit) != 0;
    if (level == kCharging) {
        PulseState state;
        if (last && last->hasCapacity) {
            state.hasCapacity = true;
            state.capacity = last->capacity;
        }
        state.charging = true;
        state.connected = connected;
        return state;
    }
    if (level > 100)
        return last;
    return PulseState{true, level, false, connected};
}

std::map<std::wstring, PulseState>& states() {
    static std::map<std::wstring, PulseState> value;
    return value;
}
std::set<std::wstring>& asked() {
    static std::set<std::wstring> value;
    return value;
}
std::map<std::wstring, unsigned long long>& handles() {
    static std::map<std::wstring, unsigned long long> value;
    return value;
}

void forgetOnNewHandle(const std::wstring& path, unsigned long long generation) {
    const auto found = handles().find(path);
    if (found != handles().end() && found->second == generation)
        return;
    if (found != handles().end()) {
        const auto state = states().find(path);
        if (state != states().end())
            state->second.charging = false;
        asked().erase(path);
    }
    handles()[path] = generation;
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* channel = channelOf(device);
    if (!channel)
        failDriver(DriverErrorKind::Other, "no status channel");
    const unsigned long long generation = session.acquire(channel->path);
    forgetOnNewHandle(channel->path, generation);
    std::optional<PulseState> state;
    if (const auto found = states().find(channel->path); found != states().end())
        state = found->second;

    std::vector<Bytes> queued;
    readQueuedOrFail(session, channel->path, queued);
    for (const auto& frame : queued)
        state = remember(state, frame);

    if (asked().count(channel->path) == 0) {
        asked().insert(channel->path);
        Bytes report;
        if (getInputReportNative(channel->path, kStatus, kReportSize, report))
            state = remember(state, report);
    }
    if (state)
        states()[channel->path] = *state;
    if (!state)
        failDriver(DriverErrorKind::Other, "waiting for headset update");
    if (!state->connected)
        failDriver(DriverErrorKind::Offline, "headset is off");
    if (!state->hasCapacity || state->capacity < 1)
        failDriver(DriverErrorKind::Other, "waiting for headset update");
    BatteryReadResult result;
    result.status = ReadStatus::Ok;
    result.capacity = state->capacity;
    result.charging = state->charging;
    return result;
}

} // namespace

const Driver& driverPulse3d() {
    static const Driver instance{
        L"pulse3d", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
