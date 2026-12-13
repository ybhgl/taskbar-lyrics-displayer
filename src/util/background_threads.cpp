#include "util/background_threads.h"

BackgroundThreads::~BackgroundThreads() {
    stopAndJoin();
}

void BackgroundThreads::cancel(uint64_t id) {
    if (id == 0)
        return;
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& worker : workers_) {
        if (worker.id == id) {
            worker.cancelled->store(true);
            break;
        }
    }
}

void BackgroundThreads::stopAndJoin() {
    std::vector<Worker> toJoin;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& worker : workers_)
            worker.cancelled->store(true);
        toJoin = std::move(workers_);
        workers_.clear();
    }
    for (auto& worker : toJoin) {
        if (worker.thread.joinable())
            worker.thread.join();
    }
}

void BackgroundThreads::push(Worker worker) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::erase_if(workers_, [](Worker& value) {
        if (!value.done->load())
            return false;
        if (value.thread.joinable())
            value.thread.join();
        return true;
    });
    workers_.push_back(std::move(worker));
}
