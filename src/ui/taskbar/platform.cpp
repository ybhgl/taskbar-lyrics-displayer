#include "ui/taskbar/platform.h"
#include <shellapi.h>
#include <algorithm>
#include <cwchar>
#include <unordered_map>
#include <iterator>
#include <utility>
namespace taskbar_detail {

template <class T> T regDword(HKEY root, const wchar_t* path, const wchar_t* name, T defaultValue) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, path, 0, KEY_READ, &key) != ERROR_SUCCESS)
        return defaultValue;
    DWORD value = 0;
    DWORD size = sizeof(value);
    DWORD type = REG_DWORD;
    LONG err = RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<LPBYTE>(&value), &size);
    RegCloseKey(key);
    if (err != ERROR_SUCCESS || type != REG_DWORD)
        return defaultValue;
    return static_cast<T>(value);
}

bool isTaskbarCenterAlign() {
    // 0 = 左对齐，1 = 居中（默认）
    return regDword(HKEY_CURRENT_USER,
                    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced",
                    L"TaskbarAl", 1) != 0;
}

bool isValidTaskbarEdge(UINT edge) {
    return edge == ABE_LEFT || edge == ABE_TOP || edge == ABE_RIGHT || edge == ABE_BOTTOM;
}

UINT queryTaskbarEdge(HWND taskbar, const RECT& taskbarRect) {
    APPBARDATA data{};
    data.cbSize = sizeof(data);
    if (SHAppBarMessage(ABM_GETTASKBARPOS, &data) != 0 && isValidTaskbarEdge(data.uEdge) &&
        data.rc.left == taskbarRect.left && data.rc.top == taskbarRect.top &&
        data.rc.right == taskbarRect.right && data.rc.bottom == taskbarRect.bottom)
        return data.uEdge;

    // ABM_GETTASKBARPOS 是首选；旧版 Shell 或第三方任务栏替代实现不可用时，
    // 用任务栏矩形相对显示器边界的位置兜底，避免把侧边任务栏误判成横向。
    HMONITOR monitor = MonitorFromWindow(taskbar, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (monitor && GetMonitorInfoW(monitor, &info)) {
        const int width = taskbarRect.right - taskbarRect.left;
        const int height = taskbarRect.bottom - taskbarRect.top;
        if (height > width) {
            if (taskbarRect.left <= info.rcMonitor.left)
                return ABE_LEFT;
            if (taskbarRect.right >= info.rcMonitor.right)
                return ABE_RIGHT;
        } else {
            if (taskbarRect.top <= info.rcMonitor.top)
                return ABE_TOP;
            if (taskbarRect.bottom >= info.rcMonitor.bottom)
                return ABE_BOTTOM;
        }
    }
    return (taskbarRect.bottom - taskbarRect.top) > (taskbarRect.right - taskbarRect.left)
               ? ABE_LEFT
               : ABE_BOTTOM;
}

struct DisplayEnumeration {
    std::vector<TaskbarDisplayInfo>* displays = nullptr;
};

BOOL CALLBACK collectDisplayMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM parameter) {
    auto* enumeration = reinterpret_cast<DisplayEnumeration*>(parameter);
    if (!enumeration || !enumeration->displays)
        return FALSE;

    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info))
        return TRUE;
    if (info.rcMonitor.right <= info.rcMonitor.left || info.rcMonitor.bottom <= info.rcMonitor.top)
        return TRUE;

    TaskbarDisplayInfo display;
    display.monitor = monitor;
    display.deviceName = info.szDevice;
    display.displayName = display.deviceName;
    display.monitorRect = info.rcMonitor;
    display.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;

    std::wstring activeMonitorLabel;
    std::wstring fallbackMonitorLabel;
    for (DWORD monitorIndex = 0;; ++monitorIndex) {
        DISPLAY_DEVICEW device{};
        device.cb = sizeof(device);
        if (!EnumDisplayDevicesW(info.szDevice, monitorIndex, &device, 0))
            break;
        if (device.DeviceString[0] == L'\0')
            continue;
        if (fallbackMonitorLabel.empty())
            fallbackMonitorLabel = device.DeviceString;
        if ((device.StateFlags & DISPLAY_DEVICE_ACTIVE) == 0)
            continue;
        if (activeMonitorLabel.empty()) {
            activeMonitorLabel = device.DeviceString;
        } else if (activeMonitorLabel.find(device.DeviceString) == std::wstring::npos) {
            activeMonitorLabel += L" / ";
            activeMonitorLabel += device.DeviceString;
        }
    }
    if (!activeMonitorLabel.empty())
        display.displayName = std::move(activeMonitorLabel);
    else if (!fallbackMonitorLabel.empty())
        display.displayName = std::move(fallbackMonitorLabel);

    enumeration->displays->push_back(std::move(display));
    return TRUE;
}

struct TaskbarWindowEnumeration {
    std::vector<TaskbarDisplayInfo>* displays = nullptr;
    DWORD shellProcessId = 0;
};

BOOL CALLBACK findTaskbarForDisplay(HWND window, LPARAM parameter) {
    auto* enumeration = reinterpret_cast<TaskbarWindowEnumeration*>(parameter);
    if (!enumeration || !enumeration->displays)
        return FALSE;

    wchar_t className[128]{};
    const int length = GetClassNameW(window, className, static_cast<int>(std::size(className)));
    const bool isPrimaryClass = length > 0 && wcscmp(className, L"Shell_TrayWnd") == 0;
    const bool isSecondaryClass = length > 0 && wcscmp(className, L"Shell_SecondaryTrayWnd") == 0;
    if (!isPrimaryClass && !isSecondaryClass)
        return TRUE;

    DWORD processId = 0;
    GetWindowThreadProcessId(window, &processId);
    if (enumeration->shellProcessId != 0 && processId != enumeration->shellProcessId)
        return TRUE;

    const HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    auto it = std::find_if(
        enumeration->displays->begin(), enumeration->displays->end(),
        [monitor](const TaskbarDisplayInfo& display) { return display.monitor == monitor; });
    if (it == enumeration->displays->end())
        return TRUE;

    // 同一显示器同时命中两类任务栏窗口时（如启动或拓扑切换瞬间窗口矩形尚未落位），
    // 主显示器优先保留 Shell_TrayWnd，副显示器优先保留 Shell_SecondaryTrayWnd。
    if (it->taskbarWindow && ((it->primary && isSecondaryClass) || (!it->primary && isPrimaryClass)))
        return TRUE;

    it->taskbarWindow = window;
    RECT taskbarRect{};
    if (GetWindowRect(window, &taskbarRect)) {
        const UINT edge = queryTaskbarEdge(window, taskbarRect);
        it->horizontalTaskbar = edge == ABE_TOP || edge == ABE_BOTTOM;
    }
    return TRUE;
}

bool isVerticalTaskbarEdge(UINT edge) { return edge == ABE_LEFT || edge == ABE_RIGHT; }

int taskbarCrossPixels(const RECT& rect, UINT edge) {
    return isVerticalTaskbarEdge(edge) ? rect.right - rect.left : rect.bottom - rect.top;
}

// 避让探测统一在工作线程执行；其中 UIA 会阻塞等待 Explorer。
// UI 线程不能调用 UIA，也不能同步等待探测线程退出，否则 Explorer 同时
// 等待任务栏子窗口处理消息时会形成循环等待（WER: AppHangXProcB1）。

HWND findTrafficMonitorWnd(HWND taskbar) {
    if (!taskbar)
        return nullptr;
    HWND child = nullptr;
    while ((child = FindWindowExW(taskbar, child, nullptr, nullptr)) != nullptr) {
        wchar_t text[256] = {};
        GetWindowTextW(child, text, 256);
        if (wcscmp(text, L"TrafficMonitorTaskbarWindow") == 0)
            return child;
    }
    return nullptr;
}

// 酷狗官方任务栏歌词可能是酷狗进程创建的任务栏子窗口，也可能是叠在任务栏上的独立窗口。
// 不能依赖固定窗口类名：不同版本的酷狗客户端可能使用不同的 UI 框架和类名；这里按进程
// 镜像名识别，再只保留与当前任务栏相交的可见窗口。所有调用都在探测工作线程执行。
struct KugouWindowProbeContext {
    RECT taskbarRect{};
    std::vector<RECT>* out = nullptr;
    std::unordered_map<DWORD, bool> processCache;
};

bool isKugouProcess(DWORD processId, std::unordered_map<DWORD, bool>& cache) {
    const auto cached = cache.find(processId);
    if (cached != cache.end())
        return cached->second;

    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!process) {
        cache.emplace(processId, false);
        return false;
    }

    wchar_t path[32768]{};
    DWORD length = static_cast<DWORD>(std::size(path));
    const bool queried = QueryFullProcessImageNameW(process, 0, path, &length) != FALSE;
    CloseHandle(process);
    if (!queried) {
        cache.emplace(processId, false);
        return false;
    }

    const wchar_t* fileName = wcsrchr(path, L'\\');
    fileName = fileName ? fileName + 1 : path;
    const bool match = _wcsicmp(fileName, L"KuGou.exe") == 0;
    cache.emplace(processId, match);
    return match;
}

void collectKugouTaskbarWindow(HWND window, KugouWindowProbeContext& context) {
    if (!window || !IsWindowVisible(window))
        return;

    DWORD processId = 0;
    GetWindowThreadProcessId(window, &processId);
    if (!isKugouProcess(processId, context.processCache))
        return;

    RECT windowRect{};
    RECT intersection{};
    if (GetWindowRect(window, &windowRect) &&
        IntersectRect(&intersection, &windowRect, &context.taskbarRect))
        context.out->push_back(intersection);
}

BOOL CALLBACK collectKugouTopLevelWindow(HWND window, LPARAM parameter) {
    auto* context = reinterpret_cast<KugouWindowProbeContext*>(parameter);
    if (context)
        collectKugouTaskbarWindow(window, *context);
    return TRUE;
}

BOOL CALLBACK collectKugouTaskbarChildWindow(HWND window, LPARAM parameter) {
    auto* context = reinterpret_cast<KugouWindowProbeContext*>(parameter);
    if (context)
        collectKugouTaskbarWindow(window, *context);
    return TRUE;
}

void queryKugouTaskbarWindows(HWND taskbar, std::vector<RECT>& out) {
    out.clear();
    if (!taskbar)
        return;

    KugouWindowProbeContext context;
    if (!GetWindowRect(taskbar, &context.taskbarRect))
        return;
    context.out = &out;

    // 顶层枚举覆盖独立置顶/覆盖窗口；任务栏子树枚举覆盖被 Explorer 承载的嵌入窗口。
    EnumWindows(collectKugouTopLevelWindow, reinterpret_cast<LPARAM>(&context));
    EnumChildWindows(taskbar, collectKugouTaskbarChildWindow, reinterpret_cast<LPARAM>(&context));

    std::sort(out.begin(), out.end(), [](const RECT& a, const RECT& b) {
        if (a.left != b.left)
            return a.left < b.left;
        if (a.top != b.top)
            return a.top < b.top;
        if (a.right != b.right)
            return a.right < b.right;
        return a.bottom < b.bottom;
    });
    out.erase(std::unique(out.begin(), out.end(),
                          [](const RECT& a, const RECT& b) { return EqualRect(&a, &b) != FALSE; }),
              out.end());
}

namespace {
IUIAutomationCondition* createStringPropertyCondition(IUIAutomation* uia, PROPERTYID propertyId,
                                                      const wchar_t* value) {
    if (!uia || !value)
        return nullptr;
    VARIANT prop{};
    prop.vt = VT_BSTR;
    prop.bstrVal = SysAllocString(value);
    if (!prop.bstrVal)
        return nullptr;
    IUIAutomationCondition* cond = nullptr;
    uia->CreatePropertyCondition(propertyId, prop, &cond);
    VariantClear(&prop);
    return cond;
}

IUIAutomationCondition* combineOrCondition(IUIAutomation* uia, IUIAutomationCondition* first,
                                           IUIAutomationCondition* second) {
    if (!first)
        return second;
    if (!second)
        return first;
    IUIAutomationCondition* combined = nullptr;
    const HRESULT hr = uia->CreateOrCondition(first, second, &combined);
    first->Release();
    second->Release();
    return SUCCEEDED(hr) ? combined : nullptr;
}

bool isSelfProcessWindow(HWND window, DWORD selfPid) {
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    return pid != 0 && pid == selfPid;
}

bool readWindowClassName(HWND window, wchar_t (&buffer)[128]) {
    buffer[0] = L'\0';
    return GetClassNameW(window, buffer, static_cast<int>(std::size(buffer))) > 0;
}

bool appendClippedOccupiedRect(const RECT& rect, const RECT& clipRect, bool vertical, int maxMajor,
                               std::vector<RECT>& out) {
    RECT clipped{};
    if (!IntersectRect(&clipped, &rect, &clipRect))
        return false;
    const int major = vertical ? (clipped.bottom - clipped.top) : (clipped.right - clipped.left);
    if (major <= 0 || (maxMajor > 0 && major >= maxMajor))
        return false;
    out.push_back(clipped);
    return true;
}

// Windows 10 经典任务栏的 MSTaskListWClass 客户区通常会撑满中间剩余区域，不能整块当成占用区；
// 通过其 UIA 直接子元素读取各个已固定/运行中的应用按钮实际矩形，仅把真实图标范围计入占用。
void collectTaskListButtonsUia(IUIAutomation* uia, HWND taskList, const RECT& taskbarRect,
                               bool vertical, int maxMajor, std::vector<RECT>& out) {
    if (!uia || !taskList || !IsWindowVisible(taskList))
        return;
    RECT listRect{};
    RECT listClip{};
    if (!GetWindowRect(taskList, &listRect) || !IntersectRect(&listClip, &listRect, &taskbarRect))
        return;

    IUIAutomationElement* listElem = nullptr;
    if (FAILED(uia->ElementFromHandle(taskList, &listElem)) || !listElem)
        return;

    IUIAutomationCondition* trueCond = nullptr;
    uia->CreateTrueCondition(&trueCond);
    IUIAutomationElementArray* arr = nullptr;
    if (trueCond) {
        listElem->FindAll(TreeScope_Children, trueCond, &arr);
        trueCond->Release();
    }
    listElem->Release();
    if (!arr)
        return;

    int count = 0;
    arr->get_Length(&count);
    for (int i = 0; i < count; ++i) {
        IUIAutomationElement* el = nullptr;
        arr->GetElement(i, &el);
        if (!el)
            continue;
        BOOL offscreen = FALSE;
        RECT rc{};
        el->get_CurrentIsOffscreen(&offscreen);
        el->get_CurrentBoundingRectangle(&rc);
        el->Release();
        if (!offscreen && rc.right > rc.left && rc.bottom > rc.top)
            appendClippedOccupiedRect(rc, listClip, vertical, maxMajor, out);
    }
    arr->Release();
}

void collectTaskSwButtonsUia(IUIAutomation* uia, HWND container, const RECT& taskbarRect,
                             bool vertical, int maxMajor, std::vector<RECT>& out) {
    HWND taskList = nullptr;
    while ((taskList = FindWindowExW(container, taskList, L"MSTaskListWClass", nullptr)) != nullptr)
        collectTaskListButtonsUia(uia, taskList, taskbarRect, vertical, maxMajor, out);
    HWND nestedTaskSw = nullptr;
    while ((nestedTaskSw = FindWindowExW(container, nestedTaskSw, L"MSTaskSwWClass", nullptr)) !=
           nullptr) {
        HWND nestedList = nullptr;
        while ((nestedList = FindWindowExW(nestedTaskSw, nestedList, L"MSTaskListWClass",
                                           nullptr)) != nullptr)
            collectTaskListButtonsUia(uia, nestedList, taskbarRect, vertical, maxMajor, out);
    }
}

void collectClassicReBarOccupied(IUIAutomation* uia, HWND rebar, const RECT& taskbarRect,
                                 bool vertical, int maxMajor, DWORD selfPid,
                                 std::vector<RECT>& out) {
    HWND child = nullptr;
    while ((child = FindWindowExW(rebar, child, nullptr, nullptr)) != nullptr) {
        if (!IsWindowVisible(child) || isSelfProcessWindow(child, selfPid))
            continue;
        wchar_t className[128]{};
        if (!readWindowClassName(child, className))
            continue;
        if (wcscmp(className, L"MSTaskSwWClass") == 0) {
            collectTaskSwButtonsUia(uia, child, taskbarRect, vertical, maxMajor, out);
        } else if (wcscmp(className, L"MSTaskListWClass") == 0) {
            collectTaskListButtonsUia(uia, child, taskbarRect, vertical, maxMajor, out);
        } else {
            RECT rc{};
            if (GetWindowRect(child, &rc))
                appendClippedOccupiedRect(rc, taskbarRect, vertical, maxMajor, out);
        }
    }
}

// 当 TaskbarFrame UIA 树未返回任何按钮时（如 Windows 10 22H2 经典 Win32 任务栏），
// 回退遍历任务栏子窗口层级：直接收集开始、搜索、任务视图、新闻与兴趣、托盘与其他工具栏
// 的窗口矩形，并对 ReBarWindow32 / WorkerW 下的 MSTaskListWClass 下钻采集真实应用按钮。
void queryTaskbarButtonsClassicFallback(IUIAutomation* uia, HWND taskbar, std::vector<RECT>& out) {
    RECT taskbarRect{};
    if (!GetWindowRect(taskbar, &taskbarRect))
        return;
    const int tbW = taskbarRect.right - taskbarRect.left;
    const int tbH = taskbarRect.bottom - taskbarRect.top;
    if (tbW <= 0 || tbH <= 0)
        return;

    const bool vertical = tbH > tbW;
    const int tbMajor = vertical ? tbH : tbW;
    // 过滤占满整条任务栏的布局或透明承载窗口，避免误把整个主轴判为已占用。
    const int maxStandaloneMajor = (tbMajor * 17) / 20;
    const DWORD selfPid = GetCurrentProcessId();

    HWND child = nullptr;
    while ((child = FindWindowExW(taskbar, child, nullptr, nullptr)) != nullptr) {
        if (!IsWindowVisible(child) || isSelfProcessWindow(child, selfPid))
            continue;
        wchar_t className[128]{};
        if (!readWindowClassName(child, className))
            continue;
        // 跳过 Windows 11 XAML 承载窗，避免 Explorer 重启瞬间未就绪时误判。
        if (wcscmp(className, L"Windows.UI.Composition.DesktopWindowContentBridge") == 0)
            continue;
        if (wcscmp(className, L"ReBarWindow32") == 0) {
            collectClassicReBarOccupied(uia, child, taskbarRect, vertical, maxStandaloneMajor,
                                        selfPid, out);
        } else if (wcscmp(className, L"WorkerW") == 0) {
            // Windows 10 副屏任务栏将 MSTaskListWClass 承载在 WorkerW 下；
            // 空背景 WorkerW 不计入占用区。
            collectTaskSwButtonsUia(uia, child, taskbarRect, vertical, maxStandaloneMajor, out);
        } else if (wcscmp(className, L"MSTaskSwWClass") == 0) {
            collectTaskSwButtonsUia(uia, child, taskbarRect, vertical, maxStandaloneMajor, out);
        } else if (wcscmp(className, L"MSTaskListWClass") == 0) {
            collectTaskListButtonsUia(uia, child, taskbarRect, vertical, maxStandaloneMajor, out);
        } else {
            RECT rc{};
            if (GetWindowRect(child, &rc))
                appendClippedOccupiedRect(rc, taskbarRect, vertical, maxStandaloneMajor, out);
        }
    }
}
} // namespace

// 通过 UI Automation 取任务栏 XAML 部件（开始/搜索/任务视图/小组件/固定与运行中的
// 应用图标）的屏幕包围矩形。这些按钮是 XAML 元素而非窗口，HWND 枚举看不到，
// 但 UIA 的 TaskbarFrame 子树完整暴露；小组件等后续新增的按钮同样作为其子元素出现。
// 在 Windows 10 经典任务栏等缺少 TaskbarFrame 按钮的环境下，回退到 Win32 子窗口层级
// 与 MSTaskListWClass UIA 按钮探测推导占用区间。
// 副屏任务栏（Shell_SecondaryTrayWnd）通常没有 TrayNotifyWnd 子窗口，因此在缺少
// TrayNotifyWnd 时额外补查系统托盘/时钟 UIA 元素，避免内嵌歌词压住副屏时钟。
// uia 实例由探测工作线程创建与持有
void queryTaskbarButtonsUia(IUIAutomation* uia, HWND taskbar, std::vector<RECT>& out) {
    out.clear();
    if (!taskbar)
        return;

    IUIAutomationElement* tb = nullptr;
    bool foundFrameButtons = false;
    if (uia && SUCCEEDED(uia->ElementFromHandle(taskbar, &tb)) && tb) {
        IUIAutomationCondition* frameCond =
            createStringPropertyCondition(uia, UIA_AutomationIdPropertyId, L"TaskbarFrame");
        IUIAutomationElement* frame = nullptr;
        if (frameCond) {
            tb->FindFirst(TreeScope_Descendants, frameCond, &frame);
            frameCond->Release();
        }
        if (frame) {
            IUIAutomationCondition* trueCond = nullptr;
            uia->CreateTrueCondition(&trueCond);
            IUIAutomationElementArray* arr = nullptr;
            if (trueCond) {
                frame->FindAll(TreeScope_Children, trueCond, &arr);
                trueCond->Release();
            }
            frame->Release();
            if (arr) {
                int n = 0;
                arr->get_Length(&n);
                for (int i = 0; i < n; ++i) {
                    IUIAutomationElement* el = nullptr;
                    arr->GetElement(i, &el);
                    if (!el)
                        continue;
                    BOOL offscreen = FALSE;
                    RECT rc{};
                    el->get_CurrentIsOffscreen(&offscreen);
                    el->get_CurrentBoundingRectangle(&rc);
                    el->Release();
                    if (!offscreen && rc.right > rc.left && rc.bottom > rc.top) {
                        out.push_back(rc);
                        foundFrameButtons = true;
                    }
                }
                arr->Release();
            }
        }
    }

    if (!foundFrameButtons)
        queryTaskbarButtonsClassicFallback(uia, taskbar, out);

    // 副屏任务栏通常没有 TrayNotifyWnd，补充读取时钟/托盘按钮矩形；过滤掉占满整栏的布局容器。
    RECT taskbarRect{};
    if (uia && tb && !FindWindowExW(taskbar, nullptr, L"TrayNotifyWnd", nullptr) &&
        GetWindowRect(taskbar, &taskbarRect)) {
        const int tbW = taskbarRect.right - taskbarRect.left;
        const int tbH = taskbarRect.bottom - taskbarRect.top;
        const bool vertical = tbH > tbW;
        const int tbMajor = vertical ? tbH : tbW;
        IUIAutomationCondition* trayCond = nullptr;
        trayCond = combineOrCondition(
            uia, trayCond,
            createStringPropertyCondition(uia, UIA_AutomationIdPropertyId, L"SystemTrayIcon"));
        trayCond = combineOrCondition(
            uia, trayCond,
            createStringPropertyCondition(uia, UIA_AutomationIdPropertyId, L"ClockButton"));
        trayCond = combineOrCondition(
            uia, trayCond,
            createStringPropertyCondition(uia, UIA_ClassNamePropertyId,
                                          L"SystemTray.DateTimeIconContent"));
        trayCond = combineOrCondition(
            uia, trayCond,
            createStringPropertyCondition(uia, UIA_ClassNamePropertyId, L"SystemTray.NormalButton"));
        if (trayCond) {
            IUIAutomationElementArray* trayArr = nullptr;
            tb->FindAll(TreeScope_Descendants, trayCond, &trayArr);
            trayCond->Release();
            if (trayArr) {
                int n = 0;
                trayArr->get_Length(&n);
                for (int i = 0; i < n; ++i) {
                    IUIAutomationElement* el = nullptr;
                    trayArr->GetElement(i, &el);
                    if (!el)
                        continue;
                    BOOL offscreen = FALSE;
                    RECT rc{};
                    el->get_CurrentIsOffscreen(&offscreen);
                    el->get_CurrentBoundingRectangle(&rc);
                    el->Release();
                    RECT clipped{};
                    if (offscreen || !IntersectRect(&clipped, &rc, &taskbarRect))
                        continue;
                    const int elemMajor =
                        vertical ? (clipped.bottom - clipped.top) : (clipped.right - clipped.left);
                    if (tbMajor > 0 && elemMajor > 0 && elemMajor < (tbMajor * 3) / 4)
                        out.push_back(clipped);
                }
                trayArr->Release();
            }
        }
    }
    if (tb)
        tb->Release();
}

std::vector<TaskbarDisplayInfo> enumerateDisplays() {
    std::vector<TaskbarDisplayInfo> displays;
    DisplayEnumeration displayEnumeration{&displays};
    EnumDisplayMonitors(nullptr, nullptr, collectDisplayMonitor,
                        reinterpret_cast<LPARAM>(&displayEnumeration));

    DWORD shellProcessId = 0;
    const HWND primaryTaskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (primaryTaskbar)
        GetWindowThreadProcessId(primaryTaskbar, &shellProcessId);
    TaskbarWindowEnumeration taskbarEnumeration{&displays, shellProcessId};
    EnumWindows(findTaskbarForDisplay, reinterpret_cast<LPARAM>(&taskbarEnumeration));

    // 若 Shell_TrayWnd 已有有效矩形，但瞬时未能通过 MonitorFromWindow 归属到任何显示器，
    // 且主显示器仍缺任务栏窗口，则回退绑定到主显示器（不覆盖已成功绑定到副屏的合法布局）。
    if (primaryTaskbar && IsWindow(primaryTaskbar)) {
        const bool primaryTaskbarBound = std::any_of(
            displays.begin(), displays.end(),
            [primaryTaskbar](const TaskbarDisplayInfo& display) {
                return display.taskbarWindow == primaryTaskbar;
            });
        auto primaryDisplay = std::find_if(
            displays.begin(), displays.end(),
            [](const TaskbarDisplayInfo& display) { return display.primary; });
        RECT primaryRect{};
        if (!primaryTaskbarBound && primaryDisplay != displays.end() &&
            !primaryDisplay->taskbarWindow && GetWindowRect(primaryTaskbar, &primaryRect) &&
            primaryRect.right > primaryRect.left && primaryRect.bottom > primaryRect.top) {
            primaryDisplay->taskbarWindow = primaryTaskbar;
            const UINT edge = queryTaskbarEdge(primaryTaskbar, primaryRect);
            primaryDisplay->horizontalTaskbar = edge == ABE_TOP || edge == ABE_BOTTOM;
        }
    }

    std::stable_sort(displays.begin(), displays.end(), [](const auto& left, const auto& right) {
        return left.primary && !right.primary;
    });
    return displays;
}

} // namespace taskbar_detail

std::vector<TaskbarDisplayInfo> enumerateTaskbarDisplays() {
    return taskbar_detail::enumerateDisplays();
}
