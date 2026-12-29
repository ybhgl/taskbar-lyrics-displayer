#pragma once

#include "lyric/lyric_provider.h"
#include "util/text_encoding.h"

#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace lyric_detail {

// 进程退出前由 LyricProvider 置位，用于快速中断在途请求与目录扫描。
void setLyricShutdown(bool shutdown);
bool isLyricShuttingDown();

struct LyricRequest {
    const std::atomic<uint64_t>& generation;
    uint64_t expected;

    bool cancelled() const { return isLyricShuttingDown() || generation.load() != expected; }
};

struct DiagnosticsCollector {
    std::mutex mutex;
    std::vector<LyricRequestDiagnostic> records;

    void push(LyricRequestDiagnostic item) {
        std::lock_guard<std::mutex> lock(mutex);
        records.push_back(std::move(item));
    }

    std::vector<LyricRequestDiagnostic> snapshot() {
        std::lock_guard<std::mutex> lock(mutex);
        return records;
    }
};

std::shared_ptr<DiagnosticsCollector> currentDiagnosticsCollector();

class ScopedDiagnosticsCollector {
public:
    explicit ScopedDiagnosticsCollector(std::shared_ptr<DiagnosticsCollector> collector);
    ~ScopedDiagnosticsCollector();

    ScopedDiagnosticsCollector(const ScopedDiagnosticsCollector&) = delete;
    ScopedDiagnosticsCollector& operator=(const ScopedDiagnosticsCollector&) = delete;

private:
    std::shared_ptr<DiagnosticsCollector> previous_;
};

class RequestDiagnosticsScope {
public:
    explicit RequestDiagnosticsScope(LyricProvider::ReadyCallback& callback);
    ~RequestDiagnosticsScope();

    RequestDiagnosticsScope(const RequestDiagnosticsScope&) = delete;
    RequestDiagnosticsScope& operator=(const RequestDiagnosticsScope&) = delete;

private:
    std::shared_ptr<DiagnosticsCollector> collector_;
    std::shared_ptr<DiagnosticsCollector> previous_;
};

using text_encoding::toUtf8;
using text_encoding::toWide;
std::string jsonString(const nlohmann::json& value);
std::string xmlInnerText(const std::string& xml, const std::string& tag);

bool httpGet(CURL* curl, const std::string& url, const char* referer, std::string& out,
             const LyricRequest* request = nullptr, const wchar_t* sodaOperation = nullptr,
             const char* userAgent = nullptr, const std::atomic<bool>* cancel = nullptr,
             long timeoutMs = 0);

bool httpPost(CURL* curl, const std::string& url, const char* referer,
              const std::string& postBody, const char* contentType, std::string& out,
              const LyricRequest* request = nullptr, const char* userAgent = nullptr,
              const std::atomic<bool>* cancel = nullptr, long timeoutMs = 0,
              const char* origin = nullptr);

// 将独立 LRC 时间轴附着到最近的主歌词行（偏差超过 1500ms 忽略）。
void attachSecondary(std::vector<LyricLine>& mainLines, const std::vector<LyricLine>& secondary,
                     bool translation);

} // namespace lyric_detail
