#include "monitor/battery/lightspeed.h"

#include "monitor/battery/driver.h"
#include "monitor/battery/driver_util.h"
#include "monitor/battery/hid_io.h"

#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <functional>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

constexpr unsigned kLogitech = 0x046d;
const std::set<unsigned>& receiverIds() {
    static const std::set<unsigned> ids = {0xc547};
    return ids;
}
const std::set<unsigned>& singleReceiverIds() {
    static const std::set<unsigned> ids = {0xc539, 0xc53f, 0xc543};
    return ids;
}
constexpr unsigned char kShort = 0x10;
constexpr unsigned char kLong = 0x11;
constexpr unsigned char kReceiverIndex = 0xff;
constexpr unsigned char kGetLongRegister = 0x83;
constexpr unsigned char kPairingRegister = 0xb5;
constexpr unsigned char kError = 0x8f;
constexpr int kReplyMs = 400;
constexpr int kSlots = 6;
constexpr unsigned char kPairing = 0x20;
constexpr unsigned char kName = 0x40;

const HidChannel* channelOf(const LogicalDevice& device, unsigned usage) {
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xff00 && channel.usage == usage)
            return &channel;
    }
    return nullptr;
}

bool hasChannel(const LogicalDevice& device, unsigned usage) {
    return channelOf(device, usage) != nullptr;
}

bool isTarget(const LogicalDevice& device) {
    return device.vendorId == kLogitech && receiverIds().count(device.productId) > 0 &&
           hasChannel(device, 0x01) && hasChannel(device, 0x02);
}

bool isSingleReceiver(const LogicalDevice& device) {
    return device.vendorId == kLogitech && singleReceiverIds().count(device.productId) > 0;
}

std::wstring interfaceOf(const std::wstring& path) {
    try {
        static const std::wregex pattern(L"&col[0-9a-f]+#([^#]+)&[0-9a-f]{4}#",
                                         std::regex_constants::icase);
        std::wsmatch match;
        if (std::regex_search(path, match, pattern) && match.size() > 1) {
            std::wstring value = match[1].str();
            for (auto& ch : value)
                ch = static_cast<wchar_t>(towlower(ch));
            return value;
        }
    } catch (...) {
    }
    return {};
}

struct ReceiverPart {
    LogicalDevice receiver;
    std::wstring key;
};

std::vector<ReceiverPart> receiversOf(const LogicalDevice& device) {
    size_t longs = 0;
    for (const auto& channel : device.channels) {
        if (channel.usagePage == 0xff00 && channel.usage == 0x02)
            ++longs;
    }
    if (longs < 2)
        return {ReceiverPart{device, device.id}};

    std::vector<std::pair<std::wstring, std::vector<HidChannel>>> groups;
    for (const auto& channel : device.channels) {
        const std::wstring key = interfaceOf(channel.path);
        auto found = std::find_if(groups.begin(), groups.end(),
                                  [&](const auto& item) { return item.first == key; });
        if (found == groups.end()) {
            groups.emplace_back(key, std::vector<HidChannel>{});
            found = groups.end() - 1;
        }
        found->second.push_back(channel);
    }
    std::vector<ReceiverPart> parts;
    for (const auto& [key, channels] : groups) {
        LogicalDevice receiver = device;
        receiver.channels = channels;
        if (isTarget(receiver))
            parts.push_back(ReceiverPart{std::move(receiver), device.id + L"|" + key});
    }
    if (parts.empty())
        return {ReceiverPart{device, device.id}};
    return parts;
}

std::optional<Bytes> replyTo(const Bytes& frame, unsigned char sub) {
    if (frame.size() < 6 || frame[1] != kReceiverIndex)
        return std::nullopt;
    if (frame[0] == kShort && frame[2] == kError && frame[3] == kGetLongRegister &&
        frame[4] == kPairingRegister)
        failDriver(DriverErrorKind::Other,
                   "register error " + std::to_string(static_cast<int>(frame[5])));
    if (frame[0] != kLong || frame[2] != kGetLongRegister ||
        frame[3] != kPairingRegister || frame[4] != sub)
        return std::nullopt;
    return Bytes(frame.begin() + 4, frame.end());
}

Bytes request(unsigned char sub) {
    return Bytes{kShort, kReceiverIndex, kGetLongRegister, kPairingRegister, sub, 0x00, 0x00};
}

Bytes realAsk(HidSession& session, const LogicalDevice& receiver, unsigned char sub) {
    const HidChannel* shortChannel = channelOf(receiver, 0x01);
    const HidChannel* longChannel = channelOf(receiver, 0x02);
    if (!shortChannel || !longChannel)
        failDriver(DriverErrorKind::Timeout, "timeout waiting for register reply");
    std::vector<Bytes> stale;
    session.readQueued(shortChannel->path, stale);
    session.readQueued(longChannel->path, stale);
    writeOrFail(session, shortChannel->path, request(sub));
    const long long deadline = driverNowMs() + kReplyMs;
    while (driverNowMs() < deadline) {
        Bytes frame = readOrFail(session, shortChannel->path, 50);
        if (!frame.empty()) {
            const auto params = replyTo(frame, sub);
            if (params)
                return *params;
        }
        frame = readOrFail(session, longChannel->path, 50);
        if (!frame.empty()) {
            const auto params = replyTo(frame, sub);
            if (params)
                return *params;
        }
    }
    failDriver(DriverErrorKind::Timeout, "timeout waiting for register reply");
}

struct Pairing {
    unsigned wpid = 0;
    int kind = 0;
};

std::optional<Pairing> parsePairing(const Bytes& params) {
    if (params.size() < 5)
        return std::nullopt;
    const unsigned wpid = (static_cast<unsigned>(params[3]) << 8) | params[4];
    if (!wpid)
        return std::nullopt;
    const int kind = params.size() > 7 ? params[7] : 0;
    return Pairing{wpid, kind};
}

std::optional<std::wstring> parseName(const Bytes& params) {
    if (params.size() < 2)
        return std::nullopt;
    const size_t length = params[1];
    if (!length || params.size() < 2 + length)
        return std::nullopt;
    std::wstring name;
    name.reserve(length);
    for (size_t i = 0; i < length; ++i)
        name.push_back(static_cast<wchar_t>(params[2 + i]));
    return name;
}

struct FoundDevice {
    int slot = 0;
    unsigned wpid = 0;
    int kind = 0;
    std::optional<std::wstring> name;
};

struct ScanResult {
    bool answered = false;
    std::vector<FoundDevice> devices;
    std::vector<int> timedOut;
};

bool startsWith(const std::string& text, const char* prefix) {
    return text.rfind(prefix, 0) == 0;
}

ScanResult scanReceiver(const std::function<Bytes(unsigned char)>& ask) {
    ScanResult result;
    for (int slot = 1; slot <= kSlots; ++slot) {
        Bytes pairingParams;
        try {
            pairingParams = ask(static_cast<unsigned char>(kPairing + slot - 1));
            result.answered = true;
        } catch (const DriverError& error) {
            const std::string message(error.what());
            if (startsWith(message, "register error"))
                result.answered = true;
            else if (startsWith(message, "timeout"))
                result.timedOut.push_back(slot);
            else
                return ScanResult{false, {}, {}};
            continue;
        }
        const auto pairing = parsePairing(pairingParams);
        if (!pairing)
            continue;
        std::optional<std::wstring> name;
        try {
            const Bytes nameParams = ask(static_cast<unsigned char>(kName + slot - 1));
            if (const auto parsed = parseName(nameParams))
                name = *parsed;
        } catch (const DriverError&) {
        }
        result.devices.push_back(FoundDevice{slot, pairing->wpid, pairing->kind, name});
    }
    return result;
}

std::wstring wpidHex(unsigned wpid) {
    wchar_t buffer[8]{};
    std::swprintf(buffer, 8, L"%04x", wpid & 0xffffu);
    return buffer;
}

LogicalDevice childOf(const LogicalDevice& parent, const FoundDevice& found) {
    LogicalDevice child = parent;
    child.expanded = false;
    child.id = parent.id + L":" + wpidHex(found.wpid);
    if (found.name && !found.name->empty()) {
        child.product = *found.name;
    } else if (found.kind == 1) {
        child.product = L"Logitech keyboard";
    } else if (found.kind == 2) {
        child.product = L"Logitech mouse";
    } else {
        child.product = L"Logitech device";
    }
    child.receiver = HidReceiverInfo{found.slot, found.wpid, found.kind};
    if (found.kind == 1)
        child.deviceType = L"keyboard";
    else if (found.kind == 2)
        child.deviceType = L"mouse";
    else
        child.deviceType.clear();
    return child;
}

std::map<std::wstring, std::vector<FoundDevice>>& cache() {
    static std::map<std::wstring, std::vector<FoundDevice>> value;
    return value;
}

} // namespace

bool lightspeedIsTarget(const LogicalDevice& device) { return isTarget(device); }

bool lightspeedIsSingleReceiver(const LogicalDevice& device) { return isSingleReceiver(device); }

void lightspeedResetCache() { cache().clear(); }

void lightspeedExpandReceivers(std::vector<LogicalDevice>& devices, bool fresh) {
    HidSession session; // 扫描接收器专用短会话
    std::set<std::wstring> present;
    for (const auto& device : devices) {
        if (!isTarget(device))
            continue;
        for (const auto& part : receiversOf(device))
            present.insert(part.key);
    }
    for (auto it = cache().begin(); it != cache().end();) {
        if (present.count(it->first) == 0)
            it = cache().erase(it);
        else
            ++it;
    }

    std::vector<LogicalDevice> output;
    for (const auto& device : devices) {
        if (!isTarget(device)) {
            output.push_back(device);
            continue;
        }
        std::vector<LogicalDevice> children;
        for (const auto& part : receiversOf(device)) {
            if (fresh || cache().count(part.key) == 0) {
                ScanResult scan;
                try {
                    scan = scanReceiver([&](unsigned char sub) {
                        return realAsk(session, part.receiver, sub);
                    });
                } catch (...) {
                    scan = ScanResult{};
                }
                if (scan.answered) {
                    std::vector<FoundDevice> kept;
                    const auto existing = cache().find(part.key);
                    if (existing != cache().end()) {
                        for (const auto& old : existing->second) {
                            const bool timedOut = std::find(scan.timedOut.begin(),
                                                            scan.timedOut.end(),
                                                            old.slot) != scan.timedOut.end();
                            const bool stillFound =
                                std::any_of(scan.devices.begin(), scan.devices.end(),
                                            [&](const FoundDevice& found) {
                                                return found.wpid == old.wpid;
                                            });
                            if (timedOut && !stillFound)
                                kept.push_back(old);
                        }
                    }
                    std::vector<FoundDevice> found = scan.devices;
                    found.insert(found.end(), kept.begin(), kept.end());
                    std::stable_sort(found.begin(), found.end(),
                                     [](const FoundDevice& a, const FoundDevice& b) {
                                         return a.slot < b.slot;
                                     });
                    if (!found.empty())
                        cache()[part.key] = std::move(found);
                    else
                        cache().erase(part.key);
                }
            }
            const auto cached = cache().find(part.key);
            if (cached == cache().end())
                continue;
            for (const auto& found : cached->second) {
                const LogicalDevice child = childOf(part.receiver, found);
                if (std::none_of(children.begin(), children.end(),
                                 [&](const LogicalDevice& existing) {
                                     return existing.id == child.id;
                                 }))
                    children.push_back(child);
            }
        }
        if (children.empty()) {
            output.push_back(device);
        } else {
            // 展开后的父接收器不再单独作为电池设备显示，只保留子设备。
            output.insert(output.end(), children.begin(), children.end());
        }
    }
    devices = std::move(output);
}

} // namespace system_monitor::battery_hid
