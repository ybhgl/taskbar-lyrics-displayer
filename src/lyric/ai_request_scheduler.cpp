#include "lyric/ai_request_scheduler.h"

#include "logging/runtime_logger.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

constexpr size_t kPrepWorkerCount = 2;
constexpr size_t kRemoteWorkerCount = 2;
constexpr size_t kDefaultMaxConcurrentPerService = 2;
constexpr size_t kDegradedMaxConcurrentPerService = 1;
constexpr int64_t kDegradedWindowMs = 60000;
constexpr int64_t kBaseRateLimitBackoffMs = 2000;
constexpr int64_t kMaxRateLimitBackoffMs = 15000;

struct ServiceLimitState {
    size_t inFlight = 0;
    int consecutiveRateLimits = 0;
    Clock::time_point rateLimitUntil{};
    Clock::time_point degradedUntil{};

    size_t maxConcurrent(Clock::time_point now) const {
        return now < degradedUntil ? kDegradedMaxConcurrentPerService
                                   : kDefaultMaxConcurrentPerService;
    }
};

struct TokenState {
    std::shared_ptr<std::atomic<bool>> cancel;
    size_t pendingJobs = 1;
};

struct PrepJob {
    uint64_t token = 0;
    std::shared_ptr<std::atomic<bool>> cancel;
    std::function<std::optional<AiScheduledTask>(uint64_t, const std::atomic<bool>&)> fn;
};

struct RemoteJob {
    uint64_t token = 0;
    uint64_t seq = 0;
    std::shared_ptr<std::atomic<bool>> cancel;
    AiScheduledTask task;
    int retriesLeft = 0;
    Clock::time_point notBefore{};
};

} // namespace

struct AiRequestScheduler::Impl {
    std::atomic<bool> shutdown{false};
    std::mutex mutex;
    std::condition_variable prepCv;
    std::condition_variable remoteCv;
    bool workersStarted = false;
    std::vector<std::thread> prepWorkers;
    std::vector<std::thread> remoteWorkers;
    uint64_t nextToken = 0;
    uint64_t nextSeq = 0;
    std::deque<PrepJob> prepQueue;
    std::vector<RemoteJob> remoteQueue;
    std::unordered_map<uint64_t, TokenState> activeTokens;
    std::unordered_map<std::string, ServiceLimitState> serviceLimits;

    void ensureWorkersLocked() {
        if (workersStarted || shutdown.load())
            return;
        workersStarted = true;
        prepWorkers.reserve(kPrepWorkerCount);
        for (size_t i = 0; i < kPrepWorkerCount; ++i)
            prepWorkers.emplace_back([this] { prepLoop(); });
        remoteWorkers.reserve(kRemoteWorkerCount);
        for (size_t i = 0; i < kRemoteWorkerCount; ++i)
            remoteWorkers.emplace_back([this] { remoteLoop(); });
    }

    void releaseTokenLocked(uint64_t token) {
        if (token == 0)
            return;
        auto it = activeTokens.find(token);
        if (it == activeTokens.end())
            return;
        if (it->second.pendingJobs > 1)
            --it->second.pendingJobs;
        else
            activeTokens.erase(it);
    }

    void pushRemoteLocked(uint64_t token, std::shared_ptr<std::atomic<bool>> cancel,
                          AiScheduledTask task) {
        RemoteJob job;
        job.token = token;
        job.seq = ++nextSeq;
        job.cancel = std::move(cancel);
        job.retriesLeft = std::max(0, task.maxRateLimitRetries);
        job.notBefore =
            Clock::now() + std::chrono::milliseconds(std::max<int64_t>(0, task.delayMs));
        job.task = std::move(task);
        remoteQueue.push_back(std::move(job));
        remoteCv.notify_all();
    }

    void prepLoop() {
        for (;;) {
            PrepJob job;
            {
                std::unique_lock<std::mutex> lock(mutex);
                prepCv.wait(lock, [this] { return shutdown.load() || !prepQueue.empty(); });
                if (shutdown.load())
                    return;
                job = std::move(prepQueue.front());
                prepQueue.pop_front();
                if (job.cancel && job.cancel->load()) {
                    releaseTokenLocked(job.token);
                    continue;
                }
            }

            std::optional<AiScheduledTask> remoteTask;
            try {
                if (job.fn && !shutdown.load() && (!job.cancel || !job.cancel->load()))
                    remoteTask = job.fn(job.token, *job.cancel);
            } catch (...) {
            }

            std::lock_guard<std::mutex> lock(mutex);
            if (remoteTask && remoteTask->run && !shutdown.load() &&
                (!job.cancel || !job.cancel->load())) {
                pushRemoteLocked(job.token, std::move(job.cancel), std::move(*remoteTask));
            } else {
                releaseTokenLocked(job.token);
            }
        }
    }

    void remoteLoop() {
        for (;;) {
            RemoteJob job;
            {
                std::unique_lock<std::mutex> lock(mutex);
                for (;;) {
                    if (shutdown.load())
                        return;

                    // 先清理已经取消的排队任务。
                    for (size_t i = 0; i < remoteQueue.size();) {
                        if (remoteQueue[i].cancel && remoteQueue[i].cancel->load()) {
                            releaseTokenLocked(remoteQueue[i].token);
                            remoteQueue.erase(remoteQueue.begin() + static_cast<ptrdiff_t>(i));
                        } else {
                            ++i;
                        }
                    }

                    const auto now = Clock::now();
                    size_t bestIdx = remoteQueue.size();
                    bool hasDelayed = false;
                    Clock::time_point earliestReady{};

                    for (size_t i = 0; i < remoteQueue.size(); ++i) {
                        const RemoteJob& candidate = remoteQueue[i];
                        const ServiceLimitState& limit = serviceLimits[candidate.task.serviceKey];
                        if (limit.inFlight >= limit.maxConcurrent(now))
                            continue;
                        const auto readyAt = std::max(candidate.notBefore, limit.rateLimitUntil);
                        if (readyAt > now) {
                            if (!hasDelayed || readyAt < earliestReady) {
                                hasDelayed = true;
                                earliestReady = readyAt;
                            }
                            continue;
                        }
                        if (bestIdx == remoteQueue.size() ||
                            static_cast<int>(candidate.task.priority) <
                                static_cast<int>(remoteQueue[bestIdx].task.priority) ||
                            (candidate.task.priority == remoteQueue[bestIdx].task.priority &&
                             candidate.seq < remoteQueue[bestIdx].seq)) {
                            bestIdx = i;
                        }
                    }

                    if (bestIdx < remoteQueue.size()) {
                        job = std::move(remoteQueue[bestIdx]);
                        remoteQueue.erase(remoteQueue.begin() + static_cast<ptrdiff_t>(bestIdx));
                        serviceLimits[job.task.serviceKey].inFlight++;
                        break;
                    }

                    if (hasDelayed)
                        remoteCv.wait_until(lock, earliestReady);
                    else
                        remoteCv.wait(lock);
                }
            }

            const bool isFinalAttempt = job.retriesLeft <= 0;
            AiScheduledOutcome outcome{};
            try {
                if (job.task.run && !shutdown.load() && (!job.cancel || !job.cancel->load()))
                    outcome = job.task.run(*job.cancel, isFinalAttempt);
            } catch (...) {
            }

            std::lock_guard<std::mutex> lock(mutex);
            auto& limit = serviceLimits[job.task.serviceKey];
            if (limit.inFlight > 0)
                --limit.inFlight;

            const auto now = Clock::now();
            bool requeued = false;
            if (outcome.httpStatus == 429) {
                limit.consecutiveRateLimits = std::min(limit.consecutiveRateLimits + 1, 4);
                const int64_t expBackoff =
                    std::min(kBaseRateLimitBackoffMs << (limit.consecutiveRateLimits - 1),
                             kMaxRateLimitBackoffMs);
                const int64_t backoffMs =
                    outcome.retryAfterMs > 0 ? outcome.retryAfterMs : expBackoff;
                limit.rateLimitUntil =
                    std::max(limit.rateLimitUntil, now + std::chrono::milliseconds(backoffMs));
                limit.degradedUntil = std::max(
                    limit.degradedUntil, now + std::chrono::milliseconds(kDegradedWindowMs));
                runtime_log::writef(L"[lyric][ai-scheduler] rate-limited priority=%d backoff=%lldms "
                                    L"retries-left=%d",
                                    static_cast<int>(job.task.priority),
                                    static_cast<long long>(backoffMs), job.retriesLeft);
                if (!shutdown.load() && (!job.cancel || !job.cancel->load()) &&
                    job.retriesLeft > 0) {
                    --job.retriesLeft;
                    job.notBefore = limit.rateLimitUntil;
                    remoteQueue.push_back(std::move(job));
                    requeued = true;
                }
            } else if (outcome.httpStatus >= 200 && outcome.httpStatus < 300) {
                limit.consecutiveRateLimits = 0;
            }

            if (!requeued)
                releaseTokenLocked(job.token);
            remoteCv.notify_all();
        }
    }

    void stopAndJoin() {
        std::vector<std::thread> prepToJoin;
        std::vector<std::thread> remoteToJoin;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (shutdown.exchange(true))
                return;
            for (auto& [token, state] : activeTokens) {
                if (state.cancel)
                    state.cancel->store(true);
            }
            for (auto& job : prepQueue) {
                if (job.cancel)
                    job.cancel->store(true);
            }
            for (auto& job : remoteQueue) {
                if (job.cancel)
                    job.cancel->store(true);
            }
            prepQueue.clear();
            remoteQueue.clear();
            activeTokens.clear();
            prepToJoin = std::move(prepWorkers);
            remoteToJoin = std::move(remoteWorkers);
        }
        prepCv.notify_all();
        remoteCv.notify_all();
        for (auto& worker : prepToJoin) {
            if (worker.joinable())
                worker.join();
        }
        for (auto& worker : remoteToJoin) {
            if (worker.joinable())
                worker.join();
        }
    }
};

AiRequestScheduler::AiRequestScheduler() : impl_(std::make_unique<Impl>()) {}

AiRequestScheduler::~AiRequestScheduler() {
    shutdown();
}

uint64_t AiRequestScheduler::submit(
    std::function<std::optional<AiScheduledTask>(uint64_t token, const std::atomic<bool>& cancel)>
        prep) {
    if (!impl_ || !prep)
        return 0;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->shutdown.load())
        return 0;
    impl_->ensureWorkersLocked();
    const uint64_t token = ++impl_->nextToken;
    auto cancelFlag = std::make_shared<std::atomic<bool>>(false);
    impl_->activeTokens[token] = TokenState{cancelFlag, 1};
    impl_->prepQueue.push_back({token, std::move(cancelFlag), std::move(prep)});
    impl_->prepCv.notify_one();
    return token;
}

bool AiRequestScheduler::submitFollowupRemote(uint64_t token, AiScheduledTask task) {
    if (!impl_ || token == 0 || !task.run)
        return false;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->shutdown.load())
        return false;
    auto it = impl_->activeTokens.find(token);
    if (it == impl_->activeTokens.end() || !it->second.cancel || it->second.cancel->load())
        return false;
    impl_->ensureWorkersLocked();
    ++it->second.pendingJobs;
    impl_->pushRemoteLocked(token, it->second.cancel, std::move(task));
    return true;
}

void AiRequestScheduler::cancel(uint64_t token) {
    if (!impl_ || token == 0)
        return;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        auto it = impl_->activeTokens.find(token);
        if (it != impl_->activeTokens.end()) {
            if (it->second.cancel)
                it->second.cancel->store(true);
            impl_->activeTokens.erase(it);
        }
    }
    impl_->prepCv.notify_all();
    impl_->remoteCv.notify_all();
}

std::atomic<bool>& AiRequestScheduler::shutdownFlag() {
    return impl_->shutdown;
}

void AiRequestScheduler::shutdown() {
    if (impl_)
        impl_->stopAndJoin();
}
