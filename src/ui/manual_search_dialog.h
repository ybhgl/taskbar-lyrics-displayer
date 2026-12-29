#pragma once

#include "lyric/ai_secondary_lyric.h"
#include "lyric/ai_track_match.h"
#include "lyric/lyric_provider.h"

#include <windows.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// 手动搜索 AI 入口的当前可用性与翻译设置，不含 API Key。
struct ManualSearchAiSettings {
    bool serviceConfigured = false; // 接口地址、模型和 API Key 均已配置
    bool secondaryEnabled = false;  // AI 翻译 / AI 罗马音：开关开启且服务已配置
    bool trackMatchEnabled = false; // 「AI 辅助识别歌曲」开关，控制「AI 填充」是否显示
    AiTranslationStyle style = AiTranslationStyle::Standard;
};

// 用户发起 AI 请求时读取的服务配置（含 API Key，只按值传递）与缓存目录。
struct ManualSearchAiService {
    AiServiceConfig service;           // AI 翻译 / 罗马音使用
    AiServiceConfig trackMatchService; // AI 填充（歌曲识别）使用；model 为空时回退 service
    std::wstring secondaryCacheDir;
    std::wstring trackMatchCacheDir;
};

// 由应用提供的 AI 能力；回调只在主线程调用，取消函数可中止在途请求。
struct ManualSearchAiServices {
    std::function<uint64_t(AiSecondaryRequest, AiSecondaryLyricProvider::ResultCallback)>
        requestSecondary;
    std::function<void(uint64_t)> cancelSecondary;
    std::function<uint64_t(AiTrackMatchRequest, AiTrackMatchProvider::ResultCallback)>
        requestTrackMatch;
    std::function<void(uint64_t)> cancelTrackMatch;
    std::function<ManualSearchAiSettings()> settings;
    // 服务未配置或读取凭据失败时返回空。
    std::function<std::optional<ManualSearchAiService>()> loadService;
};

// 手动搜索/选择歌词对话框
class ManualSearchDialog {
public:
    // result 为候选原始歌词（含时间调整）及接口提供的辅助歌词，不含预览中的 AI 内容。
    using ApplyCallback = std::function<void(LyricResult result)>;

    ManualSearchDialog();
    ~ManualSearchDialog();

    ManualSearchDialog(const ManualSearchDialog&) = delete;
    ManualSearchDialog& operator=(const ManualSearchDialog&) = delete;

    // provider 必须比对话框生命周期长
    bool create(HINSTANCE inst, HWND parent, LyricProvider* provider,
                const std::wstring& targetTitle, const std::wstring& targetArtist,
                int64_t targetDurationMs, SmtcPlayerType targetPlayer,
                const std::wstring& targetNeteaseSongId, const std::wstring& targetAlbum,
                const std::wstring& targetSourceAppId = {});
    void show();
    void destroy();
    bool isOpen() const;
    HWND hwnd() const;

    // 同步当前播放进度（用于预览面板高亮/滚动）
    void setPlaybackPosition(int64_t positionMs);

    // 切歌时更新搜索目标；同曲目的进度、时长更新不覆盖手动输入。
    void setTargetSong(const std::wstring& title, const std::wstring& artist,
                       int64_t durationMs, SmtcPlayerType player, const std::wstring& neteaseSongId,
                       const std::wstring& album, const std::wstring& sourceAppId = {});

    void setApplyCallback(ApplyCallback cb);
    // 需在 create 之前设置。
    void setAiServices(ManualSearchAiServices services);
    // AI 开关或服务配置变化后重新读取可用性：停用时撤下预览中的 AI 结果并作废在途请求。
    void syncAiSettings();
    // 清除 AI 缓存前调用：按缓存类别取消在途的 AI 辅助歌词 / AI 填充请求，保留已展示的预览。
    void cancelAiRequests(bool secondary, bool trackMatch);

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};
