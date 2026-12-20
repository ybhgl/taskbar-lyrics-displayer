#include "monitor/battery/table_data.h"
#include "monitor/battery/table_helpers.h"

namespace system_monitor::battery_hid {
namespace {

using namespace table_helpers;

#define PARSE [](const Bytes& f, unsigned pid, const TableReading& now, TableReading& part) -> bool

Bytes qhwRequest() {
    static unsigned sequence = 0;
    sequence = (sequence + 1) & 0xff;
    Bytes frame = {0x4d, 1, 3, 0, 4, 9, 0, static_cast<unsigned char>(sequence)};
    unsigned char checksum = 0;
    for (size_t i = 2; i < frame.size(); ++i)
        checksum ^= frame[i];
    frame.push_back(checksum);
    return frame;
}

void appendTableDataB(std::vector<TableEntry>& entries) {
    {
        Bytes request = pad({0x09, 0x87, 0x00, 0x00, 0x01, 0x00, 0x00}, 64);
        unsigned sum = 0;
        for (size_t i = 0; i < 63; ++i)
            sum += request[i];
        request[63] = static_cast<unsigned char>((0xff - (sum % 256)) & 0xff);
        entries.push_back(
            TableBuilder(L"VGN V98Pro V4 (2.4G dongle)", L"keyboard", 0x391d,
                         {0x2a03, 0x2a04, 0x2a0a})
                .chan({ch(0xff60, 0x61)})
                .steps({ex(std::move(request), PARSE {
                    const size_t o = (!f.empty() && f[0] == 0x09) ? 1 : 0;
                    if (f.size() < o + 8 || f[o] != 0x87 || f[o + 1] != 0 || f[o + 3] != 0x01 ||
                        f[o + 4] != 0)
                        return false;
                    if (f[o + 5] < 2 || f[o + 5] > 56 || f[o + 6] < 1 || f[o + 6] > 100)
                        return false;
                    return acceptBattery(part, f[o + 6], (f[o + 7] & 0xf0) != 0);
                })}));
    }
    entries.push_back(
        TableBuilder(L"AJAZZ AF82 (2.4G dongle)", L"keyboard", 0x05ac, {0x024f})
            .product(L"^2\\.4G$")
            .chan({ch(0x00c0, 0x01), ch(0xff00, 0x0e)})
            .steps({withReportIds(ex({0x00, 0x55, 0xaa, 0x80}, parseAjazzMkbms),
                                  {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10})}));
    entries.push_back(
        TableBuilder(L"AULA MINI60 HE", L"keyboard", 0x0c45, {0x8032})
            .product(L"MINI\\s*60\\s*HE")
            .chan({ch(0xff68)})
            .steps({exPad({0x00, 0xaa, 0x10, 0x30, 0x00, 0x00, 0x00, 0x01, 0x00}, 65, PARSE {
                (void)pid;
                (void)now;
                if (f.size() <= 26 || f[0] != 0x55 || f[1] != 0x10 || f[3] != 0 || f[4] != 0 ||
                    f[25] < 1 || f[25] > 100)
                    return false;
                return acceptBattery(part, f[25], f[26] == 1);
            })}));
    entries.push_back(
        TableBuilder(L"AJAZZ AK820 MAX, AULA F87 Pro (SONiX 2.4G receiver)", L"keyboard", 0x0c45,
                     {0xfefc})
            .chan({ch(0xff80, 0x01)})
            .steps(sonixInfoSteps()));
    entries.push_back(
        TableBuilder(L"Weikav NUT75, NUT65 V2, MOX65 (SONiX 2.4G receiver)", L"keyboard", 0x0c45,
                     {0xfef9})
            .chan({ch(0xff80, 0x01), ch(0xff60)})
            .steps(sonixInfoSteps()));
    entries.push_back(
        TableBuilder(L"NuPhy keyboards (NuPhy IO)", L"keyboard", 0x19f5,
                     {0xa011, 0x8f01, 0x2620, 0x1030, 0x1031, 0x1032, 0x1033, 0x1034, 0x1035, 0x1036,
                      0x1037, 0x1038, 0x103a, 0x103b, 0x103c})
            .chan({ch(0x01, -2)})
            .steps({ex({0x00, 0x55, 0x04, 0x00, 0x10, 0x10, 0x00, 0x00, 0x00}, PARSE {
                        if (pid == 0x2620 && f.size() >= 3 && f[0] == 0xaa && f[1] == 0x04 &&
                            f[2] == 0xff)
                            return acceptFailed(
                                part, L"keyboard gives no battery level over its 2.4 GHz dongle");
                        if (f.size() < 9 || f[0] != 0xaa || f[1] != 0x04 || f[5] != 0 ||
                            f[6] != 0)
                            return false;
                        part.state["_nuphyMode"] = f[8] <= 7 ? f[8] : 0;
                        return true;
                    }),
                    exFn(
                        [](const TableReading& reading, Bytes& request) {
                            request = nuphyFuncRequest(nuphyOffset(reading));
                            return true;
                        },
                        PARSE {
                            const int offset = nuphyOffset(now);
                            return parseNuphyBattery(f, offset, pid, part);
                        })})
            .fallback({ex(nuphyFuncRequest(0x20), PARSE {
                return parseNuphyBattery(f, 0x20, pid, part);
            })}));
    entries.push_back(
        TableBuilder(L"AJAZZ AJ200 (NL AI)", L"mouse", 0x363c,
                     {0xed00, 0xed05, 0xed08, 0xed0a, 0xed0c, 0xed1c, 0xed1e, 0xed26, 0xfc08, 0xfc0a,
                      0xfc0c, 0xfc1c, 0xfc1e, 0xfc26})
            .chan({ch(0xffa0, 0x02)})
            .steps({ex({0x0b, 0x13, 0x00}, PARSE {
                (void)pid;
                (void)now;
                if (f.size() < 21 || (f[0] != 0x0a && f[0] != 0x0b) || f[1] != 0x13 ||
                    f[2] < 18 || f[3] != 0 || f[18] < 1 || f[18] > 100)
                    return false;
                return acceptBattery(part, f[18], f[17] == 1 && f[20] != 1);
            })}));
    entries.push_back(
        TableBuilder(L"AJAZZ AJ179 V2", L"mouse", 0x249a, {0x5c2f})
            .chan({ch(-1, -1, 2)})
            .steps({exPad({0x00, 0x10}, 33, parseAj179)})
            .fallback({exPad({0x10}, 32, parseAj179)}));
    entries.push_back(
        TableBuilder(L"AJAZZ AJ179 V2 (cable)", L"mouse", 0x248a, {0x5c2e, 0x5d2e, 0x5e2e})
            .wired()
            .chan({ch(-1, -1, 2)})
            .steps({exPad({0x00, 0x10}, 33, parseAj179)})
            .fallback({exPad({0x10}, 32, parseAj179)}));
    entries.push_back(
        TableBuilder(L"Keychron Nape Pro", L"mouse", 0x3434, {0xd026, 0xd027, 0x0440})
            .chan({ch(0xff60, 0x61)})
            .steps({ex({0x00, 0xb2}, PARSE {
                        (void)now;
                        if (pid == 0x0440)
                            return true;
                        if (!napeLinked(f))
                            return false;
                        return true;
                    }),
                    ex({0x00, 0xa7, 0x31}, PARSE {
                        (void)pid;
                        (void)now;
                        if (f.size() < 4 || f[0] != 0xa7 || f[1] != 0x31 || f[2] < 1 || f[2] > 100)
                            return false;
                        return acceptBattery(part, f[2], f[3] == 1);
                    })}));
    entries.push_back(
        TableBuilder(L"GameSir Nova 2 Lite", L"controller", 0x3537, {0x1098, 0x100f})
            .chan({ch(0xff7a)})
            .steps({ex({0x00, 0x01, 0x01}, PARSE {
                (void)pid;
                (void)now;
                if (f.size() < 19 || f[0] == 0xf4)
                    return false;
                if (f[18] == 0xff)
                    return acceptCharging(part, true);
                if (f[18] >= 1)
                    return acceptBattery(part, std::min<unsigned>(f[18], 100), false);
                return false;
            })}));
    entries.push_back(
        TableBuilder(L"GameSir Super Nova", L"controller", 0x3537, {0x103e})
            .chan({ch(0xffa0, 0x01)})
            .steps({exPad({0x07, 0x03, 0x0a, 0x01}, 32, PARSE {
                (void)pid;
                (void)now;
                if (f.size() < 15 || f[0] != 0x06 || f[2] != 0x0a || f[3] != 0x01)
                    return false;
                if (f[13] == 0xff)
                    return acceptCharging(part, true);
                if (f[13] >= 1)
                    return acceptBattery(part, std::min<unsigned>(f[13], 100), false);
                return false;
            })}));
    entries.push_back(
        TableBuilder(L"BEITONG BTP-KP70A", L"controller", 0x20bc, {0x5130})
            .chan({ch(0x00ff, 0x03)})
            .steps({exPad({0x02, 0x15}, 64,
                          PARSE {
                              (void)pid;
                              (void)now;
                              if (f.size() < 5 || f[0] != 0x02 || f[1] != 0x15 || f[2] < 1 ||
                                  f[2] > 100)
                                  return false;
                              return acceptBattery(part, f[2], (f[4] & 0x0f) == 1);
                          },
                          2000)}));
    entries.push_back(
        TableBuilder(L"MCHOSE K87 V3, G87 V3 (2.4G)", L"keyboard", 0x3837, {0x1015})
            .chan({ch(0xff80, 0x01)})
            .steps({exFn(
                [](const TableReading&, Bytes& request) {
                    request = qhwRequest();
                    return true;
                },
                PARSE {
                    (void)pid;
                    (void)now;
                    if (f.size() < 10 || f[0] != 0x4d || f[1] != 1 || f[2] != 3 || f[3] != 2 ||
                        f[4] != 4 || f[5] != 9 || f[8] > 2 || f[9] < 1 || f[9] > 100)
                        return false;
                    return acceptBattery(part, f[9], f[8] == 1);
                })}));
    entries.push_back(hecateEntry(L"HECATE G5 Max", {0xa00b}, 0xd0, L"mi_03&col03", L"mi_03&col04"));
    entries.push_back(
        hecateEntry(L"HECATE G5 Max (dock base)", {0xa228}, 0xd0, L"mi_04&col03", L"mi_04&col04"));
    entries.push_back(
        hecateEntry(L"HECATE G5 MAX v2", {0xa23f}, 0xd0, L"mi_04&col03", L"mi_04&col04"));
    entries.push_back(hecateEntry(L"HECATE G5 Max (cable)", {0xa211, 0xa229, 0xa23e}, 0xe0,
                                  L"mi_03&col02", L"mi_03&col03", L"HECATE G5 Max", true));
    entries.push_back(hecateEntry(L"HECATE G3 Max", {0xa22b, 0xa226}, 0xd0, L"mi_03&col03",
                                  L"mi_03&col04", L"HECATE G3 Max"));
    entries.push_back(hecateEntry(L"HECATE G3 Max (cable)", {0xa22a, 0xa225}, 0xe0,
                                  L"mi_03&col02", L"mi_03&col03", L"HECATE G3 Max", true));
    entries.push_back(
        TableBuilder(L"ATK X1 NearLink", L"mouse", 0x373b, {0x108c})
            .chan({ch(0xffb2), ch(0xffb1)})
            .steps({evisionPowerStep(0x05)})
            .fallback({evisionPowerStep(0x04)}, true));
    entries.push_back(
        TableBuilder(L"ATK X1 NearLink", L"mouse", 0x373b, {0x108b, 0x1179, 0x11b5, 0x1156})
            .chan({ch(0xffb2), ch(0xffb1)})
            .steps({evisionPowerStep(0x04)})
            .fallback({evisionPowerStep(0x05)}, true));
    entries.push_back(
        TableBuilder(L"EWEADN DK87 / DK68 / DK75 / T75 (2.4 GHz receiver)", L"keyboard", 0x056d,
                     {0xc077})
            .chan({ch(0xff87), ch(0xff88)})
            .steps({exPad({0x06, 0x1f, 0x00, 0x00, 0x19, 0x38, 0x00, 0x00}, 33, PARSE {
                (void)pid;
                (void)now;
                const int o = (!f.empty() && f[0] == 0x06 && f.size() >= 2 && f[1] == 0x1f)
                                  ? 1
                                  : ((!f.empty() && f[0] == 0x1f) ? 0 : -1);
                if (o < 0 || f.size() < static_cast<size_t>(o) + 10 ||
                    f[static_cast<size_t>(o) + 1] != 0x00)
                    return false;
                const unsigned level = f[static_cast<size_t>(o) + 7];
                const unsigned state = f[static_cast<size_t>(o) + 8];
                if (state == 2)
                    return acceptBattery(part, 100, false);
                if (level < 1 || level > 100)
                    return false;
                return acceptBattery(part, level, state == 1);
            })}));
    entries.push_back(
        TableBuilder(L"Icefall PRO G375 (I-CHIP)", L"keyboard", 0x379a, {0x0921})
            .chan({ch(0xff87, 0x20)})
            .steps({exPad({0x06, 0x1f, 0x00, 0x00, 0x02, 0x21, 0x00, 0x00}, 64, PARSE {
                (void)pid;
                (void)now;
                const int o = (!f.empty() && f[0] == 0x06 && f.size() >= 2 && f[1] == 0x1f)
                                  ? 1
                                  : ((!f.empty() && f[0] == 0x1f) ? 0 : -1);
                if (o < 0 || f.size() < static_cast<size_t>(o) + 9 ||
                    f[static_cast<size_t>(o) + 6] != 0x55)
                    return false;
                const unsigned level = f[static_cast<size_t>(o) + 7];
                if (level < 1 || level > 100)
                    return false;
                return acceptBattery(part, level,
                                     f[static_cast<size_t>(o) + 8] != 0 && level < 100);
            })}));
    for (const bool wired : {false, true}) {
        const wchar_t* name = wired ? L"AJAZZ AJ159 NearLink (cable)" : L"AJAZZ AJ159 NearLink";
        const std::vector<unsigned> pids =
            wired ? std::vector<unsigned>{0x6d25, 0x6d26, 0x6d2e}
                  : std::vector<unsigned>{0x6425, 0x6426, 0x642e};
        TableBuilder builder(name, L"mouse", 0x7768, pids);
        builder.family(L"AJAZZ AJ159 NearLink").wired(wired).chan({ch(0xffb2)});
        builder.steps({exPad({0x06, 0x05, 0x01, 0x00, 0x00, 0x00}, 64,
                             [wired](const Bytes& f, unsigned pid, const TableReading& now,
                                     TableReading& part) -> bool {
            (void)pid;
            (void)now;
            if (f.size() >= 8 && f[0] == 0x06 && f[1] == 0xfa && f[2] == 0x03 && f[5] == 0x03) {
                if (f[6] < 1 || f[6] > 100)
                    return false;
                return acceptBattery(part, f[6], wired && f[7] == 1);
            }
            if (f.size() < 14 || f[0] != 0x06 || f[1] != 0x05)
                return false;
            if (f[7] == 0 && f[8] == 0)
                return false;
            if (f[13] < 1 || f[13] > 100)
                return false;
            return acceptCapacity(part, f[13]);
        })});
        entries.push_back(std::move(builder));
    }
    struct KeychronLinkModel {
        unsigned vendorId;
        const wchar_t* name;
        std::vector<unsigned> pids;
    };
    const KeychronLinkModel kKeychronModels[] = {
        {0x3434, L"Keychron Ultra-Link 8K", {0xd028}},
        {0x362d, L"SKN Ultra-Link 8K", {0xd028}},
        {0x362d, L"Keychron Link-KM", {0xd107, 0xd108}},
        {0x391d,
         L"VGN (Keychron platform)",
         {0x103c, 0x103d, 0x1045, 0x1023, 0x1024, 0x1042, 0x1043, 0x1025, 0x1026, 0x1a35, 0x1a36,
          0x1a3e, 0x1a20, 0x1a21, 0x1a3b, 0x1a3c, 0x1a22, 0x1a23}},
    };
    for (const auto& model : kKeychronModels) {
        entries.push_back(
            TableBuilder(model.name, L"mouse", model.vendorId, model.pids)
                .chan({ch(0xffc1, 0x01)})
                .steps({exPad({0xb3, 0x06}, 64, PARSE {
                    (void)pid;
                    (void)now;
                    if (f.size() >= 6 && f[0] == 0xb6 && f[1] == 0xe2) {
                        if (f[3] != 1)
                            return false;
                        if (f[5] < 1 || f[5] > 100)
                            return false;
                        return acceptBattery(part, f[5], f[4] != 0);
                    }
                    if (f.size() < 21 || f[0] != 0xb4 || f[1] != 0x06)
                        return false;
                    if ((f[20] & 0x7f) == 0 || (f[20] & 0x7f) > 100)
                        return acceptOffline(part);
                    return acceptBattery(part, f[20] & 0x7f, f[20] >= 0x80);
                })}));
    }
    entries.push_back(
        TableBuilder(L"Razer BlackShark V3", L"headset", 0x1532, {0x0576, 0x0577, 0x0579, 0x057a})
            .chan({ch(0xff14, 0x01)})
            .steps({blackSharkV3Battery()}));
    entries.push_back(
        TableBuilder(L"Razer BlackShark V3 for PlayStation", L"headset", 0x1532, {0x101e})
            .chan({ch(0xff14, 0x01)})
            .steps({blackSharkV3Battery()}));
    entries.push_back(TableBuilder(L"MCHOSE V9 PRO", L"headset", 0x291d, {0x385d})
                          .product(L"\\b[VG]9\\s*PRO\\b")
                          .chan({ch(0xff90)})
                          .steps({exPad({0x55, 0x65, 0x01}, 64, parseMchoseStatus)}));
    entries.push_back(
        TableBuilder(L"ENDORFY Viro Wireless", L"headset", 0x3738, {0x00ee, 0x0072, 0x00f0})
            .chan({ch(0xff13, 0x01)})
            .steps({exPad({0x55, 0x65, 0x01}, 64, parseMchoseStatus)}));
    entries.push_back(
        TableBuilder(L"Logitech G633, G933", L"headset", LOGITECH, {0x0a5c, 0x0a89, 0x0a5b, 0x0a87})
            .chan({ch(0xff43, 0x0202)})
            .steps({hidppVoltageStep({0x08, 0x0a}, G633_CURVE)}));
    entries.push_back(TableBuilder(L"Logitech G733", L"headset", LOGITECH, {0x0afe})
                          .chan({ch(0xff43, 0x0202)})
                          .steps({hidppVoltageStep({0x08, 0x0a}, G733_0AFE_CURVE)}));
    entries.push_back(TableBuilder(L"Logitech G733", L"headset", LOGITECH, {0x0ab5})
                          .chan({ch(0xff43, 0x0202)})
                          .steps({hidppVoltageStep({0x08, 0x0a}, G733_0AB5_CURVE)}));
    entries.push_back(TableBuilder(L"Logitech G733", L"headset", LOGITECH, {0x0b1f})
                          .chan({ch(0xff43, 0x0202)})
                          .steps({hidppVoltageStep({0x08, 0x0a}, G733_0B1F_CURVE)}));
    entries.push_back(TableBuilder(L"Logitech G533", L"headset", LOGITECH, {0x0a66})
                          .chan({ch(0xff43, 0x0202, 3)})
                          .steps({hidppVoltageStep({0x07, 0x01}, G533_CURVE)}));
    entries.push_back(TableBuilder(L"Logitech G535", L"headset", LOGITECH, {0x0ac4})
                          .chan({ch(0xff43, 0x0202), ch(0x0c, 0x01, 3)})
                          .steps({hidppVoltageStep({0x05, 0x0d}, G535_CURVE)}));
    entries.push_back(TableBuilder(L"Logitech G PRO", L"headset", LOGITECH, {0x0aa7, 0x0aaa, 0x0afb, 0x0afc})
                          .chan({ch(0xff43, 0x0202)})
                          .steps({hidppVoltageStep({0x06, 0x0d}, GPRO_CURVE)}));
    entries.push_back(TableBuilder(L"Logitech PRO X Wireless", L"headset", LOGITECH, {0x0aba})
                          .chan({ch(0xff43, 0x0202)})
                          .steps({hidppVoltageStep({0x06, 0x0d}, PRO_X_WIRELESS_CURVE)}));
    entries.push_back(TableBuilder(L"FIFINE HT6", L"headset", 0x3142, {0x00c3})
                          .chan({ch(0xff90, 0x01)})
                          .steps({exPad({0x55, 0x65, 0x01, 0x00}, 64, parseMchoseStatus)}));
    entries.push_back(
        TableBuilder(L"Corsair HS80 RGB, Virtuoso XT (cable)", L"headset", 0x1b1c, {0x0a69, 0x0a62})
            .family(L"Corsair HS80 RGB, Virtuoso XT")
            .wired()
            .chan({ch(0xff42, 0x01)})
            .steps({bragiStep({}, BRAGI_RECEIVER, 0x0f, parseBragiBatteryValue)}));
    entries.push_back(TableBuilder(L"Corsair SABRE v3 PRO", L"mouse", 0x1b1c, {0x2b42})
                          .chan({ch(0xff42, 0x01)})
                          .steps({ex(pad({0x00, 0x01, 0x01, 0x01, 0x02, 0x0f}, 513), slipstreamV2(0x01))}));
    entries.push_back(TableBuilder(L"Corsair SABRE v3 PRO (cable)", L"mouse", 0x1b1c, {0x2b43})
                          .wired()
                          .chan({ch(0xff42, 0x01)})
                          .steps({ex(pad({0x00, 0x00, 0x01, 0x01, 0x02, 0x0f}, 65), slipstreamV2(0x00))}));
    entries.push_back(
        TableBuilder(L"Razer BlackShark V2 HyperSpeed, Kraken V4 (dongle)", L"headset", 0x1532,
                     {0x0565, 0x056c})
            .chan({ch(0xff14, 0x01)})
            .steps({razerMediaTekStep(0x80)}));
    entries.push_back(
        TableBuilder(L"Razer BlackShark V2 HyperSpeed, Kraken V4, Kraken V4 Pro (cable)", L"headset",
                     0x1532, {0x056e, 0x056b, 0x0567})
            .chan({ch(0xff14, 0x01)})
            .steps({razerMediaTekStep(0x00)}));
    {
        const unsigned char body[] = {0x12, 0x00, 0x03, 0x00};
        Bytes request = {0x01, 0xeb, 0xfe, 0x01, 0x00, 0x04, 0x00, 0x04, 0x00, 0x04, 0x00,
                         eposCrc(body, 4), 0x00, 0x12, 0x00, 0x03, 0x00};
        entries.push_back(TableBuilder(L"EPOS BTD 800", L"headset", 0x1395, {0x0382})
                              .chan({ch(0xffff, 0x01)})
                              .steps({ex(std::move(request), parseEposBattery)}));
    }
    entries.push_back(
        TableBuilder(L"Razer Barracuda X Chroma", L"headset", 0x1532, {0x0574})
            .chan({ch(0xff14, 0x01)})
            .steps({razerMediaTekStep(0x80),
                    ex(razerHeadsetRequest(0x2a), PARSE {
                        (void)pid;
                        (void)now;
                        if (f.size() < 14 || f[0] != 0x02 || f[10] != 0x2a || f[12] != 0x01 ||
                            f[13] > 1)
                            return false;
                        return acceptCharging(part, f[13] == 1);
                    })}));
    entries.push_back(
        TableBuilder(L"Razer BlackShark V2 Pro (2020), Nari, Barracuda X (2021)", L"headset", 0x1532,
                     {0x0528, 0x051c, 0x0536})
            .chan({ch(0xff00, 0x01)})
            .steps({avneraStep(
                {0xff, 0x0a, 0x00, 0xfd, 0x04, 0x12, 0xf1, 0x02, 0x05},
                PARSE {
                    (void)pid;
                    (void)now;
                    if (f.size() < 14 || f[0] != 0xff || f[1] != 0x0f || f[3] != 0xfe)
                        return false;
                    const int mv = (f[12] << 8) | f[13];
                    if (mv == 0)
                        return acceptOffline(part);
                    if (f[11] == 0x06) {
                        part.hasVoltage = true;
                        part.voltageMv = mv;
                        return acceptBattery(part, 100, false);
                    }
                    part.hasVoltage = true;
                    part.voltageMv = mv;
                    return acceptBattery(part, fromVoltage(mv, LI_ION), f[11] == 0x09);
                },
                100)}));
    entries.push_back(
        TableBuilder(L"Razer Nari Essential", L"headset", 0x1532, {0x051e})
            .chan({ch(0xff00, 0x01)})
            .steps({avneraStep(
                {0xff, 0x0a, 0x00, 0xfd, 0x04, 0x12, 0xf1, 0x02, 0x05},
                PARSE {
                    (void)pid;
                    (void)now;
                    if (f.size() < 15 || f[0] != 0xff || f[1] != 0x0f || f[3] != 0xfe)
                        return false;
                    const int mv = (f[12] << 8) | f[13];
                    if (mv == 0)
                        return acceptOffline(part);
                    part.hasVoltage = true;
                    part.voltageMv = mv;
                    const double capacity = f[14] >= 1 && f[14] <= 100 ? f[14] : fromVoltage(mv, LI_ION);
                    return acceptBattery(part, capacity, f[11] == 0x09);
                },
                100)}));
    entries.push_back(
        TableBuilder(L"Razer BlackShark V3 X HyperSpeed", L"headset", 0x1532, {0x057d, 0x057c})
            .chan({ch(0xff82, 0x01)})
            .steps({blackSharkV3xStep(0x80, [](double v, const TableReading&, TableReading& out) {
                        if (v >= 1 && v <= 100)
                            return acceptCapacity(out, v);
                        return acceptOffline(out);
                    }),
                    blackSharkV3xStep(0x84, [](double v, const TableReading&, TableReading& out) {
                        return acceptCharging(out, v == 1);
                    })}));
    entries.push_back(
        TableBuilder(L"ASUS ROG Strix Go 2.4", L"headset", 0x0b05, {0x18d6})
            .steps({avneraStep({0xff, 0x08, 0x00, 0xfd, 0x04, 0x12, 0xf1, 0x03, 0x52, 0x01},
                               parseStrixGo, 35, 3)}));
    entries.push_back(
        TableBuilder(L"ASUS ROG Delta II, Pelta, Cetra SpeedNova", L"headset", 0x0b05,
                     {0x1afa, 0x1d41, 0x1b84, 0x1ad3})
            .chan({ch(0xff00, 0x01)})
            .steps({exPad({0xcc, 0x12, 0x07}, 64, PARSE {
                        (void)pid;
                        (void)now;
                        if (f.size() < 9 || f[0] != 0xcc)
                            return false;
                        if ((f[1] == 0xff && f[2] == 0xaa) ||
                            (f[1] == 0x12 && f[2] == 0x07 && f[5] == 0xff && f[6] == 0xaa))
                            return acceptOffline(part);
                        if (f[1] != 0x12 || f[2] != 0x07 || f[6] > 100)
                            return false;
                        return acceptCapacity(part, f[6]);
                    }),
                    exPad({0xcc, 0x12, 0x08}, 64, PARSE {
                        (void)pid;
                        (void)now;
                        if (f.size() < 6 || f[0] != 0xcc || f[1] != 0x12 || f[2] != 0x08)
                            return false;
                        return acceptCharging(part, f[5] == 1);
                    })}));
}

#undef PARSE

} // namespace

void appendTableEntriesPartB(std::vector<TableEntry>& entries) { appendTableDataB(entries); }

} // namespace system_monitor::battery_hid
