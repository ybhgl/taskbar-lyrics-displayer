#pragma once

#include "lyric/ai_secondary_types.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// 为逐行歌词的模拟逐字估算每个发音词元的音节数（日语按拍）。
struct AiSyllableRequest {
    AiServiceConfig service;
    // 按歌词行号排列的发音词元；空表示该行不估算。
    std::vector<std::vector<std::wstring>> lines;
    std::wstring cacheDir;
};

struct AiSyllableResult {
    bool ok = false;
    bool fromCache = false;
    // 与请求行号一一对应；空表示该行没有可用结果。
    std::vector<std::vector<uint8_t>> counts;
    std::wstring error;
    long httpStatus = 0;
    int networkError = 0;
    int64_t elapsedMs = 0;
};

namespace ai_syllable_timing {

// content 为模型回复正文；只接受数量与词元一致的行，至少一行可用时返回 true。
bool parseResponse(const std::string& content,
                   const std::vector<std::vector<std::wstring>>& lines,
                   std::vector<std::vector<uint8_t>>& out);

} // namespace ai_syllable_timing

class AiRequestScheduler;

// 通过共享或内置调度器异步执行；结果在工作线程回调，调用方负责投递回拥有线程。
class AiSyllableTimingProvider {
public:
    using ResultCallback = std::function<void(AiSyllableResult)>;

    explicit AiSyllableTimingProvider(AiRequestScheduler* scheduler = nullptr);
    ~AiSyllableTimingProvider();

    AiSyllableTimingProvider(const AiSyllableTimingProvider&) = delete;
    AiSyllableTimingProvider& operator=(const AiSyllableTimingProvider&) = delete;

    uint64_t requestAsync(AiSyllableRequest request, ResultCallback cb);
    void cancelRequest(uint64_t id);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
