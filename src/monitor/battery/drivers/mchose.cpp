#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <optional>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kVendor = 0x3837;
constexpr unsigned kProduct = 0x600a;
constexpr unsigned char kAsleep = 0x1a;
constexpr int kListenMs = 4000;

bool matches(const LogicalDevice& device) {
    return device.vendorId == kVendor && device.productId == kProduct;
}

struct MchoseReading {
    int capacity = 0;
    bool charging = false;
};

// 帧格式：55 65 <level> <status>；status 2/3/4，其中 3 为充电中；0x1a 表示休眠。
std::optional<MchoseReading> parseFrame(const Bytes& frame) {
    if (frame.size() < 4 || frame[0] != 0x55 || frame[1] != 0x65)
        return std::nullopt;
    const int level = frame[2];
    const int status = frame[3];
    if (level == 0 || status == kAsleep)
        return std::nullopt;
    if (status < 2 || status > 4 || level > 100)
        return std::nullopt;
    return MchoseReading{level, status == 3};
}

const HidChannel* channelOf(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage >= 0xff00)
            return &channel;
    }
    if (!device.channels.empty())
        return &device.channels.front();
    return nullptr;
}

// battery-hub 中该驱动为事件驱动（设备主动推送 55 65 帧）；此处以消费排队帧 + 被动监听实现。
BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* channel = channelOf(device);
    if (!channel)
        failDriver(DriverErrorKind::Other, "no command channel");

    std::vector<Bytes> queued;
    readQueuedOrFail(session, channel->path, queued);
    std::optional<MchoseReading> last;
    for (const auto& frame : queued) {
        const auto reading = parseFrame(frame);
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

    const long long deadline = driverNowMs() + kListenMs;
    while (driverNowMs() < deadline) {
        const Bytes frame = readOrFail(session, channel->path, 100);
        if (frame.empty())
            continue;
        const auto reading = parseFrame(frame);
        if (reading) {
            BatteryReadResult result;
            result.status = ReadStatus::Ok;
            result.capacity = reading->capacity;
            result.charging = reading->charging;
            return result;
        }
    }
    failDriver(DriverErrorKind::Other, "mouse is not answering");
}

} // namespace

const Driver& driverMchose() {
    static const Driver instance{
        L"mchose", matches, readBattery, false, true,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
