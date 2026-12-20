#pragma once

#include "monitor/battery/hid_io.h"
#include "monitor/battery/hid_types.h"

#include <functional>
#include <string>
#include <vector>

// 专用协议驱动（battery-hub hid/drivers/*.js 的 C++ 移植）。
// 每个驱动实现 matches（设备是否归我读）+ readBattery（同步读取电量）。
namespace system_monitor::battery_hid {

struct Driver {
    std::wstring id;
    std::function<bool(const LogicalDevice&)> matches;
    std::function<BatteryReadResult(const LogicalDevice&, HidSession&)> readBattery;
    bool needsIdentify = false;
    bool eventDriven = false;
};

// 在指定设备上运行驱动，并把 DriverError 归一到 BatteryReadResult 的状态/详情。
BatteryReadResult runDriverRead(const Driver& driver, const LogicalDevice& device,
                                HidSession& session);

// 检测顺序与 battery-hub src/main/hid/drivers/index.js 完全一致：tabled 位于 hs6209 之后、
// audeze 之前。detectDriver 返回 nullptr 表示该设备没有可用的读取方式。
const Driver* detectDriver(const LogicalDevice& device);
const Driver* driverById(const std::wstring& id);

// 所有驱动（不含 tabled）。按检测顺序排列。
const std::vector<const Driver*>& preTableDrivers();
const std::vector<const Driver*>& postTableDrivers();
const Driver& tableDriver();

// 各驱动工厂（定义在 drivers/*.cpp）。顺序见 drivers/index.js。
const Driver& driverAtkSerial();
const Driver& driverKrakenSerial();
const Driver& driverCompx();
const Driver& driverBytech8k();
const Driver& driverKysona();
const Driver& driverMchose();
const Driver& driverMchoseMouse();
const Driver& driverSinowealth();
const Driver& driverBeken();
const Driver& driverBitmouse();
const Driver& driverYjx();
const Driver& driverCherry();
const Driver& driverAkko();
const Driver& driverRapoo();
const Driver& driverGloriousV2();
const Driver& driverRawm();
const Driver& driverGearhub();
const Driver& driverBytech();
const Driver& driverMsiGm41();
const Driver& driverBloody();
const Driver& driverDarmoshark();
const Driver& driverZowie();
const Driver& driverTurtleBeach();
const Driver& driverCorsairNxp();
const Driver& driverAtkHoltek();
const Driver& driverRogOmni();
const Driver& driverHs6209();
const Driver& driverAudeze();
const Driver& driverBarracudaX();
const Driver& driverLogitechF2();
const Driver& driverPulse3d();
const Driver& driverRazer();
const Driver& driverInzone();
const Driver& driverInzoneSerial();
const Driver& driverPlaystation();
const Driver& driverNintendo();
const Driver& driverControllers();
const Driver& driverElecom();
const Driver& driverHidpp();

} // namespace system_monitor::battery_hid
