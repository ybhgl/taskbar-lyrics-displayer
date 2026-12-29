#pragma once

#include "model/display_types.h"
#include "model/taskbar_appearance.h"
#include "ui/spectrum_effects.h"
#include "ui/lyric_effects.h"

#include "lyric_window.h"
#include "ui/ui_dispatcher.h"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// 供诊断包无阻塞读取的任务栏宿主只读快照：由宿主线程在布局与状态变化时发布，
// 主线程读取时不经 UiThread::invoke 同步等待宿主线程。
struct TaskbarHostDiagnostics {
    std::wstring monitorDeviceName;
    TaskbarViewMode viewMode = TaskbarViewMode::Embedded;
    RenderMode renderMode = RenderMode::Normal;
    bool displayed = false;
    bool verticalTaskbar = false;
    bool verticalSystemTaskbar = false;
    bool compactTaskbar = false;
    TaskbarPlacementStatus placementStatus = TaskbarPlacementStatus::Unavailable;
    TaskbarPlacementStatus spectrumPlacementStatus = TaskbarPlacementStatus::Unavailable;
    bool allowOverlap = false;
    bool visibilitySuppressed = false;
    bool displaySuspended = false;
    bool powerSaving = false;
    UINT dpi = 96;
    RECT windowRect{};
    int availableMajor = 0;
    bool probeReady = false;
    size_t uiaButtonCount = 0;
    size_t kugouWindowCount = 0;
    bool hasTrafficMonitor = false;
    std::vector<std::pair<int, int>> occupiedIntervals;
    uint64_t deviceGeneration = 0;
    uint64_t lastUpdateTickMs = 0;
};

// 当前桌面显示器及对应的 Explorer 任务栏。deviceName 用于跨进程重建时重新定位，
// monitor 仅在本次显示拓扑有效。
struct TaskbarDisplayInfo {
    HMONITOR monitor = nullptr;
    std::wstring deviceName;
    std::wstring displayName;
    RECT monitorRect{};
    HWND taskbarWindow = nullptr;
    bool primary = false;
    bool horizontalTaskbar = false;
};

// 枚举当前已连接到桌面的显示器，以及 Explorer 在该显示器上的任务栏。
std::vector<TaskbarDisplayInfo> enumerateTaskbarDisplays();

// 悬浮窗口右端的快捷按钮：切换锁定、打开设置。
enum class FloatingToolAction {
    ToggleLock,
    OpenSettings,
};

// 任务栏右键菜单请求：打开时宿主线程按值附带方向状态，主线程构建菜单时不再同步等待宿主线程。
struct TaskbarContextMenuRequest {
    POINT screenPoint{};
    bool verticalTaskbar = false;       // 同 isVerticalTaskbar()
    bool verticalSystemTaskbar = false; // 同 isVerticalSystemTaskbar()
};

// 任务栏渲染模式：极简模式只关闭附加视觉与弹窗，不改变歌词刷新策略。
// 数值保持与 settings.json 中已有的 0/1/2 语义一致，Minimal 追加为 3。

// 任务栏歌词宿主：内嵌/沉浸时作为 Shell_TrayWnd 的子窗口，AppBar 时切换为
// Shell 管理的独立顶层窗口，悬浮模式则是不注册 AppBar 的置顶窗口。横向显示封面、
// 歌曲信息和当前歌词；内嵌侧边任务栏改用窄栏封面、逐字竖排歌词和纵向控件。
class TaskbarHost : public ILyricHost {
public:
    TaskbarHost();
    ~TaskbarHost() override;

    bool create(HINSTANCE inst) override;
    bool create(HINSTANCE inst, const std::wstring& monitorDeviceName,
                TaskbarViewMode initialViewMode);
    HWND hwnd() const override;

    void setTickCallback(std::function<void()> cb) override;
    void setCloseCallback(std::function<void()> cb);
    // 宿主线程检测到竖向排版或小任务栏状态变化时在主线程回调，最多保留一个待处理请求；
    // 回调内用 isVerticalTaskbar / isCompactTaskbar 读取权威值。
    void setOrientationChangedCallback(std::function<void()> cb);
    void applyAppearance(const TaskbarAppearance& appearance);
    void applyPresentationFrame(const PresentationFrame& frame) override;
    void applyPlaybackPatch(const PlaybackPatch& patch) override;
    void applySpectrumPatch(const SpectrumPatch& patch) override;
    void setControlCallback(std::function<void(MediaControl, uint64_t, int64_t)> cb) override;
    // 沉浸/AppBar 展开视图的退出回调，不受普通内嵌控件设置影响。
    void setImmersiveExitCallback(std::function<void()> cb);
    void setAppVolume(const AppVolumeState& state) override;
    void setAppVolumeCallback(std::function<void(AppVolumeRequest)> cb) override;
    void setAudioMixer(const AudioMixerState& state) override;
    void setOtherAppVolumeCallback(std::function<void(OtherAppVolumeRequest)> cb) override;
    void setSourceOpenCallback(std::function<void(const std::wstring&)> cb);
    void setIdleAppOpenCallback(std::function<void(const std::wstring&)> cb);
    void setIdleTaskOpenCallback(std::function<void(const IdleTaskInfo&)> cb);
    void setIdleTaskCompleteCallback(std::function<void(const IdleTaskInfo&)> cb);
    void setMediaPopupOpenedCallback(std::function<void()> cb);
    // 资源详情卡片点击「以管理员权限启动」后回主线程触发提权重启。
    void setElevatedRestartCallback(std::function<void()> cb);
    void setContextMenuCallback(std::function<void(TaskbarContextMenuRequest)> cb);
    void setImmersiveMenuCallback(std::function<void(POINT)> cb);
    // Dock 模式快捷应用按钮：显示每日一言“快捷启动”配置中的应用；沉浸模式不显示。
    void setDockQuickAppsCallback(std::function<void(POINT)> cb);
    // 资源监视硬件目录变化时推送到主线程，供设置页硬件选择菜单使用。
    void setResourceHardwareCatalogCallback(
        std::function<void(const ResourceHardwareCatalog&)> cb);
    // 拖动歌词并吸附到另一有效锚点后通知应用层持久化位置。
    void setAnchorChangedCallback(std::function<void(TaskbarAnchorSpec)> cb);
    // 可用锚点集合或当前命中锚点发生变化时同步给应用层（供右键菜单使用）。
    void setAnchorOptionsChangedCallback(std::function<void(std::vector<TaskbarAnchorOption>)> cb);
    // 悬浮模式拖动松手后通知应用层持久化新的位置偏好（只有位置字段有意义）。
    void setFloatingLayoutChangedCallback(std::function<void(FloatingLayout)> cb);
    void setFloatingToolCallback(std::function<void(FloatingToolAction)> cb);
    void setStatusTextCycleCompletedCallback(std::function<void()> cb);
    void setPlacementStatusCallback(std::function<void(TaskbarPlacementStatus)> cb);
    void setAllowOverlap(bool on);
    void setVisibilitySuppressed(bool on);
    TaskbarPlacementStatus refreshPlacement();
    TaskbarPlacementStatus placementStatus() const;
    // 显示频谱后的空间判定；当前已无法放置时返回 Unavailable。
    TaskbarPlacementStatus spectrumPlacementStatus() const;
    bool isDisplayed() const;

    std::vector<LyricLine> lyrics() const override;

    bool isTaskbar() const override;
    // 当前显示的排版方向：侧边任务栏或竖向悬浮胶囊为 true。
    bool isVerticalTaskbar() const;
    // 系统任务栏本身是否位于左右两侧，与悬浮窗口方向无关；用于判断沉浸模式是否可用。
    bool isVerticalSystemTaskbar() const;
    bool isCompactTaskbar() const;
    // 仅主线程调用；返回创建时确定的目标显示器设备名，不同步等待宿主线程。
    std::wstring monitorDeviceName() const;
    // 无阻塞读取最近发布的宿主诊断快照（直接读短锁缓存，不等待宿主 UI 线程）。
    TaskbarHostDiagnostics diagnosticsSnapshot() const;
    int currentLine() const override;
    std::wstring statusText() const override;

    void changeFont(float delta) override;
    void setFont(const std::wstring& family, float size, LyricFontStyle style, int weight) override;
    // 内嵌模式内容长度策略：自动跟随任务栏最大空白区，或使用用户设定的最大长度（DIP）。
    void setEmbeddedWidthPolicy(bool autoWidth, int maxWidthDip);
    // 双击资源监视区域启动的应用；enabled 为 false 或路径为空时不响应。
    void setResourceLaunchTarget(bool enabled, const std::wstring& appPath);
    LyricFontSizeContext fontSizeContext() const;

    // 歌词外观：光晕 / 描边（任务栏独有，桌面歌词有自己的配色），开关和颜色分别独立
    // 是否在鼠标悬浮时用播放控件替换右侧歌词，默认开启。
    // 是否允许在任务栏歌词区域右键打开应用菜单，默认开启。
    // 悬浮播放控件样式：保留当前歌词区内嵌控件，或展开独立媒体卡片。
    // 媒体卡片、每日一言和快捷启动卡片共用的展开方式与外观设置。
    // 主题模式或 Windows 外观发生变化时重建任务栏与媒体卡片资源。
    void refreshTheme();

    // 渲染模式：0 正常（播放时跟随屏幕刷新率）；1 低渲染（固定 ~30fps，降低 GPU/CPU
    // 占用）；2 完全停止（隐藏窗口、停帧定时器并释放 GPU 设备，仅内存中保留数据状态）；
    // 3 极简（保留正常歌词刷新策略，只关闭附加视觉与弹窗）。
    void setRenderMode(RenderMode mode);
    // 系统息屏、锁屏或休眠时的运行期挂起态：暂停帧调度、后台探测、资源监控与浮窗，
    // 保留窗口与内存数据，亮屏后重置动画时钟并无缝恢复；不覆盖用户设置与渲染模式。
    void setDisplaySuspended(bool suspended);
    // 系统节电模式运行期约束：自动降至 ~30fps 并暂停动态背景与凝光流动，退出节电自动还原。
    void setPowerSaving(bool enabled);

    // 丢弃当前 GPU 设备链并在下一次绘制按最新渲染后端重建。
    // 用于渲染后端偏好在运行期切换：不改变外观与配置，也不移动窗口。
    void resetRenderDevice();

    // 音频频谱（任务栏独有）：高频数据通过 SpectrumPatch 更新。
    // 显示状态只在宿主线程读写；频谱读取器消费采样线程发布的原子快照。
    static constexpr int kSpectrumBands = kPresentationSpectrumBands;
    // 读取器只能访问线程安全的采样快照，不得读取应用配置或直接操作界面。
    void setSpectrumReader(std::function<std::array<float, kSpectrumBands>()> reader);
    void setSpectrumVisible(bool on);

    // 播放进度背景：从窗口左缘到歌词右缘按播放进度填充专辑主题色；
    // 与背景波浪互斥（背景波浪生效时不绘制）

    // 任务栏歌词背景：封面模糊（不透明度可调）或跟随深浅色的纯色，画在最底层

    // 沉浸模式：覆盖当前任务栏客户区；Dock 模式作为独立 AppBar。两者的遮罩
    // 颜色都跟随 Windows 应用模式，不透明度分别配置。
    void setViewMode(TaskbarViewMode mode);
    // AppBar 仅支持水平顶部/底部；位置变更会立即重新向 Shell 协商工作区。
    void setAppBarEdge(AppBarEdge edge);
    bool backgroundBlurAvailable() const;

    void show() override;
    void hide() override;

    // 任务栏上的锚定位置（0 = 通知区域左侧，1 = 最左侧，2 = 任意空白区的归一化相对锚点）。
    // 自动避开小组件/搜索/任务视图/应用图标/TrafficMonitor/酷狗官方任务栏歌词：
    // 原位优先收缩，压到最小宽度仍放不下时换到容得下的最大空闲区。
    void setAnchor(TaskbarAnchorSpec anchor);
    // Explorer 重启后重建/重附着（托盘主窗口收到 TaskbarCreated 广播后调用）；
    // 广播只投递给顶层窗口，作为任务栏子窗口的歌词窗自己收不到
    void onTaskbarCreated();

private:
    struct Impl;
    std::unique_ptr<UiDispatcher> callbacks_;
    std::unique_ptr<UiThread> thread_;
    std::shared_ptr<Impl> impl_;
    // 创建时在 invoke 内（主线程同步等待期间）写入、之后只在主线程读取的目标显示器设备名。
    mutable std::wstring monitorDeviceName_;
};
