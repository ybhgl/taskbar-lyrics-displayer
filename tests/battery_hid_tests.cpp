#include "monitor/battery/charging_trend.h"
#include "monitor/battery/device_table.h"
#include "monitor/battery/driver.h"
#include "monitor/battery/hid_catalog.h"
#include "monitor/battery/hid_io.h"
#include "monitor/battery/lightspeed.h"
#include "monitor/battery/hid_types.h"
#include "monitor/battery/table_helpers.h"
#include "test_support.h"

#include <algorithm>
#include <string>
#include <vector>

using namespace system_monitor::battery_hid;

namespace {

LogicalDevice makeDevice(unsigned vid, unsigned pid, const std::wstring& product,
                          std::vector<HidChannel> channels = {}) {
    LogicalDevice device;
    device.id = std::to_wstring(vid) + L":" + std::to_wstring(pid) + L":";
    device.vendorId = vid;
    device.productId = pid;
    device.product = product;
    device.channels = std::move(channels);
    return device;
}

HidChannel channel(const wchar_t* path, unsigned page, unsigned usage, int interfaceNumber = -1) {
    HidChannel out;
    out.path = path;
    out.usagePage = page;
    out.usage = usage;
    out.interfaceNumber = interfaceNumber;
    return out;
}

} // namespace

TEST_CASE("battery_hid_table.contains_all_sections") {
    const auto& entries = tableEntries();
    EXPECT_TRUE(entries.size() > 200u);
    // 前半段（SteelSeries/HyperX）、中段（Razer/Logitech）、后段（Ninjutso/Redragon）条目均存在
    const auto findByPid = [&](unsigned vid, unsigned pid) {
        return std::any_of(entries.begin(), entries.end(), [&](const TableEntry& entry) {
            return entry.vendorId == vid &&
                   std::find(entry.productIds.begin(), entry.productIds.end(), pid) !=
                       entry.productIds.end();
        });
    };
    EXPECT_TRUE(findByPid(0x1038, 0x220a)); // SteelSeries Arctis Nova 7
    EXPECT_TRUE(findByPid(0x0b05, 0x1c69)); // ASUS ROG Harpe II Ace (cable)
    EXPECT_TRUE(findByPid(0x1532, 0x0576)); // Razer BlackShark V3
    EXPECT_TRUE(findByPid(0x046d, 0x0aba)); // Logitech PRO X Wireless
    EXPECT_TRUE(findByPid(0x093a, 0xe010)); // Ninjutso Sora V3
    EXPECT_TRUE(findByPid(0x258a, 0x002f)); // Redragon M602-KS
}

TEST_CASE("battery_hid_table.product_regex_disambiguates") {
    // 同一 05ac:024f 下，产品名区分 Lofree 接收器 / AULA F108 Pro / S75 Pro / GANSS
    auto lofree = makeDevice(0x05ac, 0x024f, L"2.4G Wireless Receiver");
    const TableEntry* entry = findTableEntry(lofree);
    EXPECT_TRUE(entry != nullptr);
    EXPECT_TRUE(entry && entry->name == L"Lofree Flow Lite84");

    auto aulaF108 = makeDevice(0x05ac, 0x024f, L"AULA F108 Pro");
    entry = findTableEntry(aulaF108);
    EXPECT_TRUE(entry != nullptr);
    EXPECT_TRUE(entry && entry->name == L"AULA F108 Pro (dongle)");

    auto s75 = makeDevice(0x05ac, 0x024f, L"2.4G Dongle");
    entry = findTableEntry(s75);
    EXPECT_TRUE(entry != nullptr);
    EXPECT_TRUE(entry && entry->name == L"AULA S75 Pro (dongle)");

    auto ganss = makeDevice(0x05ac, 0x024f, L"GANSS GS3104T-PRO");
    entry = findTableEntry(ganss);
    EXPECT_TRUE(entry != nullptr);
    EXPECT_TRUE(entry && entry->name == L"GANSS GS3104T-PRO (2.4G dongle)");

    auto unmatched = makeDevice(0x05ac, 0x024f, L"Generic Receiver");
    EXPECT_TRUE(findTableEntry(unmatched) == nullptr);
}

TEST_CASE("battery_hid_table.generated_entries_and_channels") {
    // HECATE 生成条目：路径正则 + 厂商集合
    auto hecate = makeDevice(0x35bb, 0xa00b, L"",
                             {channel(L"\\\\?\\hid#vid_35bb&pid_a00b&mi_03&col03#x", 0xff02, 0x01),
                              channel(L"\\\\?\\hid#vid_35bb&pid_a00b&mi_03&col04#x", 0xff02, 0x02)});
    const TableEntry* entry = findTableEntry(hecate);
    EXPECT_TRUE(entry != nullptr);
    EXPECT_TRUE(entry && entry->name == L"HECATE G5 Max");
    EXPECT_TRUE(entry && entry->hasWake);
    auto channels = tableChannelsFor(hecate, *entry);
    EXPECT_EQ(channels.size(), 2u);
    EXPECT_EQ(channels[0]->path, hecate.channels[0].path);

    // ASUS 鼠标生成条目与有线家庭归属
    auto asusCable = makeDevice(0x0b05, 0x1c69, L"ASUS ROG Harpe II Ace");
    entry = findTableEntry(asusCable);
    EXPECT_TRUE(entry != nullptr);
    EXPECT_TRUE(entry && entry->wired);
    EXPECT_TRUE(entry && entry->family == L"ASUS ROG Harpe II Ace");

    // 厂商集合默认通道仅取 usagePage >= 0xFF00
    auto generic = makeDevice(0x1234, 0x0001, L"",
                              {channel(L"p1", 0x0001, 0x06), channel(L"p2", 0xff60, 0x61),
                               channel(L"p3", 0xff00, 0x01)});
    TableEntry synthetic;
    synthetic.kind = L"mouse";
    auto vendorChannels = tableChannelsFor(generic, synthetic);
    EXPECT_EQ(vendorChannels.size(), 2u);
    EXPECT_EQ(vendorChannels[0]->path, L"p2");
}

TEST_CASE("battery_hid_parsers.core_protocols") {
    using namespace table_helpers;
    TableReading out;

    // SteelSeries Nova 7 离散档位（0-4 -> 0-100%）
    const Bytes nova = {0x00, 0xb0, 0x02, 0x01, 0x00};
    EXPECT_TRUE(parseNova7(nova, 0x2202, TableReading{}, out));
    EXPECT_TRUE(out.hasCapacity);
    EXPECT_EQ(out.capacity, 50.0);
    EXPECT_TRUE(out.hasCharging && out.charging);

    // ASUS ROG 鼠标 12 07 帧（字节偏移 4 电量、9 充电标志）
    Bytes asus = pad({0x12, 0x07, 0x00, 0x00, 0x3c, 0x00, 0x00, 0x00, 0x00, 0x01}, 16);
    EXPECT_TRUE(parseAsusMouse(asus, 0, TableReading{}, out));
    EXPECT_EQ(out.capacity, 60.0);
    EXPECT_TRUE(out.charging);

    // MCHOSE 状态帧：离线判定与充电判定
    const Bytes mchoseOffline = {0x55, 0x0a, 0x00, 0x00};
    EXPECT_TRUE(parseMchoseStatus(mchoseOffline, 0, TableReading{}, out));
    EXPECT_TRUE(out.offline);
    const Bytes mchoseCharging = {0x55, 0x65, 0x64, 0x03};
    EXPECT_TRUE(parseMchoseStatus(mchoseCharging, 0, TableReading{}, out));
    EXPECT_EQ(out.capacity, 100.0);
    EXPECT_TRUE(out.charging);

    // Maono PD100W 两帧合并解析（电量 + 充电）
    out = TableReading{};
    Bytes frame = pad({0xc4, 0x0f, 0x00, 0x00, 0x04, 0x42, 0x00, 0x55, 0x00, 0x49, 0x00, 0x01,
                       0x00},
                      32);
    EXPECT_TRUE(parseMaonoBattery(frame, 0, TableReading{}, out));
    EXPECT_EQ(out.capacity, 85.0);
    EXPECT_TRUE(out.charging);

    // Redragon 简单电量帧：状态 0x11 为电池供电（非充电），0x10 为接通线缆低电量充电
    out = TableReading{};
    const Bytes redragon = {0x05, 0x90, 0x11, 0x32};
    EXPECT_TRUE(parseRedragonPower(redragon, 0, TableReading{}, out));
    EXPECT_EQ(out.capacity, 50.0);
    EXPECT_FALSE(out.charging);
    out = TableReading{};
    const Bytes redragonCable = {0x05, 0x90, 0x10, 0x32};
    EXPECT_TRUE(parseRedragonPower(redragonCable, 0, TableReading{}, out));
    EXPECT_TRUE(out.charging);

    // 电压插值（Cloud Flight 曲线）
    EXPECT_EQ(fromVoltage(3975, CLOUD_FLIGHT_CURVE), 100.0);
    EXPECT_EQ(fromVoltage(3800, CLOUD_FLIGHT_CURVE), 50.0);
    EXPECT_EQ(fromVoltage(3600, CLOUD_FLIGHT_CURVE), 8.0);
    EXPECT_EQ(fromVoltage(0, CLOUD_FLIGHT_CURVE), 0.0);
}

TEST_CASE("battery_hid_catalog.share_serialless_and_find_channel") {
    LogicalDevice named;
    named.vendorId = 0x1532;
    named.productId = 0x0099;
    named.serial = L"SER";
    named.channels.push_back(channel(L"p1", 0x0001, 0x02));
    LogicalDevice bare;
    bare.vendorId = 0x1532;
    bare.productId = 0x0099;
    bare.channels.push_back(channel(L"p2", 0xff00, 0x01));
    bare.channels.push_back(channel(L"p1", 0x0001, 0x02));
    std::vector<LogicalDevice> devices = {named, bare};
    shareSerialless(devices);
    EXPECT_EQ(devices[0].channels.size(), 2u);
    EXPECT_TRUE(findChannel(devices[0], 0xff00, -1) != nullptr);
    const HidChannel* mouse = findChannel(devices[0], 0x0001, 0x02);
    EXPECT_TRUE(mouse != nullptr);
    EXPECT_EQ(findChannel(devices[0], 0x0001, 0x06), mouse);
}

TEST_CASE("battery_hid_driver.detection_priority_and_names") {
    // compx 优先于 kysona（3554:fa09 + 0xff02/0x0002）
    auto compx = makeDevice(0x3554, 0xfa09, L"CompX Keyboard",
                            {channel(L"p", 0xff02, 0x02)});
    EXPECT_TRUE(detectDriver(compx) != nullptr);
    EXPECT_TRUE(detectDriver(compx) && detectDriver(compx)->id == L"compx");

    // 飞智手柄 → controllers
    auto flydigi = makeDevice(0x37d7, 0x2501, L"Flydigi Gamepad", {channel(L"p", 0xffa0, 0x01)});
    EXPECT_TRUE(detectDriver(flydigi) != nullptr);
    EXPECT_TRUE(detectDriver(flydigi) && detectDriver(flydigi)->id == L"controllers");

    // 罗技接收器 → hidpp（且是 Lightspeed 目标接收器）
    auto logi = makeDevice(0x046d, 0xc547, L"Logitech USB Receiver",
                           {channel(L"p", 0xff00, 0x02), channel(L"q", 0xff00, 0x01)});
    EXPECT_TRUE(lightspeedIsTarget(logi));
    EXPECT_TRUE(detectDriver(logi) && detectDriver(logi)->id == L"hidpp");

    // Razer → razer 驱动；无产品名时回退到型号名
    auto razer = makeDevice(0x1532, 0x00b7, L"", {channel(L"p", 0x0001, 0x02)});
    EXPECT_TRUE(detectDriver(razer) && detectDriver(razer)->id == L"razer");
    EXPECT_EQ(batteryFallbackProductName(0x1532, 0x00b7), L"Razer Deathadder V3 Pro Wireless");

    // Nintendo / PlayStation 各自归位
    auto nintendo = makeDevice(0x057e, 0x2009, L"Joy-Con", {channel(L"n", 0x0001, 0x05)});
    EXPECT_TRUE(detectDriver(nintendo) && detectDriver(nintendo)->id == L"nintendo");
    auto playstation = makeDevice(0x054c, 0x0ce6, L"DualSense", {channel(L"p", 0x0001, 0x05)});
    EXPECT_TRUE(detectDriver(playstation) && detectDriver(playstation)->id == L"playstation");

    // CHERRY 键盘（0xff1c/0x92）在 akko 之前命中 cherry
    auto cherry = makeDevice(0x046a, 0x0144, L"CHERRY Keyboard", {channel(L"c", 0xff1c, 0x92)});
    EXPECT_TRUE(detectDriver(cherry) && detectDriver(cherry)->id == L"cherry");

    // 未识别设备没有驱动
    auto unknown = makeDevice(0x1234, 0x5678, L"Unknown");
    EXPECT_TRUE(detectDriver(unknown) == nullptr);

    // 按 id 查找驱动（tabled 也在表内）
    EXPECT_TRUE(driverById(L"tabled") != nullptr);
    EXPECT_TRUE(driverById(L"razer") != nullptr);
    EXPECT_TRUE(driverById(L"not-a-driver") == nullptr);
}

TEST_CASE("battery_hid_trend.infer_charging_rules") {
    ChargingTrend trend;
    const long long t0 = 1000000;
    EXPECT_FALSE(trend.infer(L"a", 40, t0));
    // 仅涨 1 点视为噪声
    EXPECT_FALSE(trend.infer(L"a", 41, t0 + 60000));
    // 窗口内累计上涨 2 点且未回落 → 推断充电
    EXPECT_TRUE(trend.infer(L"a", 42, t0 + 120000));
    // 回落不再视为充电
    EXPECT_FALSE(trend.infer(L"a", 41, t0 + 180000));
    trend.clear(L"a");
    EXPECT_FALSE(trend.infer(L"a", 41, t0 + 240000));

    // 超过 20 分钟静默后视为新会话
    ChargingTrend session;
    EXPECT_FALSE(session.infer(L"b", 30, t0));
    EXPECT_FALSE(session.infer(L"b", 33, t0 + 25 * 60 * 1000));
    EXPECT_TRUE(session.infer(L"b", 35, t0 + 25 * 60 * 1000 + 60000));

    // 非粗粒度单步大跳变（>5）清空历史，后续小步上涨才成立
    ChargingTrend jump;
    EXPECT_FALSE(jump.infer(L"y", 31, t0));
    EXPECT_FALSE(jump.infer(L"y", 46, t0 + 60000));
    EXPECT_TRUE(jump.infer(L"y", 48, t0 + 120000));
    jump.clearAll();
    EXPECT_FALSE(jump.infer(L"y", 48, t0 + 180000));
}

TEST_CASE("battery_hid_names.brand_and_type_inference") {
    LogicalDevice vgn;
    vgn.vendorId = 0x3554;
    vgn.productId = 0xFB52;
    vgn.product = L"Dragonfly Y2 Master";
    vgn.manufacturer = L"Compx";
    vgn.channels.push_back({L"a", 0x0001, 0x0002, 0});
    vgn.channels.push_back({L"b", 0x0001, 0x0006, 0});
    const TableEntry* vgnEntry = findTableEntry(vgn);
    EXPECT_TRUE(vgnEntry == nullptr);
    // 表未命中时，HID 厂商串是芯片商 Compx，品牌应由产品线推断为 VGN，类型由驱动/集合推断为鼠标。
    EXPECT_EQ(batteryDeviceBrand(vgn, vgnEntry), L"VGN");
    EXPECT_EQ(batteryDeviceType(vgn, vgnEntry, L"kysona"), L"mouse");

    TableEntry kbEntry;
    kbEntry.name = L"MCHOSE G75 V2 (2.4G)";
    kbEntry.kind = L"keyboard";
    LogicalDevice kb;
    kb.product = L"G75 V2";
    kb.manufacturer = L"Compx";
    kb.channels.push_back({L"c", 0x0001, 0x0002, 0});
    kb.channels.push_back({L"d", 0x0001, 0x0006, 0});
    EXPECT_EQ(batteryDeviceType(kb, &kbEntry, L""), L"keyboard");
    EXPECT_EQ(batteryDeviceBrand(kb, &kbEntry), L"MCHOSE");

    // 未知产品名仍优先使用设备表条目品牌前缀，再退回 HID 厂商串。
    TableEntry lofree;
    lofree.name = L"Lofree Flow Lite84";
    lofree.kind = L"keyboard";
    LogicalDevice unknown;
    unknown.product = L"2.4G Wireless Receiver";
    unknown.manufacturer = L"Compx";
    EXPECT_EQ(batteryDeviceBrand(unknown, &lofree), L"Lofree");
    EXPECT_EQ(batteryDeviceBrand(unknown, nullptr), L"Compx");
    EXPECT_TRUE(batteryDeviceType(unknown, nullptr, L"unknown").empty());
}

TEST_CASE("battery_hid_io.strip_zero_report_id_and_parse_g75") {
    // 未编号报文设备：Windows 输入缓冲首字节是报文号 0x00，读取后按 hidapi 语义去掉。
    Bytes data(64, 0);
    data[0] = 0xaa;
    data[1] = 0x05;
    data[5] = 0x00;
    data[6] = 0x00;
    data[40] = static_cast<unsigned char>(77 | 0x80);
    Bytes raw;
    raw.reserve(65);
    raw.push_back(0x00);
    raw.insert(raw.end(), data.begin(), data.end());
    EXPECT_TRUE(normalizeInputReport(raw) == data);
    // 编号报文（首字节非 0）与空帧保持不变。
    Bytes numbered = {0x02, 0xaa, 0x05};
    EXPECT_TRUE(normalizeInputReport(numbered) == numbered);
    EXPECT_TRUE(normalizeInputReport(Bytes{}).empty());

    LogicalDevice g75 = makeDevice(0x3837, 0x3033, L"MCHOSE G75 V2 2.4G");
    const TableEntry* entry = findTableEntry(g75);
    EXPECT_TRUE(entry != nullptr);
    if (!entry)
        return;
    TableReading out;
    const TableReading sofar;
    const Bytes g75Request = pad({0x00, 0x55, 0x05, 0x00, 0x38, 0x38, 0x00, 0x00, 0x00}, 65);
    EXPECT_EQ(g75Request.size(), 65u);
    // 原始带前导 0 的帧会被解析器拒绝；归一化后能读出电量与充电位。
    TableReading rawOut;
    EXPECT_FALSE(entry->steps[0].parse(raw, 0x3033, sofar, rawOut));
    EXPECT_TRUE(entry->steps[0].parse(data, 0x3033, sofar, out));
    EXPECT_TRUE(out.hasCapacity && out.capacity == 77.0);
    EXPECT_TRUE(out.hasCharging && out.charging);
}
