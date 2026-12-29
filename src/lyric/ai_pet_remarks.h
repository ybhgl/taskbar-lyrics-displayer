#pragma once

#include "lyric/ai_secondary_types.h"
#include "lyric/pet_remark_types.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// 请求时的本地时段信息，只含粗粒度描述，不含精确时间与位置。
struct PetRemarkContext {
    std::wstring daypart;  // 深夜、清晨、上午、中午、下午、傍晚、晚上
    std::wstring weekday;  // 周一至周日
    std::wstring festival; // 法定节日名称，非节日为空
};

// 由 AI 结合歌词、创作背景与时段，以指定语气为伴听宠物生成一批候选评论。
// 无歌词时只发送歌名、歌手和专辑；单曲循环次数不发送，由 {n} 占位后本地替换。
struct AiPetRemarksRequest {
    AiServiceConfig service;
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    int64_t durationMs = 0;
    bool instrumental = false;
    std::vector<std::wstring> lines; // 原文，按歌词行号排列；无歌词模式为空
    // 音乐平台为歌曲标注的简介（如「《早春晴朗》电视剧主题曲」），由工作线程在请求 AI 前检索填入。
    std::wstring songIntro;
    // 为空表示「随机」：一批候选混合多种语气，每条由 AI 标明语气。
    std::optional<PetRemarkTone> tone;
    PetRemarkContext context;
    std::wstring cacheDir;
};

struct AiPetRemarksResult {
    bool ok = false;
    bool fromCache = false;
    PetRemarks remarks;
    std::wstring error;
    long httpStatus = 0;
    int networkError = 0;
    int64_t elapsedMs = 0;
};

class AiRequestScheduler;

namespace ai_pet_remarks {

inline constexpr size_t kMaxRemarkLength = 40; // UTF-16 码元，约 30 个汉字加标点，气泡两到三行

enum class CacheState { Miss, Hit, Expired };

// 歌名、专辑或歌曲简介带有影视、动画或游戏原声的字样（主题曲、插曲、OST、书名号等）时返回 true，
// 只作为提示交给 AI，是否出自某部作品仍由 AI 判断。
bool soundtrackHint(const std::wstring& title, const std::wstring& album,
                    const std::wstring& songIntro = {});
const char* toneCode(const std::optional<PetRemarkTone>& tone);
std::wstring cachePath(const AiPetRemarksRequest& request);
CacheState loadCache(const std::wstring& path, const AiPetRemarksRequest& request,
                     AiPetRemarksResult& result, std::vector<std::wstring>& avoid);
void saveCache(const std::wstring& path, const AiPetRemarksRequest& request,
               const std::string& content);
std::string bundlePromptRule(const AiPetRemarksRequest& request);
int64_t fetchSingle(const AiPetRemarksRequest& request, const std::vector<std::wstring>& avoid,
                    std::atomic<bool>& shutdown, const std::atomic<bool>& cancel,
                    AiPetRemarksResult& result, std::string& content);

// content 为模型回复正文；超长、重复、时机或行号不合法的条目逐条丢弃；tone 为空（混合语气）时
// 缺少或不认识语气的条目也丢弃。
// 回复结构可识别时返回 true（允许没有任何评论）。
bool parseResponse(const std::string& content, std::optional<PetRemarkTone> tone,
                   bool instrumental, size_t lineCount, PetRemarks& out);

} // namespace ai_pet_remarks

// 通过共享或内置调度器异步执行；结果在工作线程回调，调用方负责投递回拥有线程。
class AiPetRemarksProvider {
public:
    using ResultCallback = std::function<void(AiPetRemarksResult)>;

    explicit AiPetRemarksProvider(AiRequestScheduler* scheduler = nullptr);
    ~AiPetRemarksProvider();

    AiPetRemarksProvider(const AiPetRemarksProvider&) = delete;
    AiPetRemarksProvider& operator=(const AiPetRemarksProvider&) = delete;

    uint64_t requestAsync(AiPetRemarksRequest request, ResultCallback cb);
    void cancelRequest(uint64_t id);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
