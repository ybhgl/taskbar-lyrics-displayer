#pragma once

#include "util/cache_cleanup.h"

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace runtime_log {

struct TaskbarFrameRate {
    std::wstring display;
    unsigned refreshHz = 0;
    double fps = 0.0;
};

// 运行日志窗口读取的低频状态快照。日志正文与可视化状态分开，避免 UI 刷新
// 把资源采样或高频播放事件直接写入磁盘。
struct RuntimeLogSnapshot {
    bool playbackActive = false;
    std::wstring currentTitle;
    std::wstring currentArtist;
    int64_t durationMs = 0;
    std::wstring lyricSource = L"未加载";
    std::vector<std::pair<std::wstring, std::wstring>> playbackDetails;
    std::wstring diagnosticText;
    std::wstring renderMode;
    std::vector<TaskbarFrameRate> taskbarFrameRates;
    bool coverLoaded = false;
    std::wstring coverSource;
    std::shared_ptr<const std::vector<uint8_t>> coverImage;

    // -1 表示当前系统没有提供对应的采样值。
    double cpuPercent = -1.0;
    double gpuPercent = -1.0;
    // 当前专用工作集，口径与任务管理器的进程内存显示一致。
    uint64_t memoryBytes = 0;

    std::wstring logDirectory;
    std::wstring sessionFileName;
    int retentionDays = 30;
};

class RuntimeLogger {
public:
    RuntimeLogger();
    ~RuntimeLogger();

    RuntimeLogger(const RuntimeLogger&) = delete;
    RuntimeLogger& operator=(const RuntimeLogger&) = delete;

    // start 会创建本次运行独立的日志文件：QQMusicLyric-开始时间戳.log。
    void start(const std::wstring& directory, int retentionDays = 30);
    void stop();

    // 运行期间只格式化并入队；控制台、调试器与磁盘输出由工作线程批量处理。
    void write(const std::wstring& message);
    void writef(const wchar_t* format, ...);
    // 退出或崩溃等显式同步点；会等待输出完成，不用于普通 UI 操作。
    void flushSync();

    void setDirectory(const std::wstring& directory);
    void setRetentionDays(int days);
    std::wstring directory() const;
    int retentionDays() const;
    void openDirectory() const;
    // 历史日志文件的匹配规则（当前目录与旧版默认目录），排除本次运行正在写入的文件。
    std::vector<cache_cleanup::FileRule> historyFileRules() const;

    void setPlayback(const std::wstring& title, const std::wstring& artist,
                     int64_t durationMs, bool active);
    void setLyricSource(const std::wstring& source);
    void setDetails(std::vector<std::pair<std::wstring, std::wstring>> details,
                    std::wstring diagnosticText, std::wstring renderMode);
    void setCoverImage(const std::shared_ptr<const std::vector<uint8_t>>& cover,
                       const std::wstring& source = {});
    void setCoverLoaded(bool loaded);
    RuntimeLogSnapshot snapshot() const;
    // 复制内存队列中尚未落盘的 UTF-8 日志尾部，不触发磁盘 I/O 或 flushSync。
    std::string pendingUtf8TailCopy(size_t maxBytes) const;

    static std::wstring defaultDirectory();
    // 上一版本的默认目录，仅用于把历史默认配置迁移到新的临时目录。
    static std::wstring legacyDefaultDirectory();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// 供已有模块把原来的控制台诊断输出统一写入当前运行日志。
// logger 尚未启动时仍会输出到调试器，不会阻塞启动流程。
void writef(const wchar_t* format, ...);
// 本进程不启动日志器时的转发出口（SMTC 子进程把日志行交给主进程写入）。
// 设置后，无活动日志器时 writef 改为调用该出口，不再输出到调试器。
using ForwardSink = void (*)(const std::wstring& message);
void setForwardSink(ForwardSink sink);
void recordTaskbarFrame(uintptr_t window, const std::wstring& display, unsigned displayHz);
void removeTaskbarFrameRate(uintptr_t window);

} // namespace runtime_log
