#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

// AI 远程请求优先级：数值越小越先执行。
enum class AiRequestPriority : int {
    High = 0,   // 连接测试、模型列表、手动搜索请求、自动 AI 歌曲识别
    Normal = 1, // AI 翻译/罗马音、AI 音节估算
    Low = 2,    // 整歌分析合并包及拆分后的彩蛋、宠物编排、宠物评论
};

struct AiScheduledOutcome {
    long httpStatus = 0;
    int64_t retryAfterMs = 0;
};

struct AiScheduledTask {
    AiRequestPriority priority = AiRequestPriority::Normal;
    // 归一化后的接口源标识，用于按服务商统计并发与 429 冷却退避。
    std::string serviceKey;
    // 远程入队前的稳定延时（毫秒）；仅在未命中缓存、即将发联网请求时生效。
    int64_t delayMs = 0;
    // 收到 HTTP 429 时允许的退避重试次数；非最后一次尝试时回调可延后报告失败。
    int maxRateLimitRetries = 0;
    std::function<AiScheduledOutcome(const std::atomic<bool>& cancel, bool isFinalAttempt)> run;
};

// 统一调度所有 AI 辅助服务请求的优先级、并发上限、429 冷却退避与取消。
// 本地预检（读缓存、查询 QQ 歌曲简介）在独立预检线程执行，不占用远程并发配额；
// 析构或 shutdown() 时先释放内部锁再 join 所有工作线程。
class AiRequestScheduler {
public:
    AiRequestScheduler();
    ~AiRequestScheduler();

    AiRequestScheduler(const AiRequestScheduler&) = delete;
    AiRequestScheduler& operator=(const AiRequestScheduler&) = delete;

    // 提交两阶段任务：先在预检池执行 prep；若返回远程任务则投入按优先级与限流排队的远程池。
    // 两阶段及后续回退子任务共享同一个 token 与 cancel 标志，返回 0 表示调度器已关闭。
    uint64_t submit(std::function<std::optional<AiScheduledTask>(
                        uint64_t token, const std::atomic<bool>& cancel)>
                        prep);

    // 在已有在途任务内追加一个共享同一取消令牌的远程子任务（用于合并分析包解析失败后的
    // 单次自动拆分回退）；token 已取消或调度器关闭时返回 false。
    bool submitFollowupRemote(uint64_t token, AiScheduledTask task);

    // 取消指定令牌对应的全部阶段与子任务：排队中的立即摘除，在途的置位 cancel 以中止 curl。
    void cancel(uint64_t token);

    // 供外部按需要读取底层关闭状态（与任务的 cancel 配合中止 curl）。
    std::atomic<bool>& shutdownFlag();

    // 幂等停止调度器：置位所有在途取消标志并等待所有工作线程退出。
    void shutdown();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
