#pragma once

#include "idle/idle_types.h"
#include "lyric/ai_secondary_types.h"
#include "media/generic_smtc_filter.h"
#include "model/battery_alert.h"
#include "model/display_types.h"
#include <nlohmann/json_fwd.hpp>
#include <cstdint>
#include <string>
#include <vector>

struct MonitorTaskbarSettings {
    std::wstring deviceName;
    bool enabled = true;
    TaskbarViewMode viewMode = TaskbarViewMode::Embedded;
    int taskbarPosition = 0;
    double taskbarAnchorRatio = 1.0;
    TaskbarAnchorEdge taskbarAnchorEdge = TaskbarAnchorEdge::End;
    AppBarEdge appBarEdge = AppBarEdge::Top;
    FloatingLayout floating;
    // 横向与竖向分别保存，任务栏方向变化时互不覆盖。
    int embeddedWidthPercent = kEmbeddedLengthPercentDefault;
    int embeddedVerticalLengthPercent = kEmbeddedLengthPercentDefault;
    int immersiveBackgroundBlur = 88;
    int dockBackgroundBlur = 88;
    int immersiveBackgroundAdjustment = 0;
    int dockBackgroundAdjustment = 0;
    bool embeddedResourceMonitor = false;
    bool dockResourceCpuUsage = true;
    bool dockResourceMemoryUsage = true;
    bool dockResourceGpuUsage = false;
    bool dockResourceDownload = true;
    bool dockResourceUpload = true;
    bool dockResourceCpuFrequency = false;
    bool dockResourceDiskUsage = false;
    bool dockResourceBatteryUsage = false;
    bool dockResourceSmallFont = false;
    ResourceLabelStyle dockResourceLabelStyle = ResourceLabelStyle::Text;
    ResourcePlacement dockResourcePlacement = ResourcePlacement::End;
    DockResourceOrder dockResourceOrder = defaultDockResourceOrder();

    constexpr bool hasAnyResourceMetric() const noexcept {
        return dockResourceCpuUsage || dockResourceMemoryUsage || dockResourceDownload ||
               dockResourceUpload || dockResourceGpuUsage || dockResourceCpuFrequency ||
               dockResourceDiskUsage || dockResourceBatteryUsage;
    }
    TaskbarAnchorSpec anchor() const;
    void setAnchor(const TaskbarAnchorSpec& value);
    bool operator==(const MonitorTaskbarSettings&) const = default;
};

// 仅包含持久化的偏好与内容缓存；异步请求、窗口和播放状态不属于配置。
struct AppSettings {
    int frameRate_ = 1;
    // 软件光栅（WARP）后端：常驻内存更低，代价是光栅化落到 CPU。
    bool softwareRenderEnabled_ = false;
    bool fullscreenRenderModeEnabled_ = false;
    RenderMode fullscreenRenderMode_ = RenderMode::Stopped;
    std::wstring fullscreenRenderModeMonitorId_ = L"all";
    // 字体状态（作为字体选择器的记忆源）。hasUserFont_ 为 false 时各宿主使用各自的默认字体。
    bool hasUserFont_ = false;
    std::wstring fontFamily_ = kDefaultUiFontFamily; // 与普通窗口默认字体族一致
    float fontSize_ = 16.0f;
    LyricFontStyle fontStyle_ = LyricFontStyle::Normal;
    int fontWeight_ = kDefaultFontWeight; // 100-900，仅表达字重；斜体仍由 fontStyle_ 表达
    UiFontSource uiFontSource_ = UiFontSource::Independent;
    std::wstring uiFontFamily_ = kDefaultUiFontFamily;
    LyricFontStyle uiFontStyle_ = LyricFontStyle::Normal;
    bool lyricAppearanceGlobal_ = false;
    LyricAppearance lightLyricAppearance_;
    LyricAppearance darkLyricAppearance_;
    bool hasGlobalLyricAppearance_ = false;
    LyricAppearance globalLyricAppearance_;
    bool idleTextEnabled_ = true;
    IdleTextMode idleTextMode_ = IdleTextMode::DailyQuote;
    bool quickStartEnabled_ = true;
    bool idleAppNamesVisible_ = true;
    std::wstring idleCustomWelcome_;
    IdleQuoteSource idleQuoteSource_ = IdleQuoteSource::Hitokoto;
    IdleQuoteRefreshInterval idleQuoteRefreshInterval_ = IdleQuoteRefreshInterval::Daily;
    IdleQuoteBackground idleQuoteBackground_ = IdleQuoteBackground::None;
    IdleQuoteBackgroundScope idleQuoteBackgroundScope_ = IdleQuoteBackgroundScope::DailyQuote;
    std::wstring jinrishiciToken_;
    bool tickTickEnabled_ = false;
    std::vector<IdleAppInfo> idleApps_;
    std::string idleQuoteCacheSource_;
    std::string idleQuoteCachePeriod_;
    std::wstring idleQuoteCacheText_;
    std::wstring idleQuoteCacheOrigin_;
    std::wstring idleQuoteCacheUuid_;
    int holidayCalendarYear_ = 0;
    int64_t holidayCalendarUpdatedAt_ = 0;
    std::vector<HolidayDayInfo> holidayCalendar_;
    int taskbarPosition_ = 0;
    double taskbarAnchorRatio_ = 1.0;
    TaskbarAnchorEdge taskbarAnchorEdge_ = TaskbarAnchorEdge::End;
    TaskbarViewMode taskbarViewMode_ = TaskbarViewMode::Embedded;
    bool songTransitionEnabled_ = true;
    SongTransitionStyle songTransitionStyle_ = SongTransitionStyle::Slide;
    std::wstring taskbarMonitorId_;
    AppBarEdge appBarEdge_ = AppBarEdge::Top;
    int immersiveBackgroundBlur_ = 88;
    int dockBackgroundBlur_ = 88;
    int immersiveBackgroundAdjustment_ = 0;
    int dockBackgroundAdjustment_ = 0;
    bool embeddedResourceMonitor_ = false;
    // 内嵌模式内容长度：自动取任务栏最大空白区；关闭后使用 embeddedMaxWidth_（DIP）。
    bool embeddedAutoWidth_ = true;
    int embeddedMaxWidth_ = kEmbeddedMaxWidthDefault;
    bool dockResourceCpuUsage_ = true;
    bool dockResourceMemoryUsage_ = true;
    bool dockResourceGpuUsage_ = false;
    bool dockResourceDownload_ = true;
    bool dockResourceUpload_ = true;
    bool dockResourceCpuFrequency_ = false;
    bool dockResourceDiskUsage_ = false;    // 磁盘利用率，默认关闭
    bool dockResourceBatteryUsage_ = false; // 电池电量，默认关闭
    bool dockResourceSmallFont_ = false; // 性能监测小字模式
    ResourceLabelStyle dockResourceLabelStyle_ = ResourceLabelStyle::Text; // 性能监测标签样式：文字/图标/隐藏
    ResourcePlacement dockResourcePlacement_ = ResourcePlacement::End; // 仅内嵌模式生效
    DockResourceOrder dockResourceOrder_ = defaultDockResourceOrder(); // 指标显示顺序
    // 资源监视硬件选择：空串自动，否则为稳定硬件 ID；全局保存。
    ResourceHardwareSelection resourceHardwareSelection_;
    bool resourcePublicNetworkProbe_ = false; // 公网 IP 与公网延迟探测，默认关闭（会产生对外请求）
    bool taskbarContextMenuEnabled_ = true;
    bool petVisible_ = false; // 伴听宠物：沉浸、Dock 与内嵌任务栏，默认关闭（本分支偏好）
    bool petEmbeddedVisible_ = false; // 内嵌模式任务栏歌词最右侧的伴听宠物，需同时开启 petVisible_
    bool hoverPlaybackControls_ = true;
    HoverControlStyle hoverControlStyle_ = HoverControlStyle::Inline;
    InlineControlDisplayMode inlineControlDisplayMode_ = InlineControlDisplayMode::Hover;
    bool showOtherAppVolumes_ = false; // 音量浮窗与媒体卡片音量面板同时列出其他正在播放的应用
    MediaPopupTrigger floatingCardTrigger_ = MediaPopupTrigger::Hover;
    MediaPopupBackground floatingCardBackground_ = MediaPopupBackground::Solid;
    bool floatingCardBackgroundColorCustomized_ = false;
    COLORREF floatingCardBackgroundColor_ = RGB(255, 255, 255);
    bool floatingCardFollowAlbum_ = false;
    bool floatingCardAutoTextContrast_ = true;
    bool floatingCardLyricPanel_ = false; // 媒体卡片控制行显示歌词面板按钮
    bool songToastEnabled_ = false;
    int songToastDurationSec_ = 4;
    bool songToastSkipFullscreen_ = true; // 前台有全屏应用时不弹出
    ToastPosition songToastPosition_ = ToastPosition::BottomCenter;
    bool songToastFollowMouseMonitor_ = false;
    // 低电量提醒：独立于切歌弹窗的显示偏好，按设备保存阈值与是否启用。
    bool batteryAlertEnabled_ = false;
    int batteryAlertDurationSec_ = 4;
    bool batteryAlertSkipFullscreen_ = true; // 前台有全屏应用时不弹出
    ToastPosition batteryAlertPosition_ = ToastPosition::BottomCenter;
    bool batteryAlertFollowMouseMonitor_ = false;
    std::vector<battery_alert::DeviceRule> batteryAlertDevices_;
    bool songToastInteractive_ = false; // false 鼠标穿透（默认），true 允许悬停暂停与切歌控制
    fluent::ThemeMode taskbarThemeMode_ = fluent::ThemeMode::FollowSystem;
    fluent::ThemeMode windowThemeMode_ = fluent::ThemeMode::FollowApp;
    bool spectrumOn_ = false;
    SpectrumStyle spectrumStyle_ = SpectrumStyle::Default;
    COLORREF spectrumColor_ = RGB(49, 194, 124);
    bool spectrumCustomColor_ = false;
    bool spectrumFollowAlbum_ = false;
    bool spectrumGradient_ = false;
    uint32_t spectrumEffects_ = 0;
    bool spectrumBackground_ = false;
    int spectrumOpacity_ = 40;
    bool progressBackground_ = false;
    int progressBackgroundOpacity_ = 25;
    int taskbarBackground_ = 0;
    int coverBackgroundOpacity_ = 60;
    bool autoCheckOnStartup_ = true; // 自动检查更新（涵盖启动后与运行期间）
    bool useGiteeUpdateSource_ = false;
    bool useSystemUpdateNotification_ = false;
    int64_t updateLastCheckUnixSec_ = 0;
    std::string updateGithubEtag_;
    std::wstring updateGithubEtagVersion_;
    std::string updateGiteeEtag_;
    std::wstring updateGiteeEtagVersion_;
    std::wstring skippedUpdateVersion_;
    bool lyricFollowAlbum_ = false;
    bool secondaryLyricEnabled_ = true;
    bool preferRomanization_ = false;
    // AI 辅助服务总开关：关闭时停用全部 AI 功能，保留服务配置和各功能开关。
    bool aiServiceEnabled_ = true;
    bool aiSecondaryEnabled_ = false;
    bool aiAlwaysTranslate_ = false; // 自动获取的歌词默认使用 AI 翻译（设置版本）
    bool aiTrackMatchEnabled_ = false; // 常规匹配失败后由 AI 识别歌名再检索
    bool aiSyllableTimingEnabled_ = false; // 逐行歌词模拟逐字时由 AI 估算音节数
    bool aiEasterEggsEnabled_ = false;     // 由 AI 结合歌词语境判定歌词彩蛋
    bool aiPetChoreographyEnabled_ = false; // 由 AI 分析歌曲情绪编排伴听宠物的动作
    bool aiPetRemarksEnabled_ = false;      // 由 AI 生成伴听宠物的歌曲评论
    int petRemarkTone_ = 0;      // 0 随机，1~5 依次为温柔、俏皮、毒舌、文艺、中二
    int petRemarkFrequency_ = 1; // 0 少、1 适中、2 多
    std::vector<GenericSmtcAppRule> aiTrackMatchFirstPlayers_; // 每首歌先由 AI 识别歌名的播放器
    AiTranslationStyle aiTranslationStyle_ = AiTranslationStyle::Standard;
    std::wstring aiBaseUrl_;
    std::wstring aiModel_;
    // 按功能区分模型的可选覆盖；为空时跟随默认模型 aiModel_。
    std::wstring aiSecondaryModel_;
    std::wstring aiSyllableTimingModel_;
    std::wstring aiEasterEggsModel_;
    std::wstring aiPetChoreographyModel_;
    std::wstring aiPetRemarksModel_;
    std::wstring aiTrackMatchModel_;
    bool doubleLineLyricsEnabled_ = false;
    uint32_t lyricEffects_ = 0;
    bool lyricPlayedGradient_ = false;
    bool simulateWordByWordLyrics_ = false;
    bool interludeIndicator_ = false; // 长前奏与长间奏期间显示进唱指示器
    InterludeIndicatorStyle interludeIndicatorStyle_ = InterludeIndicatorStyle::Dots;
    bool convertTraditionalChinese_ = false; // 歌曲信息与歌词的繁体字转为简体显示
    LyricAlignment lyricAlignment_ = LyricAlignment::Left;
    LyricAlignment idleQuoteAlignment_ = LyricAlignment::Left;
    bool songInfoVisible_ = true;
    SongInfoContent songInfoContent_ = SongInfoContent::TitleArtistAlbum;
    SongInfoPosition songInfoPosition_ = SongInfoPosition::Column;
    SongInfoAlignment songInfoAlignment_ = SongInfoAlignment::Center;
    bool albumCoverVisible_ = true;
    // 双击资源监视区域启动指定应用（默认关闭）。
    bool resourceDoubleClickLaunch_ = false;
    std::wstring resourceLaunchApp_;
    bool platformIconVisible_ = false;
    // 暂停时隐藏的内容，仅内嵌模式生效
    bool pauseHideLyrics_ = false;
    bool pauseHideCover_ = false;
    bool pauseHideSongInfo_ = false;
    AlbumCoverEffect albumCoverEffect_ = AlbumCoverEffect::Default;
    bool qqLocalLyricsEnabled_ = false;
    bool qqLocalLyricsPersistOrder_ = false;
    std::wstring qqLocalLyricsPath_;
    bool customLocalLyricsEnabled_ = false;
    std::wstring customLocalLyricsPath_;
    CustomLocalLyricsScope customLocalLyricsScope_ = CustomLocalLyricsScope::All;
    std::vector<GenericSmtcAppRule> customLocalLyricsPlayers_;
    bool genericSmtcEnabled_ = false;
    GenericSmtcFilterMode genericSmtcFilterMode_ = GenericSmtcFilterMode::All;
    std::vector<GenericSmtcAppRule> genericSmtcAllowList_;
    std::vector<GenericSmtcAppRule> genericSmtcBlockList_;
    std::vector<std::wstring> highPriorityPlaybackSources_; // 按播放优先级由高到低保存。
    bool playbackLatestFirstOverride_ = false; // 用户主动选择最新优先时保存。
    // 点击专辑封面时改为运行指定程序的播放器，未命中时按默认方式打开播放器。
    std::vector<PlayerOpenRule> playerOpenRules_;
    // 酷狗进度插件的启用偏好；是否已安装以插件文件为准，不保存。
    bool kugouTimelinePluginEnabled_ = false;
    // 播放酷狗音乐时的插件提示各只发出一次：未安装时提示安装，已安装但关闭时提示开启。
    bool kugouPluginInstallPrompted_ = false;
    bool kugouPluginEnablePrompted_ = false;
    std::wstring logDirectory_;
    int logRetentionDays_ = 30;
    // 大类缓存容量上限（单位 MB，0 表示不限制）；内部按各桶权重与文件数护栏自动分配。
    int mediaCacheLimitMb_ = 100;
    int aiCacheLimitMb_ = 50;
    // 按显示器设备名保存的展示模式与模式专属效果；空时沿用上方全局字段向后兼容。
    std::vector<MonitorTaskbarSettings> monitorTaskbarSettings_;

    bool usesCustomPlaybackOrder() const noexcept {
        return !playbackLatestFirstOverride_ && !highPriorityPlaybackSources_.empty();
    }

    const std::wstring& aiModelOverride(AiFeature feature) const;
    std::wstring& aiModelOverrideMutable(AiFeature feature);
    const std::wstring& effectiveAiModel(AiFeature feature) const;

    // 保留既有字段读取规则及主题初始化顺序；迁移标志在部分字段异常时仍保留。
    TaskbarAnchorSpec taskbarAnchor() const;
    void setTaskbarAnchor(const TaskbarAnchorSpec& anchor);
    MonitorTaskbarSettings defaultMonitorTaskbarSettings(const std::wstring& deviceName,
                                                         bool primary) const;
    MonitorTaskbarSettings monitorTaskbarSettingsFor(const std::wstring& deviceName,
                                                     bool primary) const;
    MonitorTaskbarSettings& ensureMonitorTaskbarSettings(const std::wstring& deviceName,
                                                         bool primary);
    void syncLegacyTaskbarFieldsFromMonitor(const MonitorTaskbarSettings& profile);
    void readJson(const nlohmann::json& document, bool hasTickTickToken,
                  bool& migrateLegacyLogDirectory);
    nlohmann::json toJson() const;
};
