#include "monitor/disk_sampler.h"

#include <windows.h>
#include <winioctl.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace system_monitor {
namespace {

constexpr int kDiskReenumerateEveryTicks = 30;
constexpr int kDiskMaxConsecutiveFailures = 3;
constexpr uint32_t kDiskMaxProbeIndex = 15;

std::wstring trimSpaces(std::wstring value) {
    const auto notSpace = [](wchar_t ch) { return ch != L' ' && ch != L'\t'; };
    const auto begin = std::find_if(value.begin(), value.end(), notSpace);
    const auto end = std::find_if(value.rbegin(), value.rend(), notSpace).base();
    if (begin >= end)
        return {};
    return std::wstring(begin, end);
}

std::wstring asciiField(const std::uint8_t* buffer, DWORD bufferSize, DWORD offset) {
    if (!buffer || offset == 0 || offset >= bufferSize)
        return {};
    const char* source = reinterpret_cast<const char*>(buffer + offset);
    const size_t maxLength = static_cast<size_t>(bufferSize - offset);
    size_t length = 0;
    while (length < maxLength && source[length] != '\0')
        ++length;
    if (length == 0)
        return {};
    const int wideLength =
        MultiByteToWideChar(CP_ACP, 0, source, static_cast<int>(length), nullptr, 0);
    if (wideLength <= 0)
        return {};
    std::wstring result(static_cast<size_t>(wideLength), L'\0');
    MultiByteToWideChar(CP_ACP, 0, source, static_cast<int>(length), result.data(), wideLength);
    return trimSpaces(std::move(result));
}

std::wstring asciiToWideTrimmed(const std::wstring& value) { return trimSpaces(value); }

struct DiskEntry {
    DiskDeviceSample info;
    DISK_PERFORMANCE previous{};
    bool haveBaseline = false;
    int failures = 0;
};

std::map<DWORD, std::wstring> buildDriveLetterMap() {
    std::map<DWORD, std::wstring> map;
    for (wchar_t ch = L'A'; ch <= L'Z'; ++ch) {
        wchar_t root[4] = {ch, L':', L'\\', L'\0'};
        const UINT driveType = GetDriveTypeW(root);
        if (driveType != DRIVE_FIXED && driveType != DRIVE_REMOVABLE)
            continue;
        wchar_t device[4] = {ch, L':', L'\0'};
        wchar_t target[MAX_PATH]{};
        if (QueryDosDeviceW(device, target, _countof(target)) == 0)
            continue;
        if (wcsncmp(target, L"\\Device\\HarddiskVolume", 22) != 0)
            continue;
        wchar_t volumePath[8] = {L'\\', L'\\', L'.', L'\\', ch, L':', L'\0'};
        HANDLE volume = CreateFileW(volumePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                    OPEN_EXISTING, 0, nullptr);
        if (volume == INVALID_HANDLE_VALUE)
            continue;
        std::array<std::uint8_t, 1024> buffer{};
        DWORD returned = 0;
        const BOOL ok = DeviceIoControl(volume, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0,
                                        buffer.data(), static_cast<DWORD>(buffer.size()),
                                        &returned, nullptr);
        CloseHandle(volume);
        if (!ok || returned < sizeof(VOLUME_DISK_EXTENTS))
            continue;
        const auto* extents = reinterpret_cast<const VOLUME_DISK_EXTENTS*>(buffer.data());
        if (extents->NumberOfDiskExtents == 0)
            continue;
        DWORD diskNumber = extents->Extents[0].DiskNumber;
        std::wstring& text = map[diskNumber];
        if (!text.empty())
            text += L' ';
        text += ch;
        text += L':';
    }
    return map;
}

std::wstring diskPath(DWORD index) {
    wchar_t path[64]{};
    swprintf_s(path, L"\\\\.\\PhysicalDrive%lu", static_cast<unsigned long>(index));
    return path;
}

bool probeDisk(DWORD index, const std::map<DWORD, std::wstring>& letters,
               DiskDeviceSample& out) {
    const std::wstring path = diskPath(index);
    HANDLE handle =
        CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                    0, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return false;

    STORAGE_PROPERTY_QUERY propertyQuery{};
    propertyQuery.PropertyId = StorageDeviceProperty;
    propertyQuery.QueryType = PropertyStandardQuery;
    std::array<std::uint8_t, 1024> descriptorBuffer{};
    DWORD returned = 0;
    bool haveDescriptor = false;
    STORAGE_DEVICE_DESCRIPTOR descriptor{};
    if (DeviceIoControl(handle, IOCTL_STORAGE_QUERY_PROPERTY, &propertyQuery,
                        sizeof(propertyQuery), descriptorBuffer.data(),
                        static_cast<DWORD>(descriptorBuffer.size()), &returned, nullptr) &&
        returned >= sizeof(STORAGE_DEVICE_DESCRIPTOR)) {
        std::memcpy(&descriptor, descriptorBuffer.data(), sizeof(descriptor));
        haveDescriptor = true;
        if (descriptor.BusType == BusTypeFileBackedVirtual) {
            CloseHandle(handle);
            return false;
        }
    }

    std::wstring vendor =
        haveDescriptor ? asciiField(descriptorBuffer.data(), returned, descriptor.VendorIdOffset)
                       : std::wstring{};
    std::wstring product =
        haveDescriptor ? asciiField(descriptorBuffer.data(), returned, descriptor.ProductIdOffset)
                       : std::wstring{};
    std::wstring name = asciiToWideTrimmed(vendor + L" " + product);
    if (name.empty()) {
        wchar_t fallback[32]{};
        swprintf_s(fallback, L"磁盘 %lu", static_cast<unsigned long>(index));
        name = fallback;
    }

    DiskMediaKind kind = DiskMediaKind::Unknown;
    const STORAGE_BUS_TYPE busType =
        haveDescriptor ? descriptor.BusType : static_cast<STORAGE_BUS_TYPE>(BusTypeUnknown);
    if (busType == BusTypeSCM) {
        kind = DiskMediaKind::Scm;
    } else if (busType == BusTypeUsb) {
        kind = DiskMediaKind::Usb;
    } else if (busType == BusTypeSd || busType == BusTypeMmc) {
        kind = DiskMediaKind::Sd;
    } else {
        STORAGE_PROPERTY_QUERY seekQuery{};
        seekQuery.PropertyId = StorageDeviceSeekPenaltyProperty;
        seekQuery.QueryType = PropertyStandardQuery;
        DEVICE_SEEK_PENALTY_DESCRIPTOR seek{};
        DWORD seekReturned = 0;
        if (DeviceIoControl(handle, IOCTL_STORAGE_QUERY_PROPERTY, &seekQuery, sizeof(seekQuery),
                            &seek, sizeof(seek), &seekReturned, nullptr) &&
            seekReturned >= sizeof(seek))
            kind = seek.IncursSeekPenalty ? DiskMediaKind::Hdd : DiskMediaKind::Ssd;
    }

    uint64_t sizeBytes = 0;
    std::array<std::uint8_t, 256> geometryBuffer{};
    DWORD geometryReturned = 0;
    if (DeviceIoControl(handle, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, nullptr, 0,
                        geometryBuffer.data(), static_cast<DWORD>(geometryBuffer.size()),
                        &geometryReturned, nullptr) &&
        geometryReturned >= sizeof(DISK_GEOMETRY_EX)) {
        const auto* geometry =
            reinterpret_cast<const DISK_GEOMETRY_EX*>(geometryBuffer.data());
        if (geometry->DiskSize.QuadPart > 0)
            sizeBytes = static_cast<uint64_t>(geometry->DiskSize.QuadPart);
    }
    CloseHandle(handle);

    out = {};
    out.id = L"disk" + std::to_wstring(index);
    out.name = std::move(name);
    out.index = index;
    out.kind = kind;
    out.sizeBytes = sizeBytes;
    if (const auto found = letters.find(index); found != letters.end())
        out.driveLetters = found->second;
    return true;
}

} // namespace

struct DiskSampler::Impl {
    std::vector<DiskEntry> disks;
    std::map<DWORD, std::wstring> driveLetters;
    int ticksSinceEnumerate = kDiskReenumerateEveryTicks; // 首次采样即枚举

    void reenumerate() {
        const auto letters = buildDriveLetterMap();
        driveLetters = letters;
        std::vector<DiskEntry> next;
        for (uint32_t index = 0; index <= kDiskMaxProbeIndex; ++index) {
            DiskDeviceSample info;
            if (!probeDisk(index, letters, info))
                continue;
            DiskEntry entry;
            // 保留同一磁盘的计数基线，避免重枚举造成一次速率尖峰。
            const auto existing = std::find_if(
                disks.begin(), disks.end(),
                [index](const DiskEntry& item) { return item.info.index == index; });
            if (existing != disks.end() &&
                existing->info.id == info.id) {
                entry.previous = existing->previous;
                entry.haveBaseline = existing->haveBaseline;
            }
            entry.info = std::move(info);
            next.push_back(std::move(entry));
        }
        disks.swap(next);
    }

    bool queryDisk(DiskEntry& entry) {
        const std::wstring path = diskPath(entry.info.index);
        HANDLE handle = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                    OPEN_EXISTING, 0, nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            ++entry.failures;
            entry.info.utilizationPercent = 0.0;
            entry.info.readBytesPerSecond = 0;
            entry.info.writeBytesPerSecond = 0;
            entry.info.responseTimeMs = 0.0;
            entry.info.metricsAvailable = false;
            return false;
        }

        DISK_PERFORMANCE current{};
        DWORD returned = 0;
        const BOOL ok = DeviceIoControl(handle, IOCTL_DISK_PERFORMANCE, nullptr, 0, &current,
                                        sizeof(current), &returned, nullptr);
        CloseHandle(handle);
        if (!ok || returned < sizeof(DISK_PERFORMANCE)) {
            ++entry.failures;
            entry.info.metricsAvailable = false;
            return false;
        }
        entry.failures = 0;

        if (!entry.haveBaseline) {
            entry.previous = current;
            entry.haveBaseline = true;
            entry.info.utilizationPercent = 0.0;
            entry.info.readBytesPerSecond = 0;
            entry.info.writeBytesPerSecond = 0;
            entry.info.responseTimeMs = 0.0;
            entry.info.metricsAvailable = false;
            return true;
        }

        const long long queryDelta = current.QueryTime.QuadPart - entry.previous.QueryTime.QuadPart;
        if (queryDelta <= 0) {
            entry.previous = current;
            entry.info.utilizationPercent = 0.0;
            entry.info.readBytesPerSecond = 0;
            entry.info.writeBytesPerSecond = 0;
            entry.info.responseTimeMs = 0.0;
            entry.info.metricsAvailable = false;
            return true;
        }

        const long long idleDelta = current.IdleTime.QuadPart - entry.previous.IdleTime.QuadPart;
        double utilization =
            idleDelta < queryDelta ? (1.0 - static_cast<double>(idleDelta) /
                                                static_cast<double>(queryDelta)) * 100.0
                                   : 0.0;
        utilization = std::clamp(utilization, 0.0, 100.0);

        const double seconds = static_cast<double>(queryDelta) / 10000000.0;
        const double readDelta =
            static_cast<double>(current.BytesRead.QuadPart - entry.previous.BytesRead.QuadPart);
        const double writeDelta =
            static_cast<double>(current.BytesWritten.QuadPart - entry.previous.BytesWritten.QuadPart);
        entry.info.utilizationPercent = utilization;
        entry.info.readBytesPerSecond =
            seconds > 0.0 && readDelta > 0.0 ? static_cast<uint64_t>(readDelta / seconds) : 0;
        entry.info.writeBytesPerSecond =
            seconds > 0.0 && writeDelta > 0.0 ? static_cast<uint64_t>(writeDelta / seconds) : 0;

        double responseMs =
            (static_cast<double>(current.WriteTime.QuadPart - entry.previous.WriteTime.QuadPart) +
             static_cast<double>(current.ReadTime.QuadPart - entry.previous.ReadTime.QuadPart)) /
            10000.0;
        const long long readOps = current.ReadCount - entry.previous.ReadCount;
        if (readOps != 0)
            responseMs /= static_cast<double>(readOps);
        entry.info.responseTimeMs = std::max(0.0, responseMs);
        entry.info.metricsAvailable = true;
        entry.previous = current;
        return true;
    }
};

DiskSampler::DiskSampler() : impl_(std::make_unique<Impl>()) {}
DiskSampler::~DiskSampler() = default;

void DiskSampler::reset() {
    impl_->disks.clear();
    impl_->ticksSinceEnumerate = kDiskReenumerateEveryTicks;
}

std::vector<DiskDeviceSample> DiskSampler::sample() {
    if (++impl_->ticksSinceEnumerate >= kDiskReenumerateEveryTicks) {
        impl_->reenumerate();
        impl_->ticksSinceEnumerate = 0;
    }

    for (auto& entry : impl_->disks)
        impl_->queryDisk(entry);

    impl_->disks.erase(
        std::remove_if(impl_->disks.begin(), impl_->disks.end(),
                       [](const DiskEntry& entry) {
                           return entry.failures >= kDiskMaxConsecutiveFailures;
                       }),
        impl_->disks.end());

    std::vector<DiskDeviceSample> result;
    result.reserve(impl_->disks.size());
    for (const auto& entry : impl_->disks) {
        DiskDeviceSample sample = entry.info;
        sample.driveLetters.clear();
        if (const auto found = impl_->driveLetters.find(sample.index);
            found != impl_->driveLetters.end())
            sample.driveLetters = found->second;
        result.push_back(std::move(sample));
    }
    std::sort(result.begin(), result.end(),
              [](const DiskDeviceSample& a, const DiskDeviceSample& b) {
                  return a.index < b.index;
              });
    return result;
}

} // namespace system_monitor
