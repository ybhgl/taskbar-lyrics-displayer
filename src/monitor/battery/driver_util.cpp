#include "monitor/battery/driver_util.h"

#include <windows.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <setupapi.h>

#include <algorithm>
#include <cstdio>
#include <ctime>

namespace system_monitor::battery_hid {
namespace {

HANDLE openReadWrite(const std::wstring& path) {
    return CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
}

} // namespace

[[noreturn]] void failDriver(DriverErrorKind kind, const std::string& message) {
    throw DriverError(kind, message);
}

void sleepDriverMs(int milliseconds) {
    if (milliseconds > 0)
        Sleep(static_cast<DWORD>(milliseconds));
}

long long driverNowMs() {
    return static_cast<long long>(GetTickCount64());
}

long long unixNowSeconds() {
    return static_cast<long long>(std::time(nullptr));
}

void writeOrFail(HidSession& session, const std::wstring& path, const Bytes& bytes) {
    if (!session.write(path, bytes))
        failDriver(DriverErrorKind::CannotWrite, "cannot write to hid device");
}

void sendFeatureOrFail(HidSession& session, const std::wstring& path, const Bytes& bytes) {
    if (!session.sendFeature(path, bytes))
        failDriver(DriverErrorKind::CannotWrite, "cannot write to hid device");
}

Bytes getFeatureOrFail(HidSession& session, const std::wstring& path, unsigned reportId,
                       unsigned length) {
    Bytes out;
    if (!session.getFeature(path, reportId, length, out))
        failDriver(DriverErrorKind::CannotRead, "could not read from hid device");
    return out;
}

void readQueuedOrFail(HidSession& session, const std::wstring& path, std::vector<Bytes>& frames) {
    frames.clear();
    while (frames.size() < 64) {
        Bytes frame;
        const IoStatus status = session.read(path, 0, frame);
        if (status == IoStatus::Error)
            failDriver(DriverErrorKind::CannotRead, "could not read from hid device");
        if (status == IoStatus::Timeout)
            break;
        frames.push_back(std::move(frame));
    }
}

Bytes readOrFail(HidSession& session, const std::wstring& path, unsigned timeoutMs) {
    Bytes frame;
    const IoStatus status = session.read(path, timeoutMs, frame);
    if (status == IoStatus::Error)
        failDriver(DriverErrorKind::CannotRead, "could not read from hid device");
    if (status == IoStatus::Timeout)
        return {};
    return frame;
}

void drainInput(HidSession& session, const std::wstring& path) {
    std::vector<Bytes> stale;
    session.readQueued(path, stale);
}

std::string hexKey(unsigned vendorId, unsigned productId) {
    char buffer[16]{};
    std::snprintf(buffer, sizeof(buffer), "%04x:%04x", vendorId & 0xffffu, productId & 0xffffu);
    return buffer;
}

bool setOutputReportNative(const std::wstring& path, const Bytes& report) {
    HANDLE handle = openReadWrite(path);
    if (handle == INVALID_HANDLE_VALUE)
        return false;
    Bytes buffer = report;
    const BOOL ok = HidD_SetOutputReport(handle, buffer.data(), static_cast<ULONG>(buffer.size()));
    CloseHandle(handle);
    return ok != FALSE;
}

bool getInputReportNative(const std::wstring& path, unsigned reportId, unsigned size, Bytes& out) {
    HANDLE handle = openReadWrite(path);
    if (handle == INVALID_HANDLE_VALUE)
        return false;
    const unsigned length = std::max(size, 1u);
    Bytes buffer(length, 0);
    buffer[0] = static_cast<unsigned char>(reportId & 0xff);
    const BOOL ok = HidD_GetInputReport(handle, buffer.data(), static_cast<ULONG>(buffer.size()));
    CloseHandle(handle);
    if (!ok)
        return false;
    out = std::move(buffer);
    return true;
}

std::vector<Bytes> listenReadOnly(const std::wstring& path, int listenMs) {
    std::vector<Bytes> frames;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return frames;
    HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!event) {
        CloseHandle(file);
        return frames;
    }

    unsigned size = 65;
    PHIDP_PREPARSED_DATA preparsed = nullptr;
    if (HidD_GetPreparsedData(file, &preparsed) && preparsed) {
        HIDP_CAPS caps{};
        if (HidP_GetCaps(preparsed, &caps) == HIDP_STATUS_SUCCESS && caps.InputReportByteLength > 0)
            size = caps.InputReportByteLength;
        HidD_FreePreparsedData(preparsed);
    }

    const long long stopAt = driverNowMs() + listenMs;
    while (true) {
        const long long left = stopAt - driverNowMs();
        if (left <= 0)
            break;
        Bytes buffer(size, 0);
        OVERLAPPED overlapped{};
        overlapped.hEvent = event;
        ResetEvent(event);
        DWORD received = 0;
        BOOL ok = ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &received,
                           &overlapped);
        if (!ok) {
            if (GetLastError() != ERROR_IO_PENDING)
                break;
            const DWORD wait = WaitForSingleObject(event, static_cast<DWORD>(left));
            if (wait != WAIT_OBJECT_0) {
                CancelIoEx(file, &overlapped);
                DWORD cancelled = 0;
                GetOverlappedResult(file, &overlapped, &cancelled, TRUE);
                break;
            }
            if (!GetOverlappedResult(file, &overlapped, &received, FALSE))
                break;
        }
        if (received > 0)
            frames.emplace_back(buffer.begin(),
                                buffer.begin() + std::min<size_t>(received, buffer.size()));
    }

    CloseHandle(event);
    CloseHandle(file);
    return frames;
}

bool inputReportExchange(const std::wstring& path, const Bytes& request, unsigned size,
                         unsigned inputReportId, int listenMs, std::vector<Bytes>& reports) {
    reports.clear();
    HANDLE handle = openReadWrite(path);
    if (handle == INVALID_HANDLE_VALUE)
        return false;
    Bytes payload(size, 0);
    std::copy(request.begin(), request.begin() + static_cast<std::ptrdiff_t>(
                                                std::min<size_t>(request.size(), payload.size())),
              payload.begin());
    DWORD written = 0;
    if (!WriteFile(handle, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr)) {
        CloseHandle(handle);
        return false;
    }
    const long long stopAt = driverNowMs() + listenMs;
    while (driverNowMs() < stopAt) {
        Sleep(50);
        Bytes report(size, 0);
        report[0] = static_cast<unsigned char>(inputReportId & 0xff);
        if (HidD_GetInputReport(handle, report.data(), static_cast<ULONG>(report.size())) &&
            report.size() > 1 && report[1] > 0)
            reports.push_back(std::move(report));
    }
    CloseHandle(handle);
    return true;
}


namespace {

bool containsIgnoreCase(const std::wstring& text, const std::wstring& needle) {
    if (needle.empty() || needle.size() > text.size())
        return false;
    for (size_t i = 0; i + needle.size() <= text.size(); ++i) {
        bool same = true;
        for (size_t k = 0; k < needle.size(); ++k) {
            if (towlower(text[i + k]) != towlower(needle[k])) {
                same = false;
                break;
            }
        }
        if (same)
            return true;
    }
    return false;
}

std::wstring findSerialPort(const SerialConfig& config) {
    const std::wstring target = L"VID_" + config.vendorHex + L"&PID_" + config.productHex;
    HDEVINFO set = SetupDiGetClassDevsW(nullptr, L"PORTS", nullptr, DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE)
        return {};
    std::wstring port;
    for (DWORD index = 0;; ++index) {
        SP_DEVINFO_DATA info{};
        info.cbSize = sizeof(info);
        if (!SetupDiEnumDeviceInfo(set, index, &info))
            break;
        DWORD type = 0;
        DWORD required = 0;
        SetupDiGetDeviceRegistryPropertyW(set, &info, SPDRP_HARDWAREID, &type, nullptr, 0,
                                          &required);
        if (required == 0)
            continue;
        std::vector<unsigned char> buffer(required + sizeof(wchar_t), 0);
        if (!SetupDiGetDeviceRegistryPropertyW(set, &info, SPDRP_HARDWAREID, &type, buffer.data(),
                                               required, &required))
            continue;
        const wchar_t* cursor = reinterpret_cast<const wchar_t*>(buffer.data());
        const wchar_t* end = cursor + required / sizeof(wchar_t);
        bool matched = false;
        while (cursor < end && *cursor) {
            if (containsIgnoreCase(cursor, target)) {
                matched = true;
                break;
            }
            cursor += wcslen(cursor) + 1;
        }
        if (!matched)
            continue;
        HKEY key = SetupDiOpenDevRegKey(set, &info, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
        if (key == INVALID_HANDLE_VALUE)
            continue;
        wchar_t name[128]{};
        DWORD size = sizeof(name);
        DWORD valueType = 0;
        const LONG status =
            RegQueryValueExW(key, L"PortName", nullptr, &valueType,
                             reinterpret_cast<LPBYTE>(name), &size);
        RegCloseKey(key);
        if (status == ERROR_SUCCESS && name[0]) {
            port = name;
            break;
        }
    }
    SetupDiDestroyDeviceInfoList(set);
    return port;
}

bool prefixReached(const Bytes& got, const Bytes& prefix, int replyLength) {
    if (prefix.empty())
        return false;
    if (got.size() < static_cast<size_t>(replyLength) || got.size() < prefix.size())
        return false;
    for (size_t at = 0; at + static_cast<size_t>(replyLength) <= got.size(); ++at) {
        bool same = true;
        for (size_t k = 0; k < prefix.size(); ++k) {
            if (got[at + k] != prefix[k]) {
                same = false;
                break;
            }
        }
        if (same)
            return true;
    }
    return false;
}

bool echoReached(const Bytes& got, const Bytes& frame) {
    for (size_t at = 0; at + 64 <= got.size(); at += 64) {
        if (got[at + 1] == frame[1] && got[at + 2] == frame[2])
            return true;
    }
    return false;
}

} // namespace

SerialResult serialExchange(const SerialConfig& config, const std::vector<Bytes>& requests,
                            std::vector<Bytes>& responses) {
    responses.clear();
    const std::wstring port = findSerialPort(config);
    if (port.empty())
        return SerialResult::NoPort;
    const std::wstring devicePath = L"\\\\.\\" + port;
    HANDLE handle = CreateFileW(devicePath.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                OPEN_EXISTING, 0, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return SerialResult::Busy;

    DCB dcb{};
    dcb.DCBlength = sizeof(dcb);
    if (!GetCommState(handle, &dcb)) {
        CloseHandle(handle);
        return SerialResult::Error;
    }
    dcb.BaudRate = static_cast<DWORD>(config.baud);
    dcb.ByteSize = 8;
    dcb.Parity = NOPARITY;
    dcb.StopBits = ONESTOPBIT;
    dcb.fBinary = TRUE;
    dcb.fOutxCtsFlow = FALSE;
    dcb.fOutxDsrFlow = FALSE;
    dcb.fOutX = FALSE;
    dcb.fInX = FALSE;
    dcb.fDsrSensitivity = FALSE;
    dcb.fDtrControl = config.dtr ? DTR_CONTROL_ENABLE : DTR_CONTROL_DISABLE;
    dcb.fRtsControl = config.dtr ? RTS_CONTROL_ENABLE : RTS_CONTROL_DISABLE;
    if (!SetCommState(handle, &dcb)) {
        CloseHandle(handle);
        return SerialResult::Error;
    }
    COMMTIMEOUTS timeouts{};
    timeouts.ReadIntervalTimeout = 50;
    timeouts.ReadTotalTimeoutMultiplier = 0;
    timeouts.ReadTotalTimeoutConstant = 100;
    timeouts.WriteTotalTimeoutMultiplier = 0;
    timeouts.WriteTotalTimeoutConstant = 500;
    SetCommTimeouts(handle, &timeouts);

    SerialResult result = SerialResult::Ok;
    for (const auto& request : requests) {
        PurgeComm(handle, PURGE_RXCLEAR | PURGE_TXCLEAR);
        Bytes frame(static_cast<size_t>(std::max(1, config.frameLength)), 0);
        std::copy(request.begin(),
                  request.begin() + static_cast<std::ptrdiff_t>(
                                        std::min(request.size(), frame.size())),
                  frame.begin());
        DWORD written = 0;
        if (!WriteFile(handle, frame.data(), static_cast<DWORD>(frame.size()), &written, nullptr)) {
            result = SerialResult::Error;
            break;
        }
        Bytes got;
        const long long stopAt = driverNowMs() + config.timeoutMs;
        bool done = false;
        while (!done && driverNowMs() < stopAt) {
            DWORD errors = 0;
            COMSTAT status{};
            if (!ClearCommError(handle, &errors, &status)) {
                result = SerialResult::Error;
                break;
            }
            if (status.cbInQue == 0) {
                Sleep(20);
                continue;
            }
            const DWORD want = std::min<DWORD>(status.cbInQue, 4096);
            Bytes chunk(want, 0);
            DWORD read = 0;
            if (!ReadFile(handle, chunk.data(), want, &read, nullptr) || read == 0)
                continue;
            got.insert(got.end(), chunk.begin(), chunk.begin() + read);
            done = config.replyPrefix.empty()
                       ? echoReached(got, frame)
                       : prefixReached(got, config.replyPrefix, config.replyLength);
        }
        if (result != SerialResult::Ok)
            break;
        responses.push_back(std::move(got));
    }
    CloseHandle(handle);
    return result;
}

} // namespace system_monitor::battery_hid
