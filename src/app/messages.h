#pragma once
#include <windows.h>
constexpr UINT kMsgSmtcChanged = WM_APP + 1;
constexpr UINT kMsgLyricReady = WM_APP + 2;
constexpr UINT kMsgCoverReady = WM_APP + 3;
constexpr UINT kMsgQqLocalFolderReady = WM_APP + 4;
// 应用音频会话的音量/静音/可用性变化（AppVolumeController 从 COM 回调线程投递）
constexpr UINT kMsgAppVolumeChanged = WM_APP + 5;
constexpr UINT kMsgIdleQuoteReady = WM_APP + 6;
constexpr UINT kMsgIdleAppReady = WM_APP + 7;
constexpr UINT kMsgHolidayReady = WM_APP + 8;
constexpr UINT kMsgTickTickTasksReady = WM_APP + 9;
constexpr UINT kMsgTickTickTaskCompleteReady = WM_APP + 10;
constexpr UINT kMsgTaskbarNoSpace = WM_APP + 11;
constexpr UINT kMsgQqCoverInfoReady = WM_APP + 12;
constexpr UINT kMsgTaskbarRebuild = WM_APP + 13;
constexpr UINT kMsgRequestQuit = WM_APP + 14;
constexpr UINT kMsgGenericSmtcAppReady = WM_APP + 15;
constexpr UINT kMsgCustomLocalFolderReady = WM_APP + 16;
constexpr UINT kMsgPlayerRuleExeReady = WM_APP + 17;
constexpr UINT kMsgAiSecondaryReady = WM_APP + 18;
constexpr UINT kMsgAiConnectionTestReady = WM_APP + 19;
constexpr UINT kMsgAiModelListReady = WM_APP + 20;
constexpr UINT kMsgAiTrackMatchReady = WM_APP + 21;
constexpr UINT kMsgCacheUsageReady = WM_APP + 22;
constexpr UINT kMsgCacheCleanupReady = WM_APP + 23;
constexpr UINT kMsgAiSyllablesReady = WM_APP + 24;
constexpr UINT kMsgAiEasterEggsReady = WM_APP + 25;
constexpr UINT kMsgAiPetChoreographyReady = WM_APP + 26;
// 酷狗进度插件运行状态变化（SmtcMonitor 从子进程消息读取线程投递）
constexpr UINT kMsgKugouTimelineStatus = WM_APP + 27;
// 设置页请求卸载酷狗进度插件：确认框改由主消息循环弹出，不嵌套在设置窗口的命令处理中。
constexpr UINT kMsgKugouPluginUninstallRequested = WM_APP + 28;
// 设置页为打开方式列表选好了要运行的程序（选择窗口在独立线程中运行）。
constexpr UINT kMsgPlayerOpenProgramReady = WM_APP + 29;
// 运行日志窗口选好了日志保存目录（选择窗口在独立线程中运行）。
constexpr UINT kMsgLogDirectoryReady = WM_APP + 30;
// 导出脱敏诊断包：保存对话框路径已返回 / 后台打包线程已完成。
constexpr UINT kMsgDiagnosticExportPathReady = WM_APP + 31;
constexpr UINT kMsgDiagnosticExportFinished = WM_APP + 32;
constexpr UINT kMsgAiPetRemarksReady = WM_APP + 33;
constexpr UINT kMsgAiSongAnalysisReady = WM_APP + 34;
constexpr UINT kMsgCacheEvictNeeded = WM_APP + 35;
constexpr UINT kMsgCacheEvictReady = WM_APP + 36;
// 以下为本分支独占消息（避开上游新占用号段顺延）。
constexpr UINT kMsgCustomLocalPlayerExeReady = WM_APP + 37;
// 双击资源监视区域启动应用：选好了要启动的程序。
constexpr UINT kMsgResourceLaunchAppReady = WM_APP + 38;
// 低电量提醒后台电池轮询结果（BatteryStatusMonitor 从采样线程投递）。
constexpr UINT kMsgBatteryStatusUpdated = WM_APP + 39;

constexpr UINT_PTR kTimerTickTickStartupRetry = 6;
