#pragma once

#include "diagnostics/redaction.h"
#include "diagnostics/self_healing.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace diagnostics {

struct RectSnapshot {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
};

struct MonitorDiagnosticInfo {
    std::string deviceName;
    std::string displayName;
    bool primary = false;
    RectSnapshot monitorRect;
    RectSnapshot workRect;
    unsigned dpiX = 96;
    unsigned dpiY = 96;
    int scalePercent = 100;
    unsigned refreshHz = 0;
    bool hasTaskbar = false;
    RectSnapshot taskbarRect;
    bool taskbarHorizontal = true;
    bool taskbarAutoHide = false;
};

struct TaskbarHostDiagnostic {
    std::string monitorDeviceName;
    std::string viewMode;
    std::string renderMode;
    bool displayed = false;
    bool verticalTaskbar = false;
    bool verticalSystemTaskbar = false;
    bool compactTaskbar = false;
    std::string placementStatus;
    std::string spectrumPlacementStatus;
    bool allowOverlap = false;
    bool visibilitySuppressed = false;
    bool displaySuspended = false;
    bool powerSaving = false;
    unsigned dpi = 96;
    RectSnapshot windowRect;
    int availableMajor = 0;
    bool probeReady = false;
    size_t uiaButtonCount = 0;
    size_t kugouWindowCount = 0;
    bool hasTrafficMonitor = false;
    std::vector<std::pair<int, int>> occupiedIntervals;
    uint64_t deviceGeneration = 0;
    uint64_t lastUpdateTickMs = 0;
    unsigned refreshHz = 0;
    double measuredFps = 0.0;
};

struct RenderBackendDiagnostic {
    std::string preferredBackend;
    uint64_t backendGeneration = 0;
    unsigned liveSharedDevices = 0;
    uint64_t totalDevicesCreated = 0;
    uint64_t totalDeviceLost = 0;
    uint64_t totalCreateFailures = 0;
    uint64_t throttleCount = 0;
    uint32_t lastDeviceLostHr = 0;
    uint32_t lastCreateFailHr = 0;
    std::string adapterDescription;
    uint32_t adapterVendorId = 0;
    uint32_t adapterDeviceId = 0;
    uint64_t adapterDedicatedVideoMemoryMB = 0;
    std::string adapterDriverVersion;
};

struct SmtcHostProcessDiagnostic {
    bool running = false;
    uint32_t pid = 0;
    unsigned restartCount = 0;
    uint32_t lastExitCode = 0;
    uint64_t lastUptimeMs = 0;
    uint64_t commandOverflowCount = 0;
};

struct SmtcSourceEntry {
    std::string appUserModelId;
    std::string player;
};

struct SmtcDiagnostic {
    SmtcHostProcessDiagnostic host;
    bool sessionAlive = false;
    uint64_t sessionGeneration = 0;
    std::string player;
    std::string sourceAppUserModelId;
    bool enhancedSmtc = false;
    std::string status;
    std::string title;
    std::string artist;
    std::string album;
    int64_t durationMs = 0;
    int64_t positionMs = 0;
    bool timelineStale = false;
    bool canPrev = false;
    bool canPlayPause = false;
    bool canNext = false;
    bool canSeek = false;
    bool canRepeat = false;
    bool canSwitchSource = false;
    std::string preferredSource;
    std::vector<SmtcSourceEntry> availableSources;
    std::vector<std::string> observedGenericSources;
};

struct PluginDiagnostic {
    std::string id;
    std::string name;
    bool bundled = false;
    bool installed = false;
    bool enabled = false;
    std::string version;
    std::string runtimeState;
    std::string statusText;
    std::string actionStatus;
};

struct AudioDiagnostic {
    bool spectrumSettingOn = false;
    bool spectrumRequested = false;
    std::string spectrumSkipReason;
    std::string targetDescription;
    uint32_t attachedPid = 0;
    std::string attachedExe;
    std::string attachSource;
    bool audioActive = false;
    std::string lastErrorStage;
    uint32_t lastErrorHr = 0;
    uint64_t noDataRebuildCount = 0;
    bool appVolumeAvailable = false;
    int appVolumePercent = 0;
    bool appVolumeMuted = false;
    size_t otherAppSessionCount = 0;
};

struct LyricRuntimeDiagnostic {
    std::string lyricSource;
    bool coverLoaded = false;
    std::string coverSource;
    std::vector<std::pair<std::string, std::string>> playbackDetails;
    std::string diagnosticText;
    double cpuPercent = -1.0;
    double gpuPercent = -1.0;
    uint64_t memoryBytes = 0;
    std::string sessionFileName;
    int logRetentionDays = 30;
};

struct LogFileEntry {
    std::string fileName;
    std::string rawUtf8Content;
    bool truncated = false;
};

struct CrashDumpFileEntry {
    std::string fileName;
    std::string rawBytes; // 二进制原始转储内容，不经文本脱敏
    uint64_t originalSizeBytes = 0;
    bool omittedForSizeLimit = false;
};

struct DiagnosticBundleInput {
    std::string generatedAt;
    std::string appName;
    std::string appVersion;
    std::string buildConfig;
    uint32_t processId = 0;
    bool isElevated = false;
    uint64_t uptimeMs = 0;
    bool startedAfterUiHang = false;
    std::string renderModeName;
    bool powerSavingActive = false;
    bool displaySuspended = false;
    bool fullscreenRenderModeActive = false;

    std::string osVersion;
    uint32_t osBuild = 0;
    uint32_t osUbr = 0;
    std::string osArchitecture;
    bool dwmCompositionEnabled = false;
    bool systemDarkMode = false;
    bool appDarkMode = false;
    bool transparencyEnabled = false;

    std::vector<MonitorDiagnosticInfo> monitors;
    std::vector<TaskbarHostDiagnostic> taskbarHosts;
    RenderBackendDiagnostic renderBackend;
    SmtcDiagnostic smtc;
    std::vector<PluginDiagnostic> plugins;
    AudioDiagnostic audio;
    LyricRuntimeDiagnostic lyric;

    nlohmann::json rawSettingsJson;
    bool aiApiKeyConfigured = false;
    bool tickTickTokenConfigured = false;

    SelfHealingSnapshot selfHealing;
    std::vector<LogFileEntry> logFiles;
    bool crashDumpsRequested = false;
    size_t localCrashDumpCount = 0;
    uint64_t localCrashDumpBytes = 0;
    std::vector<CrashDumpFileEntry> crashDumpFiles;
    RedactionContext redaction;
};

struct HealthFinding {
    std::string severity; // "warning" | "info"
    std::string area;
    std::string summary;
    std::string suggestion;
};

struct ExportResult {
    bool ok = false;
    uint64_t bytesWritten = 0;
    size_t includedLogCount = 0;
    size_t includedDumpCount = 0;
    std::string error;
};

// 保留日志头部启动信息与尾部最新记录，按换行或 UTF-8 字符边界截断。
std::string truncateLogContent(std::string_view raw, size_t maxBytes, bool& truncated);

// 基于采集快照与自愈账本做确定性的健康检查，不修改任何配置。
std::vector<HealthFinding> analyzeHealth(const DiagnosticBundleInput& input);

std::string buildSummaryMarkdown(const DiagnosticBundleInput& input,
                                 const std::vector<HealthFinding>& findings);
nlohmann::json buildEnvironmentJson(const DiagnosticBundleInput& input);
nlohmann::json buildRuntimeStateJson(const DiagnosticBundleInput& input);
nlohmann::json buildSelfHealingJson(const DiagnosticBundleInput& input,
                                    const std::vector<HealthFinding>& findings);

ExportResult exportDiagnosticBundle(const DiagnosticBundleInput& input,
                                    const std::filesystem::path& outputZipPath);

} // namespace diagnostics
