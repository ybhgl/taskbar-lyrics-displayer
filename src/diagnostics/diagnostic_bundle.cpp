#include "diagnostics/diagnostic_bundle.h"
#include "diagnostics/zip_writer.h"

#include <algorithm>
#include <cstdio>
#include <sstream>

namespace diagnostics {
namespace {

std::string formatHex32(uint32_t value) {
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "0x%08X", value);
    return buf;
}

std::string formatDurationShort(uint64_t ms) {
    const uint64_t totalSec = ms / 1000;
    const uint64_t hours = totalSec / 3600;
    const uint64_t minutes = (totalSec % 3600) / 60;
    const uint64_t seconds = totalSec % 60;
    char buf[64]{};
    if (hours > 0)
        std::snprintf(buf, sizeof(buf), "%lluh %02llum %02llus",
                      static_cast<unsigned long long>(hours),
                      static_cast<unsigned long long>(minutes),
                      static_cast<unsigned long long>(seconds));
    else if (minutes > 0)
        std::snprintf(buf, sizeof(buf), "%llum %02llus", static_cast<unsigned long long>(minutes),
                      static_cast<unsigned long long>(seconds));
    else
        std::snprintf(buf, sizeof(buf), "%llus", static_cast<unsigned long long>(seconds));
    return buf;
}

nlohmann::json rectToJson(const RectSnapshot& r) {
    return {{"left", r.left},
            {"top", r.top},
            {"right", r.right},
            {"bottom", r.bottom},
            {"width", r.right - r.left},
            {"height", r.bottom - r.top}};
}

std::string formatRect(const RectSnapshot& r) {
    return "[" + std::to_string(r.left) + "," + std::to_string(r.top) + " " +
           std::to_string(r.right - r.left) + "x" + std::to_string(r.bottom - r.top) + "]";
}

bool isUtf8Continuation(unsigned char ch) {
    return (ch & 0xC0u) == 0x80u;
}

} // namespace

std::string truncateLogContent(std::string_view raw, size_t maxBytes, bool& truncated) {
    if (raw.size() <= maxBytes) {
        truncated = false;
        return std::string(raw);
    }
    truncated = true;
    if (maxBytes < 256) {
        size_t start = raw.size() - maxBytes;
        while (start < raw.size() && isUtf8Continuation(static_cast<unsigned char>(raw[start])))
            ++start;
        return std::string(raw.substr(start));
    }

    const size_t headTarget = std::min<size_t>(maxBytes / 8, 128 * 1024);
    size_t headEnd = headTarget;
    if (const size_t nl = raw.rfind('\n', headTarget); nl != std::string_view::npos && nl > 0) {
        headEnd = nl + 1;
    } else {
        while (headEnd > 0 && isUtf8Continuation(static_cast<unsigned char>(raw[headEnd])))
            --headEnd;
    }

    const size_t markerReserve = 96;
    const size_t tailBudget =
        maxBytes > headEnd + markerReserve ? maxBytes - headEnd - markerReserve : maxBytes / 2;
    size_t tailStart = raw.size() > tailBudget ? raw.size() - tailBudget : headEnd;
    if (tailStart < headEnd)
        tailStart = headEnd;
    if (const size_t nl = raw.find('\n', tailStart); nl != std::string_view::npos && nl + 1 < raw.size()) {
        tailStart = nl + 1;
    } else {
        while (tailStart < raw.size() &&
               isUtf8Continuation(static_cast<unsigned char>(raw[tailStart])))
            ++tailStart;
    }

    const size_t omitted = tailStart > headEnd ? tailStart - headEnd : 0;
    std::string out;
    out.reserve(headEnd + (raw.size() - tailStart) + 96);
    out.append(raw.data(), headEnd);
    out.append("\n... [diagnostic bundle truncated ");
    out.append(std::to_string(omitted));
    out.append(" bytes] ...\n");
    out.append(raw.data() + tailStart, raw.size() - tailStart);
    return out;
}

std::vector<HealthFinding> analyzeHealth(const DiagnosticBundleInput& input) {
    std::vector<HealthFinding> findings;

    if (input.selfHealing.hasPreviousCrash ||
        input.selfHealing.categoryCounts[static_cast<size_t>(HealingCategory::NativeCrash)] > 0) {
        std::string summary = "检测到原生崩溃转储记录";
        if (!input.selfHealing.previousCrashSummary.empty()) {
            summary += "（" +
                       redactLogText(input.selfHealing.previousCrashSummary, input.redaction) +
                       "）";
        }
        findings.push_back(
            {"warning", "native_crash", std::move(summary),
             "建议勾选附带本地崩溃转储（.dmp）导出诊断包，并结合同版本符号文件（.pdb）定位故障堆栈。"});
    } else if (input.localCrashDumpCount > 0) {
        findings.push_back(
            {"info", "native_crash",
             "本地保留有 " + std::to_string(input.localCrashDumpCount) +
                 " 份近期崩溃/卡死转储文件（.dmp）",
             input.crashDumpsRequested
                 ? "本次导出已按勾选附带相关转储文件，可直接用调试器加载分析。"
                 : "如需定位历史闪退或卡死，可在导出诊断包时勾选附带本地转储文件。"});
    }

    if (input.startedAfterUiHang ||
        input.selfHealing.categoryCounts[static_cast<size_t>(HealingCategory::UiHang)] > 0) {
        std::string summary = "检测到 UI 线程卡死看门狗触发记录";
        if (!input.selfHealing.previousHangSummary.empty())
            summary += "（" + input.selfHealing.previousHangSummary + "）";
        findings.push_back({"warning", "ui_watchdog", std::move(summary),
                            "请重点检查对应时刻的显卡驱动重置、远程桌面/虚拟屏切换或 UIA 探测日志。"});
    }

    if (input.renderBackend.totalDeviceLost > 0 || input.renderBackend.totalCreateFailures > 0) {
        std::string summary =
            "D3D/DComp 设备异常：丢失 " + std::to_string(input.renderBackend.totalDeviceLost) +
            " 次，创建失败 " + std::to_string(input.renderBackend.totalCreateFailures) + " 次";
        if (input.renderBackend.lastDeviceLostHr != 0)
            summary += "，最近丢失错误码 " + formatHex32(input.renderBackend.lastDeviceLostHr);
        if (input.renderBackend.lastCreateFailHr != 0)
            summary += "，最近创建错误码 " + formatHex32(input.renderBackend.lastCreateFailHr);
        std::string suggestion =
            input.renderBackend.preferredBackend == "hardware"
                ? "当前使用硬件渲染，如反复出现闪烁或设备重置，可在设置中临时切换为软件渲染（WARP）对照验证。"
                : "当前已启用软件渲染（WARP），请结合系统显卡驱动与 DWM 状态进一步排查。";
        findings.push_back({"warning", "render_backend", std::move(summary), std::move(suggestion)});
    }

    for (const auto& host : input.taskbarHosts) {
        if (host.placementStatus == "NoSpace" || host.placementStatus == "Unavailable") {
            std::string summary = "显示器 " + host.monitorDeviceName + " 任务栏放置状态为 " +
                                  host.placementStatus + "（UIA 按钮 " +
                                  std::to_string(host.uiaButtonCount) + " 个，占用区间 " +
                                  std::to_string(host.occupiedIntervals.size()) + " 段）";
            if (host.hasTrafficMonitor)
                summary += "，检测到 TrafficMonitor";
            if (host.kugouWindowCount > 0)
                summary += "，检测到酷狗任务栏窗口";
            findings.push_back(
                {"warning", "taskbar_placement", std::move(summary),
                 "可核对 runtime_state.json 中该屏的 occupiedIntervals 与任务栏矩形，确认是否存在第三方任务栏插件占用空闲区。"});
        } else if (host.placementStatus == "ForcedOverlap" || host.placementStatus == "Relocated") {
            findings.push_back(
                {"info", "taskbar_placement",
                 "显示器 " + host.monitorDeviceName + " 已触发任务栏避让降级（" +
                     host.placementStatus + "）",
                 "属于空间受限时的既有自动避让行为，可在 runtime_state.json 查看占用区间细节。"});
        }
    }

    if (input.audio.spectrumSettingOn && !input.audio.spectrumRequested) {
        findings.push_back(
            {"info", "audio_spectrum",
             "音频频谱开关已开启，但当前未启动采样：" +
                 (input.audio.spectrumSkipReason.empty() ? "受当前显示模式或运行状态限制"
                                                         : input.audio.spectrumSkipReason),
             "悬浮模式、竖排任务栏、低渲染/极简/停止模式及空间不足时会自动暂停频谱采样。"});
    } else if (input.audio.spectrumRequested && input.audio.lastErrorHr != 0) {
        findings.push_back(
            {"warning", "audio_spectrum",
             "WASAPI 进程回环捕获出现错误（阶段：" + input.audio.lastErrorStage + "，错误码：" +
                 formatHex32(input.audio.lastErrorHr) + "，目标：" + input.audio.targetDescription +
                 "）",
             "请确认系统版本支持进程级回环（Windows 10 2004+），且播放器并非以高于本程序的权限运行。"});
    } else if (input.audio.spectrumRequested && input.smtc.sessionAlive &&
               input.smtc.status == "Playing" && !input.audio.audioActive) {
        findings.push_back(
            {"warning", "audio_spectrum",
             "正在播放但频谱未收到有效音频包（目标：" + input.audio.targetDescription + "，附着进程：" +
                 (input.audio.attachedExe.empty() ? "无" : input.audio.attachedExe) + "，无包重建 " +
                 std::to_string(input.audio.noDataRebuildCount) + " 次）",
             "请核对播放器的实际发声子进程是否落在附着进程树内，或检查是否切换了输出设备。"});
    }

    if (input.smtc.host.restartCount > 0 || !input.smtc.host.running) {
        std::string summary =
            "SMTC 独立子进程状态异常：当前" +
            std::string(input.smtc.host.running ? "运行中" : "未连接") + "，累计重启 " +
            std::to_string(input.smtc.host.restartCount) + " 次";
        if (input.smtc.host.lastExitCode != 0)
            summary += "，最近退出码 " + formatHex32(input.smtc.host.lastExitCode);
        findings.push_back(
            {"warning", "smtc_host", std::move(summary),
             "SMTC 子进程已自动退避重启，请查看 logs 目录下的 [smtc-host] 日志定位系统 WinRT 媒体服务异常。"});
    }

    for (const auto& plugin : input.plugins) {
        if (plugin.installed && plugin.enabled &&
            (plugin.runtimeState == "Unsupported" || plugin.runtimeState == "Failed")) {
            findings.push_back(
                {"warning", "plugin",
                 "插件「" + plugin.name + "」（版本 " +
                     (plugin.version.empty() ? "未知" : plugin.version) + "）运行态为 " +
                     plugin.runtimeState,
                 "请检查播放器版本是否与当前插件协议兼容，并查看日志中的 [kugou-timeline] 记录。"});
        }
    }

    if (input.selfHealing.categoryCounts[static_cast<size_t>(HealingCategory::SettingsFallback)] > 0) {
        findings.push_back(
            {"warning", "settings", "本次启动期间发生过配置文件读取异常回退",
             "请检查配置目录权限、磁盘空间及 settings.json 文件完整性。"});
    }

    return findings;
}

std::string buildSummaryMarkdown(const DiagnosticBundleInput& input,
                                 const std::vector<HealthFinding>& findings) {
    std::ostringstream md;
    md << "# 诊断与异常自愈报告\n\n";
    size_t includedDumps = 0;
    for (const auto& dump : input.crashDumpFiles) {
        if (!dump.fileName.empty() && !dump.omittedForSizeLimit && !dump.rawBytes.empty())
            ++includedDumps;
    }
    if (includedDumps > 0) {
        md << "> 本诊断包的配置与日志已自动脱敏（不含 AI API Key、滴答清单 Token、今日诗词 Token 及用户目录隐私）；"
              "同时由用户主动勾选附带了 "
           << includedDumps
           << " 份原始崩溃/卡死转储文件（位于 `crashes/` 目录，二进制内容未脱敏，仅用于定位异常）。\n\n";
    } else {
        md << "> 本诊断包已自动脱敏，不包含 AI API Key、滴答清单 Token、今日诗词 Token 及本地用户目录隐私。\n\n";
    }

    md << "## 基本环境\n\n";
    md << "- 应用版本：" << input.appName << " " << input.appVersion << " (" << input.buildConfig
       << ")\n";
    md << "- 生成时间：" << input.generatedAt << "\n";
    md << "- 进程状态：PID " << input.processId << "，运行时长 "
       << formatDurationShort(input.uptimeMs) << "，管理员权限："
       << (input.isElevated ? "是" : "否") << "，看门狗重启拉起："
       << (input.startedAfterUiHang ? "是" : "否") << "\n";
    md << "- 操作系统：" << input.osVersion << " (Build " << input.osBuild << "." << input.osUbr
       << ", " << input.osArchitecture << ")\n";
    md << "- 桌面外观：DWM 合成 " << (input.dwmCompositionEnabled ? "开启" : "关闭")
       << "，系统深色 " << (input.systemDarkMode ? "是" : "否") << "，应用深色 "
       << (input.appDarkMode ? "是" : "否") << "，透明效果 "
       << (input.transparencyEnabled ? "开启" : "关闭") << "\n";
    md << "- 运行模式：" << input.renderModeName
       << "（全屏自动模式：" << (input.fullscreenRenderModeActive ? "生效中" : "未触发")
       << "，节电模式：" << (input.powerSavingActive ? "是" : "否") << "，显示挂起："
       << (input.displaySuspended ? "是" : "否") << "）\n\n";

    md << "## 自动体检结论\n\n";
    if (findings.empty()) {
        md << "未检测到明显的运行期异常或降级记录。\n\n";
    } else {
        for (const auto& f : findings) {
            md << "- **[" << f.severity << "][" << f.area << "]** " << f.summary << "\n";
            if (!f.suggestion.empty())
                md << "  - 排查建议：" << f.suggestion << "\n";
        }
        md << "\n";
    }

    md << "## 异常自愈摘要\n\n";
    md << "- 累计记录事件：" << input.selfHealing.totalEvents << " 条\n";
    if (!input.selfHealing.previousHangSummary.empty()) {
        md << "- 上一次看门狗恢复记录："
           << redactLogText(input.selfHealing.previousHangSummary, input.redaction) << "\n";
    }
    if (!input.selfHealing.previousCrashSummary.empty()) {
        md << "- 上一次原生崩溃记录："
           << redactLogText(input.selfHealing.previousCrashSummary, input.redaction) << "\n";
    }
    if (input.localCrashDumpCount > 0 || !input.crashDumpFiles.empty()) {
        md << "- 本地崩溃/卡死转储：" << input.localCrashDumpCount << " 份（"
           << input.localCrashDumpBytes << " 字节），本次导出勾选附带："
           << (input.crashDumpsRequested ? "是" : "否") << "\n";
        for (const auto& dump : input.crashDumpFiles) {
            if (dump.fileName.empty())
                continue;
            md << "  - `" << dump.fileName << "`（" << dump.originalSizeBytes << " 字节";
            if (dump.omittedForSizeLimit)
                md << "，超过单文件体积上限未打包";
            else if (!dump.rawBytes.empty())
                md << "，已打包至 `crashes/" << dump.fileName << "`";
            md << "）\n";
        }
    }
    bool anyCategory = false;
    for (size_t i = 0; i < kHealingCategoryCount; ++i) {
        if (input.selfHealing.categoryCounts[i] == 0)
            continue;
        anyCategory = true;
        md << "- " << healingCategoryLabel(static_cast<HealingCategory>(i)) << "："
           << input.selfHealing.categoryCounts[i] << " 次\n";
    }
    if (!anyCategory)
        md << "- 本次运行未发生自愈或降级事件。\n";
    md << "\n";

    md << "## 渲染后端\n\n";
    md << "- 当前偏好：" << input.renderBackend.preferredBackend << "（代次 "
       << input.renderBackend.backendGeneration << "，活跃共享设备 "
       << input.renderBackend.liveSharedDevices << "，累计创建 "
       << input.renderBackend.totalDevicesCreated << "，设备丢失 "
       << input.renderBackend.totalDeviceLost << "，创建失败 "
       << input.renderBackend.totalCreateFailures << "，重建限频 "
       << input.renderBackend.throttleCount << "）\n";
    if (!input.renderBackend.adapterDescription.empty()) {
        md << "- 图形适配器：" << input.renderBackend.adapterDescription << "（Vendor "
           << formatHex32(input.renderBackend.adapterVendorId) << "，Device "
           << formatHex32(input.renderBackend.adapterDeviceId) << "，专用显存 "
           << input.renderBackend.adapterDedicatedVideoMemoryMB << " MB";
        if (!input.renderBackend.adapterDriverVersion.empty())
            md << "，驱动 " << input.renderBackend.adapterDriverVersion;
        md << "）\n";
    }
    md << "\n";

    md << "## 显示器与任务栏拓扑\n\n";
    for (const auto& mon : input.monitors) {
        md << "- `" << mon.deviceName << "`" << (mon.primary ? "（主屏）" : "") << "：区域 "
           << formatRect(mon.monitorRect) << "，工作区 " << formatRect(mon.workRect) << "，DPI "
           << mon.dpiX << "x" << mon.dpiY << " (" << mon.scalePercent << "%)，" << mon.refreshHz
           << " Hz，任务栏："
           << (mon.hasTaskbar
                   ? (std::string(mon.taskbarHorizontal ? "横向 " : "竖向 ") +
                      formatRect(mon.taskbarRect) + (mon.taskbarAutoHide ? "（自动隐藏）" : ""))
                   : "无")
           << "\n";
    }
    if (!input.taskbarHosts.empty()) {
        md << "\n### 活跃任务栏宿主\n\n";
        for (const auto& host : input.taskbarHosts) {
            md << "- `" << host.monitorDeviceName << "`：模式 " << host.viewMode << " / "
               << host.renderMode << "，显示=" << (host.displayed ? "是" : "否")
               << "，放置=" << host.placementStatus << "，频谱空间="
               << host.spectrumPlacementStatus << "，DPI=" << host.dpi << "，窗口 "
               << formatRect(host.windowRect) << "，UIA 按钮=" << host.uiaButtonCount
               << "，占用区间=" << host.occupiedIntervals.size() << "，设备代次="
               << host.deviceGeneration;
            if (host.refreshHz > 0)
                md << "，帧率=" << static_cast<int>(host.measuredFps + 0.5) << "/" << host.refreshHz
                   << " FPS";
            md << "\n";
        }
    }
    md << "\n";

    md << "## SMTC、频谱与插件\n\n";
    md << "- SMTC 子进程：" << (input.smtc.host.running ? "运行中" : "未连接") << "（PID "
       << input.smtc.host.pid << "，重启 " << input.smtc.host.restartCount << " 次，最近退出码 "
       << formatHex32(input.smtc.host.lastExitCode) << "）\n";
    md << "- 活跃会话：" << (input.smtc.sessionAlive ? "是" : "否");
    if (input.smtc.sessionAlive) {
        md << "（播放器：" << input.smtc.player << "，AUMID：`" << input.smtc.sourceAppUserModelId
           << "`，状态：" << input.smtc.status << "，增强："
           << (input.smtc.enhancedSmtc ? "是" : "否") << "，进度：" << input.smtc.positionMs
           << "/" << input.smtc.durationMs << " ms）";
    }
    md << "\n";
    md << "- WASAPI 频谱：开关=" << (input.audio.spectrumSettingOn ? "开" : "关")
       << "，采样中=" << (input.audio.spectrumRequested ? "是" : "否")
       << "，活跃音频=" << (input.audio.audioActive ? "是" : "否") << "，目标=`"
       << input.audio.targetDescription << "`";
    if (input.audio.attachedPid != 0)
        md << "，附着=" << input.audio.attachedExe << " (PID " << input.audio.attachedPid << ", "
           << input.audio.attachSource << ")";
    if (input.audio.lastErrorHr != 0)
        md << "，最近错误=" << input.audio.lastErrorStage << " "
           << formatHex32(input.audio.lastErrorHr);
    md << "\n";
    for (const auto& plugin : input.plugins) {
        md << "- 插件「" << plugin.name << "」：附带=" << (plugin.bundled ? "是" : "否")
           << "，已安装=" << (plugin.installed ? "是" : "否")
           << "，已启用=" << (plugin.enabled ? "是" : "否")
           << "，版本=" << (plugin.version.empty() ? "无" : plugin.version)
           << "，运行态=" << plugin.runtimeState << "\n";
    }
    md << "\n";

    md << "## 包含文件清单\n\n";
    md << "- `summary.md`：本摘要报告\n";
    md << "- `environment.json`：系统环境与多显示器 DPI 拓扑\n";
    md << "- `runtime_state.json`：任务栏宿主、UIA 占用、渲染后端、SMTC、WASAPI 与插件现场\n";
    md << "- `settings.redacted.json`：脱敏后的配置快照\n";
    md << "- `self_healing.json`：结构化异常自愈事件账本\n";
    for (const auto& logFile : input.logFiles) {
        md << "- `logs/" << logFile.fileName << "`" << (logFile.truncated ? "（已截断保留头尾）" : "")
           << "\n";
    }
    return md.str();
}

nlohmann::json buildEnvironmentJson(const DiagnosticBundleInput& input) {
    nlohmann::json monitors = nlohmann::json::array();
    for (const auto& mon : input.monitors) {
        monitors.push_back({
            {"deviceName", mon.deviceName},
            {"displayName", mon.displayName},
            {"primary", mon.primary},
            {"monitorRect", rectToJson(mon.monitorRect)},
            {"workRect", rectToJson(mon.workRect)},
            {"dpiX", mon.dpiX},
            {"dpiY", mon.dpiY},
            {"scalePercent", mon.scalePercent},
            {"refreshHz", mon.refreshHz},
            {"hasTaskbar", mon.hasTaskbar},
            {"taskbarRect", rectToJson(mon.taskbarRect)},
            {"taskbarHorizontal", mon.taskbarHorizontal},
            {"taskbarAutoHide", mon.taskbarAutoHide},
        });
    }

    return {
        {"generatedAt", input.generatedAt},
        {"app",
         {
             {"name", input.appName},
             {"version", input.appVersion},
             {"buildConfig", input.buildConfig},
             {"processId", input.processId},
             {"isElevated", input.isElevated},
             {"uptimeMs", input.uptimeMs},
             {"startedAfterUiHang", input.startedAfterUiHang},
             {"renderMode", input.renderModeName},
             {"powerSavingActive", input.powerSavingActive},
             {"displaySuspended", input.displaySuspended},
             {"fullscreenRenderModeActive", input.fullscreenRenderModeActive},
         }},
        {"os",
         {
             {"version", input.osVersion},
             {"build", input.osBuild},
             {"ubr", input.osUbr},
             {"architecture", input.osArchitecture},
             {"dwmCompositionEnabled", input.dwmCompositionEnabled},
             {"systemDarkMode", input.systemDarkMode},
             {"appDarkMode", input.appDarkMode},
             {"transparencyEnabled", input.transparencyEnabled},
         }},
        {"monitors", std::move(monitors)},
    };
}

nlohmann::json buildRuntimeStateJson(const DiagnosticBundleInput& input) {
    nlohmann::json hosts = nlohmann::json::array();
    for (const auto& host : input.taskbarHosts) {
        nlohmann::json intervals = nlohmann::json::array();
        for (const auto& [start, end] : host.occupiedIntervals)
            intervals.push_back({start, end});
        hosts.push_back({
            {"monitorDeviceName", host.monitorDeviceName},
            {"viewMode", host.viewMode},
            {"renderMode", host.renderMode},
            {"displayed", host.displayed},
            {"verticalTaskbar", host.verticalTaskbar},
            {"verticalSystemTaskbar", host.verticalSystemTaskbar},
            {"compactTaskbar", host.compactTaskbar},
            {"placementStatus", host.placementStatus},
            {"spectrumPlacementStatus", host.spectrumPlacementStatus},
            {"allowOverlap", host.allowOverlap},
            {"visibilitySuppressed", host.visibilitySuppressed},
            {"displaySuspended", host.displaySuspended},
            {"powerSaving", host.powerSaving},
            {"dpi", host.dpi},
            {"windowRect", rectToJson(host.windowRect)},
            {"availableMajor", host.availableMajor},
            {"probeReady", host.probeReady},
            {"uiaButtonCount", host.uiaButtonCount},
            {"kugouWindowCount", host.kugouWindowCount},
            {"hasTrafficMonitor", host.hasTrafficMonitor},
            {"occupiedIntervals", std::move(intervals)},
            {"deviceGeneration", host.deviceGeneration},
            {"lastUpdateTickMs", host.lastUpdateTickMs},
            {"refreshHz", host.refreshHz},
            {"measuredFps", host.measuredFps},
        });
    }

    nlohmann::json availableSources = nlohmann::json::array();
    for (const auto& src : input.smtc.availableSources) {
        availableSources.push_back({{"appUserModelId", src.appUserModelId}, {"player", src.player}});
    }

    nlohmann::json plugins = nlohmann::json::array();
    for (const auto& plugin : input.plugins) {
        plugins.push_back({
            {"id", plugin.id},
            {"name", plugin.name},
            {"bundled", plugin.bundled},
            {"installed", plugin.installed},
            {"enabled", plugin.enabled},
            {"version", plugin.version},
            {"runtimeState", plugin.runtimeState},
            {"statusText", plugin.statusText},
            {"actionStatus", plugin.actionStatus},
        });
    }

    nlohmann::json playbackDetails = nlohmann::json::array();
    for (const auto& [k, v] : input.lyric.playbackDetails)
        playbackDetails.push_back({{"label", k}, {"value", v}});

    return {
        {"taskbarHosts", std::move(hosts)},
        {"renderBackend",
         {
             {"preferredBackend", input.renderBackend.preferredBackend},
             {"backendGeneration", input.renderBackend.backendGeneration},
             {"liveSharedDevices", input.renderBackend.liveSharedDevices},
             {"totalDevicesCreated", input.renderBackend.totalDevicesCreated},
             {"totalDeviceLost", input.renderBackend.totalDeviceLost},
             {"totalCreateFailures", input.renderBackend.totalCreateFailures},
             {"throttleCount", input.renderBackend.throttleCount},
             {"lastDeviceLostHr", formatHex32(input.renderBackend.lastDeviceLostHr)},
             {"lastCreateFailHr", formatHex32(input.renderBackend.lastCreateFailHr)},
             {"adapter",
              {
                  {"description", input.renderBackend.adapterDescription},
                  {"vendorId", formatHex32(input.renderBackend.adapterVendorId)},
                  {"deviceId", formatHex32(input.renderBackend.adapterDeviceId)},
                  {"dedicatedVideoMemoryMB", input.renderBackend.adapterDedicatedVideoMemoryMB},
                  {"driverVersion", input.renderBackend.adapterDriverVersion},
              }},
         }},
        {"smtc",
         {
             {"hostProcess",
              {
                  {"running", input.smtc.host.running},
                  {"pid", input.smtc.host.pid},
                  {"restartCount", input.smtc.host.restartCount},
                  {"lastExitCode", formatHex32(input.smtc.host.lastExitCode)},
                  {"lastUptimeMs", input.smtc.host.lastUptimeMs},
                  {"commandOverflowCount", input.smtc.host.commandOverflowCount},
              }},
             {"sessionAlive", input.smtc.sessionAlive},
             {"sessionGeneration", input.smtc.sessionGeneration},
             {"player", input.smtc.player},
             {"sourceAppUserModelId", input.smtc.sourceAppUserModelId},
             {"enhancedSmtc", input.smtc.enhancedSmtc},
             {"status", input.smtc.status},
             {"title", input.smtc.title},
             {"artist", input.smtc.artist},
             {"album", input.smtc.album},
             {"durationMs", input.smtc.durationMs},
             {"positionMs", input.smtc.positionMs},
             {"timelineStale", input.smtc.timelineStale},
             {"capabilities",
              {
                  {"canPrev", input.smtc.canPrev},
                  {"canPlayPause", input.smtc.canPlayPause},
                  {"canNext", input.smtc.canNext},
                  {"canSeek", input.smtc.canSeek},
                  {"canRepeat", input.smtc.canRepeat},
                  {"canSwitchSource", input.smtc.canSwitchSource},
              }},
             {"preferredSource", input.smtc.preferredSource},
             {"availableSources", std::move(availableSources)},
             {"observedGenericSources", input.smtc.observedGenericSources},
         }},
        {"plugins", std::move(plugins)},
        {"audio",
         {
             {"spectrumSettingOn", input.audio.spectrumSettingOn},
             {"spectrumRequested", input.audio.spectrumRequested},
             {"spectrumSkipReason", input.audio.spectrumSkipReason},
             {"targetDescription", input.audio.targetDescription},
             {"attachedPid", input.audio.attachedPid},
             {"attachedExe", input.audio.attachedExe},
             {"attachSource", input.audio.attachSource},
             {"audioActive", input.audio.audioActive},
             {"lastErrorStage", input.audio.lastErrorStage},
             {"lastErrorHr", formatHex32(input.audio.lastErrorHr)},
             {"noDataRebuildCount", input.audio.noDataRebuildCount},
             {"appVolumeAvailable", input.audio.appVolumeAvailable},
             {"appVolumePercent", input.audio.appVolumePercent},
             {"appVolumeMuted", input.audio.appVolumeMuted},
             {"otherAppSessionCount", input.audio.otherAppSessionCount},
         }},
        {"lyricAndResources",
         {
             {"lyricSource", input.lyric.lyricSource},
             {"coverLoaded", input.lyric.coverLoaded},
             {"coverSource", input.lyric.coverSource},
             {"playbackDetails", std::move(playbackDetails)},
             {"diagnosticText", redactLogText(input.lyric.diagnosticText, input.redaction)},
             {"cpuPercent", input.lyric.cpuPercent},
             {"gpuPercent", input.lyric.gpuPercent},
             {"memoryBytes", input.lyric.memoryBytes},
             {"sessionFileName", input.lyric.sessionFileName},
             {"logRetentionDays", input.lyric.logRetentionDays},
         }},
    };
}

nlohmann::json buildSelfHealingJson(const DiagnosticBundleInput& input,
                                    const std::vector<HealthFinding>& findings) {
    nlohmann::json counts = nlohmann::json::object();
    for (size_t i = 0; i < kHealingCategoryCount; ++i) {
        counts[healingCategoryName(static_cast<HealingCategory>(i))] =
            input.selfHealing.categoryCounts[i];
    }

    nlohmann::json events = nlohmann::json::array();
    for (const auto& ev : input.selfHealing.recentEvents) {
        events.push_back({
            {"timestamp", ev.timestamp},
            {"category", healingCategoryName(ev.category)},
            {"outcome", healingOutcomeName(ev.outcome)},
            {"action", ev.action},
            {"detail", redactLogText(ev.detail, input.redaction)},
        });
    }

    nlohmann::json findingArr = nlohmann::json::array();
    for (const auto& f : findings) {
        findingArr.push_back({
            {"severity", f.severity},
            {"area", f.area},
            {"summary", f.summary},
            {"suggestion", f.suggestion},
        });
    }

    nlohmann::json dumpFiles = nlohmann::json::array();
    for (const auto& dump : input.crashDumpFiles) {
        if (dump.fileName.empty())
            continue;
        dumpFiles.push_back({
            {"fileName", dump.fileName},
            {"sizeBytes", dump.originalSizeBytes},
            {"included", !dump.omittedForSizeLimit && !dump.rawBytes.empty()},
            {"omittedForSizeLimit", dump.omittedForSizeLimit},
        });
    }

    return {
        {"startedAfterUiHang", input.selfHealing.startedAfterUiHang},
        {"previousHangSummary", redactLogText(input.selfHealing.previousHangSummary, input.redaction)},
        {"hasPreviousCrash", input.selfHealing.hasPreviousCrash},
        {"previousCrashSummary",
         redactLogText(input.selfHealing.previousCrashSummary, input.redaction)},
        {"crashDumps",
         {
             {"requested", input.crashDumpsRequested},
             {"localCount", input.localCrashDumpCount},
             {"localBytes", input.localCrashDumpBytes},
             {"files", std::move(dumpFiles)},
         }},
        {"totalEvents", input.selfHealing.totalEvents},
        {"categoryCounts", std::move(counts)},
        {"recentEvents", std::move(events)},
        {"healthFindings", std::move(findingArr)},
    };
}

ExportResult exportDiagnosticBundle(const DiagnosticBundleInput& input,
                                    const std::filesystem::path& outputZipPath) {
    ExportResult result;
    const auto findings = analyzeHealth(input);
    const std::string summaryMd = buildSummaryMarkdown(input, findings);
    const std::string envJson = buildEnvironmentJson(input).dump(2);
    const std::string runtimeJson = buildRuntimeStateJson(input).dump(2);
    const std::string settingsJson =
        redactSettingsJson(input.rawSettingsJson, input.redaction, input.aiApiKeyConfigured,
                           input.tickTickTokenConfigured)
            .dump(2);
    const std::string healingJson = buildSelfHealingJson(input, findings).dump(2);

    ZipWriter zip;
    if (!zip.open(outputZipPath, &result.error))
        return result;

    if (!zip.addFile("summary.md", summaryMd, &result.error) ||
        !zip.addFile("environment.json", envJson, &result.error) ||
        !zip.addFile("runtime_state.json", runtimeJson, &result.error) ||
        !zip.addFile("settings.redacted.json", settingsJson, &result.error) ||
        !zip.addFile("self_healing.json", healingJson, &result.error)) {
        return result;
    }

    size_t includedLogs = 0;
    for (const auto& logFile : input.logFiles) {
        if (logFile.fileName.empty())
            continue;
        const std::string redacted = redactLogText(logFile.rawUtf8Content, input.redaction);
        if (!zip.addFile("logs/" + logFile.fileName, redacted, &result.error))
            return result;
        ++includedLogs;
    }

    size_t includedDumps = 0;
    if (input.crashDumpsRequested) {
        for (const auto& dumpFile : input.crashDumpFiles) {
            if (dumpFile.fileName.empty() || dumpFile.omittedForSizeLimit ||
                dumpFile.rawBytes.empty())
                continue;
            if (!zip.addFile("crashes/" + dumpFile.fileName, dumpFile.rawBytes, &result.error))
                return result;
            ++includedDumps;
        }
    }

    if (!zip.finish(&result.bytesWritten, &result.error))
        return result;

    result.ok = true;
    result.includedLogCount = includedLogs;
    result.includedDumpCount = includedDumps;
    return result;
}

} // namespace diagnostics
