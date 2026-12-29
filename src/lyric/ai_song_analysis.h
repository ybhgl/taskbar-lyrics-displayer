#pragma once

#include "lyric/ai_easter_eggs.h"
#include "lyric/ai_pet_choreography.h"
#include "lyric/ai_pet_remarks.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class AiRequestScheduler;

// 同模型整歌分析合并请求：承载当前曲目需要运行、且解析到同一模型的辅助分析子任务。
// 各子任务保持独立缓存目录与原有缓存格式，只在均未命中缓存时合并为单次结构化请求。
struct AiSongAnalysisRequest {
    AiServiceConfig service;
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    int64_t durationMs = 0;
    bool instrumental = false;
    std::vector<std::wstring> lines; // 原文，按歌词行号排列；无歌词模式为空

    bool wantEasterEggs = false;
    std::wstring easterEggsCacheDir;

    bool wantPetChoreography = false;
    std::wstring petChoreographyCacheDir;

    bool wantPetRemarks = false;
    std::optional<PetRemarkTone> petRemarkTone;
    PetRemarkContext petRemarkContext;
    std::wstring petRemarksCacheDir;

    // 联网请求前的切歌稳定防抖延时（仅在存在未命中缓存的子任务时生效）。
    int64_t remoteDelayMs = 1500;
};

// 可能分批回调：预检命中缓存的子项立刻回传一次，远程合包或单次拆分回退完成后再回传剩余项。
struct AiSongAnalysisResult {
    std::optional<AiEasterEggResult> easterEggs;
    std::optional<AiPetChoreographyResult> petChoreography;
    std::optional<AiPetRemarksResult> petRemarks;
};

struct AiSongAnalysisParsed {
    bool easterEggsParsed = false;
    std::vector<std::vector<LyricEggCue>> easterEggCues;
    std::string easterEggsCacheJson;

    bool choreographyParsed = false;
    PetChoreography choreography;
    std::string choreographyCacheJson;

    bool remarksParsed = false;
    PetRemarks remarks;
    std::string remarksCacheJson;
};

namespace ai_song_analysis {

// 分字段解析合并响应正文：任一子字段缺失或格式损坏不影响其他合法字段。
// 解析成功的字段会同步产出对应子模块单任务兼容的 JSON 原文，用于写入各自原有缓存目录。
void parseBundleResponse(const std::string& content, const AiSongAnalysisRequest& request,
                         bool expectEggs, bool expectChoreography, bool expectRemarks,
                         AiSongAnalysisParsed& out);

} // namespace ai_song_analysis

class AiSongAnalysisProvider {
public:
    using ResultCallback = std::function<void(AiSongAnalysisResult)>;

    explicit AiSongAnalysisProvider(AiRequestScheduler* scheduler = nullptr);
    ~AiSongAnalysisProvider();

    AiSongAnalysisProvider(const AiSongAnalysisProvider&) = delete;
    AiSongAnalysisProvider& operator=(const AiSongAnalysisProvider&) = delete;

    uint64_t requestAsync(AiSongAnalysisRequest request, ResultCallback cb);
    void cancelRequest(uint64_t id);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
