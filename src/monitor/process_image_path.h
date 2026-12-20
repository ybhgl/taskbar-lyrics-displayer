#pragma once

#include <windows.h>

#include <cstdint>
#include <string>

namespace system_monitor {

// 查询进程可执行文件路径（详情页进程图标使用）；无权限、进程已退出或 PID 无效返回空。
inline std::wstring queryProcessImagePath(uint32_t pid) {
    if (pid == 0)
        return {};
    HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!handle)
        return {};
    wchar_t buffer[32768]{};
    DWORD length = static_cast<DWORD>(sizeof(buffer) / sizeof(buffer[0]));
    std::wstring path;
    if (QueryFullProcessImageNameW(handle, 0, buffer, &length) && length > 0)
        path.assign(buffer, length);
    CloseHandle(handle);
    return path;
}

} // namespace system_monitor
