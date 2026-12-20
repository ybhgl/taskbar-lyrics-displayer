#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"

#include "monitor/battery/device_table.h"
#include "monitor/battery/hid_catalog.h"
#include "monitor/battery/drivers/kysona.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

constexpr int kFrameLength = 17;
constexpr int kOffAnswers = 2;
constexpr int kResponseTimeoutMs = 4000;
constexpr int kRepokeMs = 500;
constexpr int kFeatureWaitMs = 150;
constexpr int kFeatureReads = 4;
const char* const kAsleepMessage = "mouse is asleep";

const Bytes& batteryRequest() {
    static const Bytes request =
        concat({0x08, 0x04, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x49});
    return request;
}
const Bytes& statusRequest() {
    static const Bytes request =
        concat({0x08, 0x03, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x4a});
    return request;
}

const std::set<unsigned>& knownVendorIds() {
    static const std::set<unsigned> ids = {0x3554};
    return ids;
}
const std::set<unsigned>& compxChipVendorIds() {
    static const std::set<unsigned> ids = {0x373b, 0x25a7, 0x260d, 0x379a};
    return ids;
}
const std::set<unsigned>& vgnCompxProductIds() {
    static const std::set<unsigned> ids = {0x1005, 0x1a05, 0x101d, 0x1a1a, 0x1032, 0x102d,
                                           0x1034, 0x1a2f, 0x1035, 0x1a30, 0x1036, 0x1a31,
                                           0x1038, 0x1a32, 0x1039, 0x1a33};
    return ids;
}
const std::set<std::string>& otherBrands() {
    static const std::set<std::string> ids = {
        "3710:5406", "3710:3414", "3710:3510", "3710:3527", "3710:5504",
        "3710:7507", "33e4:3854", "3367:1961", "14a5:c009", "14a5:c010", "35bb:d3fb",
    };
    return ids;
}
const std::set<std::string>& voltageLevelIds() {
    static const std::set<std::string> ids = {
        "3554:f54c", "3554:f54f", "3554:f54d", "3554:f517",
        "3554:f5f4", "3554:f5f7", "3554:f515", "3554:f5f6",
    };
    return ids;
}
const std::set<unsigned>& tenthsReceivers() {
    static const std::set<unsigned> ids = {0xfa3f, 0xfa07, 0xfa08, 0xfa4a};
    return ids;
}

bool hasCollection(const LogicalDevice& device, unsigned usagePage, unsigned usage) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == usagePage && channel.usage == usage)
            return true;
    }
    return false;
}

bool hasCompxLayout(const LogicalDevice& device) {
    return hasCollection(device, 0xff02, 0x0002) && hasCollection(device, 0xff04, 0x0002);
}

const HidChannel* answerChannel(const LogicalDevice& device) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xff01)
            return &channel;
    }
    return nullptr;
}

bool matches(const LogicalDevice& device) {
    const Driver* compx = driverById(L"compx");
    if (compx && compx->matches(device))
        return false;
    if (findTableEntry(device))
        return false;
    if (device.vendorId == 0x391d)
        return vgnCompxProductIds().count(device.productId) > 0 &&
               hasCollection(device, 0xff02, 0x0002);
    if (otherBrands().count(hexKey(device.vendorId, device.productId)) > 0)
        return hasCollection(device, 0xff02, 0x0002);
    if (knownVendorIds().count(device.vendorId) > 0)
        return findChannel(device, 0xff02, -1) != nullptr;
    if (compxChipVendorIds().count(device.vendorId) > 0 && hasCompxLayout(device))
        return true;
    return device.vendorId == 0x25a7 && hasCollection(device, 0xff02, 0x0002) &&
           answerChannel(device) != nullptr;
}

struct KysonaReading {
    int capacity = 0;
    bool charging = false;
    int voltageMv = -1;
};

std::optional<KysonaReading> parseFrame(const Bytes& arr, bool tenths, bool twoCharges) {
    if (arr.size() < 2 || arr[1] != 0x04)
        return std::nullopt;
    if (arr[0] == 0x08) {
        if (arr.size() < 7)
            return std::nullopt;
        int capacity = arr[6];
        if (!(capacity > 0 && capacity <= 100))
            return std::nullopt;
        if (tenths && capacity <= 10)
            capacity *= 10;
        const bool charging =
            capacity < 100 && (arr[7] == 1 || (twoCharges && arr[7] == 2));
        const int voltageMv = arr.size() >= 10 ? (static_cast<int>(arr[8]) << 8) | arr[9] : -1;
        return KysonaReading{capacity, charging, voltageMv};
    }
    if (arr[0] != 0x09 || arr.size() < 8)
        return std::nullopt;
    int capacity = arr[6] & 0x7f;
    if ((tenths || arr[5] == 0x01 || arr[4] == 0x0a) && capacity <= 10)
        capacity *= 10;
    if (!(capacity > 0 && capacity <= 100))
        return std::nullopt;
    const bool charging = capacity < 100 && (arr[7] != 0 || (arr[6] & 0x80) != 0);
    return KysonaReading{capacity, charging, -1};
}

std::optional<bool> parseStatus(const Bytes& arr) {
    if (arr.size() < static_cast<size_t>(kFrameLength) || (arr[0] != 0x08 && arr[0] != 0x09) ||
        arr[1] != 0x03 || arr[6] > 1)
        return std::nullopt;
    int sum = 0;
    for (int i = 0; i < kFrameLength - 1; ++i)
        sum += arr[static_cast<size_t>(i)];
    if (((0x55 - sum) & 0xff) != arr[static_cast<size_t>(kFrameLength - 1)])
        return std::nullopt;
    return arr[6] == 1;
}

std::vector<const HidChannel*> commandChannels(const LogicalDevice& device) {
    const HidChannel* main = findChannel(device, 0xff02, -1);
    std::vector<const HidChannel*> channels;
    if (!main)
        return channels;
    channels.push_back(main);
    for (const auto& channel : device.channels) {
        if (&channel != main && channel.usagePage >= 0xff00)
            channels.push_back(&channel);
    }
    return channels;
}

const int kPulsarMv[] = {3050, 3420, 3480, 3540, 3600, 3660, 3720, 3760, 3800,
                         3840, 3880, 3920, 3940, 3960, 3980, 4000, 4020, 4040,
                         4060, 4080, 4110};

bool usesVoltage(const LogicalDevice& device) {
    return device.vendorId == 0x3710 ||
           voltageLevelIds().count(hexKey(device.vendorId, device.productId)) > 0;
}

std::optional<int> pulsarLevel(int millivolts, bool charging) {
    if (!(millivolts > 0))
        return std::nullopt;
    const int count = static_cast<int>(sizeof(kPulsarMv) / sizeof(kPulsarMv[0]));
    int step = -1;
    for (int i = 0; i < count; ++i) {
        if (millivolts < kPulsarMv[i]) {
            step = i;
            break;
        }
    }
    if (step == -1)
        return charging ? 99 : 100;
    if (step == 0)
        return std::nullopt;
    const int low = kPulsarMv[step - 1];
    double level = static_cast<double>(millivolts - low) /
                       ((kPulsarMv[step] - low) / 5.0) +
                   5.0 * (step - 1);
    if (level == 0 || level == 15)
        level += 1;
    const int rounded = static_cast<int>(std::lround(level));
    if (rounded == 0)
        return std::nullopt;
    return rounded;
}

bool tenthsId(const std::wstring& id) {
    if (id.empty())
        return false;
    const size_t first = id.find(L':');
    if (first == std::wstring::npos)
        return false;
    const size_t second = id.find(L':', first + 1);
    const std::wstring vendorText = id.substr(0, first);
    const std::wstring productText =
        id.substr(first + 1, second == std::wstring::npos ? std::wstring::npos : second - first - 1);
    wchar_t* vendorEnd = nullptr;
    wchar_t* productEnd = nullptr;
    const unsigned long vendor = std::wcstoul(vendorText.c_str(), &vendorEnd, 10);
    const unsigned long product = std::wcstoul(productText.c_str(), &productEnd, 10);
    if (vendorEnd == vendorText.c_str() || productEnd == productText.c_str())
        return false;
    return vendor == 0x25a7 && tenthsReceivers().count(static_cast<unsigned>(product)) > 0;
}

bool readsTenths(const LogicalDevice& device) {
    return tenthsReceivers().count(device.productId) > 0 || tenthsId(device.savedAs);
}

std::set<std::wstring>& featureOnlyPaths() {
    static std::set<std::wstring> paths;
    return paths;
}
std::set<std::wstring>& splitPaths() {
    static std::set<std::wstring> paths;
    return paths;
}

bool sameBytes(const Bytes& a, const Bytes& b) {
    return a.size() >= b.size() && std::equal(b.begin(), b.end(), a.begin());
}

Bytes askByFeature(HidSession& session, const HidChannel& channel, const Bytes& request) {
    sendFeatureOrFail(session, channel.path, request);
    for (int i = 0; i < kFeatureReads; ++i) {
        sleepDriverMs(kFeatureWaitMs);
        Bytes answer =
            getFeatureOrFail(session, channel.path, request[0], static_cast<unsigned>(kFrameLength));
        if (!sameBytes(answer, request))
            return answer;
    }
    return {};
}

KysonaReading readByFeature(HidSession& session, const HidChannel& channel, bool tenths,
                            bool twoCharges) {
    try {
        const long long deadline = driverNowMs() + kResponseTimeoutMs;
        int offInARow = 0;
        while (driverNowMs() < deadline) {
            const Bytes statusFrame = askByFeature(session, channel, statusRequest());
            const auto status = parseStatus(statusFrame);
            if (status.has_value() && !*status) {
                if (++offInARow >= kOffAnswers)
                    failDriver(DriverErrorKind::Offline, kAsleepMessage);
                // JS 对 status===false 后直接 sleep(REPOKE_MS) 再进入下轮；保持一致。
            } else {
                offInARow = 0;
                const auto reading =
                    parseFrame(askByFeature(session, channel, batteryRequest()), tenths, twoCharges);
                if (reading)
                    return *reading;
            }
            sleepDriverMs(kRepokeMs);
        }
        failDriver(DriverErrorKind::Timeout, "timeout waiting for battery response");
    } catch (const DriverError& error) {
        if (std::string(error.what()) != kAsleepMessage)
            featureOnlyPaths().erase(channel.path);
        throw;
    }
}

KysonaReading readByInput(HidSession& session, const HidChannel& channel, bool tenths,
                          bool twoCharges) {
    std::vector<Bytes> stale;
    readQueuedOrFail(session, channel.path, stale);
    const long long deadline = driverNowMs() + kResponseTimeoutMs;
    long long nextPoke = 0;
    int pokes = 0;
    std::optional<bool> connected;
    int offInARow = 0;
    while (driverNowMs() < deadline) {
        if (driverNowMs() >= nextPoke) {
            writeOrFail(session, channel.path, statusRequest());
            if ((connected.has_value() && *connected) ||
                (!connected.has_value() && pokes > 0))
                writeOrFail(session, channel.path, batteryRequest());
            ++pokes;
            nextPoke = driverNowMs() + kRepokeMs;
        }
        const Bytes frame = readOrFail(session, channel.path, 100);
        if (frame.empty())
            continue;
        const auto reading = parseFrame(frame, tenths, twoCharges);
        if (reading)
            return *reading;
        const auto status = parseStatus(frame);
        if (status.has_value() && *status) {
            if (!connected.has_value() || !*connected)
                nextPoke = 0;
            connected = true;
            offInARow = 0;
        } else if (status.has_value() && !*status) {
            connected = false;
            if (++offInARow >= kOffAnswers)
                failDriver(DriverErrorKind::Offline, kAsleepMessage);
        }
    }
    failDriver(DriverErrorKind::Timeout, "timeout waiting for battery response");
}

KysonaReading readSplit(HidSession& session, const HidChannel& channel, const HidChannel& answers,
                        bool tenths, bool twoCharges) {
    std::vector<Bytes> stale;
    readQueuedOrFail(session, answers.path, stale);
    bool byWrite = false;
    const auto send = [&](const Bytes& request) {
        if (!byWrite) {
            try {
                sendFeatureOrFail(session, channel.path, request);
                return;
            } catch (const DriverError&) {
                byWrite = true;
            }
        }
        writeOrFail(session, channel.path, request);
    };
    const long long deadline = driverNowMs() + kResponseTimeoutMs;
    long long nextPoke = 0;
    int offInARow = 0;
    std::optional<bool> connected;
    while (driverNowMs() < deadline) {
        if (driverNowMs() >= nextPoke) {
            send(statusRequest());
            if (!connected.has_value() || *connected)
                send(batteryRequest());
            nextPoke = driverNowMs() + kRepokeMs;
        }
        const Bytes frame = readOrFail(session, answers.path, 100);
        if (frame.empty())
            continue;
        const auto reading = parseFrame(frame, tenths, twoCharges);
        if (reading)
            return *reading;
        const auto status = parseStatus(frame);
        if (status.has_value() && *status) {
            connected = true;
            offInARow = 0;
        } else if (status.has_value() && !*status) {
            connected = false;
            if (++offInARow >= kOffAnswers)
                failDriver(DriverErrorKind::Offline, kAsleepMessage);
        }
    }
    failDriver(DriverErrorKind::Timeout, "timeout waiting for battery response");
}

KysonaReading readFrom(HidSession& session, const HidChannel& channel, const HidChannel* answers,
                       bool tenths, bool twoCharges) {
    if (answers && splitPaths().count(channel.path) > 0)
        return readSplit(session, channel, *answers, tenths, twoCharges);
    if (featureOnlyPaths().count(channel.path) > 0)
        return readByFeature(session, channel, tenths, twoCharges);
    try {
        return readByInput(session, channel, tenths, twoCharges);
    } catch (const DriverError& error) {
        const std::string message(error.what());
        if (message.find("could not read") == std::string::npos)
            throw;
        if (answers) {
            try {
                KysonaReading reading = readSplit(session, channel, *answers, tenths, twoCharges);
                splitPaths().insert(channel.path);
                return reading;
            } catch (const DriverError& splitError) {
                if (std::string(splitError.what()) == kAsleepMessage)
                    throw;
            }
        }
        featureOnlyPaths().insert(channel.path);
        try {
            return readByFeature(session, channel, tenths, twoCharges);
        } catch (const DriverError& featureError) {
            if (std::string(featureError.what()) == kAsleepMessage)
                throw;
            failDriver(DriverErrorKind::Other,
                       message + " (feature reports: " + featureError.what() + ")");
        }
    }
}

std::string channelName(const HidChannel* channel) {
    char page[8]{};
    std::snprintf(page, sizeof(page), "%x", channel->usagePage);
    std::string name(page);
    name += ":";
    if (channel->usage == 0) {
        name += "----";
    } else {
        char usage[8]{};
        std::snprintf(usage, sizeof(usage), "%04x", channel->usage & 0xffff);
        name += usage;
    }
    return name;
}

BatteryReadResult readMouse(const LogicalDevice& device, HidSession& session) {
    const std::vector<const HidChannel*> channels = commandChannels(device);
    if (channels.empty())
        failDriver(DriverErrorKind::Other, "no command channel");
    std::vector<std::pair<const HidChannel*, std::string>> failures;
    std::vector<std::pair<const HidChannel*, DriverErrorKind>> failureKinds;
    const HidChannel* answers = answerChannel(device);
    const bool tenths = readsTenths(device);
    const bool twoCharges = device.vendorId == 0x260d;
    for (size_t i = 0; i < channels.size(); ++i) {
        const HidChannel* channel = channels[i];
        try {
            KysonaReading reading = readFrom(session, *channel, i == 0 ? answers : nullptr, tenths,
                                             twoCharges);
            if (usesVoltage(device)) {
                const auto level = pulsarLevel(reading.voltageMv, reading.charging);
                if (level && *level != 0)
                    reading.capacity = *level;
            }
            BatteryReadResult result;
            result.status = ReadStatus::Ok;
            result.capacity = reading.capacity;
            result.charging = reading.charging;
            if (reading.voltageMv > 0)
                result.voltageMv = reading.voltageMv;
            return result;
        } catch (const DriverError& error) {
            const std::string message(error.what());
            const bool retriable = errorIsRefused(error) || errorIsReadFailure(error) ||
                                   message.find("cannot write") != std::string::npos ||
                                   message.find("could not read") != std::string::npos;
            if (!retriable)
                throw;
            failures.emplace_back(channel, message);
            failureKinds.emplace_back(channel, error.kind());
        }
    }
    if (failures.size() == 1)
        throw DriverError(failureKinds.front().second, failures.front().second);
    std::string combined;
    for (const auto& [channel, message] : failures) {
        if (!combined.empty())
            combined += "; ";
        combined += channelName(channel) + " " + message;
    }
    failDriver(DriverErrorKind::Other, combined);
}

} // namespace

BatteryReadResult kysonaReadMouse(const LogicalDevice& device, HidSession& session) {
    return readMouse(device, session);
}

const Driver& driverKysona() {
    static const Driver instance{
        L"kysona",
        matches,
        [](const LogicalDevice& device, HidSession& session) -> BatteryReadResult {
            const Driver* compx = driverById(L"compx");
            if (compx && compx->matches(device))
                return compx->readBattery(device, session);
            return readMouse(device, session);
        },
        false,
        false,
    };
    return instance;
}

} // namespace system_monitor::battery_hid
