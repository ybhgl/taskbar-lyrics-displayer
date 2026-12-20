#include "monitor/battery/table_data.h"
#include "monitor/battery/table_helpers.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <algorithm>
#include <cmath>

namespace system_monitor::battery_hid {
namespace {

using namespace table_helpers;

#define PARSE [](const Bytes& f, unsigned pid, const TableReading& now, TableReading& part) -> bool

void appendTableDataC(std::vector<TableEntry>& entries) {
    entries.push_back(
        TableBuilder(L"ASUS ROG Cetra Open Wireless", L"headset", 0x0b05, {0x1cac})
            .chan({ch(0xff00, 0x01)})
            .steps({exPad({0xcc, 0x12, 0x12, 0x00, 0x00}, 64, parseCetraOpenLevel),
                    exPad({0xcc, 0x12, 0x11, 0x00, 0x00}, 64, PARSE {
                        (void)pid;
                        (void)now;
                        if (f.size() < 6 || f[0] != 0xcc || f[1] != 0x12 || f[2] != 0x11)
                            return false;
                        return acceptCharging(part, (f[5] & 0x03) != 0);
                    })}));
    entries.push_back(
        TableBuilder(L"ASUS ROG Strix Go 2.4 (cable)", L"headset", 0x0b05, {0x18d7})
            .wired()
            .steps({avneraStep({0xff, 0x08, 0x00, 0xfd, 0x04, 0x12, 0xf1, 0x03, 0x52, 0x01},
                               PARSE {
                                   (void)now;
                                   if (!parseStrixGo(f, pid, now, part))
                                       return false;
                                   if (part.offline)
                                       return true;
                                   part.hasCharging = true;
                                   part.charging = true;
                                   return true;
                               },
                               35, 3)}));
    entries.push_back(
        TableBuilder(L"ASUS TUF Gaming H3 Wireless", L"headset", 0x0b05, {0x1963})
            .steps({avneraStep(
                {0xff, 0x07, 0x00, 0xfd, 0x04, 0x0c, 0xf1, 0x02, 0x01},
                PARSE {
                    (void)pid;
                    (void)now;
                    if (f.size() < 13 || f[0] != 0xff || f[1] != 0x12 || f[3] != 0xfe ||
                        f[9] == 0x0a)
                        return false;
                    const int mv = f[11] | (f[12] << 8);
                    if (mv < MV_MIN || mv > MV_MAX)
                        return mv == 0 ? acceptOffline(part) : false;
                    const double capacity =
                        std::min(100.0, std::ceil(fromVoltage(mv, LI_ION) / 25.0) * 25.0);
                    part.hasVoltage = true;
                    part.voltageMv = mv;
                    return acceptBattery(part, capacity, f[9] == 0x05);
                },
                50, 4)}));
    entries.push_back(
        TableBuilder(L"HyperX Cloud Core Wireless", L"headset", KINGSTON, {0x173f, 0x1740})
            .chan({ch(0xff00, 0x01)})
            .steps({hyperxCoreStep()}));
    entries.push_back(
        TableBuilder(L"HyperX Cloud Stinger Core Wireless", L"headset", KINGSTON, {0x170b})
            .chan({ch(0xff00, 0x01)})
            .steps({hyperxCoreStep()}));
    entries.push_back(
        TableBuilder(L"HyperX Cloud Stinger Core Wireless (HP)", L"headset", HP, {0x0a93, 0x0a8e})
            .family(L"HyperX Cloud Stinger Core Wireless")
            .chan({ch(0xff00, 0x01)})
            .steps({hyperxCoreStep()}));
    entries.push_back(
        TableBuilder(L"HyperX Cloud Alpha 2 Wireless", L"headset", HP, {0x08be})
            .chan({ch(0xff13, 0xff00)})
            .steps(hyperxAlpha2Steps()));
    entries.push_back(
        TableBuilder(L"SteelSeries Arctis Nova Pro Omni, Nova Elite", L"headset", STEELSERIES,
                     {0x2290, 0x2244})
            .chan({ch(0xffc0, 0x01, 3)})
            .steps({exPad({0x01, 0xb0}, 64, PARSE {
                (void)pid;
                (void)now;
                if (f.size() < 16 || f[0] != 0x01 || f[1] != 0xb0)
                    return false;
                if (f[6] > 100)
                    return false;
                if (f[15] == 0x01 || f[6] == 0)
                    return acceptOffline(part);
                return acceptBattery(part, f[6], f[15] == 0x02);
            })}));
    entries.push_back(
        TableBuilder(L"SteelSeries Arctis GameBuds", L"headset", STEELSERIES, {0x230a})
            .chan({ch(0xffc0, 0x01, 3)})
            .steps({ex({0x00, 0xb0}, PARSE {
                (void)pid;
                (void)now;
                if (f.size() < 7 || f[0] != 0xb0)
                    return false;
                unsigned best = 101;
                bool any = false;
                const unsigned states[2] = {f[3], f[4]};
                const unsigned levels[2] = {f[5], f[6]};
                for (int i = 0; i < 2; ++i) {
                    if (states[i] == 3 && levels[i] >= 1 && levels[i] <= 100) {
                        any = true;
                        best = std::min(best, levels[i]);
                    }
                }
                if (!any)
                    return acceptOffline(part);
                return acceptBattery(part, best, false);
            })}));
    entries.push_back(
        TableBuilder(L"Logitech G325", L"headset", LOGITECH, {0x0b21})
            .chan({ch(0xffa0, 0x01, 3)})
            .steps({exPad({0x50, 0x23, 0x0b, 0x00, 0x03, 0x1a, 0x00, 0x03, 0x00, 0x07, 0x0a}, 64,
                          PARSE {
                              (void)pid;
                              (void)now;
                              if (f.size() < 14 || f[0] != 0x50 || f[1] != 0x23 || f[2] != 0x0b ||
                                  f[5] != 0x10 || f[9] != 0x07)
                                  return false;
                              if (f[12] < 1 || f[12] > 100)
                                  return false;
                              return acceptBattery(part, f[12], f[13] == 0x02);
                          })}));
    entries.push_back(
        TableBuilder(L"Logitech G522", L"headset", LOGITECH, {0x0b18})
            .chan({ch(0xffa0, 0x01, 3)})
            .steps({exPad({0x50, 0x23, 0x0a, 0x00, 0x03, 0x1a, 0x00, 0x05, 0x00, 0x00, 0x0a, 0x01,
                           0x04},
                          64, PARSE {
                              (void)pid;
                              (void)now;
                              if (f.size() < 12 || f[0] != 0x50 || f[1] != 0x23 || f[4] != 0x03 ||
                                  f[5] != 0x10 || f[9] != 0x00 || f[10] != 0x0a || f[11] == 0)
                                  return false;
                              part.state["_battery"] = f[11];
                              return true;
                          }),
                    exFn(
                        [](const TableReading& reading, Bytes& request) {
                            const double battery = reading.stateValue("_battery", 0.0);
                            if (battery == 0.0)
                                return false;
                            request = pad({0x50, 0x23, 0x08, 0x00, 0x03, 0x1a, 0x00, 0x03, 0x00,
                                           static_cast<int>(battery), 0x0a},
                                          64);
                            return true;
                        },
                        PARSE {
                            if (f.size() < 14 || f[0] != 0x50 || f[1] != 0x23 || f[4] != 0x03 ||
                                f[5] != 0x10 || f[9] != static_cast<unsigned>(now.stateValue("_battery")) ||
                                f[10] != 0x0a || f[11] < 1 || f[11] > 100)
                                return false;
                            return acceptBattery(part, f[11], f[13] == 1 || f[13] == 2);
                        })}));
    entries.push_back(
        TableBuilder(L"Logitech G PRO X 2", L"headset", LOGITECH, {0x0af7})
            .chan({ch(0xffa0, 0x01, 3)})
            .steps({exPad({0x51, 0x0a, 0x00, 0x03, 0x1a, 0x00, 0x05, 0x00, 0x00, 0x0a, 0x01, 0x04},
                          64, PARSE {
                              (void)pid;
                              (void)now;
                              if (f.size() < 11 || f[0] != 0x51)
                                  return false;
                              if (f[1] == 0x05 && f[4] == 0x00 && f[6] == 0x00)
                                  return acceptOffline(part);
                              if (f[3] != 0x03 || f[4] != 0x10 || f[8] != 0x00 || f[9] != 0x0a ||
                                  !f[10])
                                  return false;
                              part.state["_battery"] = f[10];
                              return true;
                          }),
                    exFn(
                        [](const TableReading& reading, Bytes& request) {
                            const double battery = reading.stateValue("_battery", 0.0);
                            if (battery == 0.0)
                                return false;
                            request = pad({0x51, 0x08, 0x00, 0x03, 0x1a, 0x00, 0x03, 0x00,
                                           static_cast<int>(battery), 0x0a},
                                          64);
                            return true;
                        },
                        PARSE {
                            if (f.size() < 13 || f[0] != 0x51)
                                return false;
                            if (f[1] == 0x05 && f[4] == 0x00 && f[6] == 0x00)
                                return acceptOffline(part);
                            if (f[3] != 0x03 || f[4] != 0x10 ||
                                f[8] != static_cast<unsigned>(now.stateValue("_battery")) ||
                                f[9] != 0x0a || f[10] < 1 || f[10] > 100)
                                return false;
                            return acceptBattery(part, f[10], f[12] == 1 || f[12] == 2);
                        })})
            .fallback({exPad({0x51, 0x08, 0x00, 0x03, 0x1a, 0x00, 0x03, 0x00, 0x04, 0x0a}, 64,
                             PARSE {
                                 (void)pid;
                                 (void)now;
                                 if (f.size() < 13 || f[0] != 0x51)
                                     return false;
                                 if (f[1] == 0x05 && f[6] == 0x00)
                                     return acceptOffline(part);
                                 if (f[1] != 0x0b || f[8] != 0x04)
                                     return false;
                                 if (f[10] < 1 || f[10] > 100)
                                     return false;
                                 return acceptBattery(part, f[10], f[12] == 0x02);
                             })}));
    entries.push_back(
        TableBuilder(L"Dark Project ONIONITE 87 (2.4G)", L"keyboard", 0x342d, {0xe411})
            .product(L"ONIONITE")
            .chan({ch(0xff60, 0x61)})
            .steps({exPad({0x00, 0x05, 0x01, 0x01, 0x0a, 0x07, 0x8b}, 33, parseGskyBattery, 2500)})
            .fallback({exPad({0x07, 0x05, 0x01, 0x01, 0x0a, 0x07, 0x8b}, 33, parseGskyBattery, 2500)},
                      true));
    entries.push_back(
        TableBuilder(L"Maono PD100W", L"headset", 0x352f, {0x0414})
            .chan({ch(-1, -1, 3, L"mi_03&col0[2-9]")})
            .steps(
                {exPad({0xc4, 0x09, 0x00, 0x00, 0x04, 0x42, 0x00, 0xed, 0xfe}, 64,
                       parseMaonoBattery, 1500)})
            .fallback({exPad({0x00, 0xc4, 0x09, 0x00, 0x00, 0x04, 0x42, 0x00, 0xed, 0xfe}, 65,
                             parseMaonoBattery, 1500)},
                      true));
    entries.push_back(
        TableBuilder(L"Mouse on 1919:1919 receiver", L"mouse", 0x1919, {0x1919})
            .chan({ch(0xff00, 0x01)})
            .steps({feat(pad({0x05, 0x80}, 8), 0x05, 8, 30, 3, PARSE {
                        (void)pid;
                        (void)now;
                        if (f.size() < 3 || f[0] != 0x05 || f[1] != 0x80)
                            return false;
                        return f[2] == 0x01 ? true : acceptOffline(part);
                    }),
                    feat(pad({0x05, 0x90}, 8), 0x05, 8, 30, 3, parseRedragonPower)}));
    entries.push_back(
        TableBuilder(L"Yealink BT51 (headset)", L"headset", 0x6993, {0xb204})
            .chan({ch(0xff00)})
            .steps({exPad({0xc8, 0x13, 0x10, 0x00, 0x31, 0x02, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
                           0x02},
                          64,
                          PARSE {
                              (void)pid;
                              (void)now;
                              if (f.size() < 15 || f[0] != 0xc8 || (f[1] >> 3) != 7 ||
                                  !(f[1] & 1) || (f[1] & 4) ||
                                  ((f[2] | (f[3] << 8)) & 0x3ff) < 16 || f[4] != 0x0a ||
                                  f[5] != 0x00 || f[8] != 0x02 || f[13] < 1 || f[13] > 100)
                                  return false;
                              return acceptBattery(part, f[13], f[14] == 1);
                          },
                          2000)}));
    const Bytes zirconRequest = [] {
        Bytes request = {0x05, 0x24, 0xfa, 0x48};
        request.resize(33, 0);
        return request;
    }();
    entries.push_back(
        TableBuilder(L"Genesis Zircon 660 Pro", L"mouse", 0x331a, {0x502e})
            .chan({ch(0x01, -2), ch(0x01, 0)})
            .steps({ex(zirconRequest, parseGenesisZircon)}));
    entries.push_back(TableBuilder(L"SMX Bonobo V2 RGB", L"mouse", 0x248a, {0x8373})
                          .chan({ch(0x01, -2), ch(0x01, 0)})
                          .steps({ex(zirconRequest, parseSmxBonobo)}));
    entries.push_back(
        TableBuilder(L"SMX Bonobo V2 RGB (cable)", L"mouse", 0x248a, {0xfb01})
            .wired()
            .chan({ch(0x01, -2), ch(0x01, 0)})
            .steps({ex(zirconRequest, PARSE {
                (void)pid;
                (void)now;
                if (!parseSmxBonobo(f, pid, now, part))
                    return false;
                part.hasCharging = true;
                part.charging = true;
                return true;
            })}));
    entries.push_back(
        TableBuilder(L"MelGeek keyboard (MG-Dongle)", L"keyboard", 0x0416, {0xe324})
            .chan({ch(0xff01), ch(0xff00)})
            .steps({withReportIds(ex({0x00, 0x10, 0x60}, parseMelgeekBattery),
                                  {0xf0, 0, 1, 2, 3, 4, 5, 6, 7, 8}, 1700)}));
    entries.push_back(
        TableBuilder(L"Jabra Link 390", L"headset", 0x0b0e, {0x2e50, 0x2e51, 0x2e56, 0x2e57})
            .chan({ch(0xff00, 0x05)})
            .steps({jabraStep(0x04)}));
    entries.push_back(
        TableBuilder(L"Jabra Link 380", L"headset", 0x0b0e, {0x24c7, 0x24c8, 0x24c9, 0x24ca, 0x24e9})
            .chan({ch(0xff00, 0x01)})
            .steps({jabraStep(0x04)}));
    entries.push_back(TableBuilder(L"Jabra Evolve3 75", L"headset", 0x0b0e, {0x2546, 0x2547, 0x2548})
                          .chan({ch(0xff00, 0x05)})
                          .steps({jabraStep(0x08)}));
    entries.push_back(
        TableBuilder(L"Jabra Evolve2 65 Flex", L"headset", 0x0b0e, {0x2517, 0x2518, 0x2519})
            .chan({ch(0xff00, 0x01)})
            .steps({jabraStep(0x08)}));
    entries.push_back(
        TableBuilder(L"Lenovo Wireless VoIP Headset", L"headset", 0x17ef, {0xa07d})
            .chan({ch(0xff07, 0x0222)})
            .steps({featIn(pad({0x24, 0x01}, 61), PARSE {
                (void)pid;
                (void)now;
                if (f.size() < 8 || f[0] != 0x27 || f[1] != 0x01)
                    return false;
                if (f[2] != 0)
                    return acceptOffline(part);
                if (f[7] < 1 || f[7] > 100)
                    return false;
                return acceptCapacity(part, f[7]);
            })}));
    entries.push_back(
        TableBuilder(L"Logitech G321", L"headset", LOGITECH, {0x0b39})
            .chan({ch(0xff00, 0x0212, 3)})
            .steps({featIn(pad({0x24, 0x2b, 0x00}, 67), PARSE {
                (void)pid;
                (void)now;
                if (f.size() < 15 || f[0] != 0x27 || f[1] != 0x2b || f[2] != 0x00 || f[3] != 0x0b)
                    return false;
                if (f[14] < 1 || f[14] > 100)
                    return false;
                return acceptCapacity(part, f[14]);
            }, 800)}));
    entries.push_back(
        TableBuilder(L"Poly BT600 (Voyager headsets)", L"headset", 0x047f, {0x02ee, 0x02f7})
            .chan({ch(0xffa2, 0x03)})
            .steps({silent({0x06, 0x01}, 100, [](const Bytes&, unsigned, const TableReading&,
                                                 TableReading&) { return false; }),
                    silent(pad({0x07, 0x01, 0x01, 0x10, 0x07, 0x00, 0x00, 0x00, 0x01, 0x01, 0x02}, 64),
                           150, [](const Bytes&, unsigned, const TableReading&, TableReading&) {
                               return false;
                           }),
                    silent(pad({0x07, 0x01, 0x01, 0x10, 0x07, 0x20, 0x00, 0x00, 0x01, 0x01, 0x02}, 64),
                           150, [](const Bytes&, unsigned, const TableReading&, TableReading&) {
                               return false;
                           }),
                    exPad({0x07, 0x01, 0x01, 0x10, 0x06, 0x20, 0x00, 0x00, 0x02, 0x0a, 0x1a}, 64,
                          PARSE {
                              (void)pid;
                              (void)now;
                              if (f.size() < 14 || f[0] != 0x07 || f[1] != 0x01 || f[2] != 0x01 ||
                                  f[3] != 0x10)
                                  return false;
                              if (f[8] != 0x03 || f[9] != 0x0a || f[10] != 0x1a || f[12] < 2)
                                  return false;
                              const double capacity = clampPercent(
                                  std::round((static_cast<double>(f[11]) / (f[12] - 1)) * 100.0));
                              return acceptBattery(part, capacity, f[13] != 0);
                          })}));
    entries.push_back(
        TableBuilder(L"JBL Quantum 810, 910", L"headset", 0x0ecb, {0x2069, 0x2088})
            .chan({ch(0xff13)})
            .steps({feat(Bytes{}, 0x68, 2, 0, 1, PARSE {
                        (void)pid;
                        (void)now;
                        if (f.empty() || f[0] != 0x68)
                            return false;
                        return f.size() > 1 && f[1] == 1 ? true : acceptOffline(part);
                    }),
                    feat(Bytes{}, 0x49, 2, 0, 1, PARSE {
                        (void)pid;
                        (void)now;
                        if (f.size() < 2 || f[0] != 0x49 || f[1] < 1 || f[1] > 100)
                            return false;
                        return acceptCapacity(part, f[1]);
                    })}));
    entries.push_back(
        TableBuilder(L"JBL Quantum 350, 360X Wireless", L"headset", 0x0ecb, {0x206b, 0x20a5})
            .chan({ch(0x0001, -2)})
            .steps({feat(Bytes{}, 0x68, 2, 0, 1, PARSE {
                        (void)pid;
                        (void)now;
                        if (f.empty() || f[0] != 0x68)
                            return false;
                        return f.size() > 1 && f[1] == 1 ? true : acceptOffline(part);
                    }),
                    feat(Bytes{}, 0x49, 2, 0, 1, PARSE {
                        (void)pid;
                        (void)now;
                        if (f.size() < 2 || f[0] != 0x49 || f[1] < 1 || f[1] > 100)
                            return false;
                        return acceptCapacity(part, f[1]);
                    })}));
    entries.push_back(
        TableBuilder(L"SteelSeries Apex Pro Wireless", L"keyboard", STEELSERIES,
                     {0x1644, 0x1624, 0x1630})
            .family(L"SteelSeries Apex Pro Wireless")
            .chan({ch(0xffc0, 0x01, 3)})
            .steps({exPad({0x00, 0xbc}, 65, PARSE {
                        (void)pid;
                        (void)now;
                        if (f.size() < 2 || f[0] != 0xbc)
                            return false;
                        return f[1] == 0x01 ? true : acceptOffline(part);
                    }),
                    exPad({0x00, 0xd2}, 65, PARSE {
                        (void)now;
                        if (f.size() < 2 || f[0] != 0xd2)
                            return false;
                        return parseAeroxBattery(f, pid, now, part);
                    })}));
    entries.push_back(
        TableBuilder(L"SteelSeries Apex Pro TKL Wireless (cable)", L"keyboard", STEELSERIES,
                     {0x1646, 0x1632})
            .family(L"SteelSeries Apex Pro Wireless")
            .wired()
            .chan({ch(0xffc0, 0x01, 3)})
            .steps({exPad({0x00, 0x92}, 65, PARSE {
                (void)now;
                if (f.size() < 2 || f[0] != 0x92)
                    return false;
                return parseAeroxBattery(f, pid, now, part);
            })}));
    entries.push_back(TableBuilder(L"EVGA X20", L"mouse", 0x3842, {0x2402})
                          .chan({ch(0xffff, -2), ch(0xffff)})
                          .steps({evgaX20Battery(0x02)}));
    entries.push_back(TableBuilder(L"EVGA X20 (cable)", L"mouse", 0x3842, {0x2420})
                          .wired()
                          .chan({ch(0xffff, -2), ch(0xffff)})
                          .steps({evgaX20Battery(0x00)}));
    entries.push_back(
        TableBuilder(L"ATK A9 PRO MAX (Hechi)", L"mouse", 0x373b, {0x1147, 0x1148, 0x1196})
            .chan({ch(0xffa0, 0x02)})
            .steps({exPad({0x0b, 0x14}, 64, PARSE {
                        (void)pid;
                        (void)now;
                        if (f.size() < 5 || f[0] != 0x0b || f[1] != 0x14)
                            return false;
                        return f[4] == 0 ? acceptOffline(part) : true;
                    }),
                    exPad({0x0b, 0x13}, 64, PARSE {
                        (void)pid;
                        (void)now;
                        if (f.size() < 19 || f[0] != 0x0b || f[1] != 0x13 || f[18] < 1)
                            return false;
                        return acceptBattery(part, std::min<unsigned>(f[18], 100), f[17] == 1);
                    })}));
    entries.push_back(
        TableBuilder(L"DAREU 2.4G receiver (TG)", L"keyboard", 0x260d, {0x0042, 0x0037})
            .chan({ch(0x000c, 0x01)})
            .steps({feat(pad({0x00, 0x10, 0x04, 0x07, 0x80}, 65), 0x00, 65, 50, 6,
                         parseDareuTgBattery)}));
    entries.push_back(
        TableBuilder(L"DAREU 2.4G mouse receiver (TG)", L"mouse", 0x260d, {0x1131})
            .chan({ch(0x000c, 0x01)})
            .steps({feat(pad({0x0a, 0x10, 0x04, 0x07, 0x80}, 65), 0x0a, 65, 50, 6,
                         parseDareuTgBattery)}));
    entries.push_back(TableBuilder(L"Akko 2.4G receiver", L"keyboard", 0x25a7, {0x2420})
                          .chan({ch(0x0001, 0x0006)})
                          .steps({feat(pad({0x00, 0xfd}, 65), 0x00, 65, 20, 4, parseAkkoMode),
                                  feat(pad({0x00, 0xfb}, 65), 0x00, 65, 20, 4, parseAkkoBattery)}));
    entries.push_back(
        TableBuilder(L"ATK YOGO 75 PRO (dongle)", L"keyboard", 0x373b, {0x11ff})
            .chan({ch(0xff60, 0x61)})
            .steps({exPad({0x00, 0xaa, 0x10, 0, 0, 0, 0x01, 0x00}, 33, parseAtkEvisionStart),
                    exPad({0x00, 0xaa, 0x30, 0, 0, 0, 0x02, 0x00}, 33, parseAtkEvisionPower)})
            .fallback({exPad({0x00, 0xaa, 0x10, 0, 0, 0, 0x01, 0x00}, 65, parseAtkEvisionStart),
                       exPad({0x00, 0xaa, 0x30, 0, 0, 0, 0x02, 0x00}, 65, parseAtkEvisionPower)}));
    entries.push_back(TableBuilder(L"KRUX Drox (dongle)", L"keyboard", 0x3299, {0x2736})
                          .chan({ch(0xff60, 0x61)})
                          .steps(pmoSteps()));
    entries.push_back(TableBuilder(L"PMO keyboard (2.4G receiver)", L"keyboard", 0x36b0, {0x3002})
                          .chan({ch(0xff60, 0x61)})
                          .steps(pmoSteps()));
    entries.push_back(
        TableBuilder(L"Keychron mouse (Keychron Link)", L"mouse", 0x3434, {0xd030})
            .chan({ch(0x008c, 0x0001)})
            .steps({feat(pad({0x51, 0x06}, 21), 0x51, 21, 200, 4, PARSE {
                (void)pid;
                (void)now;
                if (f.size() < 13 || f[0] != 0x51 || f[1] != 0x06 || f[11] < 1 || f[11] > 100)
                    return false;
                return acceptBattery(part, f[11], (f[12] & 3) != 0);
            })}));
    entries.push_back(
        TableBuilder(L"ATK Duckbill ELITE (Waizowl)", L"mouse", 0x373b, {0x1282, 0x1283})
            .chan({ch(0xff02, 0x02)})
            .steps({feat(pad({0x02, 0x0e, 0x81, 0x01}, 64), 0x02, 64, 20, 5, PARSE {
                (void)pid;
                (void)now;
                if (f.size() < 7 || f[0] != 0x02 || f[3] != 0x01)
                    return false;
                if (f[6] == 2)
                    return acceptOffline(part);
                if (f[5] < 1 || f[5] > 100)
                    return false;
                return acceptBattery(part, f[5], f[6] == 1);
            })}));
    entries.push_back(
        TableBuilder(L"MCHOSE A5 V3, A7 V3, K7 V2, R7 Ultra, V7 Pro, G3 V3", L"mouse", 0x3837,
                     {0x1014, 0x1016, 0x1018, 0x101c, 0x101d, 0x4026, 0x4027, 0x4028, 0x4029,
                      0x402a, 0x4030, 0x4031, 0x4032, 0x4033, 0x4034, 0x4035, 0x4037, 0x4038,
                      0x403a, 0x403b, 0x403d, 0x403e, 0x4041})
            .chan({ch(0xff01), ch(0xff0b)})
            .steps({exPad({0x4d, 0x01, 0x01, 0x00, 0x00, 0x09, 0x00, 0x00, 0x08}, 64, PARSE {
                (void)pid;
                (void)now;
                if (f.size() < 21 || f[0] != 0x4d || f[4] != 0x00 || f[5] != 0x09 || f[8] == 0xff)
                    return false;
                if (f[20] == 0 || f[20] > 100)
                    return false;
                return acceptBattery(part, f[20], f[19] == 1);
            })}));
    entries.push_back(
        TableBuilder(L"VGN Dragonfly F1 V2 Extreme, Falcon3 Extreme", L"mouse", 0x391d,
                     {0x101b, 0x1a18, 0x102e, 0x1a2a, 0x1037, 0x1a29})
            .chan({ch(0xffa0, 0x02)})
            .steps({exPad({0xa0, 0x02, 0x25}, 33, PARSE {
                (void)pid;
                (void)now;
                if (f.size() < 4 || f[0] != 0xa0 || f[1] != 0x02 || f[2] != 0x25 || f[3] < 1 ||
                    f[3] > 100)
                    return false;
                return acceptCapacity(part, f[3]);
            })}));
    entries.push_back(TableBuilder(L"VGN (king)", L"mouse", 0x372e, {0x10ac, 0x10ad})
                          .chan({ch(0xff10, 0x10)})
                          .steps({vgnKingStep()}));
    entries.push_back(TableBuilder(L"VGN (king)", L"mouse", 0x9981, {0x6002, 0x7002})
                          .chan({ch(0xff10, 0x10)})
                          .steps({vgnKingStep()}));
    entries.push_back(
        TableBuilder(L"Pulsar Xlite V4, X3, Feinmann (Fusion2)", L"mouse", 0x3710,
                     {0x5402, 0x5403, 0x5404, 0x3401, 0x3409, 0x3410})
            .chan({ch(-1, -1, 3)})
            .steps({pulsarFusion2Step(0x81, [](double v, const TableReading&, TableReading& out) {
                        if (v == 0xff)
                            return acceptOffline(out);
                        if (v >= 1 && v <= 100)
                            return acceptCapacity(out, v);
                        return false;
                    }),
                    pulsarFusion2Step(0x83, [](double v, const TableReading&, TableReading& out) {
                        return acceptCharging(out, v == 1);
                    })}));
    entries.push_back(
        TableBuilder(L"Zebronics receiver", L"mouse", 0x3554, {0xfc0a})
            .chan({ch(0xff02, 0x02)})
            .steps({feat(Bytes{}, 0x06, 8, 0, 2, PARSE {
                (void)pid;
                (void)now;
                if (f.size() < 6 || f[0] != 0x06 || f[5] < 1 || f[5] > 100)
                    return false;
                return acceptCapacity(part, f[5]);
            })}));
    entries.push_back(TableBuilder(L"Darmoshark N5 (cable)", L"mouse", 0x1915, {0x073c})
                          .family(L"Darmoshark")
                          .wired()
                          .chan({ch(0xff0a, 0x01)})
                          .steps({ex(nordicRequest(0x01, 0x1e), PARSE {
                              (void)pid;
                              (void)now;
                              return nordicBattery(f, part);
                          })}));
    entries.push_back(
        TableBuilder(L"SteelSeries Aerox 3 Wireless Gen 2", L"mouse", STEELSERIES, {0x1890})
            .chan({ch(-1, -1, 3)})
            .steps({ex({0x00, 0xd2}, aerox3Gen2(0xd2))}));
    entries.push_back(
        TableBuilder(L"SteelSeries Aerox 3 Wireless Gen 2 (cable)", L"mouse", STEELSERIES, {0x1892})
            .wired()
            .chan({ch(-1, -1, 3)})
            .steps({ex({0x00, 0x92}, aerox3Gen2(0x92))}));
    entries.push_back(
        TableBuilder(L"SteelSeries Rival 650 Wireless", L"mouse", STEELSERIES, {0x1726})
            .chan({ch(-1, -1, 0)})
            .steps({ex({0x00, 0xaa, 0x01}, PARSE {
                (void)pid;
                (void)now;
                if (f.size() < 3)
                    return false;
                if (f[0] == 0 || f[0] > 100)
                    return acceptOffline(part);
                return acceptBattery(part, f[0], f[2] != 0);
            })}));
    entries.push_back(
        TableBuilder(L"SteelSeries Rival 650 Wireless (cable)", L"mouse", STEELSERIES, {0x172b})
            .wired()
            .chan({ch(-1, -1, 0)})
            .steps({ex({0x00, 0xaa, 0x01}, PARSE {
                (void)pid;
                (void)now;
                if (f.size() < 3 || f[0] == 0 || f[0] > 100)
                    return false;
                return acceptBattery(part, f[0], f[2] != 0);
            })}));
    entries.push_back(TableBuilder(L"SteelSeries Rival Pro", L"mouse", STEELSERIES, {0x1880})
                          .chan({ch(-1, -1, 2)})
                          .steps({ex({0x00, 0x92}, PARSE {
                              (void)pid;
                              (void)now;
                              if (f.size() < 3 || f[0] != 0x92 || f[2] < 1 || f[2] > 100)
                                  return false;
                              return acceptCapacity(part, f[2]);
                          })}));
    for (auto& mouseEntry : asusMouseEntries())
        entries.push_back(std::move(mouseEntry));
    entries.push_back(
        TableBuilder(L"HyperX Pulsefire Haste 2 Wireless", L"mouse", HP, {0x0f98, 0x0d97, 0x0ab5})
            .chan({ch(0xff00, 0x01)})
            .steps(hyperxAlpha2Steps()));
    entries.push_back(
        TableBuilder(L"HyperX Pulsefire Dart", L"mouse", KINGSTON, {0x16e1, 0x16e2})
            .chan({ch(0xff00), ch(0xff13)})
            .steps({exPad({0x00, 0x51}, 65, PARSE {
                (void)pid;
                (void)now;
                if (f.size() < 6 || f[0] != 0x51 || f[4] < 1 || f[4] > 100)
                    return false;
                return acceptBattery(part, f[4], f[5] == 1);
            })}));
    entries.push_back(
        TableBuilder(L"MSI VERSA PRO Wireless", L"mouse", 0x0db0, {0x1fc6})
            .chan({ch(0x00ff, 0x01)})
            .steps({exPad({0x00, 0x0d, 0xb0, 0x01, 0x00, 0x00, 0x00, 0x05}, 65, PARSE {
                (void)pid;
                (void)now;
                if (f.size() < 10 || f[6] != 0x05 || f[8] < 1 || f[8] > 100)
                    return false;
                return acceptBattery(part, f[8], f[9] == 0x01);
            })}));
    entries.push_back(
        TableBuilder(L"NZXT Lift Elite Wireless", L"mouse", 0x1e71, {0x2101, 0x2129})
            .chan({ch(0xffca, 0x01)})
            .steps({exPad({0x4e, 0x02, 0x81, 0x00, 0xb0}, 64, PARSE {
                (void)pid;
                (void)now;
                if (f.size() < 27 || f[0] != 0x4e || f[1] != 0x02 || f[2] != 0x97)
                    return false;
                const unsigned level = f[17] | (f[18] << 8);
                if (level < 1 || level > 100)
                    return false;
                return acceptBattery(part, level, (f[22] & 1) != 0);
            })}));
    entries.push_back(
        TableBuilder(L"Cooler Master MM712, MM731", L"mouse", 0x2516, {0x01b7, 0x0169, 0x0167})
            .chan({ch(0xff0a, -1, 3)})
            .steps({ex({0x00, 0x46, 0x81, 0x00}, PARSE {
                (void)pid;
                (void)now;
                if (f.size() < 12 || f[0] != 0x47 || f[1] != 0x81 || f[10] < 1 || f[10] > 100)
                    return false;
                return acceptBattery(part, f[10], f[11] != 0);
            })}));
    entries.push_back(
        TableBuilder(L"VAXEE wireless", L"mouse", 0x3057, {0x1001, 0x1002, 0x2001, 0x2002})
            .chan({ch(0xff05)})
            .steps({vaxeeStep(0x0b, [](double v, const TableReading&, TableReading& out) {
                        if (v >= 1 && v <= 20)
                            return acceptCapacity(out, v * 5);
                        return false;
                    }),
                    vaxeeStep(0x10, [](double v, const TableReading&, TableReading& out) {
                        return acceptCharging(out, v != 0);
                    })}));
    entries.push_back(TableBuilder(L"CROCIRIS X7", L"mouse", 0x36f9, {0xaa20})
                          .chan({ch(0xff0a, 0x01)})
                          .steps({exPad({0x00, 0xaa, 0x12, 0x00, 0x00}, 65, PARSE {
                              (void)pid;
                              (void)now;
                              if (f.size() < 8 || f[0] != 0x55 || f[1] != 0x12)
                                  return false;
                              if ((f[7] & 0x0f) != 1 || f[5] == 0)
                                  return acceptOffline(part);
                              if (f[5] > 100)
                                  return false;
                              return acceptBattery(part, f[5], f[4] != 0);
                          })}));
    entries.push_back(
        TableBuilder(L"DARKRIM SHADOW", L"mouse", 0x3654, {0x6901})
            .chan({ch(0xff02, 0x02, 3)})
            .steps({exPad({0x00, 0xfe, 0x03, 0x10, 0x00, 0x01, 0x00, 0x01, 0x02, 0x00, 0x01, 0x00,
                           0x9b, 0x15},
                          65, PARSE {
                              (void)pid;
                              (void)now;
                              if (f.size() < 12 || f[0] != 0xfe || f[1] != 0x03 || f[2] != 0x10 ||
                                  f[4] != 0x02 || (f[11] & 0x7f) < 1 || (f[11] & 0x7f) > 100)
                                  return false;
                              return acceptBattery(part, f[11] & 0x7f, (f[11] & 0x80) != 0);
                          })}));
    entries.push_back(TableBuilder(L"Ninjutso Sora V3", L"mouse", 0x093a, {0xe010})
                          .chan({ch(0xff01), ch(0xff00), ch(0xff02)})
                          .steps(ninjutsoSteps()));
    for (const unsigned pid : {0xeb02u, 0xeb03u, 0xeb01u}) {
        std::vector<TableStep> steps;
        steps.push_back(ninjutsoOnlineStep());
        for (auto& step : ninjutsoSteps())
            steps.push_back(std::move(step));
        entries.push_back(TableBuilder(pid == 0xeb01u ? L"Ninjutso TEN" : L"Ninjutso Sora V3",
                                       L"mouse", 0x093a, {pid})
                              .chan({ch(0xff01), ch(0xff00), ch(0xff02)})
                              .steps(std::move(steps)));
    }
    for (const int link : {1, 0}) {
        const bool wired = link == 0;
        const wchar_t* name = wired ? L"G-Wolves VUK (cable)" : L"G-Wolves VUK";
        entries.push_back(
            TableBuilder(name, L"mouse", 0x33e4, {wired ? 0x3908u : 0x3917u})
                .family(L"G-Wolves VUK")
                .wired(wired)
                .chan({ch(0xffff)})
                .steps({feat(pad({0x00, 0x00, 0x02, 0x8f, link}, 65), 0x00, 65, 50, 4, PARSE {
                    (void)pid;
                    (void)now;
                    int found = -1;
                    for (int o = 0; o <= 2; ++o) {
                        if (f.size() >= static_cast<size_t>(o) + 3 && f[o] == 0xa1 &&
                            f[o + 1] == 0x02 && f[o + 2] == 0x8f) {
                            found = o;
                            break;
                        }
                    }
                    if (found < 0 || f.size() < static_cast<size_t>(found) + 6)
                        return false;
                    const unsigned level = f[static_cast<size_t>(found) + 5];
                    if (level < 1 || level > 100)
                        return false;
                    return acceptBattery(part, level, f[static_cast<size_t>(found) + 4] == 1);
                })}));
    }
    struct GWolvesModel {
        const wchar_t* name;
        unsigned pid;
        bool wired;
        const wchar_t* family;
    };
    const GWolvesModel kGWolvesModels[] = {
        {L"G-Wolves Fenrir Pro", 0x3617, false, nullptr},
        {L"G-Wolves Fenrir Pro (cable)", 0x3608, true, nullptr},
        {L"G-Wolves HSK Pro 2.0", 0x6817, false, nullptr},
        {L"G-Wolves HSK Pro 2.0 (cable)", 0x6808, true, nullptr},
        {L"G-Wolves HTXU", 0x5617, false, nullptr},
        {L"G-Wolves HTXU (cable)", 0x5608, true, nullptr},
        {L"G-Wolves mouse (8K receiver)", 0x3817, false, L"G-Wolves HTM Plus"},
        {L"G-Wolves HTM Plus (cable)", 0x3808, true, L"G-Wolves HTM Plus"},
    };
    for (const auto& model : kGWolvesModels) {
        TableBuilder builder(model.name, L"mouse", 0x33e4, {model.pid});
        if (model.family)
            builder.family(model.family);
        builder.wired(model.wired).chan({ch(0xffff)});
        builder.steps({feat(pad({0x00, 0x00, 0x00, 0x02, 0x02, 0x00, 0x83}, 65), 0x00, 65, 100, 4,
                            PARSE {
                                (void)pid;
                                (void)now;
                                int found = -1;
                                for (int o = 0; o <= 1; ++o) {
                                    if (f.size() >= static_cast<size_t>(o) + 6 && f[o] == 0xa1 &&
                                        f[o + 3] == 0x02 && f[o + 5] == 0x83) {
                                        found = o;
                                        break;
                                    }
                                }
                                if (found < 0 || f.size() < static_cast<size_t>(found) + 8)
                                    return false;
                                const unsigned level = f[static_cast<size_t>(found) + 7];
                                if (level < 1 || level > 100)
                                    return false;
                                return acceptBattery(
                                    part, level, f[static_cast<size_t>(found) + 6] == 1);
                            })});
        entries.push_back(std::move(builder));
    }
    {
        TableStep step;
        step.via = StepVia::Feature;
        step.requestFn = [](const TableReading&, Bytes& out) {
            out = deluxRequest();
            return true;
        };
        step.reportId = 0x0c;
        step.length = 33;
        step.wait = 50;
        step.tries = 4;
        step.parse = PARSE {
            (void)pid;
            (void)now;
            if (f.size() < 20 || f[0] != 0x0c || f[2] != 0x20 || f[18] < 1 || f[18] > 100)
                return false;
            return acceptBattery(part, f[18], f[19] == 1);
        };
        entries.push_back(TableBuilder(L"Delux M800 Pro", L"mouse", 0x248a, {0x5b2f, 0x5b2e})
                              .chan({ch(0xff00, 0x01)})
                              .steps({std::move(step)}));
    }
    entries.push_back(
        TableBuilder(L"Redragon M690 PRO", L"mouse", 0x258a, {0x002f})
            .product(L"M690")
            .chan({ch(0xff00, 0x01, 1)})
            .steps({feat(pad({0x05, 0x80}, 8), 0x05, 8, 30, 3, PARSE {
                        (void)pid;
                        (void)now;
                        if (f.size() < 3 || f[0] != 0x05 || f[1] != 0x80)
                            return false;
                        return f[2] == 1 ? true : acceptOffline(part);
                    }),
                    feat(pad({0x05, 0x90}, 8), 0x05, 8, 30, 3, parseRedragonPower)}));
    entries.push_back(TableBuilder(L"Redragon M602-KS", L"mouse", 0x258a, {0x002f})
                          .chan({ch(0xff00, 0x01, 1)})
                          .steps({feat(pad({0x05, 0x90}, 8), 0x05, 8, 30, 3, parseRedragonPower)}));
    entries.push_back(
        TableBuilder(L"SteelSeries Rival 3 Wireless", L"mouse", STEELSERIES, {0x1830, 0x1872})
            .chan({ch(-1, -1, 3)})
            .steps({ex({0x00, 0xaa, 0x01}, PARSE {
                (void)pid;
                (void)now;
                if (f.size() < 3)
                    return false;
                if (f[0] > 100)
                    return acceptOffline(part);
                return acceptBattery(part, f[0], f[2] != 0);
            })}));
    entries.push_back(
        TableBuilder(L"SteelSeries Aerox and Prime Wireless", L"mouse", STEELSERIES,
                     {0x1838, 0x1878, 0x1852, 0x185c, 0x1860, 0x1858, 0x1874, 0x1840, 0x1848})
            .chan({ch(-1, -1, 3)})
            .steps({ex({0x00, 0xd2}, parseAeroxBattery)}));
    entries.push_back(
        TableBuilder(L"SteelSeries Aerox and Prime Wireless (cable)", L"mouse", STEELSERIES,
                     {0x183a, 0x187a, 0x1854, 0x185e, 0x1862, 0x185a, 0x1876, 0x1842, 0x184a})
            .wired()
            .chan({ch(-1, -1, 3)})
            .steps({ex({0x00, 0x92}, parseAeroxBattery)}));
}

#undef PARSE

} // namespace

void appendTableEntriesPartC(std::vector<TableEntry>& entries) { appendTableDataC(entries); }

} // namespace system_monitor::battery_hid
