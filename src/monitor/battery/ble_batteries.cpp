#include "monitor/battery/ble_batteries.h"

#include "monitor/battery/system_batteries.h"

#include <windows.h>
#include <objbase.h>
#include <cfgmgr32.h>

#include <winrt/Windows.Devices.Bluetooth.Advertisement.h>
#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cwctype>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace system_monitor {
namespace {

namespace ble = winrt::Windows::Devices::Bluetooth;
namespace gatt = winrt::Windows::Devices::Bluetooth::GenericAttributeProfile;
namespace adv = winrt::Windows::Devices::Bluetooth::Advertisement;
namespace streams = winrt::Windows::Storage::Streams;
using winrt::Windows::Foundation::AsyncStatus;
using winrt::Windows::Foundation::IAsyncOperation;
using winrt::Windows::Foundation::TypedEventHandler;

constexpr ULONG kFilterEnumerator = 0x1;
constexpr ULONG kFilterPresent = 0x100;
constexpr ULONG kFilterClass = 0x200;
constexpr wchar_t kBluetoothClass[] = L"{e0cbf06c-cd8b-4647-bb8a-263b43f0f974}";
constexpr wchar_t kBatteryFmtid[] = L"{104EA319-6EE2-4701-BD47-8DDBF425BBE5}";
constexpr wchar_t kConnectedFmtid[] = L"{83DA6326-97A6-4088-9453-A1923F573B29}";
constexpr wchar_t kNameFmtid[] = L"{b725f130-47ef-101a-a5f1-02608c9eebac}";
constexpr long long kScanIntervalMs = 15 * 60 * 1000;
constexpr long long kStaleMs = 2 * kScanIntervalMs + 60 * 1000;
constexpr int kScanBudgetMs = 45000;

// WinRT GATT 对象在离开作用域时显式关闭，尽快释放 BLE 连接，避免外设被持续保活。
template <typename T>
struct CloseOnExit {
    T value{nullptr};
    ~CloseOnExit() {
        if (value) {
            try {
                value.Close();
            } catch (...) {
            }
        }
    }
};

template <typename T>
std::optional<T> waitAsync(IAsyncOperation<T> const& operation, int timeoutMs) {
    struct State {
        std::mutex mutex;
        std::condition_variable cv;
        bool done = false;
        bool ok = false;
        std::optional<T> value;
    };
    auto state = std::make_shared<State>();
    operation.Completed([state](IAsyncOperation<T> const& sender, AsyncStatus const& status) {
        if (status == AsyncStatus::Completed) {
            try {
                state->value.emplace(sender.GetResults());
                state->ok = true;
            } catch (...) {
            }
        }
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            state->done = true;
        }
        state->cv.notify_all();
    });
    std::unique_lock<std::mutex> lock(state->mutex);
    if (!state->cv.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                            [&] { return state->done; })) {
        try {
            operation.Cancel();
        } catch (...) {
        }
        return std::nullopt;
    }
    if (!state->ok || !state->value)
        return std::nullopt;
    return *state->value;
}

std::wstring upperCopy(std::wstring text) {
    for (auto& ch : text)
        ch = static_cast<wchar_t>(towupper(ch));
    return text;
}

bool pnpHasBatteryProperty(const std::wstring& id) {
    unsigned node = 0;
    if (!battery_system::pnpLocate(id, node))
        return false;
    return !battery_system::pnpReadProperty(node, kBatteryFmtid, 2).empty();
}

std::wstring bleDeviceLabel(const std::wstring& id) {
    unsigned node = 0;
    if (!battery_system::pnpLocate(id, node))
        return {};
    return battery_system::pnpText(battery_system::pnpReadProperty(node, kNameFmtid, 10));
}

std::optional<bool> bleDeviceConnected(const std::wstring& id) {
    unsigned node = 0;
    if (!battery_system::pnpLocate(id, node))
        return std::nullopt;
    const auto bytes = battery_system::pnpReadProperty(node, kConnectedFmtid, 15);
    if (bytes.empty())
        return std::nullopt;
    return bytes[0] != 0;
}

uint64_t macAddress(const std::wstring& mac) {
    return static_cast<uint64_t>(std::wcstoull(mac.c_str(), nullptr, 16));
}

// ---- BLE GATT 电池服务 ----
int bleGattLevel(uint64_t address) {
    try {
        const auto deviceOpt =
            waitAsync(ble::BluetoothLEDevice::FromBluetoothAddressAsync(address), 3000);
        if (!deviceOpt || !deviceOpt.value())
            return -1;
        const ble::BluetoothLEDevice device = *deviceOpt;
        CloseOnExit<ble::BluetoothLEDevice> deviceCloser{device};
        const auto services = waitAsync(
            device.GetGattServicesForUuidAsync(gatt::GattServiceUuids::Battery(),
                                               ble::BluetoothCacheMode::Uncached),
            5000);
        if (!services || services->Status() != gatt::GattCommunicationStatus::Success)
            return -1;
        for (const auto& service : services->Services()) {
            CloseOnExit<gatt::GattDeviceService> serviceCloser{service};
            const auto characteristics = waitAsync(
                service.GetCharacteristicsForUuidAsync(gatt::GattCharacteristicUuids::BatteryLevel(),
                                                       ble::BluetoothCacheMode::Uncached),
                3000);
            if (!characteristics ||
                characteristics->Status() != gatt::GattCommunicationStatus::Success)
                continue;
            for (const auto& characteristic : characteristics->Characteristics()) {
                const auto value = waitAsync(
                    characteristic.ReadValueAsync(ble::BluetoothCacheMode::Uncached), 3000);
                if (!value || value->Status() != gatt::GattCommunicationStatus::Success)
                    continue;
                const streams::IBuffer buffer = value->Value();
                if (!buffer || buffer.Length() < 1)
                    continue;
                streams::DataReader reader = streams::DataReader::FromBuffer(buffer);
                const unsigned char level = reader.ReadByte();
                if (level <= 100)
                    return static_cast<int>(level);
            }
        }
    } catch (...) {
    }
    return -1;
}

// ---- XP-Pen（FFE0 服务，短 UUID 1 写、2/3 通知） ----
unsigned short shortUuid(winrt::guid const& uuid) {
    GUID raw{};
    static_assert(sizeof(raw) == sizeof(uuid));
    memcpy(&raw, &uuid, sizeof(raw));
    return static_cast<unsigned short>(raw.Data1 & 0xffffu);
}

winrt::guid penServiceUuid() {
    GUID raw{};
    CLSIDFromString(L"{0000ffe0-0000-1000-8000-00805f9b34fb}", &raw);
    winrt::guid out{};
    memcpy(&out, &raw, sizeof(raw));
    return out;
}

std::set<std::wstring> xpPenMacs() {
    std::set<std::wstring> macs;
    try {
        static const std::wregex pattern(
            L"VID&0228BD_PID&[0-9A-F]{4}_REV&[0-9A-F]{4}_([0-9A-F]{12}",
            std::regex_constants::icase);
        for (const auto& id : battery_system::pnpDeviceIds(
                 L"HID", kFilterEnumerator | kFilterPresent)) {
            std::wsmatch match;
            if (std::regex_search(id, match, pattern) && match.size() > 1)
                macs.insert(upperCopy(match[1].str()));
        }
    } catch (...) {
    }
    return macs;
}

std::optional<std::pair<int, bool>> xpPenFrame(const std::vector<unsigned char>& frame) {
    if (frame.size() < 5 || frame[1] != 0xF2 || frame[3] < 1 || frame[3] > 100)
        return std::nullopt;
    return std::make_pair(static_cast<int>(frame[3]), frame[4] == 1);
}

std::optional<std::pair<int, bool>> xpPenLevel(uint64_t address) {
    try {
        const auto deviceOpt =
            waitAsync(ble::BluetoothLEDevice::FromBluetoothAddressAsync(address), 3000);
        if (!deviceOpt || !deviceOpt.value())
            return std::nullopt;
        const ble::BluetoothLEDevice device = *deviceOpt;
        CloseOnExit<ble::BluetoothLEDevice> deviceCloser{device};
        const auto services = waitAsync(
            device.GetGattServicesForUuidAsync(penServiceUuid(), ble::BluetoothCacheMode::Uncached),
            5000);
        if (!services || services->Status() != gatt::GattCommunicationStatus::Success)
            return std::nullopt;
        for (const auto& service : services->Services()) {
            CloseOnExit<gatt::GattDeviceService> serviceCloser{service};
            const auto characteristics =
                waitAsync(service.GetCharacteristicsAsync(ble::BluetoothCacheMode::Uncached), 3000);
            if (!characteristics ||
                characteristics->Status() != gatt::GattCommunicationStatus::Success)
                continue;
            gatt::GattCharacteristic write{nullptr};
            std::vector<gatt::GattCharacteristic> notify;
            for (const auto& characteristic : characteristics->Characteristics()) {
                const unsigned short id = shortUuid(characteristic.Uuid());
                if (id == 1)
                    write = characteristic;
                else if (id == 2 || id == 3)
                    notify.push_back(characteristic);
            }
            if (!write || notify.empty())
                continue;

            std::mutex gate;
            std::optional<std::pair<int, bool>> result;
            std::vector<std::pair<gatt::GattCharacteristic, winrt::event_token>> subscriptions;
            for (const auto& characteristic : notify) {
                const bool split = shortUuid(characteristic.Uuid()) == 3;
                auto handler = [&](gatt::GattCharacteristic const&,
                                   gatt::GattValueChangedEventArgs const& args) {
                    try {
                        const streams::IBuffer buffer = args.CharacteristicValue();
                        if (!buffer || buffer.Length() == 0)
                            return;
                        std::vector<unsigned char> value(buffer.Length(), 0);
                        streams::DataReader reader = streams::DataReader::FromBuffer(buffer);
                        reader.ReadBytes(
                            winrt::array_view<unsigned char>(value.data(), value.data() + value.size()));
                        const auto accept = [&](const std::vector<unsigned char>& frame) {
                            const auto parsed = xpPenFrame(frame);
                            if (!parsed)
                                return;
                            std::lock_guard<std::mutex> lock(gate);
                            result = parsed;
                        };
                        if (split && value.size() >= 16) {
                            const size_t half = value.size() / 2;
                            accept(std::vector<unsigned char>(value.begin(),
                                                              value.begin() +
                                                                  static_cast<std::ptrdiff_t>(half)));
                            accept(std::vector<unsigned char>(
                                value.begin() + static_cast<std::ptrdiff_t>(half), value.end()));
                        } else {
                            accept(value);
                        }
                    } catch (...) {
                    }
                };
                subscriptions.emplace_back(characteristic, characteristic.ValueChanged(handler));
                try {
                    waitAsync(characteristic.WriteClientCharacteristicConfigurationDescriptorAsync(
                                  gatt::GattClientCharacteristicConfigurationDescriptorValue::Notify),
                              3000);
                } catch (...) {
                }
            }

            streams::DataWriter writer;
            const std::array<unsigned char, 10> requestBytes = {0x02, 0xB8, 0x04, 0, 0, 0, 0, 0, 0, 0};
            writer.WriteBytes(winrt::array_view<const unsigned char>(
                requestBytes.data(), requestBytes.data() + requestBytes.size()));
            const streams::IBuffer request = writer.DetachBuffer();
            std::optional<std::pair<int, bool>> found;
            for (int attempt = 0; attempt < 2 && !found; ++attempt) {
                try {
                    waitAsync(write.WriteValueAsync(request), 3000);
                } catch (...) {
                }
                const long long end = GetTickCount64() + (attempt == 0 ? 3000 : 2000);
                while (GetTickCount64() < end) {
                    {
                        std::lock_guard<std::mutex> lock(gate);
                        if (result)
                            found = result;
                    }
                    if (found)
                        break;
                    Sleep(50);
                }
            }
            for (auto& [characteristic, token] : subscriptions) {
                try {
                    characteristic.ValueChanged(token);
                } catch (...) {
                }
            }
            if (found)
                return found;
        }
    } catch (...) {
    }
    return std::nullopt;
}

// ---- Apple 广播（07 19 制造数据） ----
int familyOf(int model) { return model == 0x202D ? 0x201F : model; }

const std::vector<int>& appleSingleModels() {
    static const std::vector<int> models = {0x200A, 0x201F, 0x202D, 0x2009,
                                            0x2006, 0x2005, 0x2003};
    return models;
}

bool isAppleModel(int model) {
    const auto& models = appleSingleModels();
    return std::find(models.begin(), models.end(), model) != models.end();
}

std::optional<std::pair<int, bool>> appleLevel(const std::array<unsigned char, 27>& d) {
    if (d[0] != 0x07 || d[1] != 0x19)
        return std::nullopt;
    const int model = d[3] | (d[4] << 8);
    if (!isAppleModel(model))
        return std::nullopt;
    int count = d[6] & 0x0F;
    unsigned char chargeBit = 0x10;
    if (count == 0x0F) {
        count = d[6] >> 4;
        chargeBit = 0x20;
        if (count == 0)
            return std::nullopt;
    }
    if (count > 10)
        return std::nullopt;
    return std::make_pair(count == 0 ? 5 : count * 10, (d[7] & chargeBit) != 0);
}

struct AppleTarget {
    std::wstring mac;
    std::wstring instanceId;
    int model = 0;
    std::wstring name;
    std::array<unsigned char, 27> best{};
    bool hasBest = false;
    int rssi = -999;
};

std::vector<AppleTarget> appleTargets() {
    std::vector<AppleTarget> targets;
    try {
        static const std::wregex modelPattern(
            L"_VID&0001004C_PID&([0-9A-F]{4})\\.*&([0-9A-F]{12})_C[0-9A-F]+$",
            std::regex_constants::icase);
        std::map<std::wstring, int> models;
        for (const auto& id : battery_system::pnpDeviceIds(
                 L"BTHENUM", kFilterEnumerator | kFilterPresent)) {
            std::wsmatch match;
            if (std::regex_search(id, match, modelPattern) && match.size() > 2) {
                const std::wstring modelText = match[1].str();
                const int model =
                    static_cast<int>(std::wcstoul(modelText.c_str(), nullptr, 16));
                models[upperCopy(match[2].str())] = model;
            }
        }
        if (models.empty())
            return targets;
        static const std::wregex devPattern(L"^BTHENUM\\\\DEV_([0-9A-F]{12})\\\\",
                                            std::regex_constants::icase);
        for (const auto& id : battery_system::pnpDeviceIds(
                 kBluetoothClass, kFilterPresent | kFilterClass)) {
            std::wsmatch dev;
            if (!std::regex_search(id, dev, devPattern) || dev.size() <= 1)
                continue;
            const std::wstring mac = upperCopy(dev[1].str());
            const auto found = models.find(mac);
            if (found == models.end() || !isAppleModel(found->second))
                continue;
            unsigned node = 0;
            if (!battery_system::pnpLocate(id, node))
                continue;
            if (!battery_system::pnpReadProperty(node, kBatteryFmtid, 2).empty())
                continue;
            const auto connected = battery_system::pnpReadProperty(node, kConnectedFmtid, 15);
            if (connected.empty() || connected[0] == 0)
                continue;
            std::wstring name = battery_system::pnpText(
                battery_system::pnpReadProperty(node, kNameFmtid, 10));
            if (name.empty())
                name = L"Bluetooth headset";
            AppleTarget target;
            target.mac = mac;
            target.instanceId = id;
            target.model = found->second;
            target.name = std::move(name);
            targets.push_back(std::move(target));
        }
        std::map<int, int> families;
        for (const auto& target : targets)
            ++families[familyOf(target.model)];
        targets.erase(
            std::remove_if(targets.begin(), targets.end(),
                           [&](const AppleTarget& target) {
                               return families[familyOf(target.model)] > 1;
                           }),
            targets.end());
    } catch (...) {
    }
    return targets;
}

void listenApple(std::vector<AppleTarget>& targets) {
    if (targets.empty())
        return;
    try {
        adv::BluetoothLEAdvertisementWatcher watcher;
        watcher.ScanningMode(adv::BluetoothLEScanningMode::Passive);
        std::mutex gate;
        std::optional<long long> allSeenAt;
        auto handler = [&](adv::BluetoothLEAdvertisementWatcher const&,
                           adv::BluetoothLEAdvertisementReceivedEventArgs const& args) {
            try {
                const int rssi = static_cast<int>(args.RawSignalStrengthInDBm());
                if (rssi == -127 || rssi < -80)
                    return;
                for (const auto& data : args.Advertisement().ManufacturerData()) {
                    if (data.CompanyId() != 0x004C)
                        continue;
                    const streams::IBuffer buffer = data.Data();
                    if (!buffer || buffer.Length() != 27)
                        continue;
                    std::array<unsigned char, 27> bytes{};
                    streams::DataReader reader = streams::DataReader::FromBuffer(buffer);
                    reader.ReadBytes(winrt::array_view<unsigned char>(
                        bytes.data(), bytes.data() + bytes.size()));
                    const auto level = appleLevel(bytes);
                    if (!level)
                        continue;
                    const int model = bytes[3] | (bytes[4] << 8);
                    std::lock_guard<std::mutex> lock(gate);
                    for (auto& target : targets) {
                        if (familyOf(target.model) != familyOf(model) || rssi <= target.rssi)
                            continue;
                        target.best = bytes;
                        target.hasBest = true;
                        target.rssi = rssi;
                    }
                    const bool allSeen = std::all_of(targets.begin(), targets.end(),
                                                     [](const AppleTarget& target) {
                                                         return target.hasBest;
                                                     });
                    if (allSeen && !allSeenAt)
                        allSeenAt = GetTickCount64();
                }
            } catch (...) {
            }
        };
        const winrt::event_token token = watcher.Received(handler);
        watcher.Start();
        const long long end = GetTickCount64() + 6000;
        while (GetTickCount64() < end &&
               watcher.Status() != adv::BluetoothLEAdvertisementWatcherStatus::Aborted) {
            {
                std::lock_guard<std::mutex> lock(gate);
                if (allSeenAt && GetTickCount64() - *allSeenAt > 1500)
                    break;
            }
            Sleep(50);
        }
        watcher.Stop();
        try {
            watcher.Received(token);
        } catch (...) {
        }
    } catch (...) {
    }
}

BatteryDeviceSample makeSample(const std::wstring& id, const std::wstring& name, int percent) {
    BatteryDeviceSample sample;
    sample.id = id;
    sample.name = name;
    sample.kind = BatteryDeviceKind::External;
    sample.present = true;
    sample.percent = percent;
    sample.deviceType = L"bluetooth";
    sample.chargingKnown = false;
    return sample;
}

std::vector<BatteryDeviceSample> scanBle(
    std::map<std::wstring, std::wstring>& sampleInstanceIds) {
    std::vector<BatteryDeviceSample> found;
    std::set<std::wstring> seen;
    std::set<std::wstring> xppen = xpPenMacs();

    std::vector<std::wstring> ids = battery_system::pnpDeviceIds(
        kBluetoothClass, kFilterPresent | kFilterClass);
    static const std::wregex bleDevPattern(L"^BTHLE\\\\DEV_([0-9A-F]{12})\\\\",
                                           std::regex_constants::icase);
    const auto isXpPen = [&](const std::wstring& id) {
        std::wsmatch match;
        if (!std::regex_search(id, match, bleDevPattern) || match.size() <= 1)
            return false;
        return xppen.count(upperCopy(match[1].str())) > 0;
    };
    std::stable_sort(ids.begin(), ids.end(),
                     [&](const std::wstring& a, const std::wstring& b) {
                         return static_cast<int>(isXpPen(a)) > static_cast<int>(isXpPen(b));
                     });

    const long long stopAt = GetTickCount64() + kScanBudgetMs;
    for (const auto& id : ids) {
        if (GetTickCount64() > stopAt)
            break;
        std::wsmatch match;
        if (!std::regex_search(id, match, bleDevPattern) || match.size() <= 1)
            continue;
        const std::wstring mac = upperCopy(match[1].str());
        if (!seen.insert(mac).second)
            continue;
        unsigned node = 0;
        if (!battery_system::pnpLocate(id, node))
            continue;
        if (!battery_system::pnpReadProperty(node, kBatteryFmtid, 2).empty())
            continue;
        int level = bleGattLevel(macAddress(mac));
        std::optional<bool> charging;
        if (level < 0 && xppen.count(mac) > 0) {
            const auto pen = xpPenLevel(macAddress(mac));
            if (pen) {
                level = pen->first;
                charging = pen->second;
            }
        }
        if (level < 0)
            continue;
        std::wstring label = battery_system::pnpText(
            battery_system::pnpReadProperty(node, kNameFmtid, 10));
        if (label.empty())
            label = L"Bluetooth device";
        BatteryDeviceSample sample = makeSample(L"ble:" + mac, label, level);
        if (charging) {
            sample.chargingKnown = true;
            sample.charging = *charging;
        }
        sampleInstanceIds[sample.id] = id;
        found.push_back(std::move(sample));
    }

    std::vector<AppleTarget> targets = appleTargets();
    listenApple(targets);
    for (const auto& target : targets) {
        if (!target.hasBest || !seen.insert(target.mac).second)
            continue;
        const auto level = appleLevel(target.best);
        if (!level)
            continue;
        BatteryDeviceSample sample = makeSample(L"ble:" + target.mac, target.name, level->first);
        sample.chargingKnown = true;
        sample.charging = level->second;
        if (!target.instanceId.empty())
            sampleInstanceIds[sample.id] = target.instanceId;
        found.push_back(std::move(sample));
    }
    return found;
}

// 轻量查询当前已连接的蓝牙 PnP 设备（不建立 GATT 连接），用于 6 秒级设备状态刷新。
std::set<std::wstring> connectedBluetoothInstanceIds() {
    std::set<std::wstring> connected;
    try {
        for (const auto& id : battery_system::pnpDeviceIds(
                 kBluetoothClass, kFilterPresent | kFilterClass)) {
            if (id.rfind(L"BTHLE\\", 0) != 0 && id.rfind(L"BTHENUM\\", 0) != 0)
                continue;
            const auto state = bleDeviceConnected(id);
            if (state && *state)
                connected.insert(id);
        }
    } catch (...) {
    }
    return connected;
}

} // namespace

struct BleBatteryService::Impl {
    struct Entry {
        BatteryDeviceSample sample;
        long long seenAt = 0;
        std::wstring instanceId; // 对应 PnP 设备实例 ID，用于轻量连接状态检查
    };
    std::thread worker;
    std::atomic<bool> running{false};
    std::atomic<bool> stopRequested{false};
    mutable std::mutex mutex;
    std::condition_variable cv;
    std::map<std::wstring, Entry> cache;

    void updateCache(std::vector<BatteryDeviceSample> found,
                     const std::map<std::wstring, std::wstring>& sampleInstanceIds) {
        const long long now = GetTickCount64();
        const long long updatedUnixMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch())
                .count();
        std::map<std::wstring, BatteryDeviceSample> byId;
        for (auto& sample : found) {
            sample.lastUpdatedUnixMs = updatedUnixMs;
            const std::wstring id = sample.id;
            byId[id] = std::move(sample);
        }
        std::lock_guard<std::mutex> lock(mutex);
        for (auto& [id, entry] : cache) {
            const auto it = byId.find(id);
            if (it != byId.end()) {
                entry.sample = std::move(it->second);
                entry.sample.present = true;
                entry.seenAt = now;
                const auto instance = sampleInstanceIds.find(id);
                if (instance != sampleInstanceIds.end())
                    entry.instanceId = instance->second;
                byId.erase(it);
            } else {
                // 本轮扫描未读到该设备：立即视为未连接，避免旧缓存持续显示。
                entry.sample.present = false;
            }
        }
        for (auto& [id, sample] : byId) {
            Entry entry;
            entry.sample = std::move(sample);
            entry.sample.present = true;
            entry.seenAt = now;
            const auto instance = sampleInstanceIds.find(id);
            if (instance != sampleInstanceIds.end())
                entry.instanceId = instance->second;
            cache[id] = std::move(entry);
        }
    }

    void markDisconnectedExcept(const std::set<std::wstring>& connectedIds) {
        std::lock_guard<std::mutex> lock(mutex);
        for (auto& [id, entry] : cache) {
            (void)id;
            if (!entry.instanceId.empty() && connectedIds.count(entry.instanceId) == 0)
                entry.sample.present = false;
        }
    }

    void run() {
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
        } catch (...) {
        }
        {
            std::unique_lock<std::mutex> lock(mutex);
            if (cv.wait_for(lock, std::chrono::milliseconds(800),
                            [&] { return stopRequested.load(std::memory_order_relaxed); }))
                return;
        }
        std::set<std::wstring> lastConnected;
        bool firstScan = true;
        long long nextPeriodicScan = 0;
        while (!stopRequested.load(std::memory_order_relaxed)) {
            const std::set<std::wstring> connected = connectedBluetoothInstanceIds();
            const long long now = GetTickCount64();
            const bool hasNewConnection =
                std::any_of(connected.begin(), connected.end(),
                            [&](const std::wstring& id) { return lastConnected.count(id) == 0; });
            if (firstScan || hasNewConnection || now >= nextPeriodicScan) {
                std::vector<BatteryDeviceSample> found;
                std::map<std::wstring, std::wstring> sampleInstanceIds;
                try {
                    found = scanBle(sampleInstanceIds);
                } catch (...) {
                }
                updateCache(std::move(found), sampleInstanceIds);
                nextPeriodicScan = GetTickCount64() + kScanIntervalMs;
                firstScan = false;
            }
            markDisconnectedExcept(connected);
            lastConnected = connected;
            {
                std::unique_lock<std::mutex> lock(mutex);
                if (cv.wait_for(lock, std::chrono::milliseconds(6000),
                                [&] { return stopRequested.load(std::memory_order_relaxed); }))
                    break;
            }
        }
        try {
            winrt::uninit_apartment();
        } catch (...) {
        }
    }
};

BleBatteryService::BleBatteryService() : impl_(std::make_unique<Impl>()) {}
BleBatteryService::~BleBatteryService() { stop(); }

void BleBatteryService::start() {
    if (impl_->running.load(std::memory_order_acquire))
        return;
    impl_->stopRequested.store(false, std::memory_order_relaxed);
    impl_->running.store(true, std::memory_order_release);
    impl_->worker = std::thread([this] {
        impl_->run();
        impl_->running.store(false, std::memory_order_release);
    });
}

void BleBatteryService::stop() {
    if (!impl_->worker.joinable()) {
        impl_->running.store(false, std::memory_order_release);
        return;
    }
    impl_->stopRequested.store(true, std::memory_order_relaxed);
    impl_->cv.notify_all();
    impl_->worker.join();
    impl_->worker = std::thread();
    impl_->running.store(false, std::memory_order_release);
}

std::vector<BatteryDeviceSample> BleBatteryService::snapshot() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const long long now = GetTickCount64();
    std::vector<BatteryDeviceSample> out;
    out.reserve(impl_->cache.size());
    for (const auto& [id, entry] : impl_->cache) {
        (void)id;
        BatteryDeviceSample sample = entry.sample;
        if (now - entry.seenAt > kStaleMs)
            sample.present = false;
        out.push_back(std::move(sample));
    }
    return out;
}

} // namespace system_monitor
