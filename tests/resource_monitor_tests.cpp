#include "test_support.h"

#include "monitor/gpu_instance_name.h"
#include "monitor/process_image_path.h"
#include "ui/resource_format.h"
#include "monitor/resource_selection.h"
#include "monitor/resource_types.h"
#include "ui/popup_placement.h"
#include "ui/card_material.h"
#include "ui/card_timing.h"
#include "ui/popup_background_theme.h"
#include "ui/resource_detail_tab.h"
#include "model/battery_alert.h"
#include "model/taskbar_appearance.h"
#include "settings/app_settings.h"

#include <nlohmann/json.hpp>

using namespace system_monitor;

TEST_CASE("dock_resource_settings.legacy_order_disk_battery_and_hardware_selection") {
    const int cpu = static_cast<int>(DockResourceMetric::Cpu);
    const int memory = static_cast<int>(DockResourceMetric::Memory);
    const int upload = static_cast<int>(DockResourceMetric::Upload);
    const int download = static_cast<int>(DockResourceMetric::Download);
    const int gpu = static_cast<int>(DockResourceMetric::Gpu);
    const int frequency = static_cast<int>(DockResourceMetric::CpuFrequency);

    AppSettings defaults;
    EXPECT_FALSE(defaults.dockResourceDiskUsage_);
    EXPECT_FALSE(defaults.dockResourceBatteryUsage_);
    EXPECT_TRUE(defaults.resourceHardwareSelection_.gpu.empty());
    EXPECT_FALSE(defaults.resourcePublicNetworkProbe_); // 公网探测默认关闭

    // 旧配置：全局顺序只有 6 项、每显示器顺序也只有 6 项，读取后按枚举顺序补上磁盘与电池。
    nlohmann::json legacy = defaults.toJson();
    legacy["dockResourceOrder"] = nlohmann::json::array({5, 4, 3, 2, 1, 0});
    nlohmann::json monitorEntry = {
        {"deviceName", "LEGACY-MONITOR"},
        {"enabled", true},
        {"dockResourceOrder", {download, upload, memory, cpu, gpu, frequency}},
        {"dockResourceDiskUsage", true},
        {"dockResourceBatteryUsage", true},
    };
    legacy["monitorTaskbarSettings"] = nlohmann::json::array({monitorEntry});
    // 旧版本遗留键不应被当成本次新开关读取。
    legacy["dockResourceDisk"] = true;
    legacy["dockResourceBattery"] = true;

    AppSettings loaded;
    bool migrateLog = false;
    loaded.readJson(legacy, false, migrateLog);
    EXPECT_EQ(loaded.dockResourceOrder_,
              (DockResourceOrder{frequency, gpu, download, upload, memory, cpu,
                                 static_cast<int>(DockResourceMetric::Disk),
                                 static_cast<int>(DockResourceMetric::Battery)}));
    EXPECT_FALSE(loaded.dockResourceDiskUsage_);
    EXPECT_FALSE(loaded.dockResourceBatteryUsage_);

    const auto profile = loaded.monitorTaskbarSettingsFor(L"LEGACY-MONITOR", true);
    EXPECT_EQ(profile.dockResourceOrder,
              (DockResourceOrder{download, upload, memory, cpu, gpu, frequency,
                                 static_cast<int>(DockResourceMetric::Disk),
                                 static_cast<int>(DockResourceMetric::Battery)}));
    EXPECT_TRUE(profile.dockResourceDiskUsage);
    EXPECT_TRUE(profile.dockResourceBatteryUsage);
    EXPECT_TRUE(profile.hasAnyResourceMetric());

    // 新开关与全局硬件选择持久化往返；旧遗留键不再写回。
    AppSettings custom;
    custom.dockResourceDiskUsage_ = true;
    custom.dockResourceBatteryUsage_ = true;
    custom.resourceHardwareSelection_.gpu = L"gpu-00000000-0000ABCD";
    custom.resourceHardwareSelection_.network = L"6B2D9A10-1234-4ABC-9DEF-0123456789AB";
    custom.resourceHardwareSelection_.disk = L"disk1";
    custom.resourceHardwareSelection_.batteries = {kSystemBatteryOptionId, L"bt-mouse"};
    custom.resourceHardwareSelection_.batteryOrder = {L"bt-mouse", kSystemBatteryOptionId};
    custom.resourcePublicNetworkProbe_ = true;
    auto& monitor = custom.ensureMonitorTaskbarSettings(L"NEW-MONITOR", true);
    monitor.dockResourceDiskUsage = true;
    monitor.dockResourceBatteryUsage = false;
    const nlohmann::json dumped = custom.toJson();
    EXPECT_FALSE(dumped.contains("dockResourceDisk"));
    EXPECT_FALSE(dumped.contains("dockResourceBattery"));
    EXPECT_TRUE(dumped.value("dockResourceDiskUsage", false));
    EXPECT_TRUE(dumped.value("dockResourceBatteryUsage", false));

    AppSettings roundTrip;
    roundTrip.readJson(dumped, false, migrateLog);
    EXPECT_TRUE(roundTrip.dockResourceDiskUsage_);
    EXPECT_TRUE(roundTrip.dockResourceBatteryUsage_);
    EXPECT_TRUE(roundTrip.resourcePublicNetworkProbe_);
    EXPECT_TRUE(dumped.value("resourcePublicNetworkProbe", false));
    EXPECT_EQ(roundTrip.resourceHardwareSelection_, custom.resourceHardwareSelection_);
    const auto reloadedMonitor = roundTrip.monitorTaskbarSettingsFor(L"NEW-MONITOR", true);
    EXPECT_TRUE(reloadedMonitor.dockResourceDiskUsage);
    EXPECT_FALSE(reloadedMonitor.dockResourceBatteryUsage);

    // 有效外观携带全局硬件选择与每显示器的新增监控项开关。
    AppearanceContext context;
    context.monitorSettings = &reloadedMonitor;
    const TaskbarAppearance appearance = resolveTaskbarAppearance(roundTrip, context);
    EXPECT_TRUE(appearance.dockResourceVisibility.diskUsage);
    EXPECT_FALSE(appearance.dockResourceVisibility.batteryUsage);
    EXPECT_EQ(appearance.resourceHardwareSelection, custom.resourceHardwareSelection_);
    EXPECT_TRUE(appearance.resourcePublicNetworkProbe);
}

TEST_CASE("resource_selection.auto_and_manual_fallback_rules") {
    std::vector<GpuAdapterSample> gpus(2);
    gpus[0].id = L"gpu-a";
    gpus[0].utilizationPercent = 12.0;
    gpus[0].utilizationAvailable = true;
    gpus[1].id = L"gpu-b";
    gpus[1].utilizationPercent = 67.0;
    gpus[1].utilizationAvailable = true;
    EXPECT_EQ(selectGpuAdapterIndex(gpus, L""), 1u); // 自动取最高占用
    EXPECT_EQ(selectGpuAdapterIndex(gpus, L"gpu-a"), 0u);
    EXPECT_EQ(selectGpuAdapterIndex(gpus, L"gpu-missing"), 1u); // 缺失回退自动
    EXPECT_EQ(selectGpuAdapterIndex({}, L""), kNoResourceSelection);

    std::vector<NetworkAdapterSample> adapters(3);
    adapters[0].id = L"nic-virtual";
    adapters[0].connected = true;
    adapters[0].physical = false;
    adapters[0].totalReceivedBytes = 9000;
    adapters[1].id = L"nic-phys-a";
    adapters[1].connected = true;
    adapters[1].physical = true;
    adapters[1].isDefaultRoute = false;
    adapters[1].totalReceivedBytes = 500;
    adapters[2].id = L"nic-phys-b";
    adapters[2].connected = true;
    adapters[2].physical = true;
    adapters[2].isDefaultRoute = true;
    adapters[2].totalReceivedBytes = 100;
    EXPECT_EQ(selectNetworkAdapterIndex(adapters, L""), 2u); // 默认出口物理网卡优先
    adapters[2].isDefaultRoute = false;
    adapters[1].totalSentBytes = 400;
    EXPECT_EQ(selectNetworkAdapterIndex(adapters, L""), 1u); // 无默认出口时取累计流量最大物理网卡
    adapters[1].connected = false;
    EXPECT_EQ(selectNetworkAdapterIndex(adapters, L""), 2u);
    adapters[2].connected = false;
    EXPECT_EQ(selectNetworkAdapterIndex(adapters, L""), 0u); // 退回可用虚拟接口
    adapters[2].connected = true;
    EXPECT_EQ(selectNetworkAdapterIndex(adapters, L"nic-phys-b"), 2u);
    EXPECT_EQ(selectNetworkAdapterIndex(adapters, L"nic-phys-a"), 2u); // 手动设备断开回退自动

    std::vector<DiskDeviceSample> disks(2);
    disks[0].id = L"disk0";
    disks[0].utilizationPercent = 10.0;
    disks[0].readBytesPerSecond = 1000;
    disks[0].writeBytesPerSecond = 2000;
    disks[0].metricsAvailable = true;
    disks[1].id = L"disk1";
    disks[1].utilizationPercent = 30.0;
    disks[1].readBytesPerSecond = 3000;
    disks[1].writeBytesPerSecond = 6000;
    disks[1].metricsAvailable = true;
    const DiskHeadline average = computeDiskHeadline(disks, L"");
    EXPECT_NEAR(average.utilizationPercent, 20.0, 1e-6);
    EXPECT_EQ(average.readBytesPerSecond, 2000u);
    EXPECT_EQ(average.writeBytesPerSecond, 4000u);
    const DiskHeadline specific = computeDiskHeadline(disks, L"disk1");
    EXPECT_NEAR(specific.utilizationPercent, 30.0, 1e-6);
    EXPECT_EQ(specific.readBytesPerSecond, 3000u);
    const DiskHeadline missing = computeDiskHeadline(disks, L"disk9");
    EXPECT_NEAR(missing.utilizationPercent, 20.0, 1e-6); // 指定磁盘缺失回退平均
    disks[0].metricsAvailable = false;
    EXPECT_NEAR(computeDiskHeadline(disks, L"").utilizationPercent, 30.0, 1e-6);

    std::vector<BatteryDeviceSample> batteries(2);
    batteries[0].id = L"bt-mouse";
    batteries[0].kind = BatteryDeviceKind::External;
    batteries[0].present = true;
    batteries[0].percent = 55;
    batteries[1].id = L"laptop";
    batteries[1].kind = BatteryDeviceKind::System;
    batteries[1].present = true;
    batteries[1].percent = 80;
    EXPECT_EQ(selectBatterySampleIndex(batteries, kSystemBatteryOptionId), 1u);
    EXPECT_EQ(selectBatterySampleIndex(batteries, L"bt-mouse"), 0u);
    EXPECT_EQ(selectBatterySampleIndex(batteries, L"missing"), kNoResourceSelection);
    // 缺省选择固定为“电脑电池”，单测兼容包装空串等价电脑电池。
    EXPECT_EQ(selectBatteryIndex(batteries, L""), 1u);
    batteries[1].percent = -1;
    EXPECT_EQ(selectBatterySampleIndex(batteries, kSystemBatteryOptionId), 1u);
    EXPECT_EQ(selectBatterySampleIndex(batteries, L"bt-mouse"), 0u);
    // 电池菜单顺序：已保存顺序优先，目录补齐新设备，缺失的已选项追加在后。
    ResourceHardwareCatalog catalog;
    catalog.batteries = {{kSystemBatteryOptionId, L"电脑电池"}, {L"bt-mouse", L"鼠标"}};
    ResourceHardwareSelection selection;
    selection.batteries = {L"bt-mouse", kSystemBatteryOptionId};
    selection.batteryOrder = {L"bt-mouse", kSystemBatteryOptionId};
    const auto ordered = orderedBatteryOptions(catalog, selection);
    EXPECT_EQ(ordered.size(), 2u);
    EXPECT_EQ(ordered[0].id, L"bt-mouse");
    EXPECT_EQ(ordered[1].id, kSystemBatteryOptionId);

    ResourceHistory history;
    for (int i = 0; i < 65; ++i)
        history.push(static_cast<float>(i));
    EXPECT_EQ(history.count, kResourceHistoryCapacity);
    EXPECT_EQ(history.values.front(), 5.0f);
    EXPECT_EQ(history.values.back(), 64.0f);
    history.clear();
    EXPECT_EQ(history.count, 0u);
}

TEST_CASE("gpu_instance_name.pdh_luid_order_and_engine_parse") {
    // PDH 实例名中第一个 LUID 十六进制段为 HighPart，第二个为 LowPart。
    uint32_t low = 0;
    uint32_t high = 0;
    unsigned physical = 99;
    EXPECT_TRUE(parseGpuLuidInstance(L"luid_0x00000000_0x00013E82_phys_0", low, high, physical));
    EXPECT_EQ(low, 0x00013E82u);
    EXPECT_EQ(high, 0x00000000u);
    EXPECT_EQ(physical, 0u);
    EXPECT_EQ(formatGpuLuidId(low, high), L"gpu-00013E82-00000000");

    // 非零高位同样按「高在前、低在后」解析。
    EXPECT_TRUE(parseGpuLuidInstance(L"pid_1234_luid_0x00000002_0x1234ABCD_phys_1_eng_0_engtype_3D",
                                     low, high, physical));
    EXPECT_EQ(low, 0x1234ABCDu);
    EXPECT_EQ(high, 0x00000002u);
    EXPECT_EQ(physical, 1u);

    ParsedGpuEngineInstance engine;
    EXPECT_TRUE(parseGpuEngineInstance(
        L"pid_11448_luid_0x00000000_0x00013E82_phys_0_eng_7_engtype_Compute", engine));
    EXPECT_EQ(engine.luidLow, 0x00013E82u);
    EXPECT_EQ(engine.luidHigh, 0u);
    EXPECT_EQ(engine.engineIndex, 7u);
    EXPECT_EQ(engine.engineType, L"Compute");
    EXPECT_EQ(engine.engineKey, L"7|Compute");
    EXPECT_EQ(formatGpuLuidId(engine.luidLow, engine.luidHigh), L"gpu-00013E82-00000000");

    // 显存实例名不含 eng 字段，不应被当作引擎实例。
    EXPECT_FALSE(parseGpuEngineInstance(L"luid_0x00000000_0x00013E82_phys_0", engine));
    EXPECT_FALSE(parseGpuLuidInstance(L"pid_1_luid_bad", low, high, physical));
}

TEST_CASE("gpu_sensors.format_clock_power_and_unavailable_fallback") {
    // 新字段默认不可用，避免采样器未填充时被误显示为 0。
    GpuAdapterSample gpu;
    EXPECT_EQ(gpu.coreClockMHz, -1.0);
    EXPECT_EQ(gpu.memoryClockMHz, -1.0);
    EXPECT_EQ(gpu.powerWatts, -1.0);
    EXPECT_EQ(gpu.powerLimitWatts, -1.0);

    gpu.coreClockMHz = 2505.0;
    gpu.memoryClockMHz = 11001.0;
    gpu.temperatureCelsius = 62.0;
    gpu.powerWatts = 43.2;
    gpu.powerLimitWatts = 115.0;
    EXPECT_EQ(resource_ui::formatClockMHz(gpu.coreClockMHz), L"2505 MHz");
    EXPECT_EQ(resource_ui::formatClockMHz(gpu.memoryClockMHz), L"11001 MHz");
    EXPECT_EQ(resource_ui::formatTemperature(gpu.temperatureCelsius), L"62\u00B0C");
    EXPECT_EQ(resource_ui::formatPower(gpu.powerWatts, gpu.powerLimitWatts), L"43.2 / 115 W");
    EXPECT_EQ(resource_ui::formatVoltage(-1.0), L"\u2014");
    EXPECT_EQ(resource_ui::formatVoltage(950.0), L"0.95 V");

    // 缺少功耗上限时只显示当前功耗；不支持时统一显示破折号。
    EXPECT_EQ(resource_ui::formatPower(gpu.powerWatts, -1.0), L"43.2 W");
    EXPECT_EQ(resource_ui::formatPower(-1.0, 115.0), L"\u2014");
    EXPECT_EQ(resource_ui::formatClockMHz(-1.0), L"\u2014");
}

TEST_CASE("resource_detail_tab.initial_tab_follows_displayed_device") {
    using resource_detail_ui::DetailKind;
    EXPECT_TRUE(resource_detail_ui::detailKindForMetric(DockResourceMetric::CpuFrequency) ==
                DetailKind::Cpu);
    EXPECT_TRUE(resource_detail_ui::detailKindForMetric(DockResourceMetric::Download) ==
                DetailKind::Network);
    EXPECT_TRUE(resource_detail_ui::detailKindForMetric(DockResourceMetric::Upload) ==
                DetailKind::Network);
    EXPECT_TRUE(resource_detail_ui::detailKindForMetric(DockResourceMetric::Battery) ==
                DetailKind::Battery);

    ResourceSnapshot snapshot;
    ResourceHardwareSelection selection;

    GpuAdapterSample gpuA;
    gpuA.id = L"gpu-a";
    GpuAdapterSample gpuB;
    gpuB.id = L"gpu-b";
    GpuAdapterSample gpuC;
    gpuC.id = L"gpu-c";
    snapshot.gpus = {gpuA, gpuB, gpuC};
    snapshot.selectedGpuId = L"gpu-b";
    selection.gpu = L"gpu-a";
    // 点击格带回的实际展示设备优先于手动选择与快照字段。
    EXPECT_EQ(resource_detail_ui::initialTabFor(DetailKind::Gpu, snapshot, selection, L"gpu-c"),
              2u);
    EXPECT_EQ(resource_detail_ui::initialTabFor(DetailKind::Gpu, snapshot, selection, L""), 0u);
    selection.gpu.clear();
    EXPECT_EQ(resource_detail_ui::initialTabFor(DetailKind::Gpu, snapshot, selection, L""), 1u);
    EXPECT_EQ(
        resource_detail_ui::initialTabFor(DetailKind::Gpu, snapshot, selection, L"missing"), 1u);

    DiskDeviceSample disk0;
    disk0.id = L"disk0";
    DiskDeviceSample disk1;
    disk1.id = L"disk1";
    DiskDeviceSample disk2;
    disk2.id = L"disk2";
    snapshot.disks = {disk0, disk1, disk2};
    snapshot.selectedDiskId = L"disk1";
    selection.disk = L"disk2";
    EXPECT_EQ(resource_detail_ui::initialTabFor(DetailKind::Disk, snapshot, selection, L"disk0"),
              0u);
    EXPECT_EQ(resource_detail_ui::initialTabFor(DetailKind::Disk, snapshot, selection, L""), 2u);
    selection.disk.clear();
    EXPECT_EQ(resource_detail_ui::initialTabFor(DetailKind::Disk, snapshot, selection, L""), 1u);

    NetworkAdapterSample net0;
    net0.id = L"net0";
    NetworkAdapterSample net1;
    net1.id = L"net1";
    snapshot.networks = {net0, net1};
    snapshot.selectedNetworkId = L"net1";
    EXPECT_EQ(resource_detail_ui::initialTabFor(DetailKind::Network, snapshot, selection, L""),
              1u);
    EXPECT_EQ(resource_detail_ui::initialTabFor(DetailKind::Network, snapshot, selection,
                                                L"net0"),
              0u);

    BatteryMetricSample sys;
    sys.id = kSystemBatteryOptionId;
    BatteryMetricSample mouse;
    mouse.id = L"hid:mouse";
    snapshot.batteryReadings = {sys, mouse};
    snapshot.selectedBatteryId = L"hid:mouse";
    selection.batteries = {kSystemBatteryOptionId, L"hid:mouse"};
    // 点击任务栏某一电池格时选中该设备页签；否则回退首个已选电池。
    EXPECT_EQ(resource_detail_ui::initialTabFor(DetailKind::Battery, snapshot, selection,
                                                L"hid:mouse"),
              1u);
    EXPECT_EQ(resource_detail_ui::initialTabFor(DetailKind::Battery, snapshot, selection, L""),
              0u);
}

TEST_CASE("process_image_path.current_process_and_invalid_pid") {
    const std::wstring current = queryProcessImagePath(GetCurrentProcessId());
    EXPECT_TRUE(!current.empty());
    EXPECT_TRUE(queryProcessImagePath(0).empty());
    EXPECT_TRUE(queryProcessImagePath(0xFFFFFFFFu).empty());
}

TEST_CASE("popup_placement.center_on_mouse_and_clamp") {
    // 底部任务栏：工作区底边 1040，光标在任务栏上（1060），卡片应横向居中且底边留 12 间隙。
    const RECT work{0, 0, 1920, 1040};
    const POINT bottom = popup_placement::centerOnPoint(POINT{960, 1060}, work, SIZE{540, 240}, 12);
    EXPECT_EQ(bottom.x, 690);
    EXPECT_EQ(bottom.y, 788); // 1040 - 12 - 240

    // 靠近左右边缘时夹到安全边距内。
    const POINT left = popup_placement::centerOnPoint(POINT{5, 500}, work, SIZE{540, 240}, 12);
    EXPECT_EQ(left.x, 12);
    EXPECT_EQ(left.y, 380);
    const POINT right = popup_placement::centerOnPoint(POINT{1915, 500}, work, SIZE{540, 240}, 12);
    EXPECT_EQ(right.x, 1368); // 1920 - 12 - 540
    EXPECT_EQ(right.y, 380);

    // 卡片比工作区还大时固定在最小边，不产生负坐标或越界。
    const POINT oversized =
        popup_placement::centerOnPoint(POINT{500, 500}, work, SIZE{2000, 200}, 12);
    EXPECT_EQ(oversized.x, 12);
    EXPECT_EQ(oversized.y, 400);

    // 左侧副屏（负坐标工作区）。
    const RECT leftMonitor{-1920, 0, 0, 1040};
    const POINT negative = popup_placement::centerOnPoint(POINT{-1800, 500}, leftMonitor,
                                                         SIZE{400, 200}, 12);
    EXPECT_EQ(negative.x, -1908);
    EXPECT_EQ(negative.y, 400);
}

TEST_CASE("battery_alert.tracker_triggers_once_skips_charging_and_resets") {
    using namespace battery_alert;
    DeviceRule rule{kSystemBatteryOptionId, true, 20};
    DeviceStatus device;
    device.optionId = kSystemBatteryOptionId;
    device.sample.kind = BatteryDeviceKind::System;
    device.sample.present = true;
    device.sample.percent = 15;
    device.sample.charging = false;

    Tracker tracker;
    auto events = tracker.update({rule}, {device});
    EXPECT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0].deviceId, std::wstring(kSystemBatteryOptionId));
    EXPECT_EQ(events[0].percent, 15);
    EXPECT_EQ(events[0].thresholdPercent, 20);
    // 每个设备每次运行只提醒一次。
    EXPECT_TRUE(tracker.update({rule}, {device}).empty());

    // 充电中跳过并清除该设备记录；拔电后仍低于阈值可再次提醒。
    device.sample.charging = true;
    EXPECT_TRUE(tracker.update({rule}, {device}).empty());
    device.sample.charging = false;
    events = tracker.update({rule}, {device});
    EXPECT_EQ(events.size(), 1u);
    EXPECT_TRUE(tracker.update({rule}, {device}).empty());

    // 修改该设备设置后清除记录。
    tracker.resetDevice(kSystemBatteryOptionId);
    EXPECT_EQ(tracker.update({rule}, {device}).size(), 1u);

    // 等于阈值不提醒；禁用规则不提醒；阈值 1 时 0% 触发。
    Tracker edge;
    device.sample.percent = 20;
    EXPECT_TRUE(edge.update({rule}, {device}).empty());
    rule.enabled = false;
    device.sample.percent = 5;
    EXPECT_TRUE(edge.update({rule}, {device}).empty());
    rule.enabled = true;
    rule.thresholdPercent = 1;
    device.sample.percent = 0;
    EXPECT_EQ(edge.update({rule}, {device}).size(), 1u);
}

TEST_CASE("battery_alert.level_and_icon_mapping") {
    EXPECT_TRUE(battery_alert::levelForPercent(100) == battery_alert::AlertLevel::Normal);
    EXPECT_TRUE(battery_alert::levelForPercent(60) == battery_alert::AlertLevel::Normal);
    EXPECT_TRUE(battery_alert::levelForPercent(59) == battery_alert::AlertLevel::Warning);
    EXPECT_TRUE(battery_alert::levelForPercent(20) == battery_alert::AlertLevel::Warning);
    EXPECT_TRUE(battery_alert::levelForPercent(19) == battery_alert::AlertLevel::Critical);
    EXPECT_TRUE(battery_alert::levelForPercent(0) == battery_alert::AlertLevel::Critical);

    BatteryDeviceSample mouse;
    mouse.id = L"bt-mouse";
    mouse.kind = BatteryDeviceKind::External;
    mouse.deviceType = L"mouse";
    EXPECT_TRUE(battery_alert::iconForDevice(mouse) == battery_alert::DeviceIcon::Mouse);
    EXPECT_EQ(battery_alert::optionIdForBattery(mouse), std::wstring(L"bt-mouse"));

    BatteryDeviceSample system;
    system.id = L"ACPI\\PNP0C0A\\1";
    system.kind = BatteryDeviceKind::System;
    EXPECT_TRUE(battery_alert::iconForDevice(system) == battery_alert::DeviceIcon::Computer);
    EXPECT_EQ(battery_alert::optionIdForBattery(system), std::wstring(kSystemBatteryOptionId));
}

TEST_CASE("battery_alert.settings_persistence_roundtrip") {
    AppSettings defaults;
    EXPECT_FALSE(defaults.batteryAlertEnabled_);
    EXPECT_EQ(defaults.batteryAlertDurationSec_, 4);
    EXPECT_TRUE(defaults.batteryAlertSkipFullscreen_);
    EXPECT_TRUE(defaults.batteryAlertPosition_ == ToastPosition::BottomCenter);
    EXPECT_FALSE(defaults.batteryAlertFollowMouseMonitor_);
    EXPECT_TRUE(defaults.batteryAlertDevices_.empty());

    // 旧配置缺少相关键：保持默认关闭与空规则。
    nlohmann::json legacy = defaults.toJson();
    legacy.erase("batteryAlert");
    legacy.erase("batteryAlertDuration");
    legacy.erase("batteryAlertSkipFullscreen");
    legacy.erase("batteryAlertPosition");
    legacy.erase("batteryAlertFollowMouseMonitor");
    legacy.erase("batteryAlertDevices");
    AppSettings loaded;
    bool migrate = false;
    loaded.readJson(legacy, false, migrate);
    EXPECT_FALSE(loaded.batteryAlertEnabled_);
    EXPECT_EQ(loaded.batteryAlertDurationSec_, 4);
    EXPECT_TRUE(loaded.batteryAlertSkipFullscreen_);
    EXPECT_TRUE(loaded.batteryAlertPosition_ == ToastPosition::BottomCenter);
    EXPECT_TRUE(loaded.batteryAlertDevices_.empty());

    // 旧配置仅有 top/bottom 两种位置值，分别迁移到中上/中下。
    nlohmann::json legacyTop = defaults.toJson();
    legacyTop["batteryAlertPosition"] = "top";
    AppSettings loadedTop;
    loadedTop.readJson(legacyTop, false, migrate);
    EXPECT_TRUE(loadedTop.batteryAlertPosition_ == ToastPosition::TopCenter);
    nlohmann::json legacyBottom = defaults.toJson();
    legacyBottom["batteryAlertPosition"] = "bottom";
    AppSettings loadedBottom;
    loadedBottom.readJson(legacyBottom, false, migrate);
    EXPECT_TRUE(loadedBottom.batteryAlertPosition_ == ToastPosition::BottomCenter);

    AppSettings custom;
    custom.batteryAlertEnabled_ = true;
    custom.batteryAlertDurationSec_ = 7;
    custom.batteryAlertSkipFullscreen_ = false;
    custom.batteryAlertPosition_ = ToastPosition::TopRight;
    custom.batteryAlertFollowMouseMonitor_ = true;
    custom.songToastSkipFullscreen_ = true;
    custom.batteryAlertDevices_ = {
        {kSystemBatteryOptionId, true, 25},
        {L"bt-mouse", false, 60},
    };
    const nlohmann::json dumped = custom.toJson();
    AppSettings restored;
    restored.readJson(dumped, false, migrate);
    EXPECT_TRUE(restored.batteryAlertEnabled_);
    EXPECT_EQ(restored.batteryAlertDurationSec_, 7);
    EXPECT_FALSE(restored.batteryAlertSkipFullscreen_);
    EXPECT_TRUE(restored.songToastSkipFullscreen_);
    EXPECT_TRUE(restored.batteryAlertPosition_ == ToastPosition::TopRight);
    EXPECT_EQ(dumped.value("batteryAlertPosition", std::string()),
              std::string("top-right"));
    EXPECT_TRUE(restored.batteryAlertFollowMouseMonitor_);
    EXPECT_EQ(restored.batteryAlertDevices_.size(), 2u);
    EXPECT_TRUE(restored.batteryAlertDevices_[0] ==
                (battery_alert::DeviceRule{kSystemBatteryOptionId, true, 25}));
    EXPECT_TRUE(restored.batteryAlertDevices_[1] ==
                (battery_alert::DeviceRule{L"bt-mouse", false, 60}));

    // 时长与阈值越界钳制；重复 ID 只保留首条；空 ID 忽略。
    nlohmann::json malformed = dumped;
    malformed["batteryAlertDuration"] = 99;
    malformed["batteryAlertDevices"] = nlohmann::json::array({
        {{"id", "bt-mouse"}, {"enabled", false}, {"threshold", 0}},
        {{"id", "bt-mouse"}, {"enabled", true}, {"threshold", 135}},
        {{"id", ""}, {"enabled", true}, {"threshold", 20}},
    });
    AppSettings clamped;
    clamped.readJson(malformed, false, migrate);
    EXPECT_EQ(clamped.batteryAlertDurationSec_, 10);
    EXPECT_EQ(clamped.batteryAlertDevices_.size(), 1u);
    EXPECT_EQ(clamped.batteryAlertDevices_[0].thresholdPercent, 1);
    EXPECT_FALSE(clamped.batteryAlertDevices_[0].enabled);
}

TEST_CASE("card_material.wallpaper_mica_and_focus_semantics") {
    using card_style::applyMicaRecipe;
    using card_style::colorLuminance;
    using card_style::isLiveBackdropMaterial;
    using card_style::micaFallbackFill;
    using card_style::micaRecipe;
    using card_style::usesWallpaperMaterial;
    EXPECT_TRUE(usesWallpaperMaterial(MediaPopupBackground::Mica));
    EXPECT_TRUE(usesWallpaperMaterial(MediaPopupBackground::MicaAlt));
    EXPECT_FALSE(usesWallpaperMaterial(MediaPopupBackground::Acrylic));
    EXPECT_TRUE(isLiveBackdropMaterial(MediaPopupBackground::Acrylic));
    EXPECT_FALSE(isLiveBackdropMaterial(MediaPopupBackground::MicaAlt));

    // 官方失焦/不支持回退色：Mica 用 SolidBackgroundFillColorBase，
    // Mica Alt 用 SolidBackgroundFillColorBaseAlt。
    const auto micaLight = micaFallbackFill(MediaPopupBackground::Mica, false);
    const auto micaDark = micaFallbackFill(MediaPopupBackground::Mica, true);
    const auto altLight = micaFallbackFill(MediaPopupBackground::MicaAlt, false);
    const auto altDark = micaFallbackFill(MediaPopupBackground::MicaAlt, true);
    EXPECT_EQ(static_cast<int>(std::lround(micaLight.r * 255.0f)), 243);
    EXPECT_EQ(static_cast<int>(std::lround(micaDark.r * 255.0f)), 32);
    EXPECT_EQ(static_cast<int>(std::lround(altLight.r * 255.0f)), 218);
    EXPECT_EQ(static_cast<int>(std::lround(altDark.r * 255.0f)), 10);

    // 配方对齐 WinUI 默认口径：共享主题底色、LuminosityOpacity=1.0；
    // Mica tint 浅 0.80 / 深 0.50，MicaAlt 更低以保留更多壁纸颜色。
    const auto micaLightParams = micaRecipe(MediaPopupBackground::Mica, false);
    const auto micaParams = micaRecipe(MediaPopupBackground::Mica, true);
    const auto altLightParams = micaRecipe(MediaPopupBackground::MicaAlt, false);
    const auto altParams = micaRecipe(MediaPopupBackground::MicaAlt, true);
    EXPECT_NEAR(micaLightParams.tintOpacity, 0.80f, 1e-6f);
    EXPECT_NEAR(micaParams.tintOpacity, 0.50f, 1e-6f);
    EXPECT_TRUE(altLightParams.tintOpacity < micaLightParams.tintOpacity);
    EXPECT_TRUE(altParams.tintOpacity < micaParams.tintOpacity);
    EXPECT_NEAR(micaLightParams.luminosityOpacity, 1.0f, 1e-6f);
    EXPECT_NEAR(micaParams.luminosityOpacity, 1.0f, 1e-6f);
    EXPECT_NEAR(altLightParams.luminosityOpacity, 1.0f, 1e-6f);
    EXPECT_NEAR(altParams.luminosityOpacity, 1.0f, 1e-6f);
    EXPECT_EQ(static_cast<int>(std::lround(micaLightParams.tintColor.r * 255.0f)), 243);
    EXPECT_EQ(static_cast<int>(std::lround(altLightParams.tintColor.r * 255.0f)), 243);
    EXPECT_EQ(static_cast<int>(std::lround(micaParams.tintColor.r * 255.0f)), 32);
    EXPECT_EQ(static_cast<int>(std::lround(altParams.tintColor.r * 255.0f)), 32);

    const D2D1_COLOR_F wallpaper = D2D1::ColorF(0.58f, 0.42f, 0.24f, 1.0f);
    const auto micaLightOut = applyMicaRecipe(wallpaper, MediaPopupBackground::Mica, false);
    const auto altLightOut = applyMicaRecipe(wallpaper, MediaPopupBackground::MicaAlt, false);
    // 浅色不再发灰：输出亮度贴近 #F3F3F3 基底，且明显高于 MicaAlt 旧回退灰底 #DADADA。
    EXPECT_NEAR(colorLuminance(micaLightOut), colorLuminance(micaLightParams.tintColor), 0.02f);
    EXPECT_NEAR(colorLuminance(altLightOut), colorLuminance(altLightParams.tintColor), 0.02f);
    EXPECT_TRUE(colorLuminance(altLightOut) > colorLuminance(altLight) + 0.1f);
    const auto micaOut = applyMicaRecipe(wallpaper, MediaPopupBackground::Mica, true);
    const auto altOut = applyMicaRecipe(wallpaper, MediaPopupBackground::MicaAlt, true);
    EXPECT_TRUE(colorLuminance(micaOut) < colorLuminance(wallpaper));
    EXPECT_TRUE(colorLuminance(altOut) < colorLuminance(wallpaper));
    EXPECT_TRUE(micaOut.r != wallpaper.r || micaOut.g != wallpaper.g || micaOut.b != wallpaper.b);
    // 深色遇到亮/暗壁纸保持稳定底色亮度；MicaAlt 保留更多壁纸饱和度。
    const D2D1_COLOR_F brightWallpaper = D2D1::ColorF(0.90f, 0.90f, 0.90f, 1.0f);
    const D2D1_COLOR_F darkWallpaper = D2D1::ColorF(0.10f, 0.10f, 0.10f, 1.0f);
    const auto micaOnBright = applyMicaRecipe(brightWallpaper, MediaPopupBackground::Mica, true);
    const auto micaOnDark = applyMicaRecipe(darkWallpaper, MediaPopupBackground::Mica, true);
    const auto altOnBright = applyMicaRecipe(brightWallpaper, MediaPopupBackground::MicaAlt, true);
    const auto altOnDark = applyMicaRecipe(darkWallpaper, MediaPopupBackground::MicaAlt, true);
    EXPECT_TRUE(colorLuminance(micaOnBright) < 0.30f);
    EXPECT_TRUE(std::fabs(colorLuminance(micaOnBright) - colorLuminance(micaOnDark)) < 0.005f);
    EXPECT_TRUE(std::fabs(colorLuminance(altOnBright) - colorLuminance(altOnDark)) < 0.005f);
    EXPECT_TRUE(card_style::w3cSaturation(altOut) > card_style::w3cSaturation(micaOut));
    PopupCardTheme theme;
    EXPECT_TRUE(theme.focused);
}

TEST_CASE("card_timing.max_frame_rate_limits_by_render_mode") {
    using card_timing::maxFrameRateHz;
    // 正常：跟随显示器刷新率；极简：最高 60Hz；低渲染/完全停止：最高 30Hz。
    EXPECT_EQ(maxFrameRateHz(static_cast<int>(RenderMode::Normal), 144), 144u);
    EXPECT_EQ(maxFrameRateHz(static_cast<int>(RenderMode::Normal), 60), 60u);
    EXPECT_EQ(maxFrameRateHz(static_cast<int>(RenderMode::Minimal), 144), 60u);
    EXPECT_EQ(maxFrameRateHz(static_cast<int>(RenderMode::Minimal), 30), 30u);
    EXPECT_EQ(maxFrameRateHz(static_cast<int>(RenderMode::Low), 144), 30u);
    EXPECT_EQ(maxFrameRateHz(static_cast<int>(RenderMode::Low), 24), 24u);
    EXPECT_EQ(maxFrameRateHz(static_cast<int>(RenderMode::Stopped), 144), 30u);
    EXPECT_EQ(maxFrameRateHz(static_cast<int>(RenderMode::Normal), 0), 60u);
}
