#include "monitor/process_net_sampler.h"

#include "logging/runtime_logger.h"
#include "util/process_elevation.h"

#include <windows.h>
#include <sdkddkver.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace system_monitor {
namespace {

constexpr size_t kTopProcessCount = 8;
// PID 停止流量后仍保留在列表中的时间（与任务管理器接近）。
constexpr uint64_t kRecentActiveMs = 10'000;

// SRUM 实时 API（srumapi.dll）导出。
using SruStatsCallback = void(CALLBACK*)(void* context, void* recordSet);
using SruRegisterRealTimeStatsFn = int(__stdcall*)(int providerClass, SYSTEMTIME* startTime,
                                                   uint32_t flags, void* context,
                                                   SruStatsCallback callback,
                                                   void** registrationHandle,
                                                   void** initialRecordSet);
using SruUnregisterRealTimeStatsFn = void(__stdcall*)(void* registrationHandle);
using SruFreeRecordSetFn = void(__stdcall*)(void* recordSet);

constexpr int kProviderClassNetwork = 0;
// 0x100 实时模式 | 0x02 管理员按进程数据范围；0x01 为普通权限范围。
constexpr uint32_t kFlagsRealtimeAdmin = 0x102;
constexpr uint32_t kFlagsRealtimeUser = 0x101;
// 注册失败后的重试间隔：覆盖登录初期 SRUM 服务未就绪等瞬时失败。
constexpr uint64_t kRetryIntervalMs = 15'000;

struct SrumApi {
    HMODULE module = nullptr;
    SruRegisterRealTimeStatsFn registerFn = nullptr;
    SruUnregisterRealTimeStatsFn unregisterFn = nullptr;
    SruFreeRecordSetFn freeRecordSetFn = nullptr;
    bool resolved = false;

    bool ensure() {
        if (resolved)
            return module && registerFn && unregisterFn && freeRecordSetFn;
        resolved = true;
        module = LoadLibraryW(L"srumapi.dll");
        if (!module)
            return false;
        registerFn = reinterpret_cast<SruRegisterRealTimeStatsFn>(
            GetProcAddress(module, "SruRegisterRealTimeStats"));
        unregisterFn = reinterpret_cast<SruUnregisterRealTimeStatsFn>(
            GetProcAddress(module, "SruUnregisterRealTimeStats"));
        freeRecordSetFn = reinterpret_cast<SruFreeRecordSetFn>(
            GetProcAddress(module, "SruFreeRecordSet"));
        return registerFn && unregisterFn && freeRecordSetFn;
    }
};

SrumApi& sharedSrumApi() {
    static SrumApi api;
    return api;
}

uint64_t monotonicMilliseconds() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

// 反向工程的记录布局：_SRU_STATS_RECORD_SET 计数@0x00、记录指针@0x08；
// _SRU_STATS_RECORD 步长 0x40，Payload@0x28、FieldCount@0x30、Fields@0x38；
// _SRU_FIELD 步长 24，Id@0x00、Value@0x08；网络字段 id：3=上行、4=下行、6=进程 ID。
constexpr int kOffsetRecordSetCount = 0x00;
constexpr int kOffsetRecordSetRecords = 0x08;
constexpr int kRecordStride = 0x40;
constexpr int kOffsetRecordPayload = 0x28;
constexpr int kOffsetRecordFieldCount = 0x30;
constexpr int kOffsetRecordFields = 0x38;
constexpr int kFieldStride = 24;
constexpr int kOffsetFieldId = 0x00;
constexpr int kOffsetFieldValue = 0x08;
constexpr short kFieldIdUp = 3;
constexpr short kFieldIdDown = 4;
constexpr short kFieldIdPid = 6;
constexpr int kMaxRecords = 4096;
constexpr int kMaxFields = 64;

template <typename T>
T readAt(const std::uint8_t* base, int offset) {
    T value{};
    memcpy(&value, base + offset, sizeof(T));
    return value;
}

void enumerateNetworkRecords(void* recordSetPtr, const std::function<void(uint32_t, uint64_t, uint64_t)>& onRecord) {
    if (!recordSetPtr)
        return;
    const auto* base = static_cast<const std::uint8_t*>(recordSetPtr);
    int count = readAt<int32_t>(base, kOffsetRecordSetCount);
    if (count <= 0)
        return;
    count = std::min(count, kMaxRecords);
    const void* recordsPtr = readAt<const void*>(base, kOffsetRecordSetRecords);
    if (!recordsPtr)
        return;
    const auto* records = static_cast<const std::uint8_t*>(recordsPtr);
    for (int i = 0; i < count; ++i) {
        const std::uint8_t* record = records + static_cast<size_t>(i) * kRecordStride;
        const void* payload = readAt<const void*>(record, kOffsetRecordPayload);
        if (!payload)
            continue; // 全局汇总行，无按进程数据
        const uint16_t fieldCount = readAt<uint16_t>(record, kOffsetRecordFieldCount);
        if (fieldCount == 0 || fieldCount > kMaxFields)
            continue;
        const void* fieldsPtr = readAt<const void*>(record, kOffsetRecordFields);
        if (!fieldsPtr)
            continue;
        const auto* fields = static_cast<const std::uint8_t*>(fieldsPtr);
        uint32_t pid = 0;
        uint64_t down = 0;
        uint64_t up = 0;
        for (uint16_t k = 0; k < fieldCount; ++k) {
            const std::uint8_t* field = fields + static_cast<size_t>(k) * kFieldStride;
            const short id = readAt<short>(field, kOffsetFieldId);
            const uint64_t value = readAt<uint64_t>(field, kOffsetFieldValue);
            if (id == kFieldIdDown)
                down = value;
            else if (id == kFieldIdUp)
                up = value;
            else if (id == kFieldIdPid)
                pid = static_cast<uint32_t>(value);
        }
        if (pid != 0)
            onRecord(pid, down, up);
    }
}

} // namespace

struct ProcessNetSampler::Impl {
    std::mutex registrationMutex;
    void* registration = nullptr;
    std::atomic<bool> available{false};

    struct Counters {
        uint64_t down = 0;
        uint64_t up = 0;
    };
    std::mutex mutex;
    std::unordered_map<uint32_t, Counters> current;
    uint64_t dataVersion = 0;
    std::atomic<int> callbacksInFlight{0};

    struct Rate {
        double down = 0.0;
        double up = 0.0;
    };
    std::unordered_map<uint32_t, Counters> previous;
    bool hasPrevious = false;
    bool firstFrameLogged = false;
    uint64_t lastTicksMs = 0;
    uint64_t consumedVersion = 0;
    std::unordered_map<uint32_t, Rate> lastRates;
    std::unordered_map<uint32_t, uint64_t> lastActive;
    uint64_t nextRetryMs = 0;

    static void CALLBACK sruCallback(void* context, void* recordSet) {
        if (!context)
            return;
        auto* self = static_cast<Impl*>(context);
        self->callbacksInFlight.fetch_add(1, std::memory_order_acq_rel);
        enumerateNetworkRecords(recordSet, [self](uint32_t pid, uint64_t down, uint64_t up) {
            std::lock_guard lock(self->mutex);
            auto& counters = self->current[pid];
            counters.down += down;
            counters.up += up;
            ++self->dataVersion;
        });
        self->callbacksInFlight.fetch_sub(1, std::memory_order_acq_rel);
    }

    // 调用线程必须已初始化 COM（任务栏 UI 线程为 STA，采样工作线程为 MTA）。
    // 管理员范围（0x102）失败时回退普通范围（0x101，任务管理器非管理员同款），
    // 某些系统版本上 0x102 会返回拒绝访问或无效数据，而 0x101 仍可正常按进程统计。
    bool startLocked() {
        SrumApi& api = sharedSrumApi();
        if (!api.ensure()) {
            runtime_log::writef(L"[srum] srumapi.dll unavailable");
            nextRetryMs = monotonicMilliseconds() + kRetryIntervalMs;
            return false;
        }
        static constexpr uint32_t kAttemptsAdmin[] = {kFlagsRealtimeAdmin, kFlagsRealtimeUser};
        static constexpr uint32_t kAttemptsUser[] = {kFlagsRealtimeUser};
        const bool elevated = process_elevation::isElevated();
        const uint32_t* attempts = elevated ? kAttemptsAdmin : kAttemptsUser;
        const size_t attemptCount = elevated ? 2 : 1;
        SYSTEMTIME now{};
        GetSystemTime(&now);
        for (size_t i = 0; i < attemptCount; ++i) {
            const uint32_t flags = attempts[i];
            void* handle = nullptr;
            void* initialRecordSet = nullptr;
            const int rc = api.registerFn(kProviderClassNetwork, &now, flags, this,
                                          &Impl::sruCallback, &handle, &initialRecordSet);
            if (initialRecordSet)
                api.freeRecordSetFn(initialRecordSet);
            if (rc >= 0 && handle) {
                registration = handle;
                available.store(true, std::memory_order_release);
                firstFrameLogged = false;
                nextRetryMs = 0;
                runtime_log::writef(L"[srum] realtime registered flags=0x%X handle=%p", flags,
                                    handle);
                return true;
            }
            if (handle && api.unregisterFn)
                api.unregisterFn(handle);
            runtime_log::writef(L"[srum] SruRegisterRealTimeStats failed flags=0x%X rc=0x%08X",
                                flags, static_cast<uint32_t>(rc));
        }
        available.store(false, std::memory_order_release);
        nextRetryMs = monotonicMilliseconds() + kRetryIntervalMs;
        return false;
    }

    void stopLocked() {
        available.store(false, std::memory_order_release);
        SrumApi& api = sharedSrumApi();
        if (registration) {
            if (api.unregisterFn)
                api.unregisterFn(registration);
            registration = nullptr;
        }
        // 等待回调退出后再允许对象析构，避免回调访问已释放内存。
        for (int i = 0; i < 500 && callbacksInFlight.load(std::memory_order_acquire) > 0; ++i)
            Sleep(1);
    }

    void start() {
        std::lock_guard lock(registrationMutex);
        if (available.load(std::memory_order_relaxed))
            return;
        startLocked();
    }

    void stop() {
        std::lock_guard lock(registrationMutex);
        stopLocked();
    }

    void reset() {
        stop();
        {
            std::lock_guard lock(mutex);
            current.clear();
            dataVersion = 0;
            consumedVersion = 0;
            previous.clear();
            hasPrevious = false;
            lastTicksMs = 0;
            lastRates.clear();
            lastActive.clear();
        }
        {
            std::lock_guard lock(registrationMutex);
            nextRetryMs = 0;
        }
    }
};

ProcessNetSampler::ProcessNetSampler() : impl_(std::make_unique<Impl>()) {
    // 延迟到 reset()（资源监视启动）再注册，未开启资源监视时不接触 SRUM。
}

ProcessNetSampler::~ProcessNetSampler() {
    if (impl_)
        impl_->stop();
}

void ProcessNetSampler::reset() {
    impl_->reset();
    impl_->start();
}

std::vector<ProcessUsageSample> ProcessNetSampler::sample(
    const std::unordered_map<uint32_t, std::wstring>& pidNames) {
    std::vector<ProcessUsageSample> result;
    if (!impl_->available.load(std::memory_order_acquire)) {
        const uint64_t retryNowMs = monotonicMilliseconds();
        bool due = false;
        {
            std::lock_guard lock(impl_->registrationMutex);
            due = !impl_->available.load(std::memory_order_relaxed) &&
                  retryNowMs >= impl_->nextRetryMs;
        }
        if (due) {
            std::lock_guard lock(impl_->registrationMutex);
            if (!impl_->available.load(std::memory_order_relaxed) &&
                retryNowMs >= impl_->nextRetryMs)
                impl_->startLocked();
        }
        if (!impl_->available.load(std::memory_order_acquire))
            return result;
    }

    std::unordered_map<uint32_t, Impl::Counters> snapshot;
    uint64_t version = 0;
    {
        std::lock_guard lock(impl_->mutex);
        snapshot = impl_->current;
        version = impl_->dataVersion;
    }
    const uint64_t nowMs = monotonicMilliseconds();

    if (version != impl_->consumedVersion) {
        const uint64_t dtMs = impl_->lastTicksMs != 0 && nowMs > impl_->lastTicksMs
                                  ? nowMs - impl_->lastTicksMs
                                  : 0;
        impl_->lastTicksMs = nowMs;
        impl_->consumedVersion = version;
        if (!impl_->hasPrevious || dtMs == 0) {
            impl_->previous = std::move(snapshot);
            impl_->hasPrevious = true;
            if (!impl_->firstFrameLogged) {
                impl_->firstFrameLogged = true;
                runtime_log::writef(L"[srum] first realtime frame received");
            }
        } else {
            const double dtSeconds = static_cast<double>(dtMs) / 1000.0;
            for (const auto& [pid, counters] : snapshot) {
                const auto prevIt = impl_->previous.find(pid);
                const Impl::Counters previous =
                    prevIt != impl_->previous.end() ? prevIt->second : Impl::Counters{};
                const uint64_t deltaDown =
                    counters.down >= previous.down ? counters.down - previous.down : 0;
                const uint64_t deltaUp =
                    counters.up >= previous.up ? counters.up - previous.up : 0;
                if (deltaDown == 0 && deltaUp == 0) {
                    impl_->lastRates.erase(pid);
                    continue;
                }
                impl_->lastActive[pid] = nowMs;
                impl_->lastRates[pid] = {static_cast<double>(deltaDown) / dtSeconds,
                                         static_cast<double>(deltaUp) / dtSeconds};
            }
            impl_->previous = std::move(snapshot);
        }
    }

    if (!impl_->hasPrevious)
        return result;

    struct Row {
        uint32_t pid = 0;
        double down = 0.0;
        double up = 0.0;
    };
    std::vector<Row> rows;
    rows.reserve(impl_->lastActive.size() + pidNames.size());
    const uint64_t expiry = nowMs > kRecentActiveMs ? nowMs - kRecentActiveMs : 0;
    for (auto it = impl_->lastActive.begin(); it != impl_->lastActive.end();) {
        if (it->second < expiry) {
            impl_->lastRates.erase(it->first);
            it = impl_->lastActive.erase(it);
            continue;
        }
        const auto rateIt = impl_->lastRates.find(it->first);
        Row row;
        row.pid = it->first;
        if (rateIt != impl_->lastRates.end()) {
            row.down = rateIt->second.down;
            row.up = rateIt->second.up;
        }
        rows.push_back(row);
        ++it;
    }
    // 显示所有在运行进程：最近无流量的排在活动进程之后，读数为 0。
    for (const auto& [pid, name] : pidNames) {
        if (pid <= 4)
            continue;
        if (_wcsicmp(name.c_str(), L"Memory Compression") == 0)
            continue;
        if (impl_->lastActive.contains(pid))
            continue;
        Row row;
        row.pid = pid;
        rows.push_back(row);
    }

    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
        const double totalA = a.down + a.up;
        const double totalB = b.down + b.up;
        if (totalA != totalB)
            return totalA > totalB;
        return a.pid < b.pid;
    });

    result.reserve(std::min(rows.size(), kTopProcessCount));
    for (const auto& row : rows) {
        ProcessUsageSample process;
        const auto nameIt = pidNames.find(row.pid);
        if (row.pid == 4)
            process.name = L"System";
        else if (nameIt != pidNames.end() && !nameIt->second.empty())
            process.name = nameIt->second;
        else
            process.name = L"PID " + std::to_wstring(row.pid);
        process.pid = row.pid;
        process.networkDownBytesPerSecond =
            static_cast<uint64_t>(std::max(0LL, std::llround(row.down)));
        process.networkUpBytesPerSecond =
            static_cast<uint64_t>(std::max(0LL, std::llround(row.up)));
        result.push_back(std::move(process));
        if (result.size() >= kTopProcessCount)
            break;
    }
    return result;
}

} // namespace system_monitor
