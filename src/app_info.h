#pragma once

namespace app_info {

inline constexpr wchar_t kName[] = L"Windows 任务栏歌词";
inline constexpr wchar_t kEnglishName[] = L"Windows Taskbar Lyrics";
inline constexpr wchar_t kAppUserModelId[] = L"H0308.WindowsTaskbarLyrics";

// 发布新版本时同步修改这里，并使用相同的版本号创建 GitHub Release 标签（本分支不提供 Gitee 更新源）。
inline constexpr wchar_t kVersion[] = L"3.4.1";
inline constexpr wchar_t kProjectUrl[] =
    L"https://github.com/ybhgl/taskbar-lyrics-displayer";
inline constexpr wchar_t kLatestReleasePage[] =
    L"https://github.com/ybhgl/taskbar-lyrics-displayer/releases/latest";
inline constexpr char kLatestReleaseApi[] =
    "https://api.github.com/repos/ybhgl/taskbar-lyrics-displayer/releases/latest";
inline constexpr wchar_t kDocsPageUrl[] =
    L"https://ybhgl.github.io/taskbar-lyrics-displayer/docs.html";
inline constexpr wchar_t kFeedbackPageUrl[] =
    L"https://ybhgl.github.io/taskbar-lyrics-displayer/feedback.html";

// 仅供上游更新服务接口兼容使用；本分支不提供 Gitee 更新源入口。
inline constexpr wchar_t kGiteeLatestReleasePage[] =
    L"https://gitee.com/EPSDA/taskbar-lyrics-displayer/releases";
inline constexpr char kGiteeLatestReleaseApi[] =
    "https://gitee.com/api/v5/repos/EPSDA/taskbar-lyrics-displayer/releases/latest";

} // namespace app_info
