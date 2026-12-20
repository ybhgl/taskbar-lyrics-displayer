#include "monitor/battery/driver.h"

#include "monitor/battery/driver_util.h"
#include "monitor/battery/table_driver.h"

#include <windows.h>

#include <cstring>

namespace system_monitor::battery_hid {
namespace {

std::wstring widenMessage(const char* raw) {
    if (!raw || !raw[0])
        return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, raw, -1, nullptr, 0);
    if (length <= 1)
        return {};
    std::wstring out(static_cast<size_t>(length - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, raw, -1, out.data(), length);
    return out;
}

} // namespace

BatteryReadResult runDriverRead(const Driver& driver, const LogicalDevice& device,
                                HidSession& session) {
    try {
        return driver.readBattery(device, session);
    } catch (const DriverError& error) {
        BatteryReadResult result;
        if (error.kind() == DriverErrorKind::Offline || errorIsOff(error))
            result.status = ReadStatus::Offline;
        else if (error.kind() == DriverErrorKind::Timeout)
            result.status = ReadStatus::NotAnswering;
        else if (error.kind() == DriverErrorKind::Unsupported)
            result.status = ReadStatus::Unsupported;
        else
            result.status = ReadStatus::Error;
        result.detail = widenMessage(error.what());
        return result;
    } catch (const std::exception& error) {
        BatteryReadResult result;
        result.status = ReadStatus::Error;
        result.detail = widenMessage(error.what());
        return result;
    } catch (...) {
        BatteryReadResult result;
        result.status = ReadStatus::Error;
        return result;
    }
}

const std::vector<const Driver*>& preTableDrivers() {
    static const std::vector<const Driver*> drivers = {
        &driverAtkSerial(),   &driverKrakenSerial(), &driverCompx(),       &driverBytech8k(),
        &driverKysona(),      &driverMchose(),       &driverMchoseMouse(), &driverSinowealth(),
        &driverBeken(),       &driverBitmouse(),     &driverYjx(),         &driverCherry(),
        &driverAkko(),        &driverRapoo(),        &driverGloriousV2(),  &driverRawm(),
        &driverGearhub(),     &driverBytech(),       &driverMsiGm41(),     &driverBloody(),
        &driverDarmoshark(),  &driverZowie(),        &driverTurtleBeach(), &driverCorsairNxp(),
        &driverAtkHoltek(),   &driverRogOmni(),      &driverHs6209(),
    };
    return drivers;
}

const std::vector<const Driver*>& postTableDrivers() {
    static const std::vector<const Driver*> drivers = {
        &driverAudeze(),     &driverBarracudaX(),  &driverLogitechF2(), &driverPulse3d(),
        &driverRazer(),      &driverInzone(),      &driverInzoneSerial(), &driverPlaystation(),
        &driverNintendo(),   &driverControllers(), &driverElecom(),     &driverHidpp(),
    };
    return drivers;
}

const Driver& tableDriver() {
    static const Driver instance{
        L"tabled",
        [](const LogicalDevice& device) { return tableDriverMatches(device); },
        [](const LogicalDevice& device, HidSession& session) {
            return readTableBattery(session, device);
        },
        false,
        false,
    };
    return instance;
}

const Driver* detectDriver(const LogicalDevice& device) {
    for (const Driver* driver : preTableDrivers()) {
        if (driver->matches(device))
            return driver;
    }
    if (tableDriver().matches(device))
        return &tableDriver();
    for (const Driver* driver : postTableDrivers()) {
        if (driver->matches(device))
            return driver;
    }
    return nullptr;
}

const Driver* driverById(const std::wstring& id) {
    if (id == L"tabled")
        return &tableDriver();
    for (const Driver* driver : preTableDrivers()) {
        if (driver->id == id)
            return driver;
    }
    for (const Driver* driver : postTableDrivers()) {
        if (driver->id == id)
            return driver;
    }
    return nullptr;
}

} // namespace system_monitor::battery_hid
