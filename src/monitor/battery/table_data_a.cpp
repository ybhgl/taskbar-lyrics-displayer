#include "monitor/battery/table_data.h"
#include "monitor/battery/table_helpers.h"

#include <initializer_list>

namespace system_monitor::battery_hid {
namespace {

using namespace table_helpers;

#define PARSE [](const Bytes& f, unsigned pid, const TableReading& now, TableReading& part) -> bool

Bytes sonixAulaRequest() {
    Bytes request(33, 0);
    request[1] = 0x20;
    request[2] = 0x01;
    request[32] = 0x21;
    return request;
}

bool parseSonixAulaLevel(const Bytes& f, TableReading& part) {
    if (f.size() < 4 || f[0] != 0x20 || f[1] != 0x01 || f[2] != 0x00 || f[3] < 1 || f[3] > 100)
        return false;
    return acceptCapacity(part, f[3]);
}

bool parseSonixAaazFallback(const Bytes& f, bool chargeOnTwo, TableReading& part) {
    const size_t o = (f.size() >= 2 && f[0] == 0x00 && f[1] == 0x55) ? 1 : 0;
    if (f.size() < o + 27 || f[o] != 0x55 || f[o + 1] != 0x10 || f[o + 3] != 0 ||
        f[o + 4] != 0)
        return false;
    const unsigned level = f[o + 25];
    if (level < 1 || level > 100)
        return false;
    const unsigned charging = f[o + 26];
    return acceptBattery(part, level, charging == 0x01 || (chargeOnTwo && charging == 0x02));
}

void appendTableDataA(std::vector<TableEntry>& entries) {
    entries.push_back(
        TableBuilder(L"SteelSeries Arctis 1", L"headset", STEELSERIES,
                     {0x12b3, 0x12b6, 0x12d5, 0x12d7})
            .chan({ch(0xff43, 0x0202, 3)})
            .steps({ex({0x06, 0x12}, PARSE {
                if (f.size() < 4)
                    return false;
                if (f[2] == 0x01)
                    return acceptOffline(part);
                return acceptCapacity(part, clampPercent(f[3]));
            })}));
    entries.push_back(
        TableBuilder(L"SteelSeries Arctis 7", L"headset", STEELSERIES,
                     {0x1252, 0x1260, 0x1280, 0x12ad})
            .chan({ch(0xff43, 0x0202, 5)})
            .steps({ex({0x06, 0x18}, PARSE {
                if (f.size() < 3)
                    return false;
                return acceptCapacity(part, clampPercent(f[2]));
            })}));
    entries.push_back(
        TableBuilder(L"SteelSeries Arctis 7+", L"headset", STEELSERIES, {0x220e, 0x2212, 0x2216, 0x2236})
            .chan({ch(0xffc0, 0x01, 3)})
            .steps({ex({0x00, 0xb0}, PARSE {
                if (f.size() < 4)
                    return false;
                if (f[1] == 0x01)
                    return acceptOffline(part);
                return acceptBattery(part, scaleValue(f[2], 0, 4), f[3] == 0x01);
            })}));
    entries.push_back(
        TableBuilder(L"SteelSeries Arctis 9", L"headset", STEELSERIES, {0x12c2, 0x12c4})
            .chan({ch(-1, -1, 0)})
            .steps({ex({0x00, 0x20}, PARSE {
                if (f.size() < 5)
                    return false;
                if (f[4] == 0xff)
                    return acceptOffline(part);
                return acceptBattery(part, scaleValue(f[3], 0x64, 0x9a), f[4] == 0x01);
            })}));
    entries.push_back(
        TableBuilder(L"SteelSeries Arctis Nova 3P/5", L"headset", STEELSERIES,
                     {0x2269, 0x226d, 0x2232, 0x2253, 0x2255, 0x2264})
            .chan({ch(0xffc0, 0x01, 3)})
            .steps({ex({0x00, 0xb0}, parseNovaWireless)}));
    entries.push_back(
        TableBuilder(L"SteelSeries Arctis Nova 7", L"headset", STEELSERIES,
                     {0x2202, 0x2206, 0x223a, 0x2258, 0x227a, 0x227e, 0x229e, 0x22a1, 0x22a4,
                      0x22a5, 0x22a9, 0x22ad, 0x220a, 0x22a7, 0x2298})
            .chan({ch(0xffc0, 0x01, 3)})
            .steps({ex({0x00, 0xb0}, parseNova7)}));
    entries.push_back(
        TableBuilder(L"SteelSeries Arctis Nova Pro Wireless", L"headset", STEELSERIES,
                     {0x12e0, 0x12e5, 0x225d})
            .chan({ch(0xffc0, 0x01, 4), ch(0xffc0, -1, 4)})
            .steps({ex({0x06, 0xb0}, PARSE {
                if (f.size() < 16 || f[0] != 0x06 || f[1] != 0xb0)
                    return false;
                if (f[15] == 0x01)
                    return acceptOffline(part);
                if (f[6] > 8)
                    return false;
                return acceptBattery(part, scaleValue(f[6], 0, 8), f[15] == 0x02);
            })}));
    entries.push_back(
        TableBuilder(L"HyperX Cloud Alpha Wireless", L"headset", HP, {0x098d})
            .steps({alphaStep(0x03, [](const Bytes& f, const TableReading&, TableReading& part) {
                        if (f.size() >= 4 && f[3] == 0x01)
                            return acceptOffline(part);
                        return true;
                    }),
                    alphaStep(0x0c, [](const Bytes& f, const TableReading&, TableReading& part) {
                        return f.size() >= 4 && acceptCharging(part, f[3] == 0x01);
                    }),
                    alphaStep(0x0b, [](const Bytes& f, const TableReading& now, TableReading& part) {
                        if (f.size() >= 4 && f[3] > 0)
                            return acceptCapacity(part, clampPercent(f[3]));
                        if (now.hasCharging && now.charging)
                            return true;
                        return acceptOffline(part);
                    })}));
    const TableParse cloudFlightParse = PARSE {
        (void)pid;
        (void)now;
        if (f.size() != 15 && f.size() != 20)
            return false;
        const int mv = (f[3] << 8) | f[4];
        part.hasVoltage = true;
        part.voltageMv = mv;
        return acceptBattery(part, fromVoltage(mv, CLOUD_FLIGHT_CURVE),
                             mv > CLOUD_FLIGHT_CHARGING_MV);
    };
    entries.push_back(TableBuilder(L"HyperX Cloud Flight", L"headset", KINGSTON,
                                   {0x16c4, 0x1723, 0x1749})
                          .steps({exPad({0x21, 0xff, 0x05}, 20, cloudFlightParse)}));
    entries.push_back(TableBuilder(L"HyperX Cloud Flight (HP)", L"headset", HP, {0x0e90})
                          .steps({exPad({0x21, 0xff, 0x05}, 20, cloudFlightParse)}));
    entries.push_back(
        TableBuilder(L"HyperX Cloud Flight S", L"headset", KINGSTON, {0x16ea, 0x16eb, 0x1718, 0x0b92})
            .chan({ch(0xff13, 0x01)})
            .steps({exPad({0x06, 0x00, 0x02, 0x00, 0x9a, 0x00, 0x00, 0x68, 0x4a, 0x8e, 0x0a, 0x00,
                           0x00, 0x00, 0xbb, 0x02},
                          62, PARSE {
                              (void)pid;
                              (void)now;
                              if (f.size() < 8 || f[0] == 0x0a || f[2] != 0xbb || f[3] != 0x02)
                                  return false;
                              if (f[7] == 0 || f[7] > 100)
                                  return acceptOffline(part);
                              return acceptCapacity(part, f[7]);
                          })}));
    entries.push_back(
        TableBuilder(L"HyperX Cloud III Wireless", L"headset", HP, {0x05b7, 0x0c9d, 0x0fcc})
            .chan({ch(0xff13, 0x01)})
            .steps({exPad({0x66, 0x89}, 52, PARSE {
                (void)pid;
                (void)now;
                if (f.size() < 5 || f[0] != 0x66 || f[1] != 0x89)
                    return false;
                if (f[4] > 100)
                    return acceptOffline(part);
                return acceptCapacity(part, f[4]);
            })}));
    entries.push_back(
        TableBuilder(L"HyperX Cloud II Core Wireless", L"headset", HP, {0x0995, 0x0795, 0x069f})
            .steps({exPad({0x66, 0x89}, 52, PARSE {
                (void)pid;
                (void)now;
                if (f.size() < 5 || f[0] != 0x66 || f[1] != 0x89)
                    return false;
                if (f[4] > 100)
                    return acceptOffline(part);
                return acceptCapacity(part, f[4]);
            })}));
    entries.push_back(
        TableBuilder(L"HyperX Cloud III S Wireless", L"headset", HP, {0x06be, 0x02cc})
            .chan({ch(0x01c0, 0x01)})
            .steps({exPad({0x0c, 0x02, 0x03, 0x01, 0x00, 0x06}, 52, PARSE {
                (void)pid;
                (void)now;
                if (f.size() < 7 || f[0] != 0x0c || f[5] != 0x06)
                    return false;
                if (f[6] > 100)
                    return acceptOffline(part);
                return acceptCapacity(part, f[6]);
            })}));
    entries.push_back(
        TableBuilder(L"HyperX Cloud II Wireless", L"headset", HP, {0x0696})
            .chan({ch(0xff90, 0x0303, 0)})
            .steps({cloud2Step(0x02, [](const Bytes& f, TableReading& part) {
                        return acceptCapacity(part, clampPercent(f[7]));
                    }),
                    cloud2Step(0x03, [](const Bytes& f, TableReading& part) {
                        return acceptCharging(part, f[4] == 1);
                    })}));
    entries.push_back(
        TableBuilder(L"HyperX Cloud II Wireless (HP)", L"headset", HP, {0x018b})
            .chan({ch(0xff90, 0x0303)})
            .steps({cloud2Step(0x02, [](const Bytes& f, TableReading& part) {
                        return acceptCapacity(part, clampPercent(f[7]));
                    }, 20),
                    cloud2Step(0x03, [](const Bytes& f, TableReading& part) {
                        return acceptCharging(part, f[4] == 1);
                    }, 20)}));
    entries.push_back(
        TableBuilder(L"HyperX Cloud Flight 2 Wireless", L"headset", HP, {0x0ac1})
            .chan({ch(0xff90, 0xff00)})
            .steps({ex({0x50, 0x02}, PARSE {
                (void)pid;
                (void)now;
                if (f.size() >= 4 && f[0] == 0x51 && f[1] == 0x02 && f[2] >= 1 && f[2] <= 100)
                    return acceptBattery(part, f[2], f[3] == 1);
                if (f.size() >= 4 && f[0] == 0xfb && f[1] == 0x13 && f[3] >= 1 && f[3] <= 100)
                    return acceptCapacity(part, f[3]);
                return false;
            })}));
    entries.push_back(
        TableBuilder(L"HyperX Cloud Stinger 2 Wireless", L"headset", HP, {0x0d93})
            .chan({ch(0xff90, 0x0303)})
            .steps({cloud2Step(0x02, [](const Bytes& f, TableReading& part) {
                        return acceptCapacity(part, clampPercent(f[7]));
                    }, 20),
                    cloud2Step(0x03, [](const Bytes& f, TableReading& part) {
                        return acceptCharging(part, f[4] == 1);
                    }, 20)}));
    entries.push_back(
        TableBuilder(L"Corsair Void Wireless v2, HS80 MAX, Virtuoso MAX", L"headset", 0x1b1c,
                     {0x2a08, 0x0a97, 0x2a02, 0x2a03, 0x2a0f, 0x2a0c, 0x2a05, 0x2a12})
            .family(L"Corsair Void Wireless v2")
            .chan({ch(0xff42, 0x01)})
            .steps({bragiStep({}, BRAGI_RECEIVER, 0x13, parseEmptyValue),
                    bragiStep({}, BRAGI_RECEIVER, 0x12, parseEmptyValue),
                    bragiStep({}, BRAGI_HEADSET, 0x12, parseEmptyValue),
                    bragiStep({}, BRAGI_HEADSET, 0x0f, parseBragiBatteryValue)}));
    entries.push_back(
        TableBuilder(L"Corsair Slipstream receiver", L"mouse", 0x1b1c,
                     {0x1bdc, 0x1b7f, 0x1ba6, 0x1b81, 0x1b66, 0x1b65, 0x2b00, 0x1b94})
            .family(L"Corsair wireless mice")
            .chan({ch(0xff42)})
            .steps({olhStep(BRAGI_HEADSET, 0x0f, parseBragiBatteryValue)})
            .fallback({bragiStep({0x00}, BRAGI_RECEIVER, 0x12, parseEmptyValue),
                       bragiStep({0x00}, BRAGI_HEADSET, 0x0f, parseBragiBatteryValue)}));
    entries.push_back(
        TableBuilder(L"Corsair K65 PLUS Wireless (dongle)", L"keyboard", 0x1b1c, {0x2b07})
            .family(L"Corsair wireless keyboards")
            .chan({ch(0xff42, 0x01)})
            .steps({olhStep(BRAGI_HEADSET, 0x0f, parseBragiBatteryValue)}));
    entries.push_back(
        TableBuilder(L"Corsair wireless mice (cable)", L"mouse", 0x1b1c,
                     {0x1bb5, 0x1bd6, 0x1b80, 0x1b7e, 0x1b4c, 0x1b5e, 0x1bb8, 0x1bdb, 0x2b22,
                      0x1bf1, 0x2b08, 0x1bf2, 0x1bb2, 0x2b32, 0x2b2e, 0x1b98})
            .family(L"Corsair wireless mice")
            .wired()
            .chan({ch(0xff42, 0x01)})
            .steps({olhStep(BRAGI_RECEIVER, 0x0f, parseBragiBatteryValue)})
            .fallback({bragiStep({0x00}, BRAGI_RECEIVER, 0x0f, parseBragiBatteryValue)}));
    entries.push_back(
        TableBuilder(L"Corsair NIGHTSWORD v2 (cable)", L"mouse", 0x1b1c, {0x2b1c})
            .family(L"Corsair wireless mice")
            .wired()
            .chan({ch(0xff42, 0x01)})
            .steps({ex(pad({0x00, 0x00, 0x01, 0x01, 0x02, 0x0f}, 65), slipstreamV2(0x00))}));
    entries.push_back(
        TableBuilder(L"Corsair wireless keyboards (cable)", L"keyboard", 0x1b1c,
                     {0x2b02, 0x2b10, 0x2b11, 0x2b23, 0x1bab, 0x1bb6, 0x2b04})
            .family(L"Corsair wireless keyboards")
            .wired()
            .chan({ch(0xff42, 0x01)})
            .steps({olhStep(BRAGI_RECEIVER, 0x0f, parseBragiBatteryValue)})
            .fallback({bragiStep({0x00}, BRAGI_RECEIVER, 0x0f, parseBragiBatteryValue)}));
    entries.push_back(
        TableBuilder(L"Corsair Virtuoso SE and XT", L"headset", 0x1b1c,
                     {0x0a3e, 0x0a3d, 0x0a40, 0x0a64, 0x0a6b, 0x0a3f})
            .family(L"Corsair HS80 RGB, Virtuoso XT")
            .chan({ch(0xff42, 0x01)})
            .steps({bragiStep({}, BRAGI_HEADSET, 0x0f, parseBragiBatteryValue)}));
    entries.push_back(
        TableBuilder(L"Corsair Void and Virtuoso", L"headset", 0x1b1c,
                     {0x1b1c, 0x1b27, 0x0a14, 0x0a16, 0x0a17, 0x0a1d, 0x0a1a, 0x1b2a, 0x1b23,
                      0x1b29, 0x0a55, 0x0a51, 0x0a52, 0x0a38, 0x0a4f, 0x0a2b, 0x0a75, 0x0a56})
            .chan({ch(0xffc5, 0x01, 3)})
            .steps({ex({0xc9, 0x64}, PARSE {
                (void)pid;
                (void)now;
                if (f.size() < 5 || f[0] != 100)
                    return false;
                if (f[4] == 0)
                    return acceptOffline(part);
                return acceptBattery(part, clampPercent(f[2] & 0x7f), f[4] == 4 || f[4] == 5);
            })}));
    entries.push_back(TableBuilder(L"MCHOSE X9", L"headset", 0x3837, {0x6045})
                          .chan({ch(0xff90, 0x01)})
                          .steps({exPad({0x55, 0x65, 0x01}, 64, parseMchoseStatus)}));
    entries.push_back(TableBuilder(L"MCHOSE V9 Turbo", L"headset", 0x3837, {0x600d})
                          .chan({ch(0xff90, 0x01)})
                          .steps({exPad({0x55, 0x65, 0x01}, 64, parseMchoseStatus)}));
    entries.push_back(TableBuilder(L"Misiom Aries Pro", L"headset", 0x39a5, {0x3d21})
                          .chan({ch(0xff90, 0x01)})
                          .steps({exPad({0x55, 0x70}, 64, PARSE {
                              (void)pid;
                              (void)now;
                              if (f.size() < 3 || f[0] != 0x55 || f[1] != 0x70 || f[2] < 1 ||
                                  f[2] > 100)
                                  return false;
                              return acceptCapacity(part, f[2]);
                          })}));
    entries.push_back(TableBuilder(L"AULA A700", L"headset", 0x38a6, {0x0001, 0x001f})
                          .product(L"A700")
                          .chan({ch(0xff90, 0x01)})
                          .steps({exPad({0x55, 0x65, 0x01}, 64, PARSE {
                              (void)pid;
                              (void)now;
                              TableReading base;
                              if (!parseMchoseStatus(f, 0, now, base))
                                  return false;
                              if (base.offline)
                                  return acceptOffline(part);
                              part = base;
                              if (f.size() > 3 && f[3] == 4 && !part.hasCharging) {
                                  part.hasCharging = true;
                                  part.charging = true;
                              }
                              return true;
                          })}));
    entries.push_back(TableBuilder(L"MCHOSE V9 Pro 2", L"headset", 0x3837, {0x6011})
                          .chan({ch(0xff07, 0x0222)})
                          .steps({mcHeadsStep()}));
    entries.push_back(TableBuilder(L"MCHOSE R9", L"headset", 0x3837, {0x6013})
                          .chan({ch(0xff07, 0x0222)})
                          .steps({mcHeadsStep()}));
    entries.push_back(TableBuilder(L"Astro A50 Gen 4", L"headset", 0x9886, {0x002c})
                          .chan({ch(0xff32, 0x74)})
                          .steps({exPad({0x02, 0x54, 0x00}, 64, PARSE {
                                      (void)pid;
                                      (void)now;
                                      if (f.size() < 4 || f[0] != 0x02 || f[1] != 0x02)
                                          return false;
                                      if (f[3] & 0x02)
                                          return true;
                                      return acceptOffline(part);
                                  }),
                                  exPad({0x02, 0x7c, 0x00}, 64, PARSE {
                                      (void)pid;
                                      (void)now;
                                      if (f.size() < 4 || f[0] != 0x02 || f[1] != 0x02 ||
                                          (f[3] & 0x7f) <= 3)
                                          return false;
                                      return acceptBattery(part, clampPercent(f[3] & 0x7f),
                                                           (f[3] & 0x80) != 0);
                                  })}));
    entries.push_back(TableBuilder(L"Astro A50 Gen 5", L"headset", LOGITECH, {0x0b1c})
                          .chan({ch(0xff32)})
                          .steps({exPad({0x02, 0x0c, 0x03, 0x00, 0x06, 0x0c}, 64, PARSE {
                              (void)pid;
                              (void)now;
                              if (f.size() < 9 || f[0] != 0x02 || f[1] != 0x0c || f[4] != 0x06)
                                  return false;
                              return acceptBattery(part, clampPercent(f[6]), f[8] != 0);
                          })}));
    entries.push_back(
        TableBuilder(L"MCHOSE G75 V2, G87 V2, K87S, K99 V3 (2.4G)", L"keyboard", 0x3837, {0x3033})
            .chan({ch(0x01, -2)})
            .steps({exPad({0x00, 0x55, 0x05, 0x00, 0x38, 0x38, 0x00, 0x00, 0x00}, 65, PARSE {
                (void)pid;
                (void)now;
                if (f.size() < 41 || f[0] != 0xaa || f[1] != 0x05 || f[5] != 0 || f[6] != 0)
                    return false;
                if ((f[40] & 0x7f) == 0)
                    return false;
                return acceptBattery(part, clampPercent(f[40] & 0x7f), (f[40] & 0x80) != 0);
            })}));
    entries.push_back(
        TableBuilder(L"ASUS ROG Claymore II, Azoth, Strix Scope", L"keyboard", 0x0b05,
                     {0x196b, 0x1a83, 0x1a85, 0x1c24, 0x1c25, 0x1b3f, 0x1cef, 0x1aae, 0x1b78, 0x1a07})
            .chan({ch(0xff00, 0x01)})
            .steps({exPad({0x00, 0x12, 0x01}, 65, PARSE {
                return parseAsusKeyboard(f, 5, part);
            })}));
    entries.push_back(TableBuilder(L"ASUS ROG Falchion", L"keyboard", 0x0b05, {0x193c, 0x193e, 0x1b04})
                          .chan({ch(0xff00, 0x01)})
                          .steps({exPad({0x00, 0x12, 0x01}, 65, PARSE {
                              return parseAsusKeyboard(f, 10, part);
                          })}));
    for (const unsigned vendor : {0x3554u, 0x05acu}) {
        entries.push_back(
            TableBuilder(L"Lofree Flow Lite84", L"keyboard", vendor,
                         {vendor == 0x3554u ? 0xfa0au : 0x024fu})
                .product(L"^2\\.4G Wireless Receiver$")
                .chan({ch(0xff02, 0x02)})
                .steps(lofreeSteps()));
    }
    entries.push_back(
        TableBuilder(L"Alienware Pro Wireless Keyboard", L"keyboard", 0x413c, {0x211d})
            .chan({ch(0xff00, 0x01)})
            .steps({featIn(pad({0x00, 0x0e, 0xa1}, 65), PARSE {
                (void)pid;
                (void)now;
                const size_t o = (!f.empty() && f[0] == 0x00) ? 1 : 0;
                if (f.size() < o + 4 || f[o] != 0x0e || f[o + 1] != 0xa1 || f[o + 2] < 1 ||
                    f[o + 2] > 100)
                    return false;
                return acceptBattery(part, f[o + 2], f[o + 3] == 0x04);
            })}));
    entries.push_back(TableBuilder(L"Red Square Alumix TKL", L"keyboard", 0x342d, {0xe411})
                          .product(L"RSQ[ _]20055")
                          .chan({ch(0xff60, 0x61)})
                          .steps({exPad({0x07, 0x05, 0x01, 0x01, 0x0a, 0x07, 0x8b}, 33, PARSE {
                              (void)pid;
                              (void)now;
                              if (f.size() < 10 || f[0] != 0x07 || f[1] != 0x05 ||
                                  f[2] != 0xa1 || f[6] != 0x8b || f[9] < 1 || f[9] > 100)
                                  return false;
                              return acceptCapacity(part, f[9]);
                          })}));
    entries.push_back(TableBuilder(L"GANSS GS3075T", L"keyboard", 0x0c45, {0xfefe})
                          .product(L"GS3075T")
                          .chan({ch(0xff60, 0x61)})
                          .steps({exPad({0x00, 0xaa, 0x10, 0x18}, 33, PARSE {
                              (void)pid;
                              (void)now;
                              const size_t o =
                                  (f.size() >= 2 && f[0] == 0x00 && f[1] == 0x55) ? 1 : 0;
                              if (f.size() < o + 27 || f[o] != 0x55 || f[o + 1] != 0x10 ||
                                  f[o + 2] != 0x18)
                                  return false;
                              const unsigned level = f[o + 25];
                              if (level < 1 || level > 100)
                                  return false;
                              const unsigned charging = f[o + 26];
                              return acceptBattery(part, level, charging == 1 || charging == 2);
                          })}));
    entries.push_back(TableBuilder(L"ASUS ROG Gladius III AimPoint", L"mouse", 0x0b05, {0x1a72})
                          .chan({ch(0xff01)})
                          .steps({exPad({0x00, 0x12, 0x07}, 65, parseAsusMouse)}));
    entries.push_back(TableBuilder(L"HUAWEI CD28-S (NearLink receiver)", L"mouse", 0x12d1, {0x10db})
                          .chan({ch(0xffb3, 0x01)})
                          .steps({exPad({0x05, 0x20, 0x00, 0x1a, 0x06}, 64,
                                        PARSE {
                                            (void)pid;
                                            (void)now;
                                            if (f.size() < 10 || f[0] != 0x05 || f[3] != 0x1a ||
                                                f[7] == 0xff || f[7] == 0xfe)
                                                return false;
                                            if (f[8] == 0)
                                                return acceptOffline(part);
                                            return acceptBattery(part, std::min<unsigned>(f[8], 100),
                                                                 f[9] > 0);
                                        },
                                        2000)}));
    entries.push_back(TableBuilder(L"MSI VERSA 300 Elite Wireless", L"mouse", 0x0db0, {0x9e22})
                          .chan({ch(0xff0d, 0xb0)})
                          .steps({exPad({0x00, 0x0f, 0x20}, 65, PARSE {
                              (void)pid;
                              (void)now;
                              if (f.size() < 15 || f[0] != 0x0f || f[1] != 0x20 ||
                                  (f[14] & 0x7f) > 100)
                                  return false;
                              if (f[14] == 0)
                                  return acceptOffline(part);
                              return acceptBattery(part, f[14] & 0x7f, (f[14] & 0x80) != 0);
                          })}));
    {
        Bytes waizowl(64, 0);
        waizowl[1] = 0x41;
        waizowl[3] = 0x81;
        waizowl[4] = 0x01;
        waizowl[63] = 0xde;
        entries.push_back(TableBuilder(L"Waizowl OGM 8K", L"mouse", 0x1915,
                                       {0x0728, 0x0723, 0x0725})
                              .chan({ch(0xff0a, 0x01)})
                              .steps({ex(std::move(waizowl), PARSE {
                                  (void)pid;
                                  (void)now;
                                  return nordicBattery(f, part);
                              })}));
    }
    entries.push_back(TableBuilder(L"Corsair Void Wireless v2 (cable)", L"headset", 0x1b1c, {0x2a09})
                          .family(L"Corsair Void Wireless v2")
                          .wired()
                          .chan({ch(0xff42, 0x01)})
                          .steps({bragiStep({}, BRAGI_RECEIVER, 0x0f, parseBragiBatteryValue)}));
    entries.push_back(TableBuilder(L"AULA F108 Pro (dongle)", L"keyboard", 0x05ac, {0x024f})
                          .product(L"F108\\s*Pro")
                          .chan({ch(0xff60, 0x61)})
                          .steps({ex(sonixAulaRequest(), PARSE {
                              (void)pid;
                              (void)now;
                              return parseSonixAulaLevel(f, part);
                          })}));
    entries.push_back(TableBuilder(L"AULA S75 Pro (dongle)", L"keyboard", 0x05ac, {0x024f})
                          .product(L"^2\\.4G Dongle$")
                          .chan({ch(0xff60, 0x61)})
                          .steps({ex(sonixAulaRequest(), PARSE {
                              (void)pid;
                              (void)now;
                              return parseSonixAulaLevel(f, part);
                          })}));
    entries.push_back(TableBuilder(L"GANSS GS3104T-PRO (2.4G dongle)", L"keyboard", 0x05ac, {0x024f})
                          .product(L"GS3104T")
                          .chan({ch(0xff60, 0x61)})
                          .steps({ex(sonixAulaRequest(), PARSE {
                              (void)pid;
                              (void)now;
                              return parseSonixAulaLevel(f, part);
                          })})
                          .fallback({exPad({0x00, 0xaa, 0x10, 0x18}, 33, PARSE {
                              (void)pid;
                              (void)now;
                              return parseSonixAaazFallback(f, false, part);
                          })}));
    entries.push_back(
        TableBuilder(L"AULA, EWEADN keyboards (SONiX 2.4G receiver)", L"keyboard", 0x0c45, {0xfefe})
            .chan({ch(0xff60, 0x61)})
            .steps({ex(sonixAulaRequest(), PARSE {
                (void)pid;
                (void)now;
                return parseSonixAulaLevel(f, part);
            })})
            .fallback({exPad({0x00, 0xaa, 0x10, 0x18}, 33, PARSE {
                (void)pid;
                (void)now;
                return parseSonixAaazFallback(f, true, part);
            })}));
    entries.push_back(TableBuilder(L"AJAZZ AK820 Pro (2.4G dongle)", L"keyboard", 0x0c45, {0xfdfd})
                          .chan({ch(0xff60, -1, 3), ch(-1, -1, 3)})
                          .steps({ex(sonixAulaRequest(), PARSE {
                              (void)pid;
                              (void)now;
                              if (f.size() < 4 || f[0] != 0x20 || f[1] != 0x01 || f[2] != 0x00)
                                  return false;
                              if (f[3] == 0)
                                  return acceptFailed(
                                      part, L"keyboard gives no battery level over its 2.4 GHz dongle");
                              return acceptCapacity(part, std::min<unsigned>(f[3], 100));
                          })}));
}

#undef PARSE

} // namespace

void appendTableEntriesPartA(std::vector<TableEntry>& entries) { appendTableDataA(entries); }

} // namespace system_monitor::battery_hid
