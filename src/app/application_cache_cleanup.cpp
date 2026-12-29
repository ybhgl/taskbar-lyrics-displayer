#include "app/application_internal.h"

#include <cwctype>

namespace lyrics_app {
namespace {

enum class CacheGroup { Media, Ai, Logs, Idle, Protected };

struct CacheBucketSpec {
    CacheCategory category;
    const wchar_t* name;
    CacheGroup group;
    bool onDisk;
    bool autoEvict;
    bool protectedAsset;
    bool aiQuotaWarning;
    // 在所属大类总上限中的体积占比（同一大类各桶权重之和为 100）。
    int weightPercent;
    // 每 MB 大类总上限对应的文件数系数及最小/最大文件数护栏，防止海量小文件堆积。
    int filesPerLimitMb;
    uint64_t minMaxFiles;
    uint64_t maxMaxFiles;
    int64_t priorityExpireSeconds;
};

constexpr int64_t kRemarkPriorityExpireSeconds = 14 * 24 * 3600;
constexpr uint64_t kLogSafetyLimitBytes = 100ull * 1024 * 1024;
constexpr uint64_t kLogSafetyMaxFiles = 500;
constexpr uint64_t kWriteEvictFileThreshold = 12;
constexpr uint64_t kWriteEvictByteThreshold = 1024 * 1024;
constexpr ULONGLONG kWriteEvictCooldownMs = 15 * 1000;

constexpr std::array<CacheBucketSpec, kCacheCategoryCount> kCacheSpecs{{
    {CacheCategory::OnlineLyrics, L"在线歌词缓存", CacheGroup::Media, true, true, false, false, 25,
     25, 1000, 15000, 0},
    {CacheCategory::AlbumCovers, L"专辑封面缓存", CacheGroup::Media, true, true, false, false, 75,
     15, 400, 10000, 0},
    {CacheCategory::AiSecondary, L"AI 翻译与罗马音", CacheGroup::Ai, true, true, false, true, 35,
     40, 800, 12000, 0},
    {CacheCategory::AiEasterEggs, L"AI 歌词彩蛋", CacheGroup::Ai, true, true, false, true, 12, 25,
     400, 6000, 0},
    {CacheCategory::AiPetChoreography, L"AI 宠物编排", CacheGroup::Ai, true, true, false, true, 15,
     25, 400, 6000, 0},
    {CacheCategory::AiPetRemarks, L"AI 宠物评论", CacheGroup::Ai, true, true, false, true, 20, 30,
     500, 8000, kRemarkPriorityExpireSeconds},
    {CacheCategory::AiSyllableTiming, L"AI 音节估算", CacheGroup::Ai, true, true, false, true, 10,
     20, 400, 6000, 0},
    {CacheCategory::AiTrackMatch, L"AI 歌曲识别", CacheGroup::Ai, true, true, false, true, 8, 20,
     400, 6000, 0},
    {CacheCategory::RuntimeLogs, L"历史运行日志", CacheGroup::Logs, true, true, false, false, 0, 0,
     0, 0, 0},
    {CacheCategory::IdleData, L"每日一言与节假日数据", CacheGroup::Idle, false, false, false, false,
     0, 0, 0, 0, 0},
    {CacheCategory::ManualLyrics, L"手动选择的歌词", CacheGroup::Protected, true, false, true,
     false, 0, 0, 0, 0, 0},
}};

const CacheBucketSpec& cacheSpec(CacheCategory category) {
    return kCacheSpecs[static_cast<size_t>(category)];
}

std::wstring normalizeDirKey(std::wstring path) {
    for (wchar_t& ch : path) {
        if (ch == L'/')
            ch = L'\\';
        else
            ch = static_cast<wchar_t>(::towlower(ch));
    }
    while (!path.empty() && path.back() == L'\\')
        path.pop_back();
    return path;
}

std::wstring formatLimitBytes(uint64_t bytes) {
    if (bytes == 0)
        return L"不限制";
    const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
    wchar_t buffer[32]{};
    const double rounded = std::round(mb);
    if (std::abs(mb - rounded) < 0.05)
        std::swprintf(buffer, std::size(buffer), L"%.0f MB", rounded);
    else
        std::swprintf(buffer, std::size(buffer), L"%.1f MB", mb);
    return buffer;
}

} // namespace

std::vector<cache_cleanup::FileRule> App::cacheFileRules(CacheCategory category) const {
    auto jsonRule = [](const std::wstring& dir) -> std::vector<cache_cleanup::FileRule> {
        if (dir.empty())
            return {};
        return {{dir, L"", L".json", L""}};
    };
    switch (category) {
    case CacheCategory::OnlineLyrics:
        return {playback_.lyricProvider().onlineCacheFileRule()};
    case CacheCategory::AlbumCovers:
        return {playback_.cover().cacheFileRule()};
    case CacheCategory::AiSecondary:
        return jsonRule(aiSecondaryCacheDir());
    case CacheCategory::AiEasterEggs:
        return jsonRule(aiEasterEggsCacheDir());
    case CacheCategory::AiPetChoreography:
        return jsonRule(aiPetChoreographyCacheDir());
    case CacheCategory::AiPetRemarks:
        return jsonRule(aiPetRemarksCacheDir());
    case CacheCategory::AiSyllableTiming:
        return jsonRule(aiSyllableTimingCacheDir());
    case CacheCategory::AiTrackMatch:
        return jsonRule(aiTrackMatchCacheDir());
    case CacheCategory::RuntimeLogs:
        return runtimeLogger_.historyFileRules();
    case CacheCategory::ManualLyrics:
        return {playback_.lyricProvider().manualOverrideFileRule()};
    case CacheCategory::IdleData:
    default:
        return {};
    }
}

cache_cleanup::LruPolicy App::cacheLruPolicy(CacheCategory category) const {
    const CacheBucketSpec& spec = cacheSpec(category);
    cache_cleanup::LruPolicy policy;
    policy.lowWatermark = 0.8;
    policy.graceSeconds = 60;
    policy.staleTempSeconds = 3600;
    policy.priorityExpireSeconds = spec.priorityExpireSeconds;

    if (spec.group == CacheGroup::Logs) {
        policy.maxBytes = kLogSafetyLimitBytes;
        policy.maxFiles = kLogSafetyMaxFiles;
        policy.graceSeconds = 300;
        return policy;
    }

    int groupLimitMb = 0;
    if (spec.group == CacheGroup::Media)
        groupLimitMb = settings_.mediaCacheLimitMb_;
    else if (spec.group == CacheGroup::Ai)
        groupLimitMb = settings_.aiCacheLimitMb_;
    else
        return policy;

    if (groupLimitMb <= 0 || spec.weightPercent <= 0)
        return policy;

    const uint64_t groupBytes = static_cast<uint64_t>(groupLimitMb) * 1024ull * 1024ull;
    policy.maxBytes = std::max<uint64_t>(
        1024ull * 1024ull, (groupBytes * static_cast<uint64_t>(spec.weightPercent)) / 100ull);
    const uint64_t scaledFiles =
        static_cast<uint64_t>(groupLimitMb) * static_cast<uint64_t>(spec.filesPerLimitMb);
    policy.maxFiles = std::clamp(scaledFiles, spec.minMaxFiles, spec.maxMaxFiles);
    return policy;
}

void App::initializeCacheGovernance() {
    {
        std::lock_guard<std::mutex> lock(cacheWriteTracker_->mutex);
        cacheWriteTracker_->normalizedDirs = {};
        for (int i = 0; i < kCacheCategoryCount; ++i) {
            const auto category = static_cast<CacheCategory>(i);
            const auto& spec = cacheSpec(category);
            if (!spec.autoEvict || spec.group == CacheGroup::Logs)
                continue;
            const auto rules = cacheFileRules(category);
            if (!rules.empty() && !rules.front().directory.empty())
                cacheWriteTracker_->normalizedDirs[i] = normalizeDirKey(rules.front().directory);
        }
    }
    cache_cleanup::setWriteObserver([tracker = cacheWriteTracker_, window = appMessageHwnd_,
                                     stopping = &cacheTasksStopping_](const std::wstring& directory,
                                                                      uint64_t bytes) {
        if (stopping->load() || directory.empty() || !window)
            return;
        const std::wstring key = normalizeDirKey(directory);
        int matchedIndex = -1;
        {
            std::lock_guard<std::mutex> lock(tracker->mutex);
            for (int i = 0; i < kCacheCategoryCount; ++i) {
                if (!tracker->normalizedDirs[i].empty() && tracker->normalizedDirs[i] == key) {
                    matchedIndex = i;
                    break;
                }
            }
            if (matchedIndex < 0)
                return;
            tracker->filesSinceEvict[matchedIndex] += 1;
            tracker->bytesSinceEvict[matchedIndex] += bytes;
            const ULONGLONG now = GetTickCount64();
            const bool overThreshold =
                tracker->filesSinceEvict[matchedIndex] >= kWriteEvictFileThreshold ||
                tracker->bytesSinceEvict[matchedIndex] >= kWriteEvictByteThreshold;
            const bool cooledDown =
                tracker->lastTriggerTick[matchedIndex] == 0 ||
                now - tracker->lastTriggerTick[matchedIndex] >= kWriteEvictCooldownMs;
            if (!overThreshold || !cooledDown)
                return;
            tracker->filesSinceEvict[matchedIndex] = 0;
            tracker->bytesSinceEvict[matchedIndex] = 0;
            tracker->lastTriggerTick[matchedIndex] = now;
        }
        PostMessageW(window, kMsgCacheEvictNeeded, static_cast<WPARAM>(matchedIndex), 0);
    });
    if (trayHwnd)
        SetTimer(trayHwnd, kTimerCacheStartupEvict, kCacheStartupEvictDelayMs, nullptr);
}

void App::onCacheStartupEvictTimer() {
    if (trayHwnd)
        KillTimer(trayHwnd, kTimerCacheStartupEvict);
    if (shutdownRequested_)
        return;
    scheduleCacheEvictionAll();
}

void App::scheduleCacheEviction(CacheCategory category) {
    if (shutdownRequested_ || !cacheSpec(category).autoEvict)
        return;
    cacheEvictPending_[static_cast<size_t>(category)] = true;
    runPendingCacheEviction();
}

void App::scheduleCacheEvictionAll() {
    if (shutdownRequested_)
        return;
    for (int i = 0; i < kCacheCategoryCount; ++i) {
        if (cacheSpec(static_cast<CacheCategory>(i)).autoEvict)
            cacheEvictPending_[i] = true;
    }
    runPendingCacheEviction();
}

void App::scheduleCacheEvictionForGroup(bool mediaGroup, bool aiGroup) {
    if (shutdownRequested_)
        return;
    for (int i = 0; i < kCacheCategoryCount; ++i) {
        const auto& spec = kCacheSpecs[i];
        if (!spec.autoEvict)
            continue;
        if ((mediaGroup && spec.group == CacheGroup::Media) ||
            (aiGroup && spec.group == CacheGroup::Ai)) {
            cacheEvictPending_[i] = true;
        }
    }
    runPendingCacheEviction();
}

void App::runPendingCacheEviction() {
    if (shutdownRequested_ || cacheCleanupRunning_ || cacheEvictRunning_)
        return;
    struct EvictTask {
        std::vector<cache_cleanup::FileRule> rules;
        cache_cleanup::LruPolicy policy;
    };
    std::vector<EvictTask> tasks;
    for (int i = 0; i < kCacheCategoryCount; ++i) {
        if (!cacheEvictPending_[i])
            continue;
        cacheEvictPending_[i] = false;
        const auto category = static_cast<CacheCategory>(i);
        auto rules = cacheFileRules(category);
        if (rules.empty())
            continue;
        tasks.push_back({std::move(rules), cacheLruPolicy(category)});
    }
    if (tasks.empty())
        return;

    cacheEvictRunning_ = true;
    if (cacheEvictThread_.joinable())
        cacheEvictThread_.join();
    cacheEvictThread_ = std::thread([window = appMessageHwnd_, tasks = std::move(tasks),
                                     stopping = &cacheTasksStopping_] {
        auto* payload = new CacheEvictPayload{};
        for (const auto& task : tasks) {
            if (stopping->load())
                break;
            const cache_cleanup::EvictionResult res =
                cache_cleanup::evictLru(task.rules, task.policy, stopping);
            payload->removedFiles += res.removedFiles;
            payload->removedBytes += res.removedBytes;
            payload->removedTempFiles += res.removedTempFiles;
            payload->skippedFiles += res.skippedFiles;
            if (res.removedFiles > 0 || res.removedTempFiles > 0)
                payload->anyBucketChanged = true;
        }
        if (stopping->load() ||
            !PostMessageW(window, kMsgCacheEvictReady, 0, reinterpret_cast<LPARAM>(payload))) {
            delete payload;
        }
    });
}

void App::onCacheEvictReady(std::unique_ptr<CacheEvictPayload> payload) {
    cacheEvictRunning_ = false;
    if (payload && payload->anyBucketChanged) {
        runtime_log::writef(L"[cache][lru] evicted files=%llu bytes=%llu temp=%llu skipped=%llu",
                            static_cast<unsigned long long>(payload->removedFiles),
                            static_cast<unsigned long long>(payload->removedBytes),
                            static_cast<unsigned long long>(payload->removedTempFiles),
                            static_cast<unsigned long long>(payload->skippedFiles));
        if (settingsDialog && settingsDialog->isOpen())
            requestCacheUsage();
    }
    runPendingCacheEviction();
}

void App::requestCacheUsage() {
    if (shutdownRequested_)
        return;
    const uint64_t revision = ++cacheUsageRevision_;
    cacheUsageLoading_ = true;
    cacheUsage_[static_cast<size_t>(CacheCategory::IdleData)] = {
        idle_.hasCachedData() ? 1ull : 0ull, 0};
    std::array<std::vector<cache_cleanup::FileRule>, kCacheCategoryCount> rules;
    for (int i = 0; i < kCacheCategoryCount; ++i) {
        if (kCacheSpecs[i].onDisk)
            rules[i] = cacheFileRules(static_cast<CacheCategory>(i));
    }
    if (settingsDialog && settingsDialog->isOpen())
        refreshSettingsDialog(true);
    if (cacheUsageThread_.joinable())
        cacheUsageThread_.join();
    cacheUsageThread_ = std::thread([window = appMessageHwnd_, revision, rules = std::move(rules),
                                     stopping = &cacheTasksStopping_] {
        if (stopping->load())
            return;
        auto* payload = new CacheUsagePayload{revision, {}};
        for (int i = 0; i < kCacheCategoryCount; ++i) {
            if (stopping->load()) {
                delete payload;
                return;
            }
            if (!rules[i].empty())
                payload->usage[i] = cache_cleanup::measureFiles(rules[i]);
        }
        if (!PostMessageW(window, kMsgCacheUsageReady, 0, reinterpret_cast<LPARAM>(payload)))
            delete payload;
    });
}

void App::onCacheUsageReady(std::unique_ptr<CacheUsagePayload> payload) {
    if (!payload || payload->revision != cacheUsageRevision_)
        return;
    for (int i = 0; i < kCacheCategoryCount; ++i) {
        if (kCacheSpecs[i].onDisk)
            cacheUsage_[i] = payload->usage[i];
    }
    cacheUsage_[static_cast<size_t>(CacheCategory::IdleData)] = {
        idle_.hasCachedData() ? 1ull : 0ull, 0};
    cacheUsageReady_ = true;
    cacheUsageLoading_ = false;
    if (settingsDialog && settingsDialog->isOpen())
        refreshSettingsDialog(true);
}

void App::clearCacheCategory(CacheCategory category) {
    if (cacheCleanupRunning_ || shutdownRequested_)
        return;
    const CacheBucketSpec& spec = cacheSpec(category);
    std::wstring message = std::wstring(L"将清除：") + spec.name + L"。";
    if (spec.aiQuotaWarning)
        message += L"\n\nAI 结果清除后需要重新请求，会再次消耗 AI 服务的调用额度。";
    if (spec.protectedAsset)
        message += L"\n\n警告：手动选择的歌词会被永久删除且无法恢复，相关歌曲之后将重新自动匹配歌词。";
    message += L"\n\n当前正在显示的歌词、封面和空闲内容不受影响。";
    const HWND owner =
        settingsDialog && settingsDialog->isOpen() ? settingsDialog->hwnd() : trayHwnd;
    const message_dialog::Result result = message_dialog::showModal(
        GetModuleHandleW(nullptr), owner, L"清除缓存", message, L"清除", L"取消", false);
    if (result != message_dialog::Result::Primary || cacheCleanupRunning_ || shutdownRequested_)
        return;

    std::array<bool, kCacheCategoryCount> selection{};
    selection[static_cast<size_t>(category)] = true;
    executeCacheCleanup(selection, category);
}

void App::clearAllRenewableCaches() {
    if (cacheCleanupRunning_ || shutdownRequested_)
        return;
    std::array<bool, kCacheCategoryCount> selection{};
    std::wstring names;
    bool hasAi = false;
    for (int i = 0; i < kCacheCategoryCount; ++i) {
        const auto category = static_cast<CacheCategory>(i);
        const auto& spec = kCacheSpecs[i];
        if (spec.protectedAsset)
            continue;
        const bool hasMemoryOnline =
            category == CacheCategory::OnlineLyrics && playback_.lyricProvider().onlineCacheCount() > 0;
        const bool hasIdle = category == CacheCategory::IdleData && idle_.hasCachedData();
        const bool hasDisk = spec.onDisk && (!cacheUsageReady_ || cacheUsage_[i].files > 0);
        if (!hasMemoryOnline && !hasIdle && !hasDisk)
            continue;
        selection[i] = true;
        if (!names.empty())
            names += L"、";
        names += spec.name;
        hasAi = hasAi || spec.aiQuotaWarning;
    }
    if (names.empty())
        return;

    std::wstring message = L"将清除：" + names + L"。";
    if (hasAi)
        message += L"\n\nAI 结果清除后需要重新请求，会再次消耗 AI 服务的调用额度。";
    message += L"\n\n手动选择的歌词不受影响，当前正在显示的歌词、封面和空闲内容不受影响。";
    const HWND owner =
        settingsDialog && settingsDialog->isOpen() ? settingsDialog->hwnd() : trayHwnd;
    const message_dialog::Result result = message_dialog::showModal(
        GetModuleHandleW(nullptr), owner, L"一键清理缓存", message, L"清除", L"取消", false);
    if (result != message_dialog::Result::Primary || cacheCleanupRunning_ || shutdownRequested_)
        return;

    executeCacheCleanup(selection, std::nullopt);
}

void App::executeCacheCleanup(const std::array<bool, kCacheCategoryCount>& selection,
                              std::optional<CacheCategory> singleCategory) {
    auto selected = [&selection](CacheCategory category) {
        return selection[static_cast<size_t>(category)];
    };

    // 先等待可能正在进行的后台淘汰结束，避免与手动清理并发删除同一目录。
    if (cacheEvictThread_.joinable())
        cacheEvictThread_.join();
    cacheEvictRunning_ = false;

    auto payload = std::make_unique<CacheCleanupPayload>();
    payload->singleCategory = singleCategory;
    std::vector<cache_cleanup::FileRule> rules;

    if (selected(CacheCategory::OnlineLyrics)) {
        payload->onlineLyrics = playback_.lyricProvider().clearOnlineCache();
        auto kindRules = cacheFileRules(CacheCategory::OnlineLyrics);
        rules.insert(rules.end(), kindRules.begin(), kindRules.end());
    }
    if (selected(CacheCategory::AlbumCovers)) {
        playback_.cover().invalidateCacheWrites();
        auto kindRules = cacheFileRules(CacheCategory::AlbumCovers);
        rules.insert(rules.end(), kindRules.begin(), kindRules.end());
    }
    if (selected(CacheCategory::ManualLyrics))
        rules.push_back(playback_.lyricProvider().clearManualOverridesMemory());
    if (selected(CacheCategory::IdleData)) {
        payload->idleData = idle_.hasCachedData();
        idle_.clearCachedData();
    }
    if (manualSearchDialog && manualSearchDialog->isOpen()) {
        manualSearchDialog->cancelAiRequests(selected(CacheCategory::AiSecondary),
                                             selected(CacheCategory::AiTrackMatch));
    }
    if (selected(CacheCategory::AiSecondary))
        playback_.invalidateAiSecondaryLyricsCacheState();
    if (selected(CacheCategory::AiSyllableTiming))
        playback_.invalidateAiSyllableTimingCacheState();
    if (selected(CacheCategory::AiEasterEggs))
        playback_.invalidateAiEasterEggsCacheState();
    if (selected(CacheCategory::AiPetChoreography))
        playback_.invalidateAiPetChoreographyCacheState();
    if (selected(CacheCategory::AiPetRemarks))
        playback_.invalidateAiPetRemarksCacheState();
    if (selected(CacheCategory::AiTrackMatch))
        playback_.invalidateAiTrackMatchCacheState();

    for (const CacheCategory category :
         {CacheCategory::AiSecondary, CacheCategory::AiEasterEggs,
          CacheCategory::AiPetChoreography, CacheCategory::AiPetRemarks,
          CacheCategory::AiSyllableTiming, CacheCategory::AiTrackMatch,
          CacheCategory::RuntimeLogs}) {
        if (!selected(category))
            continue;
        auto kindRules = cacheFileRules(category);
        rules.insert(rules.end(), kindRules.begin(), kindRules.end());
    }

    runtime_log::writef(L"[action][cache-cleanup] start single=%d online=%d cover=%d "
                        L"ai-secondary=%d ai-eggs=%d ai-pet=%d ai-remarks=%d ai-syllable=%d "
                        L"ai-match=%d logs=%d idle=%d manual=%d",
                        singleCategory ? static_cast<int>(*singleCategory) : -1,
                        selected(CacheCategory::OnlineLyrics) ? 1 : 0,
                        selected(CacheCategory::AlbumCovers) ? 1 : 0,
                        selected(CacheCategory::AiSecondary) ? 1 : 0,
                        selected(CacheCategory::AiEasterEggs) ? 1 : 0,
                        selected(CacheCategory::AiPetChoreography) ? 1 : 0,
                        selected(CacheCategory::AiPetRemarks) ? 1 : 0,
                        selected(CacheCategory::AiSyllableTiming) ? 1 : 0,
                        selected(CacheCategory::AiTrackMatch) ? 1 : 0,
                        selected(CacheCategory::RuntimeLogs) ? 1 : 0,
                        selected(CacheCategory::IdleData) ? 1 : 0,
                        selected(CacheCategory::ManualLyrics) ? 1 : 0);

    cacheCleanupRunning_ = true;
    cacheCleanupTarget_ = singleCategory;
    cacheCleanupStatus_ = singleCategory
                              ? std::wstring(L"正在清除") + cacheSpec(*singleCategory).name + L"…"
                              : L"正在清除缓存…";
    refreshSettingsDialog(true);
    if (cacheCleanupThread_.joinable())
        cacheCleanupThread_.join();
    cacheCleanupThread_ = std::thread(
        [window = appMessageHwnd_, rules = std::move(rules), payload = payload.release(),
         stopping = &cacheTasksStopping_] {
            if (!stopping->load())
                payload->files += cache_cleanup::removeFiles(rules);
            if (!PostMessageW(window, kMsgCacheCleanupReady, 0, reinterpret_cast<LPARAM>(payload)))
                delete payload;
        });
}

void App::joinCacheThreads() {
    cache_cleanup::setWriteObserver({});
    cacheTasksStopping_.store(true);
    if (cacheUsageThread_.joinable())
        cacheUsageThread_.join();
    if (cacheCleanupThread_.joinable())
        cacheCleanupThread_.join();
    if (cacheEvictThread_.joinable())
        cacheEvictThread_.join();
}

void App::onCacheCleanupReady(std::unique_ptr<CacheCleanupPayload> payload) {
    cacheCleanupRunning_ = false;
    cacheCleanupTarget_.reset();
    if (!payload) {
        cacheCleanupStatus_.clear();
        refreshSettingsDialog(true);
        runPendingCacheEviction();
        return;
    }
    std::vector<std::wstring> parts;
    if (payload->files.removedFiles > 0)
        parts.push_back(std::to_wstring(payload->files.removedFiles) + L" 个文件（" +
                        cache_cleanup::formatBytes(payload->files.removedBytes) + L"）");
    if (payload->onlineLyrics > 0 && payload->files.removedFiles == 0)
        parts.push_back(L"在线歌词内存缓存 " + std::to_wstring(payload->onlineLyrics) + L" 首");
    if (payload->idleData)
        parts.push_back(L"每日一言与节假日数据");
    std::wstring status;
    if (parts.empty()) {
        status = L"没有需要清除的内容";
    } else {
        status = L"已清除 ";
        for (size_t i = 0; i < parts.size(); ++i)
            status += (i == 0 ? L"" : L"、") + parts[i];
    }
    if (payload->files.skippedFiles > 0)
        status += L"；" + std::to_wstring(payload->files.skippedFiles) + L" 个文件正在使用，未能删除";
    cacheCleanupStatus_ = status + L"。";
    runtime_log::writef(L"[action][cache-cleanup] finished removed=%llu bytes=%llu skipped=%llu "
                        L"online=%zu idle=%d",
                        static_cast<unsigned long long>(payload->files.removedFiles),
                        static_cast<unsigned long long>(payload->files.removedBytes),
                        static_cast<unsigned long long>(payload->files.skippedFiles),
                        payload->onlineLyrics, payload->idleData ? 1 : 0);
    requestCacheUsage();
    runPendingCacheEviction();
}

void App::applyMediaCacheLimit(int optionIndex) {
    const size_t idx = static_cast<size_t>(
        std::clamp(optionIndex, 0, static_cast<int>(kMediaCacheLimitPresetsMb.size()) - 1));
    const int nextMb = kMediaCacheLimitPresetsMb[idx];
    if (settings_.mediaCacheLimitMb_ == nextMb)
        return;
    settings_.mediaCacheLimitMb_ = nextMb;
    logSettingInt(L"media-cache-limit-mb", nextMb);
    saveSettings();
    if (nextMb > 0)
        scheduleCacheEvictionForGroup(true, false);
    refreshSettingsDialog(true);
}

void App::applyAiCacheLimit(int optionIndex) {
    const size_t idx = static_cast<size_t>(
        std::clamp(optionIndex, 0, static_cast<int>(kAiCacheLimitPresetsMb.size()) - 1));
    const int nextMb = kAiCacheLimitPresetsMb[idx];
    if (settings_.aiCacheLimitMb_ == nextMb)
        return;
    settings_.aiCacheLimitMb_ = nextMb;
    logSettingInt(L"ai-cache-limit-mb", nextMb);
    saveSettings();
    if (nextMb > 0)
        scheduleCacheEvictionForGroup(false, true);
    refreshSettingsDialog(true);
}

bool App::hasAnyRenewableCacheData() const {
    for (int i = 0; i < kCacheCategoryCount; ++i) {
        const auto category = static_cast<CacheCategory>(i);
        const auto& spec = kCacheSpecs[i];
        if (spec.protectedAsset)
            continue;
        if (category == CacheCategory::OnlineLyrics &&
            playback_.lyricProvider().onlineCacheCount() > 0)
            return true;
        if (category == CacheCategory::IdleData && idle_.hasCachedData())
            return true;
        if (spec.onDisk && cacheUsageReady_ && cacheUsage_[i].files > 0)
            return true;
    }
    return false;
}

std::wstring App::cacheOverviewSummary() const {
    if (!cacheCleanupStatus_.empty())
        return cacheCleanupStatus_;
    if (cacheUsageLoading_ && !cacheUsageReady_)
        return L"正在统计各类缓存占用…";
    uint64_t totalFiles = 0;
    uint64_t totalBytes = 0;
    for (int i = 0; i < kCacheCategoryCount; ++i) {
        if (kCacheSpecs[i].protectedAsset || !kCacheSpecs[i].onDisk)
            continue;
        totalFiles += cacheUsage_[i].files;
        totalBytes += cacheUsage_[i].bytes;
    }
    if (totalFiles == 0) {
        if (playback_.lyricProvider().onlineCacheCount() > 0 || idle_.hasCachedData())
            return L"当前磁盘缓存为 0 B，含少量运行期缓存；一键清理不会删除手动选择的歌词。";
        return L"当前没有可清理的缓存文件；一键清理不会删除手动选择的歌词。";
    }
    return L"可清理缓存共 " + cache_cleanup::formatBytes(totalBytes) + L"（" +
           std::to_wstring(totalFiles) + L" 个文件），不含手动选择的歌词。";
}

std::vector<SettingsCacheItem> App::buildSettingsCacheItems() const {
    std::vector<SettingsCacheItem> items;
    items.reserve(kCacheCategoryCount);
    const size_t onlineMemCount = playback_.lyricProvider().onlineCacheCount();
    const bool idleCached = idle_.hasCachedData();

    for (int i = 0; i < kCacheCategoryCount; ++i) {
        const auto category = static_cast<CacheCategory>(i);
        const auto& spec = kCacheSpecs[i];
        SettingsCacheItem item;
        item.category = category;
        item.name = spec.name;
        item.protectedAsset = spec.protectedAsset;
        item.busy = cacheCleanupRunning_ &&
                    (!cacheCleanupTarget_ || *cacheCleanupTarget_ == category);
        item.loading = spec.onDisk && cacheUsageLoading_ && !cacheUsageReady_;

        const auto& usage = cacheUsage_[i];
        if (category == CacheCategory::IdleData) {
            item.hasData = idleCached;
            item.detail = item.busy ? L"正在清除…" : (idleCached ? L"已缓存" : L"无缓存");
        } else if (item.busy) {
            item.hasData = false;
            item.detail = L"正在清除…";
        } else if (item.loading) {
            item.hasData = false;
            item.detail = L"计算中…";
        } else {
            const bool memOnlyOnline =
                category == CacheCategory::OnlineLyrics && usage.files == 0 && onlineMemCount > 0;
            item.hasData = usage.files > 0 || memOnlyOnline;

            std::wstring usagePart;
            if (usage.files > 0) {
                const wchar_t* unit =
                    category == CacheCategory::ManualLyrics ? L" 首" : L" 个文件";
                usagePart = cache_cleanup::formatBytes(usage.bytes) + L" · " +
                            std::to_wstring(usage.files) + unit;
            } else if (memOnlyOnline) {
                usagePart = L"内存中 " + std::to_wstring(onlineMemCount) + L" 首";
            } else {
                usagePart =
                    category == CacheCategory::ManualLyrics ? L"无手动歌词" : L"无缓存";
            }

            std::wstring policyPart;
            if (spec.protectedAsset) {
                policyPart = L"不参与自动清理";
            } else if (spec.group == CacheGroup::Logs) {
                policyPart = settings_.logRetentionDays_ > 0
                                 ? (L"保留 " + std::to_wstring(settings_.logRetentionDays_) + L" 天")
                                 : L"不限天数";
            } else if (spec.group == CacheGroup::Media || spec.group == CacheGroup::Ai) {
                const auto policy = cacheLruPolicy(category);
                policyPart = policy.maxBytes > 0 ? (L"上限 " + formatLimitBytes(policy.maxBytes))
                                                 : L"不限制";
            }

            item.detail = policyPart.empty() ? usagePart : (usagePart + L" · " + policyPart);
        }

        // 任何清理任务运行期间禁止触发其他清理动作，避免并发操作磁盘。
        if (cacheCleanupRunning_)
            item.hasData = false;
        items.push_back(std::move(item));
    }
    return items;
}

} // namespace lyrics_app
