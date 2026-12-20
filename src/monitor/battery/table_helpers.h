#pragma once

#include "monitor/battery/hid_types.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// 设备表共享的协议解析辅助函数（对应 battery-hub hid/drivers/table.js 顶部的辅助定义）。
// 每个 parseXxx 遵循 TableParse 签名；参数化协议通过工厂返回 TableParse 或 TableStep。
namespace system_monitor::battery_hid::table_helpers {

using namespace system_monitor::battery_hid;

using VoltageCurve = std::vector<VoltagePoint>;
using ValueParser = std::function<bool(double value, const TableReading& sofar, TableReading& out)>;
using AlphaParser = std::function<bool(const Bytes& f, const TableReading& sofar, TableReading& out)>;

constexpr unsigned STEELSERIES = 0x1038;
constexpr unsigned LOGITECH = 0x046d;
constexpr unsigned HP = 0x03f0;
constexpr unsigned KINGSTON = 0x0951;
constexpr unsigned CLOUD_FLIGHT_CHARGING_MV = 0x100b;
constexpr double MV_MIN = 2500.0;
constexpr double MV_MAX = 4500.0;
constexpr int BRAGI_RECEIVER = 0x08;
constexpr int BRAGI_HEADSET = 0x09;
constexpr int BRAGI_GET = 0x02;

inline VoltageCurve curve(std::initializer_list<int> mv, std::initializer_list<int> pct) {
    VoltageCurve points;
    const int* v = mv.begin();
    const int* p = pct.begin();
    for (size_t i = 0; i < mv.size() && i < pct.size(); ++i)
        points.emplace_back(v[i], p[i]);
    return points;
}

inline const VoltageCurve G533_CURVE =
    curve({4200, 3850, 3790, 3750, 3680, 3330}, {100, 50, 30, 20, 5, 0});
inline const VoltageCurve G535_CURVE =
    curve({4175, 3817, 3766, 3730, 3664, 3310}, {100, 50, 30, 20, 5, 0});
inline const VoltageCurve G633_CURVE =
    curve({4100, 3950, 3850, 3750, 3650, 3500, 3450, 3300}, {100, 80, 60, 40, 20, 10, 5, 0});
inline const VoltageCurve GPRO_CURVE =
    curve({4150, 3830, 3780, 3740, 3670, 3320}, {100, 50, 30, 20, 5, 0});
inline const VoltageCurve G733_0AFE_CURVE = {{3871, 100}, {3850, 95}, {3836, 90}, {3825, 85},
                                            {3814, 80},  {3805, 75}, {3797, 70}, {3790, 65},
                                            {3783, 60},  {3777, 55}, {3768, 50}, {3755, 45},
                                            {3745, 40},  {3736, 35}, {3725, 30}, {3709, 25},
                                            {3688, 20},  {3683, 15}, {3678, 10}, {3626, 5},
                                            {3460, 0}};
inline const VoltageCurve G733_0AB5_CURVE = {{4175, 100}, {4127, 95}, {4086, 90}, {4054, 85},
                                            {4001, 80},  {3968, 75}, {3944, 70}, {3914, 65},
                                            {3875, 60},  {3840, 55}, {3818, 50}, {3800, 45},
                                            {3783, 40},  {3771, 35}, {3759, 30}, {3744, 25},
                                            {3725, 20},  {3695, 15}, {3675, 10}, {3630, 5},
                                            {3341, 0}};
inline const VoltageCurve G733_0B1F_CURVE = {{4107, 100}, {4063, 95}, {4024, 90}, {3978, 85},
                                            {3961, 80},  {3934, 75}, {3902, 70}, {3860, 65},
                                            {3837, 60},  {3819, 55}, {3804, 50}, {3791, 45},
                                            {3780, 40},  {3769, 35}, {3752, 30}, {3734, 25},
                                            {3719, 20},  {3693, 15}, {3681, 10}, {3640, 5},
                                            {3309, 0}};
inline const VoltageCurve PRO_X_WIRELESS_CURVE = {
    {4102, 100}, {4046, 95}, {3993, 90}, {3950, 85}, {3916, 80}, {3877, 75}, {3838, 70},
    {3809, 65},  {3789, 60}, {3772, 55}, {3759, 50}, {3747, 45}, {3736, 40}, {3722, 35},
    {3707, 30},  {3687, 25}, {3661, 20}, {3644, 15}, {3549, 10}, {3427, 5},  {3293, 0}};
inline const VoltageCurve CLOUD_FLIGHT_CURVE =
    curve({3975, 3900, 3800, 3700, 3648, 0}, {100, 80, 50, 25, 8, 0});
inline const VoltageCurve LI_ION =
    curve({4150, 4000, 3900, 3800, 3700, 3600, 3500, 3320}, {100, 85, 70, 55, 35, 20, 8, 0});

// 0 表示未被设备接受；1 表示接受（空）；2 表示离线；3 表示解析失败。
// 参数化解析器用 bool + out 表达接受，附辅助如下。
inline bool parseEmptyValue(double, const TableReading&, TableReading&) { return true; }
inline bool parseBragiBatteryValue(double value, const TableReading&, TableReading& out) {
    if (value < 1 || value > 1000)
        return false;
    return acceptCapacity(out, std::clamp(std::round(value / 10.0), 0.0, 100.0));
}

// ---- 简单解析函数 ----

inline bool parseRedragonPower(const Bytes& f, unsigned, const TableReading&, TableReading& out) {
    if (f.size() < 4 || f[0] != 0x05 || f[1] != 0x90 || (f[2] != 0x10 && f[2] != 0x11) ||
        f[3] < 1 || f[3] > 100)
        return false;
    return acceptBattery(out, f[3], f[2] == 0x10 && f[3] < 100);
}

inline TableStep evisionPowerStep(int reportId) {
    return ex(pad({reportId, 0x01, 0x00, 0x1a}, 64),
              [](const Bytes& f, unsigned, const TableReading&, TableReading& out) {
                  if (f.size() < 10 || f[1] != 0x01 || f[2] != 0x00)
                      return false;
                  if (f[8] == 0)
                      return acceptOffline(out);
                  return acceptBattery(out, std::min<unsigned>(f[8], 100), f[9] > 0);
              });
}

inline Bytes ajazzInfoRequest(int addr, bool last) {
    return {0x00, 0xaa, 0x10, 0x18, static_cast<unsigned char>(addr & 0xff),
            static_cast<unsigned char>((addr >> 8) & 0xff), 0x00,
            static_cast<unsigned char>(last ? 1 : 0), 0x00};
}

inline std::vector<TableStep> sonixInfoSteps() {
    std::vector<TableStep> steps;
    steps.push_back(ex(ajazzInfoRequest(0, false),
                       [](const Bytes& f, unsigned, const TableReading&, TableReading& out) {
                           if (f.size() <= 26 || f[0] != 0x55 || f[1] != 0x10 || f[3] != 0 ||
                               f[4] != 0 || f[25] < 1 || f[25] > 100)
                               return false;
                           return acceptBattery(out, f[25], f[26] == 1);
                       }));
    steps.push_back(ex(ajazzInfoRequest(24, true),
                       [](const Bytes& f, unsigned, const TableReading&, TableReading& out) {
                           return f[0] == 0x55 && f[1] == 0x10 && f[3] == 24;
                       }));
    return steps;
}

inline TableStep mcHeadsStep() {
    return ex(pad({0x55, 0xaa, 0x01, 0x00, 0x01, 0x00, 0x01, 0x0b, 0x00}, 64),
              [](const Bytes& f, unsigned, const TableReading&, TableReading& out) {
                  if (f.size() < 10 || f[0] != 0x55 || f[1] != 0xaa || f[5] != 0x00)
                      return false;
                  const bool reply = f[6] == 0x01 && f[7] == 0x0b;
                  const bool pushed = f[6] == 0x04 && f[7] == 0x22;
                  if (!reply && !pushed)
                      return false;
                  if (f[8] == 0)
                      return acceptOffline(out);
                  return acceptBattery(out, static_cast<double>(f[9] & 0x7f), (f[9] & 0x80) != 0);
              });
}

inline bool parseAj179(const Bytes& f, unsigned, const TableReading&, TableReading& out) {
    if (f.size() < 15 || f[0] != 0x10 || f[13] < 1 || f[13] > 100)
        return false;
    return acceptBattery(out, f[13], (f[12] & 1) == 1);
}

inline bool parseAjazzMkbms(const Bytes& f, unsigned, const TableReading&, TableReading& out) {
    const int o = (f.size() > 3 && f[1] == 0x55 && f[3] == 0x80)
                      ? 1
                      : (f.size() > 2 && f[0] == 0x55 && f[2] == 0x80 ? 0 : -1);
    if (o < 0 || f.size() < static_cast<size_t>(o) + 40)
        return false;
    const size_t base = static_cast<size_t>(o);
    if (f[base + 3] == 0xff && f[base + 4] == 0xff && f[base + 5] == 0xff)
        return acceptOffline(out);
    if (f[base + 3] != 0x20)
        return false;
    const unsigned flags = f[base + 4];
    const bool plugged = (flags & 0x80) != 0;
    const bool full = plugged && (flags & 0x40) != 0;
    const unsigned level = full ? 100 : f[base + 5];
    if (level < 1 || level > 100)
        return false;
    return acceptBattery(out, level, plugged && !full);
}

inline bool parseAsusMouse(const Bytes& f, unsigned, const TableReading&, TableReading& out) {
    const size_t o = (!f.empty() && f[0] == 0x03) ? 1 : 0;
    if (f.size() >= o + 2 && f[o] == 0xff && f[o + 1] == 0xaa)
        return acceptOffline(out);
    if (f.size() < 10 + o || f[o] != 0x12 || f[o + 1] != 0x07)
        return false;
    const bool charging = f[o + 9] != 0;
    if (f[o + 4] > 100 || (f[o + 4] == 0 && !charging))
        return acceptOffline(out);
    return acceptBattery(out, f[o + 4], charging);
}

inline bool parseAsusMouseQuarters(const Bytes& f, unsigned pid, const TableReading& sofar,
                                   TableReading& out) {
    TableReading temp;
    if (!parseAsusMouse(f, pid, sofar, temp))
        return false;
    out.offline = temp.offline;
    if (temp.hasCapacity && temp.capacity > 4)
        return false;
    if (temp.hasCapacity)
        temp.capacity *= 25;
    out = temp;
    return true;
}

inline bool parseNovaWireless(const Bytes& f, unsigned, const TableReading&, TableReading& out) {
    if (f.size() < 5)
        return false;
    if (f[1] == 0x02)
        return acceptOffline(out);
    return acceptBattery(out, clampPercent(f[3]), f[4] == 0x01);
}

inline bool parseNova7(const Bytes& f, unsigned productId, const TableReading&, TableReading& out) {
    if (f.size() < 4)
        return false;
    if (f[3] == 0x00)
        return acceptOffline(out);
    static const unsigned kDiscrete[] = {0x2202, 0x2206, 0x220a, 0x223a, 0x227a, 0x22a4};
    bool discrete = false;
    for (unsigned value : kDiscrete)
        discrete = discrete || value == productId;
    const double capacity = discrete ? scaleValue(f[2], 0, 4) : clampPercent(f[2]);
    return acceptBattery(out, capacity, f[3] == 0x01 || f[3] == 0x02);
}

inline TableStep hidppVoltageStep(std::initializer_list<unsigned char> command,
                                  const VoltageCurve& points) {
    const Bytes commandBytes(command);
    Bytes request = {0x11, 0xff};
    request.insert(request.end(), commandBytes.begin(), commandBytes.end());
    request = pad(request, 20);
    return ex(request, [commandBytes, points](const Bytes& f, unsigned, const TableReading&,
                                              TableReading& out) {
        if (f.size() < 7 || f[0] != 0x11)
            return false;
        if (f[2] == 0xff) {
            if (f[3] == commandBytes[0] && f[4] == commandBytes[1])
                return acceptOffline(out);
            return false;
        }
        if (f[2] != commandBytes[0] || f[3] != commandBytes[1])
            return false;
        const int mv = (f[4] << 8) | f[5];
        if (!points.empty() && mv < points.back().first)
            return acceptOffline(out);
        out.hasVoltage = true;
        out.voltageMv = mv;
        return acceptBattery(out, fromVoltage(mv, points), f[6] == 0x03);
    });
}

// cloud2Step 的解析器接收完整帧并自行判断，参数为帧解析函数。
using FrameParser = std::function<bool(const Bytes& frame, TableReading& out)>;

inline TableStep cloud2Step(int command, FrameParser parse, int length = 52) {
    return ex(pad({0x06, 0xff, 0xbb, command, 0x00}, static_cast<size_t>(length)),
              [command, parse = std::move(parse)](const Bytes& f, unsigned, const TableReading&,
                                                   TableReading& out) {
                  if (f.size() < 8 || f[0] != 0x06 || f[1] != 0xff || f[2] != 0xbb ||
                      f[3] != command)
                      return false;
                  return parse(f, out);
              });
}

inline TableStep bragiStep(std::initializer_list<int> prefix, int target, int property,
                           ValueParser parse) {
    const Bytes prefixBytes = concat(prefix);
    const bool unnumbered = !prefixBytes.empty();
    Bytes request = prefixBytes;
    request.push_back(0x02);
    request.push_back(static_cast<unsigned char>(target));
    request.push_back(BRAGI_GET);
    request.push_back(static_cast<unsigned char>(property));
    request.push_back(0x00);
    request = pad(request, unnumbered ? 65 : 64);
    return ex(request, [target, parse = std::move(parse)](const Bytes& f, unsigned,
                                                          const TableReading& sofar,
                                                          TableReading& out) {
        if (f.size() < 6 || f[0] != 0x01 || f[2] != BRAGI_GET)
            return false;
        const unsigned expected = target == BRAGI_HEADSET ? 0x01 : 0x00;
        if (f[1] != expected)
            return f[3] == 0x05 ? acceptOffline(out) : false;
        if (f[3] == 0x05)
            return acceptOffline(out);
        if (f[3] != 0x00)
            return false;
        return parse(f[4] | (f[5] << 8), sofar, out);
    });
}

inline TableStep olhStep(int target, int property, ValueParser parse) {
    const int source = target - 0x08;
    return ex(pad({0x00, target, BRAGI_GET, property}, 65),
              [source, parse = std::move(parse)](const Bytes& f, unsigned, const TableReading& sofar,
                                                TableReading& out) {
                  if (f.size() < 5 || f[0] != source || f[1] != BRAGI_GET)
                      return false;
                  if (f[2] == 0x05)
                      return acceptOffline(out);
                  if (f[2] != 0x00)
                      return false;
                  return parse(f[3] | (f[4] << 8), sofar, out);
              });
}

inline TableStep alphaStep(int command, AlphaParser parse) {
    return ex(pad({0x21, 0xbb, command}, 31),
              [command, parse = std::move(parse)](const Bytes& f, unsigned, const TableReading& sofar,
                                                 TableReading& out) {
                  if (f.size() < 4 || f[0] != 0x21 || f[1] != 0xbb || f[2] != command)
                      return false;
                  return parse(f, sofar, out);
              });
}

inline bool parseAeroxBattery(const Bytes& f, unsigned, const TableReading&, TableReading& out) {
    if (f.size() < 2)
        return false;
    const int level = ((f[1] & 0x7f) - 1) * 5;
    if (level < 0 || level > 100)
        return acceptOffline(out);
    return acceptBattery(out, level, (f[1] & 0x80) != 0);
}

inline Bytes razerHeadsetRequest(int command, int domain = 0x80) {
    Bytes r = pad({0x02, 0x00, 0x60, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, domain, command}, 64);
    unsigned char checksum = 0;
    for (size_t i = 0; i < 62; ++i)
        checksum ^= r[i];
    r[62] = checksum;
    return r;
}

inline TableStep blackSharkV3Battery() {
    return ex(razerHeadsetRequest(0x21),
              [](const Bytes& f, unsigned, const TableReading&, TableReading& out) {
                  if (f.size() < 14 || f[0] != 0x02 || f[1] != 0x02 || f[2] != 0x60 ||
                      f[9] != 0x80 || f[10] != 0x21 || (f[11] != 0x01 && f[11] != 0x02) ||
                      f[12] != 0x01)
                      return false;
                  if (f[13] == 0 || f[13] > 100)
                      return acceptOffline(out);
                  return acceptCapacity(out, f[13]);
              });
}

inline TableStep razerMediaTekStep(int domain) {
    return ex(razerHeadsetRequest(0x21, domain),
              [domain](const Bytes& f, unsigned, const TableReading&, TableReading& out) {
                  if (f.size() < 14 || f[0] != 0x02 || (f[2] & 0xe0) != 0x60 ||
                      (f[9] != domain && f[9] != 0x80) || f[10] != 0x21 ||
                      (f[11] != 0x01 && f[11] != 0x02) || f[12] != 0x01)
                      return false;
                  if (f[13] == 0 || f[13] > 100)
                      return acceptOffline(out);
                  return acceptCapacity(out, f[13]);
              });
}

inline TableStep avneraStep(Bytes request, TableParse parse, int wait = 50, int tries = 5) {
    return feat(pad(request, 64), 0xff, 64, wait, tries, std::move(parse));
}

inline bool parseGskyBattery(const Bytes& f, unsigned, const TableReading&, TableReading& out) {
    const int o = (!f.empty() && f[0] == 0x05) ? 0 : (f.size() > 1 && f[1] == 0x05 ? 1 : -1);
    if (o < 0 || f.size() < static_cast<size_t>(o) + 9 || f[o + 1] != 0xa1 ||
        f[o + 2] != 0x01 || f[o + 3] != 0x0a || f[o + 5] != 0x8b)
        return false;
    const unsigned level = f[o + 8];
    if (level < 1 || level > 100)
        return false;
    return acceptCapacity(out, level);
}

inline bool parseMaonoBattery(const Bytes& f, unsigned, const TableReading&, TableReading& out) {
    int i = (f.size() > 0 && f[0] == 0xc4)
                ? 0
                : (f.size() > 1 && (f[0] == 0x4b || f[0] == 0x00) && f[1] == 0xc4 ? 1 : -1);
    if (i < 0 || f.size() < static_cast<size_t>(i) + 9)
        return false;
    const size_t base = static_cast<size_t>(i);
    const int length = f[base + 1] | (f[base + 2] << 8);
    if (length < 11 || f[base + 3] != 0x00 || (f[base + 4] != 0x03 && f[base + 4] != 0x04))
        return false;
    bool seenCell = false;
    bool hasCapacity = false;
    bool offline = false;
    bool charging = false;
    bool chargingSet = false;
    unsigned capacity = 0;
    const size_t end = std::min(f.size(), base + static_cast<size_t>(length));
    for (size_t k = base + 5; k + 3 < end; k += 4) {
        const int id = f[k] | (f[k + 1] << 8);
        if (id == 0x0042) {
            seenCell = true;
            if (f[k + 2] >= 1 && f[k + 2] <= 100) {
                hasCapacity = true;
                capacity = f[k + 2];
            } else {
                offline = true;
            }
        }
        if (id == 0x0049 && seenCell) {
            charging = f[k + 2] == 1;
            chargingSet = true;
        }
    }
    if (!seenCell)
        return true; // JS reading 仍为 null 的时候其调用方按帧处理，这里视为接受空帧
    if (offline)
        return acceptOffline(out);
    if (hasCapacity) {
        out.hasCapacity = true;
        out.capacity = capacity;
        if (chargingSet) {
            out.hasCharging = true;
            out.charging = charging;
        }
        return true;
    }
    if (chargingSet)
        return acceptCharging(out, charging);
    return true;
}

inline bool parseGenesisZircon(const Bytes& f, unsigned, const TableReading&, TableReading& out) {
    if (f.size() < 7 || f[3] != 0x48)
        return false;
    if (!f[4] && !f[5] && !f[6])
        return acceptOffline(out);
    const int mv = static_cast<int>(
        std::floor((static_cast<double>((f[5] << 8) | f[4]) * 990.0) / 240.0));
    static const VoltageCurve kGenesis = {{4200, 100}, {4100, 90}, {4000, 80}, {3900, 70},
                                          {3800, 60},  {3700, 50}, {3500, 40}, {3400, 30},
                                          {3200, 20}};
    unsigned capacity = 10;
    for (const auto& [threshold, percent] : kGenesis) {
        if (mv >= threshold) {
            capacity = static_cast<unsigned>(percent);
            break;
        }
    }
    return acceptBattery(out, capacity, f[6] != 0);
}

inline bool parseSmxBonobo(const Bytes& f, unsigned, const TableReading&, TableReading& out) {
    if (f.size() < 6 || f[2] != 0xfa || f[3] != 0x48)
        return false;
    const int raw = (f[5] << 8) | f[4];
    if (!raw)
        return false;
    out.hasCapacity = true;
    out.capacity = std::min(100.0, std::max(0.0, std::round(100.0 * (raw - 750) / 235.0)));
    return true;
}

inline bool parseMelgeekBattery(const Bytes& f, unsigned, const TableReading&, TableReading& out) {
    int o = -1;
    for (int candidate : {1, 0}) {
        if (f.size() < static_cast<size_t>(candidate) + 2)
            continue;
        if ((f[candidate] == 0x10 && f[candidate + 1] == 0x60) ||
            (f[candidate] == 0xf0 && f[candidate + 1] == 0xb0)) {
            o = candidate;
            break;
        }
    }
    if (o < 0 || f.size() < static_cast<size_t>(o) + 11)
        return false;
    const unsigned level = f[o + 10];
    if (level < 1 || level > 100)
        return false;
    const size_t base = static_cast<size_t>(o);
    const bool longReport = f[base + 2] > 19 && f.size() >= base + 17;
    const int current = longReport ? (f[base + 15] | (f[base + 16] << 8)) : 0;
    return acceptBattery(out, level, f[base + 9] == 8 || (current > 0 && current < 0x8000));
}

inline unsigned char eposCrc(const unsigned char* bytes, size_t count) {
    unsigned char crc = 0xff;
    for (size_t i = 0; i < count; ++i) {
        crc ^= bytes[i];
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc & 0x80) ? static_cast<unsigned char>(((crc << 1) ^ 0x07) & 0xff)
                               : static_cast<unsigned char>((crc << 1) & 0xff);
    }
    return crc;
}

inline bool parseEposBattery(const Bytes& f, unsigned, const TableReading&, TableReading& out) {
    if (f.size() < 19 || f[0] != 0x01 || f[1] != 0xeb || f[2] != 0xfe)
        return false;
    const int length = f[9] | (f[10] << 8);
    if (length < 4 || static_cast<size_t>(13 + length) > f.size() || f[13] != 0x12 ||
        f[14] != 0 || f[15] != 0x03 || f[16] != 0)
        return false;
    if (f[5] == 0x05 && f[6] == 0x30)
        return acceptOffline(out);
    if (length < 6 || f[7] != 4 || eposCrc(f.data() + 13, static_cast<size_t>(length)) != f[11] ||
        f[17] > 100)
        return false;
    return acceptCapacity(out, f[17]);
}

inline TableStep jabraStep(int destination) {
    return ex(pad({0x05, destination, 0x00, 0x5a, 0x46, 0x12, 0x02}, 64),
              [](const Bytes& f, unsigned, const TableReading&, TableReading& out) {
                  if (f.size() < 9 || f[0] != 0x05 || (f[4] >> 6) != 3 || f[3] != 0x5a)
                      return false;
                  if (f[5] == 0xfe) {
                      if (f[6] == 0xf3 || f[6] == 0xf4 || f[6] == 0xf5)
                          return acceptOffline(out);
                      return false;
                  }
                  if (f[8] < 1 || f[8] > 100)
                      return false;
                  return acceptBattery(out, f[8], (f[7] & 0x01) != 0);
              });
}

inline Bytes nuphyFuncRequest(int offset) {
    return {0x00, 0x55, 0x05, 0x00,
            static_cast<unsigned char>((1 + (offset & 0xff) + (offset >> 8)) & 0xff), 0x01,
            static_cast<unsigned char>(offset & 0xff),
            static_cast<unsigned char>((offset >> 8) & 0xff), 0x00};
}

inline int nuphyOffset(const TableReading& reading) {
    return static_cast<int>(reading.stateValue("_nuphyMode", 0.0)) * 64 + 32;
}

inline bool parseDareuTgBattery(const Bytes& f, unsigned, const TableReading&, TableReading& out) {
    const bool leadingZero = !f.empty() && (f[0] == 0x0a || (f[0] & 0x0f) == 0);
    Bytes g = (f.size() == 65 || leadingZero) ? Bytes(f.begin() + 1, f.end()) : f;
    if (g.size() < 9 || (g[0] & 0x0f) != 2 || g[2] != 0x07 || g[3] != 0x80)
        return false;
    if (g[7] > 100 || g[8] > 100)
        return false;
    const bool charging = g[6] == 1 || g[6] == 2;
    if (g[7] == 0) {
        if (charging)
            return acceptCharging(out, true);
        return acceptOffline(out);
    }
    return acceptBattery(out, g[7], charging);
}

inline Bytes akkoData(const Bytes& f) {
    if (!f.empty() && f[0] == 0x00)
        return Bytes(f.begin() + 1, f.end());
    return f;
}

inline bool parseAkkoBattery(const Bytes& f, unsigned, const TableReading&, TableReading& out) {
    const Bytes g = akkoData(f);
    if (g.size() < 3 || g[0] != 1)
        return false;
    if (g[2] != 0)
        return acceptOffline(out);
    if (g[1] < 1 || g[1] > 100)
        return false;
    return acceptBattery(out, g[1], false);
}

inline bool parseAkkoMode(const Bytes& f, unsigned, const TableReading&, TableReading&) {
    const Bytes g = akkoData(f);
    return g.size() >= 2 && g[0] == 0xaa && g[1] == 0x55;
}

inline bool parseCetraOpenLevel(const Bytes& f, unsigned, const TableReading&, TableReading& out) {
    if (f.size() < 8 || f[0] != 0xcc)
        return false;
    if (f[1] == 0xff && f[2] == 0xaa)
        return acceptOffline(out);
    if (f[1] != 0x12 || f[2] != 0x12)
        return false;
    unsigned capacity = 101;
    bool any = false;
    for (unsigned value : {f[5], f[6]}) {
        if (value >= 1 && value <= 100) {
            any = true;
            capacity = std::min(capacity, value);
        }
    }
    if (!any)
        return acceptOffline(out);
    return acceptCapacity(out, capacity);
}

inline bool atkEvisionReply(const Bytes& f, int code) {
    return f.size() >= 10 && f[0] == 0xaa && f[5] == code && f[6] == 0;
}

inline bool parseAtkEvisionStart(const Bytes& f, unsigned, const TableReading&, TableReading& out) {
    if (!atkEvisionReply(f, 0x01))
        return false;
    if (f[2] == 0xff)
        return acceptOffline(out);
    return true;
}

inline bool parseAtkEvisionPower(const Bytes& f, unsigned, const TableReading&, TableReading& out) {
    if (!atkEvisionReply(f, 0x02))
        return false;
    if (f[2] == 0xff)
        return acceptOffline(out);
    const bool charging = f[9] == 2;
    if (f[8] == 0 && !charging)
        return acceptOffline(out);
    if (f[8] == 0)
        return acceptCharging(out, charging);
    return acceptBattery(out, std::min<unsigned>(f[8], 100), charging);
}

inline bool pmoReply(const Bytes& f, int command) {
    return f.size() >= 9 && f[0] == 0xaa && f[1] == command && f[7] == 0x55;
}

inline std::vector<TableStep> pmoSteps() {
    std::vector<TableStep> steps;
    steps.push_back(exPad({0x00, 0xaa, 0x10, 0, 0, 0}, 33,
                          [](const Bytes& f, unsigned, const TableReading&, TableReading& out) {
                              return pmoReply(f, 0x10) && acceptEmpty(out);
                          }));
    steps.push_back(exPad({0x00, 0xaa, 0x30, 0, 0, 0x18}, 33,
                          [](const Bytes& f, unsigned, const TableReading&, TableReading& out) {
                              if (!pmoReply(f, 0x30) || f[8] < 1)
                                  return false;
                              return acceptBattery(out, std::min<unsigned>(f[8], 100),
                                                   f.size() > 9 && f[9] > 0);
                          }));
    steps.push_back(silent(pad({0x00, 0xaa, 0x11, 0, 0, 0}, 33), 30,
                           [](const Bytes&, unsigned, const TableReading&, TableReading&) {
                               return false;
                           }));
    return steps;
}

inline bool parseNuphyBattery(const Bytes& f, int offset, unsigned productId, TableReading& out) {
    const bool refused = productId == 0x2620 && f.size() >= 3 && f[0] == 0xaa && f[1] == 0x05 &&
                         f[2] == 0xff;
    if (refused) {
        return acceptFailed(out, L"keyboard gives no battery level over its 2.4 GHz dongle");
    }
    if (f.size() < 9 || f[0] != 0xaa || f[1] != 0x05 || f[2] != 0 || f[4] != 1 ||
        f[5] != (offset & 0xff) || f[6] != ((offset >> 8) & 0xff) || f[7] != 0)
        return false;
    unsigned sum = 0;
    for (size_t i = 4; i < f.size(); ++i)
        sum += f[i];
    if ((sum & 0xff) != f[3])
        return false;
    const unsigned level = f[8] & 0x7f;
    if (level < 1 || level > 100)
        return false;
    return acceptBattery(out, level, (f[8] & 0x80) != 0);
}

// ---- 后段辅助（300-540 行） ----

inline bool hecateBattery(const Bytes& f, int report, TableReading& out) {
    if (f.size() < 8 || f[0] != report || f[1] != 0x35 || f[2] != 0xbb || f[3] < 3 || f[4] != 0)
        return false;
    if (report == 0xd0 && f[5] != 1)
        return acceptOffline(out);
    const unsigned level = f[6] % 101;
    if (level < 1)
        return false;
    if (f[3] >= 4)
        return acceptBattery(out, level, f[7] % 3 == 1);
    return acceptCapacity(out, level);
}

inline bool napeLinked(const Bytes& f) {
    if (f.size() < 17 || f[0] != 0xb2)
        return false;
    for (int o : {2, 7, 12}) {
        const unsigned word = (f[static_cast<size_t>(o) + 3] << 8) |
                              f[static_cast<size_t>(o) + 2];
        if (word == 0x0440 && f[static_cast<size_t>(o) + 4] == 1)
            return true;
    }
    return false;
}

inline TableStep hyperxCoreStep() {
    return avneraStep(
        {0xff, 0x07, 0x00, 0xfd, 0x04, 0x0c, 0xf1, 0x02, 0x01, 0x04, 0xf0, 0x0c},
        [](const Bytes& f, unsigned, const TableReading&, TableReading& out) {
            if (f.size() < 13 || f[0] != 0xff || f[1] != 0x12 || f[3] != 0xfe)
                return false;
            const int mv = f[11] | (f[12] << 8);
            if (mv < MV_MIN || mv > MV_MAX)
                return mv == 0 ? acceptOffline(out) : false;
            out.hasVoltage = true;
            out.voltageMv = mv;
            return acceptBattery(out, fromVoltage(mv, CLOUD_FLIGHT_CURVE), f[9] == 0x05);
        },
        20, 8);
}

inline bool parseMchoseStatus(const Bytes& f, unsigned, const TableReading&, TableReading& out) {
    if (f.size() < 4 || f[0] != 0x55)
        return false;
    if (f[1] == 0x0a)
        return acceptOffline(out);
    if (f[1] != 0x65)
        return false;
    if (f[3] == 26)
        return acceptOffline(out);
    if (f[3] < 2 || f[3] > 4)
        return false;
    return acceptBattery(out, clampPercent(f[2]), f[3] == 3);
}

inline TableParse slipstreamV2(int endpoint) {
    return [endpoint](const Bytes& f, unsigned, const TableReading& sofar, TableReading& out) {
        if (f.size() < 7 || f[0] != endpoint || f[2] != 0x01 || f[3] != 0x02)
            return false;
        if (f[4] != 0x00)
            return acceptOffline(out);
        return parseBragiBatteryValue(f[5] | (f[6] << 8), sofar, out);
    };
}

inline TableStep blackSharkV3xStep(int command, ValueParser parse) {
    Bytes request = pad({0x07, 0x00, 0x03, 0x00, 0x00, 0x00, 0x02, 0x07, command}, 64);
    unsigned char checksum = 0;
    for (size_t i = 3; i < 61; ++i)
        checksum ^= request[i];
    request[62] = checksum;
    return feat(std::move(request), 0x07, 64, 50, 4,
                [command, parse = std::move(parse)](const Bytes& f, unsigned,
                                                    const TableReading& sofar, TableReading& out) {
                    if (f.size() < 63 || f[0] != 0x07 || f[1] != 0x02 || f[2] != 0x03 ||
                        f[7] != 0x07 || f[8] != command)
                        return false;
                    unsigned char expect = 0;
                    for (size_t i = 3; i < 61; ++i)
                        expect ^= f[i];
                    if (f[62] != expect)
                        return false;
                    return parse(f[10], sofar, out);
                });
}

inline bool parseStrixGo(const Bytes& f, unsigned, const TableReading&, TableReading& out) {
    if (f.size() < 13 || f[0] != 0xff)
        return false;
    if (f[1] == 0x00)
        return acceptOffline(out);
    if (f[1] != 0x1b)
        return false;
    const bool charging = f[9] == 0x0a;
    const int raw = f[11] | (f[12] << 8);
    if (raw < MV_MIN || raw > MV_MAX)
        return raw == 0 ? acceptOffline(out) : false;
    const int mv = raw - (charging ? 160 : 0);
    const double capacity = mv >= 4100 ? 100 : mv >= 3800 ? 75 : mv >= 3700 ? 50 : mv >= 3500 ? 25 : 10;
    out.hasVoltage = true;
    out.voltageMv = mv;
    return acceptBattery(out, capacity, charging);
}

inline std::vector<TableStep> hyperxAlpha2Steps() {
    std::vector<TableStep> steps;
    steps.push_back(exPad({0x52, 0x01}, 64,
                          [](const Bytes& f, unsigned, const TableReading&, TableReading& out) {
                              if (f.size() < 3 || f[0] != 0x53 || f[1] != 0x01)
                                  return false;
                              return f[2] ? true : acceptOffline(out);
                          }));
    steps.push_back(exPad({0x50, 0x02}, 64,
                          [](const Bytes& f, unsigned, const TableReading&, TableReading& out) {
                              if (f.size() < 4 || f[0] != 0x51 || f[1] != 0x02 || f[2] < 1 ||
                                  f[2] > 100)
                                  return false;
                              return acceptBattery(out, f[2], f[3] == 1);
                          }));
    return steps;
}

inline bool parseAsusKeyboard(const Bytes& f, int levelAt, TableReading& out) {
    if (f.size() >= 2 && f[0] == 0xff && f[1] == 0xaa)
        return acceptOffline(out);
    if (f.size() >= 7 && f[0] == 0x12 && f[5] == 0xff && f[6] == 0xaa)
        return acceptOffline(out);
    const int minimum = std::max(9, levelAt + 1);
    if (f.size() < static_cast<size_t>(minimum) || f[0] != 0x12 || f[1] != 0x01)
        return false;
    if (f[levelAt] < 1 || f[levelAt] > 100)
        return false;
    return acceptBattery(out, f[levelAt], f[8] == 1);
}

inline Bytes lofreeFrame(int command) {
    Bytes f(17, 0);
    f[0] = 0x08;
    f[1] = static_cast<unsigned char>(command);
    f[5] = 0x80;
    unsigned sum = 0;
    for (unsigned char b : f)
        sum += b;
    f[16] = static_cast<unsigned char>((0x55 - sum) & 0xff);
    return f;
}

inline std::vector<TableStep> lofreeSteps() {
    std::vector<TableStep> steps;
    steps.push_back(ex(lofreeFrame(0x03),
                       [](const Bytes& f, unsigned, const TableReading&, TableReading& out) {
                           if (f.size() < 7 || f[0] != 0x08 || f[1] != 0x03)
                               return false;
                           return f[6] == 1 ? true : acceptOffline(out);
                       }));
    steps.push_back(ex(lofreeFrame(0x04),
                       [](const Bytes& f, unsigned, const TableReading&, TableReading& out) {
                           if (f.size() < 8 || f[0] != 0x08 || f[1] != 0x04 || f[6] < 1 ||
                               f[6] > 100)
                               return false;
                           return acceptBattery(out, f[6], f[7] != 0);
                       }));
    return steps;
}

inline Bytes nordicRequest(int type, int last) {
    Bytes request = pad({0x00, type, 0x00, 0x81, 0x01}, 64);
    request.push_back(static_cast<unsigned char>(last & 0xff));
    return request;
}

inline bool nordicBattery(const Bytes& f, TableReading& out) {
    if (f.size() < 64 || (f[0] & 0x3f) != 0x01 || f[3] != 0x01)
        return false;
    unsigned sum = 0;
    for (size_t i = 0; i < 64; ++i)
        sum += f[i];
    if ((sum & 0xff) != 0xa1)
        return false;
    const unsigned level = (f[6] == 0x15 && f[7] == 0x19) ? f[11] : f[6];
    if (level < 1 || level > 100)
        return false;
    return acceptCapacity(out, level);
}

inline TableParse aerox3Gen2(int opcode) {
    return [opcode](const Bytes& f, unsigned, const TableReading&, TableReading& out) {
        if (f.size() < 3 || f[0] != opcode || f[2] == 0xff || f[2] > 100)
            return false;
        if (f[2] == 0)
            return acceptOffline(out);
        return acceptBattery(out, f[2], f[1] == 1);
    };
}

inline TableStep vaxeeStep(int command, ValueParser parse) {
    return feat(pad({0x0e, 0xa5, command, 0x01, 0x01}, 64), 0x0e, 64, 100, 3,
                [command, parse = std::move(parse)](const Bytes& f, unsigned,
                                                    const TableReading& sofar, TableReading& out) {
                    if (f.size() < 6 || f[0] != 0x0e || f[1] != 0xa5 || f[2] != command)
                        return false;
                    return parse(f[5], sofar, out);
                });
}

inline TableStep ninjutsoStep(int command, ValueParser parse) {
    return feat(pad({0x06, command, 0x00, 0x00, 0x01}, 16), 0x06, 16, 30, 4,
                [command, parse = std::move(parse)](const Bytes& f, unsigned,
                                                    const TableReading& sofar, TableReading& out) {
                    if (f.size() < 9 || f[0] != 0x06 || f[1] != command)
                        return false;
                    return parse(f[8], sofar, out);
                });
}

inline std::vector<TableStep> ninjutsoSteps() {
    std::vector<TableStep> steps;
    steps.push_back(ninjutsoStep(0x12, [](double v, const TableReading&, TableReading& out) {
        if (v < 1 || v > 100)
            return false;
        return acceptCapacity(out, v);
    }));
    steps.push_back(ninjutsoStep(0x11, [](double v, const TableReading&, TableReading& out) {
        return acceptCharging(out, v != 0);
    }));
    return steps;
}

inline TableStep ninjutsoOnlineStep() {
    return ninjutsoStep(0x13, [](double v, const TableReading&, TableReading& out) {
        return v == 1 ? true : acceptOffline(out);
    });
}

inline Bytes deluxRequest() {
    static unsigned sequence = 0;
    sequence = (sequence + 1) & 0xff;
    return pad({0x0c, 0x01, 0x20, 0x00, static_cast<int>(sequence)}, 33);
}

inline TableStep vgnKingStep() {
    return ex(pad({0x20, 0x11, 0x00, 0x28, 0x01, 0x00, 0x01, 0x00, 0x08}, 64),
              [](const Bytes& f, unsigned, const TableReading&, TableReading& out) {
                  if (f.size() < 18 || f[0] != 0x20 || f[8] != 0x08 || f[17] < 1 || f[17] > 100)
                      return false;
                  return acceptCapacity(out, f[17]);
              });
}

inline TableStep evgaX20Battery(int device) {
    return feat(pad({0x00, 0x00, 0x00, device, 0x02, 0x00, 0x83}, 65), 0x00, 65, 20, 10,
                [](const Bytes& f, unsigned, const TableReading&, TableReading& out) {
                    if (f.size() < 9)
                        return false;
                    if (f[1] == 0xa4)
                        return acceptOffline(out);
                    if (f[1] != 0xa1 || f[8] < 1 || f[8] > 100)
                        return false;
                    return acceptBattery(out, f[8], f[7] == 1);
                });
}

inline TableStep pulsarFusion2Step(int reg, ValueParser parse) {
    Bytes request(65, 0);
    request[2] = 0x08;
    request[3] = static_cast<unsigned char>(reg);
    request[4] = 0x01;
    unsigned sum = 0;
    for (size_t i = 1; i < 63; ++i)
        sum += request[i];
    request[63] = static_cast<unsigned char>(sum & 0xff);
    request[64] = static_cast<unsigned char>((sum >> 8) & 0xff);
    return feat(std::move(request), 0x00, 65, 20, 50,
                [reg, parse = std::move(parse)](const Bytes& f, unsigned, const TableReading& sofar,
                                                TableReading& out) {
                    if (f.size() < 8 || f[2] != 0x08 || f[3] != reg)
                        return false;
                    if (f[1] == 0x05)
                        return acceptOffline(out);
                    if (f[1] != 0x01)
                        return false;
                    return parse(f[7], sofar, out);
                });
}

inline TableEntry hecateEntry(const wchar_t* name, std::initializer_list<unsigned> productIds,
                              int report, const wchar_t* queryPattern,
                              const wchar_t* wakePattern,
                              const wchar_t* family = L"HECATE G5 Max", bool wiredFlag = false) {
    TableBuilder builder(name, L"headset", 0x35bb, productIds);
    builder.family(family).wired(wiredFlag).chan({ch(-1, -1, -1, queryPattern), ch(0xff02, 0x02)});
    builder.steps({ex({report, 0x35, 0xbb, 0x01, 0x00},
                      [report](const Bytes& f, unsigned, const TableReading&, TableReading& part) {
                          return hecateBattery(f, report, part);
                      })});
    builder.wake({0xed, 0x01}, wakePattern, 200);
    return std::move(builder);
}

inline std::vector<TableEntry> asusMouseEntries() {
    struct AsusMouseModel {
        int wireless;
        int cable;
        const wchar_t* name;
        int interface;
        bool quarters;
    };
    static const AsusMouseModel kModels[] = {
        {0x1a1a, 0x1a18, L"ROG Chakram X", 0, false},
        {0x18e5, 0x18e3, L"ROG Chakram", 0, true},
        {0x197f, 0x197d, L"ROG Gladius III Wireless", 0, false},
        {-1, 0x1a70, L"ROG Gladius III AimPoint", 0, false},
        {0x1b0c, 0x1b0a, L"ROG Gladius III AimPoint EVA-02", 0, false},
        {0x1a94, 0x1a92, L"ROG Harpe Ace Aim Lab Edition", 0, false},
        {-1, 0x1b67, L"ROG Harpe Ace Extreme", 0, false},
        {-1, 0x1b63, L"ROG Harpe Ace Mini", 0, false},
        {-1, 0x1c69, L"ROG Harpe II Ace", 0, false},
        {-1, 0x1b16, L"ROG Keris II Ace", 0, false},
        {-1, 0x1c0c, L"ROG Keris II Origin", 0, false},
        {-1, 0x1d4c, L"ROG Keris II Origin", 0, false},
        {0x1a68, 0x1a66, L"ROG Keris Wireless AimPoint", 0, false},
        {0x1a24, -1, L"ASUS MD200", 2, false},
        {0x1cd3, 0x1cd5, L"ProArt MD301", 3, false},
        {0x1979, 0x1977, L"ROG Spatha X", 0, false},
        {0x19f4, -1, L"TUF Gaming M4 Wireless", 0, false},
        {0x1a8d, -1, L"TX Gaming Mouse", 0, false},
        {0x1af5, 0x1af3, L"TX Gaming Mouse Mini", 0, false},
        {0x1c57, 0x1c56, L"TUF Gaming Mini Miku Edition", 0, false},
    };
    std::vector<TableEntry> entries;
    for (const auto& model : kModels) {
        const std::vector<ChannelRule> rules = {ch(0xff01, -1, model.interface),
                                                ch(-1, -1, model.interface)};
        const TableParse parse = model.quarters ? TableParse(parseAsusMouseQuarters)
                                                : TableParse(parseAsusMouse);
        if (model.wireless >= 0) {
            std::wstring name = L"ASUS ";
            name += model.name;
            TableBuilder builder(name.c_str(), L"mouse", 0x0b05,
                                 {static_cast<unsigned>(model.wireless)});
            builder.chan({rules[0], rules[1]});
            builder.steps({ex(pad({0x00, 0x12, 0x07}, 65), parse)});
            entries.push_back(std::move(builder));
        }
        if (model.cable >= 0) {
            std::wstring name = L"ASUS ";
            name += model.name;
            name += L" (cable)";
            TableBuilder builder(name.c_str(), L"mouse", 0x0b05,
                                 {static_cast<unsigned>(model.cable)});
            builder.wired();
            if (model.wireless < 0) {
                builder.family(model.name == std::wstring(L"ROG Harpe II Ace")
                                   ? L"ASUS ROG Harpe II Ace"
                                   : L"ASUS ROG OMNI receiver");
            }
            builder.chan({rules[0], rules[1]});
            builder.steps({ex(pad({0x00, 0x12, 0x07}, 65), parse)});
            entries.push_back(std::move(builder));
        }
    }
    entries.push_back(
        TableBuilder(L"ASUS ROG Strix Impact II Wireless", L"mouse", 0x0b05, {0x1949})
            .chan({ch(0xff01, -1, 0), ch(-1, -1, 0)})
            .steps({ex(pad({0x00, 0x12, 0x07}, 65), parseAsusMouseQuarters)}));
    entries.push_back(
        TableBuilder(L"ASUS ROG Harpe II Ace (receiver)", L"mouse", 0x0b05, {0x1ad0})
            .family(L"ASUS ROG Harpe II Ace")
            .chan({ch(0xff01)})
            .steps({ex(pad({0x03, 0x12, 0x07}, 64), parseAsusMouse)}));
    return entries;
}

} // namespace system_monitor::battery_hid::table_helpers
