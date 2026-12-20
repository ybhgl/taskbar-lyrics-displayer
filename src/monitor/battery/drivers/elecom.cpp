#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include <optional>
#include <set>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kVendor = 0x056e;
constexpr unsigned kReportId = 0x03;
constexpr unsigned kReportSize = 8;

const std::set<unsigned>& productIds() {
    static const std::set<unsigned> ids = {0x00e5};
    return ids;
}

const HidChannel* batteryChannel(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0x0c && channel.usage == 0x01)
            return &channel;
    }
    return nullptr;
}

bool matches(const LogicalDevice& device) {
    return device.vendorId == kVendor && productIds().count(device.productId) > 0 &&
           batteryChannel(device);
}

std::optional<int> parseReport(const Bytes& report) {
    if (report.size() < 2 || report[0] != kReportId || report[1] == 0 || report[1] > 100)
        return std::nullopt;
    return static_cast<int>(report[1]);
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const HidChannel* channel = batteryChannel(device);
    if (!channel)
        failDriver(DriverErrorKind::Other, "battery collection not present on this device");
    Bytes report;
    if (!getInputReportNative(channel->path, kReportId, kReportSize, report))
        failDriver(DriverErrorKind::Other, "mouse is not answering");
    const auto level = parseReport(report);
    if (!level)
        failDriver(DriverErrorKind::Other, "mouse is not answering");
    BatteryReadResult result;
    result.status = ReadStatus::Ok;
    result.capacity = *level;
    return result;
}

} // namespace

const Driver& driverElecom() {
    static const Driver instance{
        L"elecom", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
