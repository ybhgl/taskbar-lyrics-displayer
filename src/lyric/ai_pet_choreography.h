#pragma once

#include "lyric/ai_secondary_types.h"
#include "lyric/lyric_types.h"
#include "lyric/pet_choreography_types.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// 由 AI 结合歌词与创作背景判断歌曲情绪，供伴听宠物编排动作。
// 有歌词时按行号给出段落情绪与关键行；无歌词时只按歌名、歌手和专辑给出循环动作池。
struct AiPetChoreographyRequest {
    AiServiceConfig service;
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    int64_t durationMs = 0;
    bool instrumental = false;
    std::vector<std::wstring> lines; // 原文，按歌词行号排列；无歌词模式为空
    std::wstring cacheDir;
};

struct AiPetChoreographyResult {
    bool ok = false;
    bool fromCache = false;
    PetChoreography choreography;
    std::wstring error;
    long httpStatus = 0;
    int networkError = 0;
    int64_t elapsedMs = 0;
};

class AiRequestScheduler;

namespace ai_pet_choreography {

// 没有歌词，或有内容的行不超过两行且都是「纯音乐，请欣赏」一类提示时，按无歌词模式请求。
bool instrumentalLyrics(const std::vector<LyricLine>& lines);
std::wstring cachePath(const AiPetChoreographyRequest& request);
bool loadCache(const std::wstring& path, const AiPetChoreographyRequest& request,
               AiPetChoreographyResult& result);
void saveCache(const std::wstring& path, const AiPetChoreographyRequest& request,
               const std::string& content);
const char* bundlePromptRule(bool instrumental);
int64_t fetchSingle(const AiPetChoreographyRequest& request, std::atomic<bool>& shutdown,
                    const std::atomic<bool>& cancel, AiPetChoreographyResult& result,
                    std::string& content);
// content 为模型回复正文；不认识的枚举、越界行号与重叠段落逐条丢弃。
// 回复结构可识别时返回 true（允许没有任何段落或关键行）。
bool parseResponse(const std::string& content, bool instrumental, size_t lineCount,
                   PetChoreography& out);

} // namespace ai_pet_choreography

// 通过共享或内置调度器异步执行；结果在工作线程回调，调用方负责投递回拥有线程。
class AiPetChoreographyProvider {
public:
    using ResultCallback = std::function<void(AiPetChoreographyResult)>;

    explicit AiPetChoreographyProvider(AiRequestScheduler* scheduler = nullptr);
    ~AiPetChoreographyProvider();

    AiPetChoreographyProvider(const AiPetChoreographyProvider&) = delete;
    AiPetChoreographyProvider& operator=(const AiPetChoreographyProvider&) = delete;

    uint64_t requestAsync(AiPetChoreographyRequest request, ResultCallback cb);
    void cancelRequest(uint64_t id);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
