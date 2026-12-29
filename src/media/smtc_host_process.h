#pragma once

#include "media/smtc_ipc.h"

#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

// 主进程侧的 SMTC 子进程管理：启动子进程、在后台线程读取消息，
// 子进程意外退出时记录退出码并按退避间隔重启。
class SmtcHostProcess {
public:
    struct Callbacks {
        // 每次子进程启动成功、开始读取消息前在读取线程调用，用于补发初始命令。
        std::function<void()> onLaunched;
        // 在读取线程调用；返回 false 表示消息非法，子进程会被结束后按退避重启。
        std::function<bool(smtc_ipc::MessageType, const std::vector<uint8_t>&)> onMessage;
    };

    SmtcHostProcess() = default;
    ~SmtcHostProcess();

    SmtcHostProcess(const SmtcHostProcess&) = delete;
    SmtcHostProcess& operator=(const SmtcHostProcess&) = delete;

    void start(Callbacks callbacks);
    // 关闭命令管道让子进程自行退出，超时后强制结束；返回后不再回调。
    void stop();
    // 只把命令放入发送队列，不等待写入管道；子进程被冻结时也不会阻塞调用线程。
    // 子进程未连接（启动前、重启间隙或已停止）或队列已满时返回 false，命令被丢弃。
    bool send(smtc_ipc::Writer& message);
    SmtcHostDiagnostics diagnostics() const;

private:
    void run();
    bool launch();
    // 每次连接一个写线程，独占命令管道写端；退出时关闭写端，子进程随即读到管道结束。
    void writeCommands(HANDLE pipe);
    // 停止接收命令并等待写线程退出，只在子进程已结束后由读取线程调用。
    void disconnect();

    Callbacks callbacks_;
    std::atomic<bool> stopping_{false};
    HANDLE job_ = nullptr;
    HANDLE stopEvent_ = nullptr;
    // process_ 与 diag_ 由 stateMutex_ 保护；命令队列由 queueMutex_ 保护；
    // writer_ 与 eventRead_ 只在读取线程使用。
    mutable std::mutex stateMutex_;
    HANDLE process_ = nullptr;
    SmtcHostDiagnostics diag_;
    std::atomic<uint64_t> commandOverflowCount_{0};
    std::mutex queueMutex_;
    std::condition_variable queueCv_;
    std::deque<std::vector<uint8_t>> queue_;
    bool accepting_ = false;
    bool overflowLogged_ = false;
    std::thread writer_;
    HANDLE eventRead_ = nullptr;
    std::thread thread_;
};
