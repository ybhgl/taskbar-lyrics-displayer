#include "app/application_internal.h"

namespace lyrics_app {
namespace {

constexpr int kCacheCleanupConfirmCommand = 100;

constexpr const wchar_t* kCacheMenuLabels[kCacheKindCount] = {
    L"在线歌词缓存",         L"AI 翻译、罗马音、音节估算与歌词彩蛋", L"AI 歌曲识别结果",
    L"历史运行日志",         L"每日一言与节假日数据", L"手动选择的歌词（删除后无法恢复）",
};

constexpr const wchar_t* kCacheNames[kCacheKindCount] = {
    L"在线歌词缓存", L"AI 翻译、罗马音、音节估算与歌词彩蛋", L"AI 歌曲识别结果",
    L"历史运行日志", L"每日一言与节假日数据", L"手动选择的歌词",
};

bool cacheKindOnDisk(CacheKind kind) {
    return kind == CacheKind::AiSecondary || kind == CacheKind::AiTrackMatch ||
           kind == CacheKind::RuntimeLogs || kind == CacheKind::ManualLyrics;
}

std::wstring cacheUsageText(CacheKind kind, const cache_cleanup::Usage& usage, bool ready) {
    if (kind == CacheKind::OnlineLyrics)
        return usage.files == 0 ? L"无" : std::to_wstring(usage.files) + L" 首";
    if (kind == CacheKind::IdleData)
        return usage.files == 0 ? L"无" : L"已缓存";
    if (!ready)
        return L"计算中…";
    return usage.files == 0 ? L"无" : cache_cleanup::formatBytes(usage.bytes);
}

} // namespace

std::vector<cache_cleanup::FileRule> App::cacheFileRules(CacheKind kind) {
    switch (kind) {
    case CacheKind::AiSecondary: {
        std::vector<cache_cleanup::FileRule> rules;
        for (const std::wstring& dir :
             {aiSecondaryCacheDir(), aiSyllableTimingCacheDir(), aiEasterEggsCacheDir()}) {
            if (!dir.empty())
                rules.push_back({dir, L"", L".json", L""});
        }
        return rules;
    }
    case CacheKind::AiTrackMatch:
        if (const std::wstring dir = aiTrackMatchCacheDir(); !dir.empty())
            return {{dir, L"", L".json", L""}};
        return {};
    case CacheKind::RuntimeLogs:
        return runtimeLogger_.historyFileRules();
    case CacheKind::ManualLyrics:
        return {playback_.lyricProvider().manualOverrideFileRule()};
    default:
        return {};
    }
}

void App::showCacheCleanupMenu() {
    if (!settingsDialog || !settingsDialog->isOpen() || cacheCleanupRunning_)
        return;
    cacheCleanupSelection_ = {};
    cacheCleanupSelection_[static_cast<int>(CacheKind::OnlineLyrics)] = true;
    cacheCleanupSelection_[static_cast<int>(CacheKind::RuntimeLogs)] = true;
    requestCacheUsage();
    POINT pt{};
    GetCursorPos(&pt);
    cacheCleanupMenuSerial_ =
        fluent::FluentMenu::show(settingsDialog->hwnd(), pt, cacheCleanupMenuItems(),
                                 [this](int id) { onCacheCleanupMenuCommand(id); });
}

std::vector<fluent::FluentMenuItem> App::cacheCleanupMenuItems() const {
    std::vector<fluent::FluentMenuItem> items;
    bool anySelected = false;
    for (int i = 0; i < kCacheKindCount; ++i) {
        const auto kind = static_cast<CacheKind>(i);
        if (kind == CacheKind::ManualLyrics) {
            fluent::FluentMenuItem separator;
            separator.separator = true;
            items.push_back(std::move(separator));
        }
        fluent::FluentMenuItem item;
        item.id = i + 1;
        item.text = kCacheMenuLabels[i];
        item.rightText = cacheUsageText(kind, cacheUsage_[i], cacheUsageReady_);
        item.checked = cacheCleanupSelection_[i];
        item.keepOpen = true;
        items.push_back(std::move(item));
        anySelected = anySelected || cacheCleanupSelection_[i];
    }
    fluent::FluentMenuItem separator;
    separator.separator = true;
    items.push_back(std::move(separator));
    fluent::FluentMenuItem confirm;
    confirm.id = kCacheCleanupConfirmCommand;
    confirm.text = L"清除所选…";
    confirm.enabled = anySelected && !cacheCleanupRunning_;
    items.push_back(std::move(confirm));
    return items;
}

void App::onCacheCleanupMenuCommand(int id) {
    if (id == kCacheCleanupConfirmCommand) {
        confirmCacheCleanup();
        return;
    }
    const int index = id - 1;
    if (index < 0 || index >= kCacheKindCount)
        return;
    cacheCleanupSelection_[index] = !cacheCleanupSelection_[index];
    fluent::FluentMenu::refresh(cacheCleanupMenuSerial_, cacheCleanupMenuItems());
}

void App::requestCacheUsage() {
    const uint64_t revision = ++cacheUsageRevision_;
    cacheUsageReady_ = false;
    cacheUsage_ = {};
    cacheUsage_[static_cast<int>(CacheKind::OnlineLyrics)].files =
        playback_.lyricProvider().onlineCacheCount();
    cacheUsage_[static_cast<int>(CacheKind::IdleData)].files = idle_.hasCachedData() ? 1 : 0;
    std::array<std::vector<cache_cleanup::FileRule>, kCacheKindCount> rules;
    for (int i = 0; i < kCacheKindCount; ++i) {
        if (cacheKindOnDisk(static_cast<CacheKind>(i)))
            rules[i] = cacheFileRules(static_cast<CacheKind>(i));
    }
    if (cacheUsageThread_.joinable())
        cacheUsageThread_.join();
    cacheUsageThread_ = std::thread(
        [window = appMessageHwnd_, revision, rules = std::move(rules),
         stopping = &cacheTasksStopping_] {
            if (stopping->load())
                return;
            auto* payload = new CacheUsagePayload{revision, {}};
            for (int i = 0; i < kCacheKindCount; ++i) {
                if (stopping->load()) {
                    delete payload;
                    return;
                }
                payload->usage[i] = cache_cleanup::measureFiles(rules[i]);
            }
            if (!PostMessageW(window, kMsgCacheUsageReady, 0, reinterpret_cast<LPARAM>(payload)))
                delete payload;
        });
}

void App::onCacheUsageReady(std::unique_ptr<CacheUsagePayload> payload) {
    if (!payload || payload->revision != cacheUsageRevision_)
        return;
    for (int i = 0; i < kCacheKindCount; ++i) {
        if (cacheKindOnDisk(static_cast<CacheKind>(i)))
            cacheUsage_[i] = payload->usage[i];
    }
    cacheUsageReady_ = true;
    fluent::FluentMenu::refresh(cacheCleanupMenuSerial_, cacheCleanupMenuItems());
}

void App::confirmCacheCleanup() {
    if (cacheCleanupRunning_ || shutdownRequested_)
        return;
    const auto selection = cacheCleanupSelection_;
    auto selected = [&selection](CacheKind kind) { return selection[static_cast<int>(kind)]; };
    std::wstring names;
    for (int i = 0; i < kCacheKindCount; ++i) {
        if (!selection[i])
            continue;
        if (!names.empty())
            names += L"、";
        names += kCacheNames[i];
    }
    if (names.empty())
        return;

    std::wstring message = L"将清除：" + names + L"。";
    if (selected(CacheKind::AiSecondary) || selected(CacheKind::AiTrackMatch))
        message += L"\n\nAI 结果清除后需要重新请求，会再次消耗 AI 服务的调用额度。";
    if (selected(CacheKind::ManualLyrics))
        message += L"\n\n警告：手动选择的歌词会被永久删除且无法恢复，相关歌曲之后将重新自动匹配歌词。";
    message += L"\n\n当前正在显示的歌词和空闲内容不受影响。";
    const HWND owner =
        settingsDialog && settingsDialog->isOpen() ? settingsDialog->hwnd() : trayHwnd;
    const message_dialog::Result result = message_dialog::showModal(
        GetModuleHandleW(nullptr), owner, L"清除缓存", message, L"清除", L"取消", false);
    // 提示框期间可能已开始退出或另一次清除，返回后重新确认。
    if (result != message_dialog::Result::Primary || cacheCleanupRunning_ || shutdownRequested_)
        return;

    auto payload = std::make_unique<CacheCleanupPayload>();
    if (selected(CacheKind::OnlineLyrics))
        payload->onlineLyrics = playback_.lyricProvider().clearOnlineCache();
    std::vector<cache_cleanup::FileRule> rules;
    if (selected(CacheKind::ManualLyrics))
        rules.push_back(playback_.lyricProvider().clearManualOverridesMemory());
    if (selected(CacheKind::IdleData)) {
        payload->idleData = idle_.hasCachedData();
        idle_.clearCachedData();
    }
    // 手动搜索窗口的 AI 请求与主流程共用同一 Provider 与缓存目录，删盘前一并取消。
    if (manualSearchDialog && manualSearchDialog->isOpen())
        manualSearchDialog->cancelAiRequests(selected(CacheKind::AiSecondary),
                                             selected(CacheKind::AiTrackMatch));
    if (selected(CacheKind::AiSecondary))
        playback_.invalidateAiSecondaryCacheState();
    if (selected(CacheKind::AiTrackMatch))
        playback_.invalidateAiTrackMatchCacheState();
    for (const CacheKind kind :
         {CacheKind::AiSecondary, CacheKind::AiTrackMatch, CacheKind::RuntimeLogs}) {
        if (!selected(kind))
            continue;
        auto kindRules = cacheFileRules(kind);
        rules.insert(rules.end(), kindRules.begin(), kindRules.end());
    }
    runtime_log::writef(L"[action][cache-cleanup] start online=%d ai-secondary=%d "
                        L"ai-track-match=%d logs=%d idle=%d manual=%d",
                        selected(CacheKind::OnlineLyrics) ? 1 : 0,
                        selected(CacheKind::AiSecondary) ? 1 : 0,
                        selected(CacheKind::AiTrackMatch) ? 1 : 0,
                        selected(CacheKind::RuntimeLogs) ? 1 : 0,
                        selected(CacheKind::IdleData) ? 1 : 0,
                        selected(CacheKind::ManualLyrics) ? 1 : 0);

    cacheCleanupRunning_ = true;
    cacheCleanupStatus_ = L"正在清除…";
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
    cacheTasksStopping_.store(true);
    if (cacheUsageThread_.joinable())
        cacheUsageThread_.join();
    if (cacheCleanupThread_.joinable())
        cacheCleanupThread_.join();
}

void App::onCacheCleanupReady(std::unique_ptr<CacheCleanupPayload> payload) {
    cacheCleanupRunning_ = false;
    if (!payload) {
        cacheCleanupStatus_.clear();
        refreshSettingsDialog(true);
        return;
    }
    std::vector<std::wstring> parts;
    if (payload->files.removedFiles > 0)
        parts.push_back(std::to_wstring(payload->files.removedFiles) + L" 个文件（" +
                        cache_cleanup::formatBytes(payload->files.removedBytes) + L"）");
    if (payload->onlineLyrics > 0)
        parts.push_back(L"在线歌词缓存 " + std::to_wstring(payload->onlineLyrics) + L" 首");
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
    refreshSettingsDialog(true);
}

} // namespace lyrics_app
