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
constexpr UINT kMsgCustomLocalPlayerExeReady = WM_APP + 26;
constexpr UINT kMsgResourceLaunchAppReady = WM_APP + 27;

constexpr UINT_PTR kTimerTickTickStartupRetry = 6;
