/**
 * @file razer_devices.cpp
 * @brief Razer 已知型号表（移植自 battery-hub hid/drivers/razer-devices.js）。
 */
#include "monitor/battery/razer_devices.h"

#include <cwctype>

namespace system_monitor::battery_hid {
namespace {

const RazerDeviceInfo kRazerDevices[] = {
    {0x001fu, 0xffu, L"naga epic"},
    {0x0024u, 0xffu, L"mamba 2012 wired"},
    {0x0025u, 0xffu, L"mamba 2012 wireless"},
    {0x0032u, 0xffu, L"ouroboros"},
    {0x003eu, 0xffu, L"naga epic chroma"},
    {0x003fu, 0xffu, L"naga epic chroma dock"},
    {0x0044u, 0xffu, L"mamba wired"},
    {0x0045u, 0xffu, L"mamba wireless"},
    {0x0059u, 0x3fu, L"lancehead wired"},
    {0x005au, 0x3fu, L"lancehead wireless"},
    {0x0062u, 0x1fu, L"atheris receiver"},
    {0x006fu, 0x3fu, L"lancehead wireless receiver"},
    {0x0070u, 0x3fu, L"lancehead wireless wired"},
    {0x0072u, 0x3fu, L"mamba wireless receiver"},
    {0x0073u, 0x3fu, L"mamba wireless wired"},
    {0x0077u, 0x1fu, L"pro click receiver"},
    {0x007au, 0xffu, L"viper ultimate wired"},
    {0x007bu, 0xffu, L"viper ultimate wireless"},
    {0x007cu, 0x3fu, L"deathadder v2 pro wired"},
    {0x007du, 0x3fu, L"deathadder v2 pro wireless"},
    {0x0080u, 0x1fu, L"pro click wired"},
    {0x0083u, 0xffu, L"basilisk x hyperspeed"},
    {0x0086u, 0x1fu, L"basilisk ultimate wired"},
    {0x0088u, 0x1fu, L"basilisk ultimate receiver"},
    {0x008fu, 0x1fu, L"naga pro wired"},
    {0x0090u, 0x1fu, L"naga pro wireless"},
    {0x0094u, 0x1fu, L"orochi v2 receiver"},
    {0x0095u, 0x1fu, L"orochi v2 bluetooth"},
    {0x009au, 0x1fu, L"pro click mini receiver"},
    {0x009cu, 0x1fu, L"deathadder v2 x hyperspeed"},
    {0x009eu, 0x1fu, L"viper mini se wired"},
    {0x009fu, 0x1fu, L"viper mini se wireless"},
    {0x00a4u, 0x1fu, L"mouse dock pro"},
    {0x00a5u, 0x1fu, L"viper v2 pro wired"},
    {0x00a6u, 0x1fu, L"viper v2 pro wireless"},
    {0x00a7u, 0x1fu, L"naga v2 pro wired"},
    {0x00a8u, 0x1fu, L"naga v2 pro wireless"},
    {0x00aau, 0x1fu, L"basilisk v3 pro wired"},
    {0x00abu, 0x1fu, L"basilisk v3 pro wireless"},
    {0x00afu, 0x1fu, L"cobra pro wired"},
    {0x00b0u, 0x1fu, L"cobra pro wireless"},
    {0x00b3u, 0x1fu, L"hyperpolling wireless dongle"},
    {0x00b4u, 0x1fu, L"naga v2 hyperspeed receiver"},
    {0x00b6u, 0x1fu, L"deathadder v3 pro wired"},
    {0x00b7u, 0x1fu, L"deathadder v3 pro wireless"},
    {0x00b8u, 0x1fu, L"viper v3 hyperspeed"},
    {0x00b9u, 0x1fu, L"basilisk v3 x hyperspeed"},
    {0x00beu, 0x1fu, L"deathadder v4 pro wired"},
    {0x00bfu, 0x1fu, L"deathadder v4 pro wireless"},
    {0x00c0u, 0x1fu, L"viper v3 pro wired"},
    {0x00c1u, 0x1fu, L"viper v3 pro wireless"},
    {0x00c2u, 0x1fu, L"deathadder v3 pro wired alt"},
    {0x00c3u, 0x1fu, L"deathadder v3 pro wireless alt"},
    {0x00c4u, 0x1fu, L"deathadder v3 hyperspeed wired"},
    {0x00c5u, 0x1fu, L"deathadder v3 hyperspeed wireless"},
    {0x00c7u, 0x1fu, L"pro click v2 vertical edition wired"},
    {0x00c8u, 0x1fu, L"pro click v2 vertical edition wireless"},
    {0x00ccu, 0x1fu, L"basilisk v3 pro 35k wired"},
    {0x00cdu, 0x1fu, L"basilisk v3 pro 35k wireless"},
    {0x00d0u, 0x1fu, L"pro click v2 wired"},
    {0x00d1u, 0x1fu, L"pro click v2 wireless"},
    {0x00d3u, 0x1fu, L"basilisk mobile wired"},
    {0x00d4u, 0x1fu, L"basilisk mobile receiver"},
    {0x00d6u, 0x1fu, L"basilisk v3 pro 35k phantom green edition wired"},
    {0x00d7u, 0x1fu, L"basilisk v3 pro 35k phantom green edition wireless"},
    {0x00dau, 0x1fu, L"cobra hyperspeed wired"},
    {0x00dbu, 0x1fu, L"cobra hyperspeed wireless"},
    {0x00deu, 0x1fu, L"viper v3 pro se wired"},
    {0x00dfu, 0x1fu, L"viper v3 pro se wireless"},
    {0x00e0u, 0x1fu, L"orochi v2 (2026) receiver"},
    {0x00e2u, 0x1fu, L"basilisk v4 pro wired"},
    {0x00e3u, 0x1fu, L"basilisk v4 pro receiver"},
    {0x00e7u, 0x1fu, L"naga v3 pro wired"},
    {0x00e8u, 0x1fu, L"naga v3 pro hyperspeed"},
    {0x00eau, 0x1fu, L"basilisk v4 hyperspeed receiver"},
    {0x00ebu, 0x1fu, L"basilisk v4 hyperspeed wired"},
    {0x00e5u, 0x1fu, L"viper v4 pro wired"},
    {0x00e6u, 0x1fu, L"viper v4 pro wireless"},
    {0x0258u, 0x1fu, L"blackwidow v3 mini hyperspeed wired"},
    {0x025au, 0x3fu, L"blackwidow v3 pro wired"},
    {0x025cu, 0x9fu, L"blackwidow v3 pro wireless"},
    {0x0271u, 0x9fu, L"blackwidow v3 mini hyperspeed wireless"},
    {0x0290u, 0x9fu, L"deathstalker v2 pro wireless"},
    {0x0292u, 0x1fu, L"deathstalker v2 pro wired"},
    {0x0296u, 0x9fu, L"deathstalker v2 pro tkl wireless"},
    {0x0298u, 0x1fu, L"deathstalker v2 pro tkl wired"},
    {0x02b9u, 0x1fu, L"blackwidow v4 mini hyperspeed wired"},
    {0x02bau, 0x9fu, L"blackwidow v4 mini hyperspeed wireless"},
    {0x02cdu, 0x1fu, L"joro"},
    {0x02d2u, 0x9fu, L"blackwidow v4 low profile tenkeyless hyperspeed wireless"},
    {0x02d4u, 0x1fu, L"blackwidow v4 low profile tenkeyless hyperspeed wired"},
    {0x02d5u, 0x9fu, L"blackwidow v4 tenkeyless hyperspeed wireless"},
    {0x02d7u, 0x1fu, L"blackwidow v4 tenkeyless hyperspeed wired"},
};

} // namespace

const RazerDeviceInfo* findRazerDevice(unsigned productId) {
    for (const auto& info : kRazerDevices) {
        if (info.productId == productId)
            return &info;
    }
    return nullptr;
}

std::wstring capitalizeWords(const std::wstring& text) {
    std::wstring out = text;
    bool start = true;
    for (auto& ch : out) {
        if (iswalnum(ch) || ch == L'_') {
            if (start)
                ch = static_cast<wchar_t>(towupper(ch));
            start = false;
        } else {
            start = true;
        }
    }
    return out;
}

} // namespace system_monitor::battery_hid
