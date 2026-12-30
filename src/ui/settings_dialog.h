#pragma once

#include "idle/idle_types.h"
#include "media/generic_smtc_filter.h"
#include "model/display_types.h"
#include "ui/fluent_theme.h"
#include "ui/settings/cache_info.h"
#include "ui/settings/plugin_info.h"
#include "ui/spectrum_effects.h"
#include "ui/lyric_effects.h"

#include <windows.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

struct SettingsPlaybackPriorityItem {
    std::wstring sourceId;
    std::wstring displayName;
};

// 设置窗口的初始状态快照（打开时由 App 填充）
struct SettingsState {
    bool idleTextEnabled = true;
    int idleTextMode = 0; // 0 每日一言 1 欢迎语
    bool quickStartEnabled = true;
    int idleQuoteSource = 0; // 0 一言 1 今日诗词 2 网易云热评
    int idleQuoteRefreshInterval = 0; // 0 每天 1 每 12 小时 2 每小时
    int idleQuoteAlignment = 0; // 0 左对齐 1 居中 2 右对齐
    int idleQuoteBackground = 0; // 0 无 1 落叶 2 闪烁星星 3 二进制 4 流光粒子
    int idleQuoteBackgroundScope = 1; // 0 都不启用 1 仅每日一言启用 2 仅歌词启用 3 都启用
    bool idleAppNamesVisible = true;
    std::vector<IdleAppInfo> idleApps;
    bool tickTickEnabled = false;
    bool tickTickApiTokenConfigured = false;
    bool tickTickConnected = false;
    bool tickTickConnecting = false;
    bool tickTickSyncing = false;
    std::wstring tickTickStatus;
    bool songInfoVisible = true;
    int songInfoContent = 2;   // 0 仅歌名 1 歌名与歌手 2 歌名、歌手与专辑
    int songInfoPosition = 0;  // 0 独立区域显示 1 歌词区域显示
    int songInfoAlignment = 2; // 0 跟随歌词 1 左对齐 2 居中 3 右对齐
    bool albumCoverVisible = true;
    bool platformIconVisible = false;
    bool pauseHideLyrics = false;
    bool pauseHideCover = false;
    bool pauseHideSongInfo = false;
    AlbumCoverEffect coverEffect = AlbumCoverEffect::Default;
    int taskbarViewMode = 0; // 0 内嵌 1 沉浸 2 AppBar 3 悬浮
    bool songTransitionEnabled = true;
    int songTransitionStyle = 0; // 0 滑入 1 缩放 2 淡化 3 擦除 4 封面翻转
    std::wstring taskbarMonitorLabel;
    bool multiMonitorConnected = false;        // 当前连接了多台显示器
    bool monitorEnabled = true;                // 当前编辑的显示器是否启用显示
    bool monitorDisableAllowed = false;        // 是否允许关闭当前编辑的显示器（至少保留一台）
    bool editingMonitorHasTaskbar = true;      // 当前编辑的显示器是否开启系统任务栏
    bool editingMonitorVertical = false;       // 当前编辑的显示器是否为竖向任务栏
    bool editingMonitorLayoutVertical = false; // 当前配置的显示器为竖排布局（含竖向胶囊）
    // 以下各项均要求当前配置的显示器已启用显示，由应用层统一计算并与保存入口共用。
    // 处于内嵌或悬浮模式：可用内嵌控件、悬浮卡片与封面模糊、纯色、进度背景
    bool editingMonitorInlineLayout = true;
    bool editingMonitorQuickStartEditable = true; // 处于内嵌、悬浮或 Dock 模式，可调整快捷启动
    bool editingMonitorHoverControlsEditable = true; // 可调整媒体控件页的播放控件（歌词面板除外）
    bool editingMonitorHorizontalInline = true;  // 处于横向内嵌或横向悬浮模式
    bool editingMonitorAlignmentEditable = true; // 所用模式支持调整歌词对齐
    bool editingMonitorSongInfoEditable = true;  // 不是透明歌词条，显示封面与歌曲信息
    bool editingMonitorSongInfoPositionEditable = true;  // 非悬浮模式，可选择歌曲信息位置
    bool editingMonitorSongInfoAlignmentEditable = true; // 横排布局，可调整歌曲信息对齐
    bool editingMonitorPauseContentEditable = true; // 内嵌模式，可在暂停时隐藏内容
    bool editingMonitorSongInfoAbove = false; // 歌曲信息位于歌词上方，双行、翻译与星尘暂停
    bool editingMonitorDoubleLineEditable = true; // 横排、非歌词面板且不是小任务栏
    bool editingMonitorIdleQuoteAlignmentEditable = true; // 横排、非透明歌词条与歌词面板
    bool editingMonitorEasterEggsAvailable = true;   // 可显示 AI 歌词彩蛋
    bool editingMonitorSongTransitionAvailable = true; // 可播放切歌动画（悬浮模式仅媒体卡片）
    bool editingMonitorSpectrumAvailable = true;     // 可显示频谱
    bool spectrumHostAvailable = true; // 当前配置的显示器不是悬浮模式（悬浮窗口不显示频谱）
    bool mediaSessionAlive = false; // 当前是否存在活动媒体会话
    int appBarEdge = 0; // 0 顶部 1 底部
    int floatingStyle = 0;       // 0 透明歌词条 1 胶囊 2 歌词面板
    bool floatingCapsuleAutoHide = false;
    bool floatingCapsuleVertical = false; // 胶囊竖向布局
    bool floatingInvertBackground = false; // 悬浮窗口背景颜色反转
    int floatingBarScale = 100;          // 歌词条等比例缩放百分比
    int floatingBarSecondaryScale = 100; // 歌词条第二行相对默认字号的百分比
    bool floatingBarSecondaryEffects = false; // 歌词条第二行沿用光晕与描边
    int floatingPanelScale = 100;   // 歌词面板等比例缩放百分比
    int floatingPanelLines = 5;     // 歌词面板显示行数
    int floatingPanelPitch = 0;     // 歌词面板上下仰俯角（度）
    int floatingPanelYaw = 0;       // 歌词面板左右转向角（度）
    int floatingPanelArrangement = 0; // 歌词面板行排列：0 平行 1 扇形
    bool floatingPanelControls = false; // 歌词面板悬停歌曲信息时显示内嵌播放控件
    int floatingPanelFanCurvature = 50; // 扇形弯曲程度百分比
    bool floatingPanelDepthBlur = false; // 歌词面板景深模糊开关
    int floatingPanelDepthBlurStrength = 50; // 歌词面板景深模糊强度百分比
    // 当前配置显示器的内嵌长度百分比；滑块按该显示器的任务栏方向显示其中一项。
    int embeddedWidthPercent = 100;
    int embeddedVerticalLengthPercent = 100;
    int floatingBackgroundOpacity = 0;   // 当前悬浮样式的背景不透明度
    bool floatingTopmost = true;
    bool floatingIgnoreFullscreen = false;
    bool floatingLocked = false; // 悬浮窗口鼠标穿透
    int immersiveBackgroundBlur = 88;
    int dockBackgroundBlur = 88;
    int immersiveBackgroundAdjustment = 0; // 0 模糊程度 1 不透明度
    int dockBackgroundAdjustment = 0; // 0 模糊程度 1 不透明度
    bool backgroundBlurSupported = true;
    bool embeddedResourceMonitor = false;
    bool dockResourceCpuUsage = true;
    bool dockResourceMemoryUsage = true;
    bool dockResourceGpuUsage = false;
    bool dockResourceSmallFont = false; // 性能监测用小一号字，块与块更紧凑
    int dockResourceLabelStyle = 0; // 0 文字 1 图标 2 隐藏（常态仅显示数值，翻页或悬停时短暂提示）
    int dockResourcePlacement = 1; // 0 横向左侧/竖向顶部 1 横向右侧/竖向底部（仅内嵌模式）
    bool dockResourceDownload = true;
    bool dockResourceUpload = true;
    bool dockResourceCpuFrequency = false;
    bool dockResourceDiskUsage = false;
    bool dockResourceBatteryUsage = false;
    bool resourcePublicNetworkProbe = false; // 公网 IP 与公网延迟探测，默认关闭
    int autoStartMode = 0; // 开机自启动：0 关闭 1 普通权限 2 管理员权限（计划任务）
    DockResourceOrder dockResourceOrder = defaultDockResourceOrder();
    ResourceHardwareSelection resourceHardwareSelection;
    ResourceHardwareCatalog resourceHardwareCatalog;
    bool spectrumOn = false;
    int spectrumStyle = 0; // 默认、柱状图、梦幻波浪、分段电平、底缘频谱带
    COLORREF spectrumColor = RGB(49, 194, 124);
    bool spectrumCustomColor = false; // true 使用自定义色
    bool spectrumFollowAlbum = false; // 跟随专辑主题色；与自定义色互斥
    bool spectrumGradient = false; // 按当前频谱基色做底深顶浅的连续渐变
    uint32_t spectrumEffects = 0;
    bool spectrumBackground = false; // 将梦幻波浪作为歌曲信息和歌词背景
    int spectrumOpacity = 40; // 背景波浪不透明度（0~100）
    bool progressBackground = false; // 播放进度背景（与背景波浪互斥）
    int progressBackgroundOpacity = 25; // 播放进度背景不透明度（0~100）
    int taskbarBackground = 0; // 任务栏歌词背景：0 无 1 封面模糊 2 纯色 3 动态凝光（画在最底层，可与其他背景叠加）
    int coverBackgroundOpacity = 60; // 封面模糊背景不透明度（0~100）
    int renderMode = 0; // 0 正常 1 低渲染 2 完全停止 3 极简
    int frameRate = 1;
    bool softwareRenderEnabled = false; // 软件光栅后端：常驻内存低，光栅化走 CPU
    bool fullscreenRenderModeEnabled = false;
    int fullscreenRenderMode = 1; // 0 低渲染 1 完全停止 2 极简
    std::wstring fullscreenRenderModeMonitorLabel;
    int mediaCacheLimitMb = 100;
    int aiCacheLimitMb = 50;
    bool cacheUsageLoading = false;
    bool cacheHasRenewableData = false;
    bool cacheCleanupRunning = false;
    std::wstring cacheCleanupStatus; // 最近一次清除结果，非空时替代默认提示
    std::wstring cacheOverviewSummary;
    std::vector<SettingsCacheItem> cacheItems;
    bool taskbarContextMenu = true;
    bool petVisible = false; // 伴听宠物默认关闭（本分支偏好）
    bool petEmbeddedVisible = false;
    bool hoverControls = true;
    int hoverControlStyle = 0; // 0 内嵌控件 1 媒体卡片
    int inlineControlDisplayMode = 0; // 0 悬浮显示 1 常驻显示
    bool showOtherAppVolumes = false; // 音量控制同时列出其他正在播放的应用
    int floatingCardTrigger = 0; // 0 悬浮展开 1 点击展开
    int floatingCardBackground = 0; // 0 纯色 1 Mica 2 Mica Alt 3 亚克力 4 动态凝光
    COLORREF floatingCardBackgroundColor = RGB(255, 255, 255);
    bool floatingCardFollowAlbum = false; // 播放时纯色背景颜色跟随当前专辑
    bool floatingCardAutoTextContrast = true; // 所有卡片背景自动适配文字颜色
    bool floatingCardLyricPanel = false; // 媒体卡片控制行显示歌词面板按钮
    bool songToastEnabled = false;    // 切歌时弹出歌曲信息卡片
    int songToastDurationSec = 4;     // 切歌弹窗停留秒数（1~10）
    bool songToastSkipFullscreen = true; // 前台有全屏应用时不弹出
    int songToastPosition = static_cast<int>(ToastPosition::BottomCenter); // 0 左上 1 中上 2 右上 3 左下 4 中下 5 右下
    bool songToastFollowMouseMonitor = false;
    bool songToastInteractive = false; // false 鼠标穿透，true 允许悬停暂停与切歌控制
    bool songToastPreviewAvailable = false;
    bool batteryAlertEnabled = false;    // 低电量提醒总开关
    int batteryAlertDurationSec = 4;     // 提醒弹窗停留秒数（1~10）
    bool batteryAlertSkipFullscreen = true; // 前台有全屏应用时不弹出
    int batteryAlertPosition = static_cast<int>(ToastPosition::BottomCenter); // 0 左上 1 中上 2 右上 3 左下 4 中下 5 右下
    bool batteryAlertFollowMouseMonitor = false;
    std::wstring batteryAlertSummary;    // 「提醒设备与阈值」按钮摘要
    fluent::ThemeMode taskbarThemeMode = fluent::ThemeMode::FollowSystem;
    fluent::ThemeMode windowThemeMode = fluent::ThemeMode::FollowApp;
    bool verticalTaskbar = false; // 侧边任务栏：禁用不适合窄栏的设置项
    bool compactTaskbar = false; // 当前配置的显示器为小任务栏；仅临时限制显示，保留用户偏好。
    bool followAlbum = false;
    bool lyricPlayedGradient = false;
    bool simulateWordByWordLyrics = false;
    bool interludeIndicator = false;
    int interludeIndicatorStyle = 0; // 0 呼吸点 1 倒计时细条 2 浮起音符 3 音量律动
    bool convertTraditionalChinese = false;
    bool doubleLineLyrics = false;
    uint32_t lyricEffects = 0;
    int lyricAlignment = 0; // 0 左对齐 1 居中 2 右对齐
    bool secondaryEnabled = true;
    bool preferRomanization = false;
    SecondaryLyricAvailability secondaryAvailability = SecondaryLyricAvailability::Available;
    std::wstring secondaryAiStatus; // 当前歌曲 AI 补全进度或失败原因，非空时替代可用性提示
    bool aiServiceEnabled = true;
    bool aiSecondaryEnabled = false;
    int aiTranslationStyle = 0; // AiTranslationStyle 下标
    bool aiAlwaysTranslate = false;
    bool aiTrackMatchEnabled = false;
    bool aiSyllableTimingEnabled = false;
    bool aiEasterEggsEnabled = false;
    bool aiPetChoreographyEnabled = false;
    bool aiPetRemarksEnabled = false;
    int petRemarkTone = 0;      // 0 随机，1~5 温柔、俏皮、毒舌、文艺、中二
    int petRemarkFrequency = 1; // 0 少、1 适中、2 多
    std::vector<GenericSmtcAppRule> aiTrackMatchFirstPlayers;
    std::wstring aiBaseUrl;
    std::wstring aiModel;
    std::wstring aiSecondaryModel;
    std::wstring aiSyllableTimingModel;
    std::wstring aiEasterEggsModel;
    std::wstring aiPetChoreographyModel;
    std::wstring aiPetRemarksModel;
    std::wstring aiTrackMatchModel;
    bool aiModelsLoading = false;
    std::wstring aiModelStatus; // 拉取模型列表的进度或失败原因
    bool aiApiKeyConfigured = false;
    bool aiConnectionTesting = false;
    std::wstring aiConnectionStatus;
    bool qqLocalLyricsEnabled = false;
    bool qqLocalLyricsPersistOrder = false;
    std::wstring qqLocalLyricsPath;
    bool customLocalLyricsEnabled = false;
    std::wstring customLocalLyricsPath;
    int customLocalLyricsScope = 0; // 0 全部应用 1 仅指定播放器
    std::vector<GenericSmtcAppRule> customLocalLyricsPlayers;
    bool genericSmtcEnabled = false;
    int genericSmtcFilterMode = 0; // 0 全部应用 1 仅白名单 2 排除黑名单
    std::vector<GenericSmtcAppRule> genericSmtcRules;
    std::vector<SettingsPlaybackPriorityItem> playbackPriorities;
    std::vector<PlayerOpenRule> playerOpenRules;
    std::vector<SettingsPluginInfo> plugins;
    std::wstring fontDesc;         // 字体设置提示文字（如 "Microsoft YaHei UI, 16px, 常规"）
    bool resourceDoubleClickLaunch = false; // 双击资源监视区域启动指定应用
    std::wstring resourceLaunchAppName;     // 已选启动应用的文件名，空表示未选
    bool resourceMonitorActive = false;     // 任一显示器启用资源监视，用于开关联动
    bool embeddedAutoWidth = true; // 内嵌内容长度自动跟随最大可用空白区
    int embeddedMaxWidth = kEmbeddedMaxWidthDefault; // 关闭自动后的最大长度（DIP）
    UiFontSource uiFontSource = UiFontSource::Independent;
    std::wstring uiFontDesc;
};

// 设置变更回调：用户操作即时生效（与右键菜单语义一致）
struct SettingsActions {
    std::function<void()> onOpenDocs;
    std::function<void()> onOpenFeedback;
    std::function<void()> onOpenAbout;
    std::function<void()> onOpenOnboarding;
    std::function<void(bool)> onIdleTextEnabled;
    std::function<void(int)> onIdleTextMode; // 0 每日一言 1 欢迎语
    std::function<void(bool)> onQuickStartEnabled;
    std::function<void(int)> onIdleQuoteSource;
    std::function<void(int)> onIdleQuoteRefreshInterval;
    std::function<void(int)> onIdleQuoteAlignment;
    std::function<void(int)> onIdleQuoteBackground;
    std::function<void(int)> onIdleQuoteBackgroundScope;
    std::function<void()> onEditIdleWelcome;
    std::function<void(bool)> onTickTickEnabled;
    std::function<void()> onEditTickTickApiToken;
    std::function<void()> onTickTickConnect;
    std::function<void()> onTickTickRefresh;
    std::function<void()> onTickTickDisconnect;
    std::function<void()> onAddIdleApp;
    std::function<void(int)> onEditIdleApp;
    std::function<void(bool)> onIdleAppNamesVisible;
    std::function<void(int)> onRemoveIdleApp;
    std::function<void(int, int)> onReorderIdleApps;
    std::function<void(bool)> onSongInfoVisible;
    std::function<void(int)> onSongInfoContent;
    std::function<void(int)> onSongInfoPosition;
    std::function<void(int)> onSongInfoAlignment;
    std::function<void(bool)> onAlbumCoverVisible;
    std::function<void(bool)> onPlatformIconVisible;
    std::function<void(bool)> onPauseHideLyrics;
    std::function<void(bool)> onPauseHideCover;
    std::function<void(bool)> onPauseHideSongInfo;
    std::function<void(AlbumCoverEffect)> onCoverEffect;
    std::function<void(int)> onTaskbarViewMode;
    std::function<void(bool)> onSongTransitionEnabled;
    std::function<void(int)> onSongTransitionStyle;
    std::function<void()> onChooseTaskbarMonitor;
    std::function<void(bool)> onMonitorEnabled;
    std::function<void()> onApplyMonitorSettingsToAll;
    std::function<void(int)> onAppBarEdge;
    std::function<void(int)> onFloatingStyle;
    std::function<void(bool)> onFloatingCapsuleAutoHide;
    std::function<void(int)> onFloatingCapsuleVertical; // 0 横向 1 竖向
    std::function<void(bool)> onFloatingInvertBackground;
    std::function<void(bool)> onFloatingTopmost;
    std::function<void(bool)> onFloatingIgnoreFullscreen;
    std::function<void(int)> onFloatingBarScale;
    std::function<void(int)> onFloatingBarSecondaryScale;
    std::function<void(bool)> onFloatingBarSecondaryEffects;
    std::function<void(int)> onFloatingPanelScale;
    std::function<void(int)> onFloatingPanelLines;
    std::function<void(int)> onFloatingPanelPitch;
    std::function<void(int)> onFloatingPanelYaw;
    std::function<void(int)> onFloatingPanelTiltPreset; // kFloatingPanelTiltPresets 下标
    std::function<void(int)> onFloatingPanelArrangement; // 0 平行 1 扇形
    std::function<void(bool)> onFloatingPanelControls;
    std::function<void(int)> onFloatingPanelFanCurvature;
    std::function<void(bool)> onFloatingPanelDepthBlur;
    std::function<void(int)> onFloatingPanelDepthBlurStrength;
    std::function<void(int)> onEmbeddedLength;
    std::function<void(int)> onFloatingBackgroundOpacity;
    std::function<void(bool)> onFloatingLocked;
    std::function<void(int)> onImmersiveBackgroundBlur;
    std::function<void(int)> onDockBackgroundBlur;
    std::function<void(int)> onImmersiveBackgroundAdjustment;
    std::function<void(int)> onDockBackgroundAdjustment;
    std::function<void(bool)> onEmbeddedResourceMonitor;
    std::function<void(bool)> onEmbeddedAutoWidth;
    std::function<void(int)> onEmbeddedMaxWidth;
    std::function<void(bool)> onResourceDoubleClickLaunch;
    std::function<void()> onPickResourceLaunchApp;
    std::function<void(bool)> onDockResourceCpuUsage;
    std::function<void(bool)> onDockResourceMemoryUsage;
    std::function<void(bool)> onDockResourceGpuUsage;
    std::function<void(bool)> onDockResourceSmallFont;
    std::function<void(int)> onDockResourceLabelStyle;
    std::function<void(int)> onDockResourcePlacement;
    std::function<void(bool)> onDockResourceDownload;
    std::function<void(bool)> onDockResourceUpload;
    std::function<void(bool)> onDockResourceCpuFrequency;
    std::function<void(bool)> onDockResourceDiskUsage;
    std::function<void(bool)> onDockResourceBatteryUsage;
    std::function<void(ResourceHardwareKind, const std::wstring&)> onResourceHardwareChanged;
    // 电池多选 + 排序：(已勾选的选项 ID 顺序, 全部选项菜单顺序)
    std::function<void(const std::vector<std::wstring>&, const std::vector<std::wstring>&)>
        onResourceBatterySelectionChanged;
    std::function<void(bool)> onResourcePublicNetworkProbe;
    std::function<void(int)> onAutoStartMode; // 0 关闭 1 普通权限 2 管理员权限
    // (监控项标识, 拖拽落位后的行号)
    std::function<void(int, int)> onDockResourceReorder;
    std::function<void(bool)> onSpectrum;
    std::function<void(int)> onSpectrumStyle;
    std::function<void(int)> onSpectrumColorMode; // 0 已播放色 1 专辑主题色 2 自定义色
    std::function<void(COLORREF)> onSpectrumColor;
    std::function<void(bool)> onSpectrumGradient;
    std::function<void(int, bool)> onSpectrumEffect;
    std::function<void(bool)> onSpectrumBackground;
    std::function<void(int)> onSpectrumOpacity;
    std::function<void(bool)> onProgressBackground;
    std::function<void(int)> onProgressBackgroundOpacity;
    std::function<void(int)> onTaskbarBackground;
    std::function<void(int)> onCoverBackgroundOpacity;
    std::function<void(int)> onRenderMode;
    std::function<void(int)> onFrameRate;
    std::function<void(bool)> onSoftwareRender;
    std::function<void(bool)> onFullscreenRenderModeEnabled;
    std::function<void(int)> onFullscreenRenderMode;
    std::function<void()> onChooseFullscreenRenderModeMonitor;
    std::function<void()> onClearCache; // 一键清理可再生缓存（不含手动选择的歌词）
    std::function<void(CacheCategory)> onClearCacheCategory;
    std::function<void(int)> onMediaCacheLimit;
    std::function<void(int)> onAiCacheLimit;
    std::function<void()> onRefreshCacheUsage;
    std::function<void(bool)> onTaskbarContextMenu;
    std::function<void(bool)> onPetVisible;
    std::function<void(bool)> onPetEmbeddedVisible;
    std::function<void(bool)> onHoverControls;
    std::function<void(int)> onHoverControlStyle;
    std::function<void(int)> onInlineControlDisplayMode;
    std::function<void(bool)> onShowOtherAppVolumes;
    std::function<void(int)> onFloatingCardTrigger;
    std::function<void(int)> onFloatingCardBackground;
    std::function<void(COLORREF)> onFloatingCardBackgroundColor;
    std::function<void(bool)> onFloatingCardFollowAlbum;
    std::function<void(bool)> onFloatingCardAutoTextContrast;
    std::function<void(bool)> onFloatingCardLyricPanel;
    std::function<void(bool)> onSongToastEnabled;
    std::function<void(int)> onSongToastDuration;
    std::function<void(bool)> onSongToastSkipFullscreen;
    std::function<void(int)> onSongToastPosition;
    std::function<void(bool)> onSongToastFollowMouseMonitor;
    std::function<void(bool)> onSongToastInteractive;
    std::function<void()> onPreviewSongToast;
    std::function<void(bool)> onBatteryAlertEnabled;
    std::function<void(int)> onBatteryAlertDuration;
    std::function<void(bool)> onBatteryAlertSkipFullscreen;
    std::function<void(int)> onBatteryAlertPosition;
    std::function<void(bool)> onBatteryAlertFollowMouseMonitor;
    std::function<void()> onEditBatteryAlertDevices;
    // 打开按设备的轮询时间配置窗（滑块 + 秒输入框）。
    std::function<void()> onEditBatteryPoll;
    std::function<void()> onPreviewBatteryAlert;
    std::function<void(fluent::ThemeMode)> onTaskbarTheme;
    std::function<void(fluent::ThemeMode)> onWindowTheme;
    std::function<void()> onPickFont;
    std::function<void(UiFontSource)> onUiFontSource;
    std::function<void()> onPickUiFont;
    std::function<void()> onFontColorEffect;
    std::function<void(bool)> onFollowAlbum;
    std::function<void(bool)> onLyricPlayedGradient;
    std::function<void(bool)> onSimulateWordByWordLyrics;
    std::function<void(bool)> onInterludeIndicator;
    std::function<void(int)> onInterludeIndicatorStyle;
    std::function<void(bool)> onConvertTraditionalChinese;
    std::function<void(bool)> onDoubleLineLyrics;
    std::function<void(int, bool)> onLyricEffect;
    std::function<void(int)> onLyricAlignment;
    std::function<void(bool)> onSecondaryEnabled;
    std::function<void(bool)> onPreferRomanization; // true = 罗马音
    std::function<void(bool)> onAiServiceEnabled;
    std::function<void(bool)> onAiSecondaryEnabled;
    std::function<void()> onPickAiTranslationStyle;  // 弹出翻译版本下拉菜单
    std::function<void(bool)> onAiAlwaysTranslate;
    std::function<void(bool)> onAiTrackMatchEnabled;
    std::function<void(bool)> onAiSyllableTimingEnabled;
    std::function<void(bool)> onAiEasterEggsEnabled;
    std::function<void(bool)> onAiPetChoreographyEnabled;
    std::function<void(bool)> onAiPetRemarksEnabled;
    std::function<void(int)> onPetRemarkTone;
    std::function<void(int)> onPetRemarkFrequency;
    std::function<void()> onAddAiTrackMatchFirstPlayer;
    std::function<void(int)> onRemoveAiTrackMatchFirstPlayer;
    std::function<void()> onEditAiBaseUrl;
    std::function<void()> onPickAiModel; // 从接口拉取模型列表并弹出默认模型选择菜单
    std::function<void(int)> onPickAiFeatureModel; // 按 AiFeature 选择某功能的独立覆盖模型
    std::function<void()> onEditAiApiKey;
    std::function<void()> onTestAiConnection;
    std::function<void(bool)> onQqLocalLyricsEnabled;
    std::function<void(bool)> onQqLocalLyricsPersistOrder;
    std::function<void()> onPickQqLocalLyricsPath;
    std::function<void(bool)> onCustomLocalLyricsEnabled;
    std::function<void()> onPickCustomLocalLyricsPath;
    std::function<void(int)> onCustomLocalLyricsScope;
    std::function<void()> onAddCustomLocalLyricsPlayer;
    std::function<void(int)> onRemoveCustomLocalLyricsPlayer;
    std::function<void(bool)> onGenericSmtcEnabled;
    std::function<void(int)> onGenericSmtcFilterMode;
    std::function<void()> onAddGenericSmtcApp;
    std::function<void(int)> onRemoveGenericSmtcApp;
    std::function<void()> onAddPlaybackPriority;
    std::function<void(const std::wstring&)> onRemovePlaybackPriority;
    std::function<void(const std::wstring&, int)> onMovePlaybackPriority;
    std::function<void()> onAddPlayerOpenRule;
    std::function<void(int)> onRemovePlayerOpenRule;
    std::function<void(const std::wstring&, bool)> onPluginEnabled;
    std::function<void(const std::wstring&)> onInstallPlugin;
    std::function<void(const std::wstring&)> onUninstallPlugin;
};

// 设置窗口：左侧大类目录 + 右侧该类别的设置项（Windows 设置式布局）。
class SettingsDialog {
public:
    SettingsDialog();
    ~SettingsDialog();

    SettingsDialog(const SettingsDialog&) = delete;
    SettingsDialog& operator=(const SettingsDialog&) = delete;

    bool create(HINSTANCE inst, HWND parent, const SettingsState& state,
                SettingsActions actions);
    // 打开前同步最新状态快照；窗口关闭后销毁，下次打开重新创建
    void updateState(const SettingsState& state);
    void updateFontDescription(const std::wstring& description);
    void show();
    // 切到该设置所在页面，滚动到对应行并短暂高亮；与搜索结果跳转相同。
    void revealSetting(int id);
    void destroy();
    bool isOpen() const;
    HWND hwnd() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
