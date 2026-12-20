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

namespace system_monitor::battery_hid {
namespace {

struct QueriedChannel {
    HidChannel channel;
    unsigned inputLength = 0;
    unsigned outputLength = 0;
    unsigned featureLength = 0;
};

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

// 读取单个接口路径的厂商/产品/字符串与集合能力；无法取得能力的集合跳过。
bool queryChannel(const std::wstring& path, unsigned vendorId, unsigned productId,
                  std::wstring& product, std::wstring& manufacturer, std::wstring& serial,
                  QueriedChannel& out) {
    HANDLE handle = openForQuery(path);
    if (handle == INVALID_HANDLE_VALUE)
        return false;

    HIDD_ATTRIBUTES attributes{};
    attributes.Size = sizeof(attributes);
    if (!HidD_GetAttributes(handle, &attributes)) {
        CloseHandle(handle);
        return false;
    }

    PHIDP_PREPARSED_DATA preparsed = nullptr;
    if (!HidD_GetPreparsedData(handle, &preparsed) || !preparsed) {
        CloseHandle(handle);
        return false;
    }
    HIDP_CAPS caps{};
    const NTSTATUS capsStatus = HidP_GetCaps(preparsed, &caps);
    HidD_FreePreparsedData(preparsed);
    if (capsStatus != HIDP_STATUS_SUCCESS) {
        CloseHandle(handle);
        return false;
    }

    if (product.empty())
        product = wideStringQuery(handle, HidD_GetProductString);
    if (manufacturer.empty())
        manufacturer = wideStringQuery(handle, HidD_GetManufacturerString);
    if (serial.empty())
        serial = wideStringQuery(handle, HidD_GetSerialNumberString);
    CloseHandle(handle);

    out.channel.path = path;
    out.channel.usagePage = caps.UsagePage;
    out.channel.usage = caps.Usage;
    out.channel.interfaceNumber = interfaceNumberFromPath(path);
    out.inputLength = caps.InputReportByteLength;
    out.outputLength = caps.OutputReportByteLength;
    out.featureLength = caps.FeatureReportByteLength;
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

    std::map<std::wstring, size_t> indexByKey;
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
        HANDLE handle = openForQuery(path);
        if (handle == INVALID_HANDLE_VALUE)
            continue;
        HIDD_ATTRIBUTES attributes{};
        attributes.Size = sizeof(attributes);
        const BOOL attrOk = HidD_GetAttributes(handle, &attributes);
        CloseHandle(handle);
        if (!attrOk)
            continue;

        const unsigned vendorId = attributes.VendorID;
        const unsigned productId = attributes.ProductID;
        const std::wstring key = std::to_wstring(vendorId) + L":" + std::to_wstring(productId);
        // 先放入临时清单，待收集字符串后再决定分组键（serial 来自任一集合）。
        wchar_t productBuffer[256]{};
        wchar_t serialBuffer[256]{};
        wchar_t manufacturerBuffer[256]{};
        HANDLE query = openForQuery(path);
        if (query != INVALID_HANDLE_VALUE) {
            HidD_GetProductString(query, productBuffer, sizeof(productBuffer));
            HidD_GetSerialNumberString(query, serialBuffer, sizeof(serialBuffer));
            HidD_GetManufacturerString(query, manufacturerBuffer, sizeof(manufacturerBuffer));
            CloseHandle(query);
        }
        const std::wstring serial = serialBuffer;
        const std::wstring groupKey = key + L":" + serial;

        size_t position = 0;
        const auto found = indexByKey.find(groupKey);
        if (found == indexByKey.end()) {
            position = devices.size();
            indexByKey.emplace(groupKey, position);
            LogicalDevice device;
            device.id = std::to_wstring(vendorId) + L":" + std::to_wstring(productId) + L":" +
                        serial;
            device.vendorId = vendorId;
            device.productId = productId;
            device.serial = serial;
            devices.push_back(std::move(device));
        } else {
            position = found->second;
        }

        LogicalDevice& device = devices[position];
        if (device.product.empty()) {
            std::wstring text = productBuffer;
            if (!text.empty()) {
                for (auto& ch : text) {
                    if (ch == L'_')
                        ch = L' ';
                }
                device.product = text;
            }
        }
        if (device.manufacturer.empty())
            device.manufacturer = manufacturerBuffer;

        QueriedChannel queried;
        std::wstring ignoredProduct, ignoredManufacturer, ignoredSerial;
        if (queryChannel(path, vendorId, productId, ignoredProduct, ignoredManufacturer,
                         ignoredSerial, queried)) {
            bool duplicate = false;
            for (const auto& existing : device.channels) {
                if (existing.path == queried.channel.path) {
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate)
                device.channels.push_back(std::move(queried.channel));
        }
    }
    SetupDiDestroyDeviceInfoList(set);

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
