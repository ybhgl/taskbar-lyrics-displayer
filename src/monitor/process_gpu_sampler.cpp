#include "monitor/process_gpu_sampler.h"
#include "monitor/gpu_instance_name.h"

#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <cwctype>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace system_monitor {
namespace {

constexpr size_t kTopProcessCount = 8;
constexpr wchar_t kGpuEngineCounterPath[] = L"\\GPU Engine(*)\\Utilization Percentage";

std::wstring normalizeEngineName(std::wstring raw) {
    if (raw.empty())
        return raw;
    // 去掉尾部实例后缀 "_N" 后再匹配。
    const size_t underscore = raw.find_last_of(L'_');
    if (underscore != std::wstring::npos && underscore > 0 && underscore + 1 < raw.size() &&
        raw[underscore + 1] >= L'0' && raw[underscore + 1] <= L'9')
        raw.resize(underscore);
    const std::wstring original = raw;
    for (auto& ch : raw)
        ch = static_cast<wchar_t>(towlower(ch));
    if (raw == L"3d")
        return L"3D";
    if (raw == L"copy")
        return L"Copy";
    if (raw == L"videoencode")
        return L"Video Encode";
    if (raw == L"videodecode")
        return L"Video Decode";
    if (raw == L"videoprocessing")
        return L"Video Processing";
    if (raw == L"compute")
        return L"Compute";
    if (raw == L"graphics")
        return L"Graphics";
    if (raw == L"security")
        return L"Security";
    if (raw == L"vr")
        return L"VR";
    return original;
}

bool scanDigitsAfter(const std::wstring& text, const wchar_t* token, unsigned& value) {
    const wchar_t* found = wcsstr(text.c_str(), token);
    if (!found)
        return false;
    const wchar_t* p = found + wcslen(token);
    if (*p < L'0' || *p > L'9')
        return false;
    unsigned parsed = 0;
    while (*p >= L'0' && *p <= L'9') {
        parsed = parsed * 10 + static_cast<unsigned>(*p - L'0');
        ++p;
    }
    value = parsed;
    return true;
}

// "pid_<n>_luid_..._eng_<k>_engtype_<type>[_part_<n>]" → PID 与引擎名称。
bool parseGpuProcessInstance(const std::wstring& instance, uint32_t& pid,
                             std::wstring& engineName) {
    if (instance.rfind(L"pid_", 0) != 0)
        return false;
    const wchar_t* start = instance.c_str() + 4;
    wchar_t* end = nullptr;
    const unsigned long parsedPid = wcstoul(start, &end, 10);
    if (!end || end == start)
        return false;
    pid = static_cast<uint32_t>(parsedPid);

    engineName.clear();
    const wchar_t* engType = wcsstr(instance.c_str(), L"_engtype_");
    if (engType) {
        const wchar_t* nameStart = engType + 9;
        const wchar_t* part = wcsstr(nameStart, L"_part_");
        std::wstring raw = part ? std::wstring(nameStart, part) : std::wstring(nameStart);
        engineName = normalizeEngineName(std::move(raw));
    }
    if (engineName.empty()) {
        unsigned ordinal = 0;
        if (scanDigitsAfter(instance, L"_eng_", ordinal))
            engineName = L"Engine " + std::to_wstring(ordinal);
    }
    return true;
}

} // namespace

struct ProcessGpuSampler::Impl {
    HQUERY query = nullptr;
    HCOUNTER counter = nullptr;
    bool available = false;
    bool opened = false;

    void open() {
        if (opened)
            return;
        opened = true;
        if (PdhOpenQueryW(nullptr, 0, &query) != ERROR_SUCCESS) {
            query = nullptr;
            return;
        }
        if (PdhAddEnglishCounterW(query, kGpuEngineCounterPath, 0, &counter) != ERROR_SUCCESS) {
            PdhCloseQuery(query);
            query = nullptr;
            counter = nullptr;
            return;
        }
        // 首次 collect 只建立基线，后续 collect 才有可用百分比。
        PdhCollectQueryData(query);
        available = true;
    }

    void close() {
        if (query) {
            PdhCloseQuery(query);
            query = nullptr;
            counter = nullptr;
        }
        available = false;
        opened = false;
    }

    bool readItems(std::vector<std::uint8_t>& buffer,
                   std::vector<PDH_FMT_COUNTERVALUE_ITEM_W>& items) {
        DWORD bufferSize = 0;
        DWORD itemCount = 0;
        PDH_STATUS status =
            PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &bufferSize, &itemCount, nullptr);
        if (status != PDH_MORE_DATA || bufferSize == 0 || itemCount == 0)
            return false;
        for (int attempt = 0; attempt < 2; ++attempt) {
            if (buffer.size() < bufferSize)
                buffer.resize(bufferSize);
            DWORD actual = static_cast<DWORD>(buffer.size());
            status = PdhGetFormattedCounterArrayW(
                counter, PDH_FMT_DOUBLE, &actual, &itemCount,
                reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data()));
            if (status == ERROR_SUCCESS) {
                items.resize(itemCount);
                memcpy(items.data(), buffer.data(), itemCount * sizeof(PDH_FMT_COUNTERVALUE_ITEM_W));
                return true;
            }
            if (status != PDH_MORE_DATA)
                return false;
            bufferSize = actual;
        }
        return false;
    }
};

ProcessGpuSampler::ProcessGpuSampler() : impl_(std::make_unique<Impl>()) {}
ProcessGpuSampler::~ProcessGpuSampler() {
    if (impl_)
        impl_->close();
}

void ProcessGpuSampler::reset() {
    impl_->close();
}

std::vector<ProcessUsageSample> ProcessGpuSampler::sample(
    const std::unordered_map<uint32_t, std::wstring>& pidNames,
    std::unordered_map<std::wstring, std::vector<ProcessUsageSample>>* processesByAdapter) {
    std::vector<ProcessUsageSample> result;
    if (processesByAdapter)
        processesByAdapter->clear();
    impl_->open();
    if (!impl_->available)
        return result;
    if (PdhCollectQueryData(impl_->query) != ERROR_SUCCESS)
        return result;

    std::vector<std::uint8_t> buffer;
    std::vector<PDH_FMT_COUNTERVALUE_ITEM_W> items;
    if (!impl_->readItems(buffer, items))
        return result;

    struct Aggregate {
        double maxPercent = 0.0;
        std::wstring engine;
    };
    std::unordered_map<uint32_t, Aggregate> byPid;
    std::unordered_map<std::wstring, std::unordered_map<uint32_t, Aggregate>> byAdapter;
    for (const auto& item : items) {
        const auto& value = item.FmtValue;
        // PDH_CSTATUS_VALID_DATA(0) 与 PDH_CSTATUS_NEW_DATA(1) 都是有效状态；
        // 只接受 NEW_DATA 会让缓冲池实例等返回 VALID_DATA 的条目整批丢失。
        if ((value.CStatus != PDH_CSTATUS_VALID_DATA &&
             value.CStatus != PDH_CSTATUS_NEW_DATA) ||
            !item.szName)
            continue;
        if (!std::isfinite(value.doubleValue))
            continue;
        const double percent = std::clamp(value.doubleValue, 0.0, 100.0);
        uint32_t pid = 0;
        std::wstring engine;
        if (!parseGpuProcessInstance(item.szName, pid, engine) || pid <= 4)
            continue;
        const auto takeMax = [&](Aggregate& aggregate) {
            if (aggregate.engine.empty() || percent > aggregate.maxPercent) {
                aggregate.maxPercent = percent;
                aggregate.engine = engine;
            }
        };
        takeMax(byPid[pid]);
        uint32_t luidLow = 0;
        uint32_t luidHigh = 0;
        unsigned physicalIndex = 0;
        if (parseGpuLuidInstance(item.szName, luidLow, luidHigh, physicalIndex)) {
            const std::wstring adapterId = formatGpuLuidId(luidLow, luidHigh);
            takeMax(byAdapter[adapterId][pid]);
        }
    }
    if (byPid.empty())
        return result;

    const auto buildRows = [&](std::unordered_map<uint32_t, Aggregate>& source) {
        std::vector<std::pair<uint32_t, Aggregate>> rows(source.begin(), source.end());
        std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
            if (a.second.maxPercent != b.second.maxPercent)
                return a.second.maxPercent > b.second.maxPercent;
            return a.first < b.first;
        });
        std::vector<ProcessUsageSample> output;
        output.reserve(std::min(rows.size(), kTopProcessCount));
        for (const auto& [pid, aggregate] : rows) {
            ProcessUsageSample process;
            const auto nameIt = pidNames.find(pid);
            process.name = nameIt != pidNames.end() && !nameIt->second.empty()
                               ? nameIt->second
                               : L"PID " + std::to_wstring(pid);
            process.pid = pid;
            process.gpuPercent = aggregate.maxPercent;
            process.gpuEngineName = aggregate.engine;
            output.push_back(std::move(process));
            if (output.size() >= kTopProcessCount)
                break;
        }
        return output;
    };

    result = buildRows(byPid);
    if (processesByAdapter) {
        for (auto& [adapterId, perProcess] : byAdapter)
            (*processesByAdapter)[adapterId] = buildRows(perProcess);
    }
    return result;
}

} // namespace system_monitor
