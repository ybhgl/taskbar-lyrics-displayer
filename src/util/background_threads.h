#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

// 后台请求线程的统一拥有者：每个任务一个线程，启动新任务时回收已结束的线程；
// stopAndJoin() 或析构时先置位全部取消标志并释放内部锁，再逐个 join。
// 任务以 const std::atomic<bool>& 接收自身的取消标志；业务退出标志由调用方维护，
// 调用方须在任务引用的成员销毁前调用 stopAndJoin()。
class BackgroundThreads {
public:
    BackgroundThreads() = default;
    BackgroundThreads(const BackgroundThreads&) = delete;
    BackgroundThreads& operator=(const BackgroundThreads&) = delete;
    ~BackgroundThreads();

    // 返回非 0 的任务编号，可传给 cancel()。
    template <typename Task>
    uint64_t start(Task&& task) {
        Worker worker;
        worker.id = ++nextId_;
        const uint64_t id = worker.id;
        auto done = worker.done;
        auto cancelled = worker.cancelled;
        worker.thread = std::thread([task = std::forward<Task>(task), done, cancelled]() mutable {
            const DoneGuard guard{done};
            task(static_cast<const std::atomic<bool>&>(*cancelled));
        });
        push(std::move(worker));
        return id;
    }

    // id 为 0 或任务已回收时忽略。
    void cancel(uint64_t id);
    void stopAndJoin();

private:
    struct Worker {
        uint64_t id = 0;
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> done = std::make_shared<std::atomic<bool>>(false);
        std::shared_ptr<std::atomic<bool>> cancelled = std::make_shared<std::atomic<bool>>(false);
    };

    // 任务的任何返回路径都置位完成标志，保证 push() 能回收线程。
    struct DoneGuard {
        std::shared_ptr<std::atomic<bool>> done;
        ~DoneGuard() { done->store(true); }
    };

    void push(Worker worker);

    std::atomic<uint64_t> nextId_{0};
    std::mutex mutex_;
    std::vector<Worker> workers_;
};
