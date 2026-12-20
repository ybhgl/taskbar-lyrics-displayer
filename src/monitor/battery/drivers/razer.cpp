#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"
#include "monitor/battery/razer_devices.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <cwctype>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kRazer = 0x1532;
constexpr size_t kReportSize = 90;
constexpr unsigned char kReportId = 0x00;
constexpr unsigned char kClassMisc = 0x07;
constexpr unsigned char kClassDevice = 0x00;
constexpr unsigned char kCmdBattery = 0x80;
constexpr unsigned char kCmdCharging = 0x84;
constexpr unsigned char kCmdDocked = 0xbf;
constexpr unsigned char kStatusNew = 0x00;
constexpr unsigned char kStatusBusy = 0x01;
constexpr unsigned char kStatusOk = 0x02;
constexpr unsigned char kStatusFailure = 0x03;
constexpr unsigned char kStatusTimeout = 0x04;
constexpr unsigned char kStatusNotSupported = 0x05;
constexpr int kAnswerWaitMs = 40;
constexpr int kMaxSends = 5;
constexpr int kReadsPerSend = 10;
constexpr int kNewReadsBeforeResend = 3;
constexpr long long kDockedTtlMs = 5 * 60 * 1000;
const std::set<unsigned>& dockIds() {
    static const std::set<unsigned> ids = {0x00a4};
    return ids;
}

bool matches(const LogicalDevice& device) {
    return device.vendorId == kRazer && findRazerDevice(device.productId) != nullptr;
}

bool endsWith(const std::string& text, const char* suffix) {
    const size_t length = std::char_traits<char>::length(suffix);
    return text.size() >= length && text.compare(text.size() - length, length, suffix) == 0;
}

bool isNoDeviceMessage(const std::string& message) {
    return endsWith(message, "is off") || endsWith(message, "is not answering");
}

int errorWeight(const DriverError& error) {
    const std::string message(error.what());
    if (isNoDeviceMessage(message))
        return 3;
    static const char* const prefixes[] = {
        "device did not accept", "device refused", "device does not support",
        "another app",           "timeout waiting",
    };
    for (const char* prefix : prefixes) {
        if (message.rfind(prefix, 0) == 0)
            return 2;
    }
    return 1;
}

Bytes buildRequest(unsigned char transactionId, unsigned char commandId,
                   unsigned char commandClass = kClassMisc, unsigned char dataSize = 0x02) {
    Bytes report(kReportSize, 0);
    report[1] = transactionId;
    report[5] = dataSize;
    report[6] = commandClass;
    report[7] = commandId;
    for (size_t i = 2; i < 88; ++i)
        report[88] ^= report[i];
    return report;
}

std::optional<Bytes> parseReply(const Bytes& report, unsigned char commandId,
                                unsigned char commandClass = kClassMisc) {
    if (report.size() < kReportSize)
        return std::nullopt;
    if (report[0] != kStatusOk || report[6] != commandClass || report[7] != commandId)
        return std::nullopt;
    return Bytes(report.begin() + 8, report.begin() + 88);
}

std::string statusText(unsigned char status) {
    static const std::map<unsigned char, const char*> finalStatus = {
        {0x06, "profile not supported"},
        {0x07, "target id not supported"},
        {0x08, "another app (Razer Synapse) has control"},
        {0x09, "not supported in this device mode"},
        {0x0a, "broadcast"},
        {0x0b, "unknown command"},
    };
    const std::string hex = [&] {
        char buffer[8]{};
        std::snprintf(buffer, sizeof(buffer), "%02x", status);
        return std::string(buffer);
    }();
    const auto found = finalStatus.find(status);
    return found == finalStatus.end() ? hex : hex + ", " + found->second;
}

Bytes ask(const std::wstring& path, HidSession& session, unsigned char transactionId,
          unsigned char commandId, unsigned char commandClass = kClassMisc,
          unsigned char dataSize = 0x02) {
    int foreign = 0;
    bool ours = false;
    bool refused = false;
    int timeouts = 0;
    for (int send = 0; send < kMaxSends; ++send) {
        Bytes frame;
        frame.push_back(kReportId);
        const Bytes request = buildRequest(transactionId, commandId, commandClass, dataSize);
        frame.insert(frame.end(), request.begin(), request.end());
        sendFeatureOrFail(session, path, frame);
        int fresh = 0;
        for (int i = 0; i < kReadsPerSend; ++i) {
            sleepDriverMs(kAnswerWaitMs);
            const Bytes raw =
                getFeatureOrFail(session, path, kReportId, static_cast<unsigned>(kReportSize + 1));
            const Bytes report(raw.size() > 1 ? raw.begin() + 1 : raw.end(), raw.end());
            const int status = report.empty() ? -1 : static_cast<int>(report[0]);
            if (status == kStatusBusy)
                continue;
            if (status == kStatusNew) {
                if (++fresh >= kNewReadsBeforeResend)
                    break;
                continue;
            }
            if (report.size() < kReportSize || report[6] != commandClass ||
                report[7] != commandId) {
                ++foreign;
                break;
            }
            ours = true;
            const auto args = parseReply(report, commandId, commandClass);
            if (args)
                return *args;
            if (status == kStatusTimeout) {
                if (++timeouts >= 2)
                    failDriver(DriverErrorKind::Other, "device is not answering");
                break;
            }
            if (status == kStatusFailure) {
                refused = true;
                break;
            }
            if (status == kStatusNotSupported)
                failDriver(DriverErrorKind::Other,
                           "device does not support the battery request (status 05)");
            failDriver(DriverErrorKind::Other,
                       "device did not accept the request (status " + statusText(static_cast<unsigned char>(status)) +
                           ")");
        }
    }
    if (refused)
        failDriver(DriverErrorKind::Other, "device refused the request (status 03)");
    if (foreign && !ours)
        failDriver(DriverErrorKind::Other,
                   "another app is using the device (Razer Synapse or Chroma)");
    failDriver(DriverErrorKind::Timeout, "timeout waiting for battery response");
}

std::wstring modelName(unsigned productId) {
    const RazerDeviceInfo* known = findRazerDevice(productId);
    if (!known)
        return {};
    std::wstring name = known->name;
    for (const wchar_t* suffix : {L" wireless", L" wired", L" receiver", L" dongle"}) {
        const size_t length = std::wcslen(suffix);
        if (name.size() >= length && name.compare(name.size() - length, length, suffix) == 0) {
            name.resize(name.size() - length);
            break;
        }
    }
    return capitalizeWords(name);
}

std::optional<std::wstring> dockedModel(const Bytes& args) {
    if (args.size() < 4)
        return std::nullopt;
    const unsigned productId = (static_cast<unsigned>(args[2]) << 8) | args[3];
    if (!productId || productId == 0xffff)
        return std::nullopt;
    const std::wstring model = modelName(productId);
    if (model.empty())
        return std::nullopt;
    return model;
}

struct DockedInfo {
    long long at = 0;
    std::optional<std::wstring> model;
};

std::map<std::wstring, DockedInfo>& dockedCache() {
    static std::map<std::wstring, DockedInfo> value;
    return value;
}
std::map<std::wstring, std::wstring>& workingChannels() {
    static std::map<std::wstring, std::wstring> value;
    return value;
}

std::optional<std::wstring> readDocked(const LogicalDevice& device, const HidChannel& channel,
                                       unsigned char transactionId, HidSession& session) {
    const auto cached = dockedCache().find(device.id);
    if (cached != dockedCache().end() && driverNowMs() - cached->second.at < kDockedTtlMs)
        return cached->second.model;
    std::optional<std::wstring> model;
    try {
        const Bytes args = ask(channel.path, session, transactionId, kCmdDocked, kClassDevice, 0x1f);
        model = dockedModel(args);
    } catch (...) {
        if (cached != dockedCache().end())
            model = cached->second.model;
    }
    dockedCache()[device.id] = DockedInfo{driverNowMs(), model};
    return model;
}

struct RazerReading {
    int capacity = 0;
    std::optional<bool> charging;
};

RazerReading readFrom(const HidChannel& channel, unsigned char transactionId, HidSession& session) {
    const Bytes level = ask(channel.path, session, transactionId, kCmdBattery);
    if (level.size() > 1 && level[1] == 0)
        failDriver(DriverErrorKind::Offline, "device is off");
    int capacity = 0;
    if (level.size() > 1)
        capacity = static_cast<int>(std::lround(static_cast<double>(level[1]) * 100.0 / 255.0));
    std::optional<bool> charging;
    try {
        const Bytes answer = ask(channel.path, session, transactionId, kCmdCharging);
        charging = answer.size() > 1 && answer[1] != 0;
    } catch (const DriverError&) {
        charging.reset();
    }
    return RazerReading{capacity, charging};
}

bool isMouse(const HidChannel& channel) {
    return channel.usagePage == 0x01 && channel.usage == 0x02;
}

BatteryReadResult readBattery(const LogicalDevice& device, HidSession& session) {
    const RazerDeviceInfo* found = findRazerDevice(device.productId);
    if (!found)
        failDriver(DriverErrorKind::Unsupported, "unsupported device");
    const unsigned char transactionId = static_cast<unsigned char>(found->transactionId);

    std::vector<const HidChannel*> channels;
    const auto working = workingChannels().find(device.id);
    if (working != workingChannels().end()) {
        for (const auto& channel : device.channels) {
            if (channel.path == working->second) {
                channels.push_back(&channel);
                break;
            }
        }
    }
    if (channels.empty()) {
        for (const auto& channel : device.channels)
            channels.push_back(&channel);
        std::stable_sort(channels.begin(), channels.end(),
                         [](const HidChannel* a, const HidChannel* b) {
                             if (a->interfaceNumber != b->interfaceNumber)
                                 return a->interfaceNumber < b->interfaceNumber;
                             return static_cast<int>(isMouse(*a)) >
                                    static_cast<int>(isMouse(*b));
                         });
    }

    std::optional<DriverError> error;
    for (const HidChannel* channel : channels) {
        try {
            const RazerReading reading = readFrom(*channel, transactionId, session);
            workingChannels()[device.id] = channel->path;
            if (dockIds().count(device.productId) > 0)
                readDocked(device, *channel, transactionId, session);
            BatteryReadResult result;
            result.status = ReadStatus::Ok;
            result.capacity = reading.capacity;
            result.charging = reading.charging;
            return result;
        } catch (const DriverError& caught) {
            if (!error || errorWeight(caught) > errorWeight(*error))
                error = caught;
            if (isNoDeviceMessage(caught.what()))
                break;
        }
    }
    workingChannels().erase(device.id);
    if (error)
        throw *error;
    failDriver(DriverErrorKind::Other, "no command channel");
}

} // namespace

const Driver& driverRazer() {
    static const Driver instance{
        L"razer", matches, readBattery, false, false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
