#include "monitor/battery/hid_io.h"

#include "monitor/battery/hid_catalog.h"

#include <windows.h>
#include <initguid.h>
#include <hidclass.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <setupapi.h>

#include <algorithm>
#include <map>
#include <mutex>
#include <set>
#include <vector>

namespace system_monitor::battery_hid {
namespace {

struct QueriedChannel {
    HidChannel channel;
    unsigned inputLength = 0;
    unsigned outputLength = 0;
    unsigned featureLength = 0;
};

// 单个 HID 接口路径的静态信息：路径本身在设备实例存续期间不变，
// 6 秒设备列表刷新只复用缓存，避免重复打开句柄和发送 HID 控制请求打断外设休眠。
struct PathInfo {
    unsigned vendorId = 0;
    unsigned productId = 0;
    std::wstring product;
    std::wstring manufacturer;
    std::wstring serial;
    bool hasChannel = false;
    QueriedChannel channel;
};

struct PathCache {
    std::mutex mutex;
    std::map<std::wstring, PathInfo> entries;
};

PathCache& pathCache() {
    static PathCache cache;
    return cache;
}

HANDLE openForQuery(const std::wstring& path) {
    HANDLE handle = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                OPEN_EXISTING, 0, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             nullptr, OPEN_EXISTING, 0, nullptr);
    return handle;
}

std::wstring wideStringQuery(HANDLE handle, BOOLEAN (*query)(HANDLE, PVOID, ULONG)) {
    wchar_t buffer[256]{};
    if (query(handle, buffer, sizeof(buffer)) && buffer[0] != L'\0')
        return buffer;
    return {};
}

int interfaceNumberFromPath(const std::wstring& path) {
    std::wstring lower = path;
    for (auto& ch : lower)
        ch = static_cast<wchar_t>(towlower(ch));
    const size_t at = lower.find(L"&mi_");
    if (at == std::wstring::npos || at + 5 >= lower.size())
        return -1;
    const wchar_t hi = lower[at + 4];
    const wchar_t lo = lower[at + 5];
    auto nibble = [](wchar_t c) -> int {
        if (c >= L'0' && c <= L'9')
            return c - L'0';
        if (c >= L'a' && c <= L'f')
            return c - L'a' + 10;
        return -1;
    };
    const int h = nibble(hi);
    const int l = nibble(lo);
    if (h < 0 || l < 0)
        return -1;
    return h * 16 + l;
}

// 首次遇到某 HID 接口路径时读取厂商/产品/字符串与集合能力；
// 无法取得枚举属性的路径跳过，集合能力失败仍保留基础信息。
bool queryPathInfo(const std::wstring& path, PathInfo& out) {
    HANDLE handle = openForQuery(path);
    if (handle == INVALID_HANDLE_VALUE)
        return false;

    HIDD_ATTRIBUTES attributes{};
    attributes.Size = sizeof(attributes);
    if (!HidD_GetAttributes(handle, &attributes)) {
        CloseHandle(handle);
        return false;
    }
    out.vendorId = attributes.VendorID;
    out.productId = attributes.ProductID;
    out.product = wideStringQuery(handle, HidD_GetProductString);
    out.manufacturer = wideStringQuery(handle, HidD_GetManufacturerString);
    out.serial = wideStringQuery(handle, HidD_GetSerialNumberString);

    PHIDP_PREPARSED_DATA preparsed = nullptr;
    if (HidD_GetPreparsedData(handle, &preparsed) && preparsed) {
        HIDP_CAPS caps{};
        const NTSTATUS capsStatus = HidP_GetCaps(preparsed, &caps);
        HidD_FreePreparsedData(preparsed);
        if (capsStatus == HIDP_STATUS_SUCCESS) {
            out.hasChannel = true;
            out.channel.channel.path = path;
            out.channel.channel.usagePage = caps.UsagePage;
            out.channel.channel.usage = caps.Usage;
            out.channel.channel.interfaceNumber = interfaceNumberFromPath(path);
            out.channel.inputLength = caps.InputReportByteLength;
            out.channel.outputLength = caps.OutputReportByteLength;
            out.channel.featureLength = caps.FeatureReportByteLength;
        }
    }
    CloseHandle(handle);
    return true;
}

} // namespace

Bytes normalizeInputReport(Bytes frame) {
    if (!frame.empty() && frame.front() == 0)
        frame.erase(frame.begin());
    return frame;
}

std::vector<LogicalDevice> enumerateHidDevices() {
    std::vector<LogicalDevice> devices;
    HDEVINFO set = SetupDiGetClassDevsW(&GUID_DEVINTERFACE_HID, nullptr, nullptr,
                                        DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE)
        return devices;

    // 仅枚举当前存在的接口路径；HID 属性与字符串走缓存，不再每轮打开设备。
    std::vector<std::wstring> paths;
    std::set<std::wstring> present;
    for (DWORD index = 0;; ++index) {
        SP_DEVICE_INTERFACE_DATA interfaceData{};
        interfaceData.cbSize = sizeof(interfaceData);
        if (!SetupDiEnumDeviceInterfaces(set, nullptr, &GUID_DEVINTERFACE_HID, index,
                                         &interfaceData))
            break;

        DWORD required = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &interfaceData, nullptr, 0, &required, nullptr);
        if (required < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W))
            continue;
        std::vector<unsigned char> buffer(required);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buffer.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &interfaceData, detail, required, nullptr,
                                              nullptr))
            continue;
        const std::wstring path = detail->DevicePath;
        if (present.insert(path).second)
            paths.push_back(path);
    }
    SetupDiDestroyDeviceInfoList(set);

    auto& cache = pathCache();
    std::lock_guard cacheLock(cache.mutex);
    for (auto it = cache.entries.begin(); it != cache.entries.end();) {
        if (present.count(it->first) == 0)
            it = cache.entries.erase(it);
        else
            ++it;
    }

    std::map<std::wstring, size_t> indexByKey;
    for (const auto& path : paths) {
        auto found = cache.entries.find(path);
        if (found == cache.entries.end()) {
            PathInfo info;
            if (!queryPathInfo(path, info))
                continue;
            found = cache.entries.emplace(path, std::move(info)).first;
        }
        const PathInfo& info = found->second;
        const std::wstring key =
            std::to_wstring(info.vendorId) + L":" + std::to_wstring(info.productId);
        const std::wstring groupKey = key + L":" + info.serial;

        size_t position = 0;
        const auto existing = indexByKey.find(groupKey);
        if (existing == indexByKey.end()) {
            position = devices.size();
            indexByKey.emplace(groupKey, position);
            LogicalDevice device;
            device.id = key + L":" + info.serial;
            device.vendorId = info.vendorId;
            device.productId = info.productId;
            device.serial = info.serial;
            devices.push_back(std::move(device));
        } else {
            position = existing->second;
        }

        LogicalDevice& device = devices[position];
        if (device.product.empty()) {
            std::wstring text = info.product;
            if (!text.empty()) {
                for (auto& ch : text) {
                    if (ch == L'_')
                        ch = L' ';
                }
                device.product = std::move(text);
            }
        }
        if (device.manufacturer.empty())
            device.manufacturer = info.manufacturer;

        if (info.hasChannel) {
            bool duplicate = false;
            for (const auto& channel : device.channels) {
                if (channel.path == info.channel.channel.path) {
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate)
                device.channels.push_back(info.channel.channel);
        }
    }

    for (auto& device : devices) {
        if (device.product.empty())
            device.product = batteryFallbackProductName(device.vendorId, device.productId);
    }
    shareSerialless(devices);
    return devices;
}

// ---- HidSession ----

struct HidSession::Impl {
    struct Handle {
        HANDLE file = INVALID_HANDLE_VALUE;
        HANDLE event = nullptr;
        unsigned inputLength = 0;
        unsigned outputLength = 0;
        unsigned featureLength = 0;
        unsigned long long generation = 0;
    };
    std::map<std::wstring, Handle> handles;
    unsigned long long nextGeneration = 0;

    Handle* ensure(const std::wstring& path) {
        const auto found = handles.find(path);
        if (found != handles.end())
            return &found->second;

        HANDLE file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                  FILE_FLAG_OVERLAPPED, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return nullptr;
        HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!event) {
            CloseHandle(file);
            return nullptr;
        }
        Handle handle;
        handle.file = file;
        handle.event = event;
        handle.generation = ++nextGeneration;
        PHIDP_PREPARSED_DATA preparsed = nullptr;
        if (HidD_GetPreparsedData(file, &preparsed) && preparsed) {
            HIDP_CAPS caps{};
            if (HidP_GetCaps(preparsed, &caps) == HIDP_STATUS_SUCCESS) {
                handle.inputLength = caps.InputReportByteLength;
                handle.outputLength = caps.OutputReportByteLength;
                handle.featureLength = caps.FeatureReportByteLength;
            }
            HidD_FreePreparsedData(preparsed);
        }
        auto [it, inserted] = handles.emplace(path, handle);
        return &it->second;
    }

    void drop(const std::wstring& path) {
        const auto found = handles.find(path);
        if (found == handles.end())
            return;
        CancelIoEx(found->second.file, nullptr);
        CloseHandle(found->second.file);
        if (found->second.event)
            CloseHandle(found->second.event);
        handles.erase(found);
    }

    void reset() {
        for (auto& [path, handle] : handles) {
            CancelIoEx(handle.file, nullptr);
            CloseHandle(handle.file);
            if (handle.event)
                CloseHandle(handle.event);
        }
        handles.clear();
    }
};

HidSession::HidSession() : impl_(std::make_unique<Impl>()) {}
HidSession::~HidSession() { impl_->reset(); }

unsigned long long HidSession::acquire(const std::wstring& path) {
    Impl::Handle* handle = impl_->ensure(path);
    return handle ? handle->generation : 0;
}

IoStatus HidSession::read(const std::wstring& path, unsigned timeoutMs, Bytes& out) {
    out.clear();
    Impl::Handle* handle = impl_->ensure(path);
    if (!handle)
        return IoStatus::Error;

    const size_t bufferSize = std::max<size_t>(handle->inputLength, 256);
    Bytes buffer(bufferSize, 0);
    OVERLAPPED overlapped{};
    overlapped.hEvent = handle->event;
    ResetEvent(handle->event);

    DWORD received = 0;
    BOOL ok = ReadFile(handle->file, buffer.data(), static_cast<DWORD>(buffer.size()), &received,
                       &overlapped);
    if (!ok) {
        const DWORD error = GetLastError();
        if (error != ERROR_IO_PENDING) {
            impl_->drop(path);
            return IoStatus::Error;
        }
        const DWORD wait = WaitForSingleObject(handle->event, timeoutMs);
        if (wait == WAIT_TIMEOUT) {
            CancelIoEx(handle->file, &overlapped);
            DWORD cancelled = 0;
            GetOverlappedResult(handle->file, &overlapped, &cancelled, TRUE);
            ResetEvent(handle->event);
            return IoStatus::Timeout;
        }
        if (wait != WAIT_OBJECT_0) {
            impl_->drop(path);
            return IoStatus::Error;
        }
        if (!GetOverlappedResult(handle->file, &overlapped, &received, FALSE)) {
            impl_->drop(path);
            return IoStatus::Error;
        }
    }
    if (received == 0)
        return IoStatus::Timeout;
    out.assign(buffer.begin(), buffer.begin() + std::min<size_t>(received, buffer.size()));
    out = normalizeInputReport(std::move(out));
    return IoStatus::Data;
}

void HidSession::readQueued(const std::wstring& path, std::vector<Bytes>& frames,
                            size_t maxFrames) {
    frames.clear();
    while (frames.size() < maxFrames) {
        Bytes frame;
        if (read(path, 0, frame) != IoStatus::Data)
            break;
        frames.push_back(std::move(frame));
    }
}

bool HidSession::write(const std::wstring& path, const Bytes& bytes) {
    Impl::Handle* handle = impl_->ensure(path);
    if (!handle)
        return false;

    size_t length = bytes.size();
    if (handle->outputLength > 0 && length < handle->outputLength)
        length = handle->outputLength;
    Bytes buffer(length, 0);
    std::copy(bytes.begin(), bytes.end(), buffer.begin());

    OVERLAPPED overlapped{};
    overlapped.hEvent = handle->event;
    ResetEvent(handle->event);
    DWORD written = 0;
    BOOL ok = WriteFile(handle->file, buffer.data(), static_cast<DWORD>(buffer.size()), &written,
                        &overlapped);
    if (!ok) {
        const DWORD error = GetLastError();
        if (error != ERROR_IO_PENDING) {
            impl_->drop(path);
            return false;
        }
        const DWORD wait = WaitForSingleObject(handle->event, 2000);
        if (wait != WAIT_OBJECT_0) {
            CancelIoEx(handle->file, &overlapped);
            DWORD cancelled = 0;
            GetOverlappedResult(handle->file, &overlapped, &cancelled, TRUE);
            impl_->drop(path);
            return false;
        }
        if (!GetOverlappedResult(handle->file, &overlapped, &written, FALSE)) {
            impl_->drop(path);
            return false;
        }
    }
    return true;
}

bool HidSession::getFeature(const std::wstring& path, unsigned reportId, unsigned length,
                            Bytes& out) {
    Impl::Handle* handle = impl_->ensure(path);
    if (!handle)
        return false;
    if (length == 0)
        length = handle->featureLength ? handle->featureLength : 64;
    Bytes buffer(length, 0);
    buffer[0] = static_cast<unsigned char>(reportId & 0xff);
    if (!HidD_GetFeature(handle->file, buffer.data(), static_cast<ULONG>(buffer.size()))) {
        impl_->drop(path);
        return false;
    }
    out = std::move(buffer);
    return true;
}

bool HidSession::sendFeature(const std::wstring& path, const Bytes& bytes) {
    Impl::Handle* handle = impl_->ensure(path);
    if (!handle)
        return false;
    size_t length = bytes.size();
    if (handle->featureLength > length)
        length = handle->featureLength;
    Bytes buffer(length, 0);
    std::copy(bytes.begin(), bytes.end(), buffer.begin());
    if (!HidD_SetFeature(handle->file, buffer.data(), static_cast<ULONG>(buffer.size()))) {
        impl_->drop(path);
        return false;
    }
    return true;
}

void HidSession::drop(const std::wstring& path) { impl_->drop(path); }
void HidSession::reset() { impl_->reset(); }

} // namespace system_monitor::battery_hid
