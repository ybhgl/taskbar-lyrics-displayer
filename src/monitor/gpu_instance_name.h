#pragma once

#include <cstdint>
#include <cwchar>
#include <string>

namespace system_monitor {

// 解析 PDH GPU 实例名中的 LUID 与物理适配器序号。
// 实例名格式为 luid_0x<HighPart>_0x<LowPart>[_phys_<n>]（注意高位在前，与 DXGI
// 结构体 LowPart/HighPart 的字段顺序相反）。
inline bool parseGpuLuidInstance(const std::wstring& name, uint32_t& luidLow,
                                 uint32_t& luidHigh, unsigned& physicalIndex) {
    const wchar_t* luid = wcsstr(name.c_str(), L"luid_0x");
    if (!luid)
        return false;
    wchar_t* end = nullptr;
    const unsigned long first = wcstoul(luid + 7, &end, 16);
    if (!end || *end != L'_')
        return false;
    const wchar_t* secondStart = end + 1;
    if (wcsncmp(secondStart, L"0x", 2) != 0)
        return false;
    const unsigned long second = wcstoul(secondStart + 2, &end, 16);
    if (!end)
        return false;
    luidHigh = static_cast<uint32_t>(first);
    luidLow = static_cast<uint32_t>(second);
    physicalIndex = 0;
    const wchar_t* phys = wcsstr(end, L"phys_");
    if (phys)
        physicalIndex = static_cast<unsigned>(wcstoul(phys + 5, nullptr, 10));
    return true;
}

inline std::wstring formatGpuLuidId(uint32_t low, uint32_t high) {
    wchar_t text[40]{};
    swprintf_s(text, L"gpu-%08lX-%08lX", static_cast<unsigned long>(low),
               static_cast<unsigned long>(high));
    return text;
}

struct ParsedGpuEngineInstance {
    uint32_t luidLow = 0;
    uint32_t luidHigh = 0;
    unsigned physicalIndex = 0;
    unsigned engineIndex = 0;
    std::wstring engineType;
    std::wstring engineKey;
};

// 解析 PDH GPU Engine 实例名：pid_<n>_luid_0x<High>_0x<Low>_phys_<n>_eng_<n>_engtype_<type>。
inline bool parseGpuEngineInstance(const std::wstring& name, ParsedGpuEngineInstance& out) {
    unsigned physicalIndex = 0;
    if (!parseGpuLuidInstance(name, out.luidLow, out.luidHigh, physicalIndex))
        return false;
    out.physicalIndex = physicalIndex;
    const wchar_t* luid = wcsstr(name.c_str(), L"luid_0x");
    const wchar_t* second = luid ? wcsstr(luid + 7, L"0x") : nullptr;
    if (!second)
        return false;
    wchar_t* end = nullptr;
    wcstoul(second + 2, &end, 16);
    if (!end)
        return false;
    const wchar_t* eng = wcsstr(end, L"eng_");
    const wchar_t* engType = wcsstr(end, L"engtype_");
    if (!eng || !engType)
        return false;
    out.engineIndex = static_cast<unsigned>(wcstoul(eng + 4, nullptr, 10));
    out.engineType = engType + 8;
    out.engineKey = std::to_wstring(out.engineIndex) + L"|" + out.engineType;
    return true;
}

} // namespace system_monitor
