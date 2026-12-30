#pragma once
#include <windows.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <utility>
#include <vector>

// 设置与显示共同使用的值类型，不依赖窗口或渲染器。
inline constexpr wchar_t kDefaultUiFontFamily[] = L"Noto Sans SC";

enum class UiFontSource { Independent, FollowGeneral, Default };
enum class SecondaryLyricAvailability { Available, Loading, Unavailable };
enum class LyricFontStyle {
    Normal,
    Bold,
    Italic,
    BoldItalic,
};

// 用户可调字重（100-900）。加粗不再作为独立样式位，而是字重的 700 档；
// 旧配置的 Bold/BoldItalic 由 legacyFontStyleWeight 迁移。
inline constexpr int kDefaultFontWeight = 400;
inline constexpr int kMinimumFontWeight = 100;
inline constexpr int kMaximumFontWeight = 900;

inline constexpr int clampFontWeight(int weight) noexcept {
    return weight < kMinimumFontWeight ? kMinimumFontWeight
         : weight > kMaximumFontWeight ? kMaximumFontWeight
                                       : weight;
}

// 旧配置只有粗体二值，读入时换算成等效字重。
inline constexpr int legacyFontStyleWeight(LyricFontStyle style) noexcept {
    return style == LyricFontStyle::Bold || style == LyricFontStyle::BoldItalic ? 700
                                                                              : kDefaultFontWeight;
}

// 以常规字重为基准整体平移：正文 400 落到用户值，标题等 600 档保持同等相对强调。
inline constexpr int shiftFontWeight(int baseWeight, int configuredWeight) noexcept {
    return clampFontWeight(baseWeight + configuredWeight - kDefaultFontWeight);
}

// 内嵌模式的用户最大内容长度（DIP）。自动模式取任务栏最大空白区，手动模式取该值；
// 两者都会被实际空白区裁切，保证内容不覆盖任务栏图标。
inline constexpr int kEmbeddedMaxWidthDefault = 280;
inline constexpr int kEmbeddedMaxWidthMinimum = 160;
inline constexpr int kEmbeddedMaxWidthMaximum = 1200;

inline constexpr int clampEmbeddedMaxWidth(int width) noexcept {
    return width < kEmbeddedMaxWidthMinimum ? kEmbeddedMaxWidthMinimum
         : width > kEmbeddedMaxWidthMaximum ? kEmbeddedMaxWidthMaximum
                                            : width;
}

namespace fluent {
enum class ThemeMode {
    FollowSystem,
    FollowApp,
    Light,
    Dark,
};
}
enum class AlbumCoverEffect {
    Default,
    Vinyl,
    Glow,
    Stack,
    Progress,
};

// 切歌内容转场样式。横向滑入保持原默认行为；淡化、擦除和翻转由上一首画面过渡到新内容。
enum class SongTransitionStyle {
    Slide,
    Zoom,
    Crossfade,
    Wipe,
    CoverFlip,
};

// 长前奏与长间奏指示器表现样式；默认保持原有三点呼吸脉动。
enum class InterludeIndicatorStyle {
    Dots,
    CountdownBar,
    FloatingNotes,
    AudioPulse,
};

// 切歌弹窗与低电量提醒共用的停靠位置（按设置页 2 行 × 3 列顺序排列；默认中下）。
enum class ToastPosition {
    TopLeft = 0,
    TopCenter = 1,
    TopRight = 2,
    BottomLeft = 3,
    BottomCenter = 4,
    BottomRight = 5,
};

enum class LyricAlignment {
    Left,
    Center,
    Right,
};

// 歌曲信息显示的字段；默认显示歌名、歌手与专辑。
enum class SongInfoContent {
    Title,
    TitleArtist,
    TitleArtistAlbum,
};

// 歌曲信息位置：封面右侧的独立分栏，或叠放在歌词上方（竖向任务栏为歌词旁的一列）。
enum class SongInfoPosition {
    Column,
    AboveLyrics,
};

// 歌曲信息对齐：跟随歌词对齐，或单独选择左、中、右。
enum class SongInfoAlignment {
    FollowLyric,
    Left,
    Center,
    Right,
};

enum class HoverControlStyle {
    Inline,
    Popup,
};

// 内嵌播放控件的显示方式：鼠标悬浮时替换歌词，或常驻在歌曲信息与歌词之间。
enum class InlineControlDisplayMode {
    Hover,
    Always,
};

// 媒体卡片展开方式：悬浮停留片刻后展开，或点击歌词区域任意位置立即展开
enum class MediaPopupTrigger {
    Hover,
    Click,
};

enum class SpectrumStyle {
    Default,
    Bars,
    DreamyWave,
    Segmented,
    BottomBand,
};

// 任务栏歌词背景：无 / 封面模糊 / 纯色（跟随任务栏深浅色）；
// 画在最底层，可与播放进度背景、频谱背景波浪叠加
enum class TaskbarBackground {
    None,
    CoverBlur,
    Solid,
    AlbumGlow,
};

enum class TaskbarPlacementStatus {
    Unavailable,
    Safe,
    Compressed,
    Relocated,
    NoSpace,
    ForcedOverlap,
};

// 任务栏可用空白区内的停靠边：Start 对应横向左端/竖向上端，End 对应横向右端/竖向下端。
enum class TaskbarAnchorEdge {
    Start = 0,
    End = 1,
};

// 任务栏锚点规格：0 = 末区末端（通知区域左侧，默认）；1 = 首区起始端（任务栏最左侧）；
// 2 = 按归一化主轴比例与停靠边匹配任意中间空闲区域。
struct TaskbarAnchorSpec {
    int mode = 0;
    double ratio = 1.0;
    TaskbarAnchorEdge edge = TaskbarAnchorEdge::End;

    static constexpr TaskbarAnchorSpec outerEnd() { return {0, 1.0, TaskbarAnchorEdge::End}; }
    static constexpr TaskbarAnchorSpec outerStart() { return {1, 0.0, TaskbarAnchorEdge::Start}; }
    static constexpr TaskbarAnchorSpec relative(double anchorRatio, TaskbarAnchorEdge anchorEdge) {
        const double clamped =
            !(anchorRatio >= 0.0) ? 0.0 : (anchorRatio > 1.0 ? 1.0 : anchorRatio);
        return {2, clamped, anchorEdge};
    }

    bool operator==(const TaskbarAnchorSpec& other) const {
        if (mode != other.mode)
            return false;
        if (mode != 2)
            return true;
        if (edge != other.edge)
            return false;
        const double diff = ratio - other.ratio;
        return (diff < 0.0 ? -diff : diff) < 1e-4;
    }
};

// 提供给托盘/任务栏右键菜单的动态可用锚点描述。
struct TaskbarAnchorOption {
    TaskbarAnchorSpec spec;
    int spanIndex = 0;
    int spanCount = 1;
    bool spanHasBothEdges = false;
    bool vertical = false;
    bool active = false;

    bool operator==(const TaskbarAnchorOption&) const = default;
};

// 内嵌模式资源区所在端：Start 对应横向左侧/竖向顶部，End 对应横向右侧/竖向底部。
enum class ResourcePlacement {
    Start,
    End,
};

// 资源监视标签显示方式：文字名称、矢量图标，或常态隐藏（翻页或悬停时短暂提示名称）。
enum class ResourceLabelStyle {
    Text = 0,
    Icon = 1,
    Hidden = 2,
};

// 资源监视项标识与显示顺序。数组保存的是标识排列，而非各指标的开关状态。
enum class DockResourceMetric : int {
    Cpu = 0,
    Memory = 1,
    Upload = 2,
    Download = 3,
    Gpu = 4,
    CpuFrequency = 5,
    Disk = 6,
    Battery = 7,
};
inline constexpr size_t kDockResourceMetricCount = 8;
// 旧版本配置只有前 6 项监控指标，读取后按枚举顺序补齐新增项到末尾。
inline constexpr size_t kLegacyDockResourceMetricCount = 6;
using DockResourceOrder = std::array<int, kDockResourceMetricCount>;

inline DockResourceOrder defaultDockResourceOrder() { return {0, 1, 2, 3, 4, 5, 6, 7}; }

// 电池选项里“电脑本体电池”的固定标识；与具体 ACPI 实例 ID 解耦，跨设备/重启保持勾选。
inline constexpr wchar_t kSystemBatteryOptionId[] = L"__system_battery__";

// 外设电量轮询间隔（按设备选项 ID 设置，单位秒）：0 表示不轮询（仅由设备输入活动触发查询）。
inline constexpr int kDefaultBatteryPollSeconds = 60;
inline constexpr int kMinBatteryPollSeconds = 0;
inline constexpr int kMaxBatteryPollSeconds = 1200;

inline int clampBatteryPollSeconds(int seconds) {
    return std::clamp(seconds, kMinBatteryPollSeconds, kMaxBatteryPollSeconds);
}

inline int batteryPollSecondsFor(const std::map<std::wstring, int>& pollSeconds,
                                 const std::wstring& optionId) {
    const auto found = pollSeconds.find(optionId);
    return found == pollSeconds.end() ? kDefaultBatteryPollSeconds
                                      : clampBatteryPollSeconds(found->second);
}

inline std::vector<std::wstring> defaultResourceBatteries() {
    return {kSystemBatteryOptionId};
}

// 资源监视硬件选择（全局偏好）：GPU/网卡/磁盘空字符串表示自动，非空为稳定硬件 ID。
// 电池改为多选并支持排序：batteries 为已勾选的选项 ID（按显示顺序），
// batteryOrder 为电池菜单中全部已知选项的排列顺序（含未勾选的“电脑电池”）。
struct ResourceHardwareSelection {
    std::wstring gpu;
    std::wstring network;
    std::wstring disk;
    std::vector<std::wstring> batteries = defaultResourceBatteries();
    std::vector<std::wstring> batteryOrder = defaultResourceBatteries();
    // 按电池设备选项 ID 保存的外设电量轮询间隔（秒）：0=不轮询，缺省按 60 秒。
    std::map<std::wstring, int> batteryPollSeconds;
    bool operator==(const ResourceHardwareSelection&) const = default;
};

enum class ResourceHardwareKind {
    Gpu,
    Network,
    Disk,
    Battery,
};

struct ResourceHardwareOption {
    std::wstring id;
    std::wstring name;
    bool operator==(const ResourceHardwareOption&) const = default;
};

// 可供设置页选择的硬件目录，由采样器枚举后经宿主线程推送到主线程。
struct ResourceHardwareCatalog {
    std::vector<ResourceHardwareOption> gpus;
    std::vector<ResourceHardwareOption> networks;
    std::vector<ResourceHardwareOption> disks;
    std::vector<ResourceHardwareOption> batteries; // 首项固定为“电脑电池”，其后为当前连接的外设电池
    bool operator==(const ResourceHardwareCatalog&) const = default;
};

inline bool resourceSelectionContains(const std::vector<std::wstring>& ids,
                                      const std::wstring& id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

// 电池选择菜单/显示共用的选项顺序：先沿用已保存顺序，再补齐已勾选但目录暂缺的项，
// 最后追加新检测到的设备。目录始终包含“电脑电池”选项。
inline std::vector<ResourceHardwareOption> orderedBatteryOptions(
    const ResourceHardwareCatalog& catalog, const ResourceHardwareSelection& selection) {
    std::vector<ResourceHardwareOption> available;
    available.push_back({kSystemBatteryOptionId, L"电脑电池"});
    for (const auto& option : catalog.batteries) {
        if (option.id == kSystemBatteryOptionId)
            continue;
        available.push_back(option);
    }
    std::vector<ResourceHardwareOption> ordered;
    const auto appendById = [&](const std::wstring& id, bool allowMissing) {
        for (const auto& existing : ordered)
            if (existing.id == id)
                return;
        for (const auto& option : available) {
            if (option.id == id) {
                ordered.push_back(option);
                return;
            }
        }
        if (allowMissing && !id.empty())
            ordered.push_back({id, L"设备（未检测到）"});
    };
    for (const auto& id : selection.batteryOrder)
        appendById(id, false);
    for (const auto& id : selection.batteries)
        appendById(id, true);
    for (const auto& option : available)
        appendById(option.id, false);
    return ordered;
}

inline const wchar_t* resourceHardwareKindLabel(ResourceHardwareKind kind) {
    switch (kind) {
    case ResourceHardwareKind::Gpu:
        return L"GPU";
    case ResourceHardwareKind::Network:
        return L"网卡";
    case ResourceHardwareKind::Disk:
        return L"磁盘";
    case ResourceHardwareKind::Battery:
        return L"电池";
    }
    return L"";
}

inline bool isValidDockResourceOrder(const DockResourceOrder& order) {
    std::array<bool, kDockResourceMetricCount> seen{};
    for (int metric : order) {
        if (metric < 0 || metric >= static_cast<int>(kDockResourceMetricCount) ||
            seen[static_cast<size_t>(metric)])
            return false;
        seen[static_cast<size_t>(metric)] = true;
    }
    return true;
}

// 拖动排序：把 metric 从当前位置取出并插入到 targetIndex（0 起，越界自动收敛到首末位）。
inline DockResourceOrder movedDockResourceOrder(const DockResourceOrder& order, int metric,
                                                int targetIndex) {
    DockResourceOrder next = order;
    if (!isValidDockResourceOrder(next) || metric < 0 ||
        metric >= static_cast<int>(kDockResourceMetricCount))
        return defaultDockResourceOrder();
    const auto found = std::find(next.begin(), next.end(), metric);
    if (found == next.end())
        return next;
    const size_t current = static_cast<size_t>(found - next.begin());
    const size_t target = static_cast<size_t>(std::clamp(
        targetIndex, 0, static_cast<int>(kDockResourceMetricCount) - 1));
    if (target == current)
        return next;
    if (target < current)
        std::rotate(next.begin() + target, next.begin() + current, next.begin() + current + 1);
    else
        std::rotate(next.begin() + current, next.begin() + current + 1, next.begin() + target + 1);
    return next;
}

// 复用 Dock 资源区；所有监控项均可独立开关，按用户设定顺序紧凑排列。
struct DockResourceVisibility {
    bool embeddedEnabled = false;
    bool cpuUsage = true;
    bool memoryUsage = true;
    bool download = true;
    bool upload = true;
    bool gpuUsage = false;
    bool cpuFrequency = false;
    bool diskUsage = false;    // 磁盘利用率，默认关闭
    bool batteryUsage = false; // 电池电量，默认关闭
    bool smallFont = false; // 性能监测用小一号字，块与块之间更紧凑
    ResourceLabelStyle labelStyle = ResourceLabelStyle::Text;
    ResourcePlacement placement = ResourcePlacement::End; // 仅内嵌模式生效，Dock 固定在右侧
    DockResourceOrder order = defaultDockResourceOrder(); // 指标标识的显示顺序
    constexpr bool hasAnyMetric() const noexcept {
        return cpuUsage || memoryUsage || download || upload || gpuUsage || cpuFrequency ||
               diskUsage || batteryUsage;
    }
    constexpr bool hideLabels() const noexcept { return labelStyle == ResourceLabelStyle::Hidden; }
    constexpr bool iconLabels() const noexcept { return labelStyle == ResourceLabelStyle::Icon; }
    bool operator==(const DockResourceVisibility&) const = default;
};

// 任务栏内容动态背景；按作用范围覆盖实际显示的内容区域，不用于悬浮卡片。
enum class IdleQuoteBackground {
    None,
    FallingLeaves,
    TwinklingStars,
    BinaryRain,
    FloatingParticles,
};

// 作用范围：不启用 / 每日一言和资源监视 / 封面、歌曲信息、歌词和频谱 / 整体。
enum class IdleQuoteBackgroundScope {
    None,
    DailyQuote,
    Lyrics,
    All,
};

// 任务栏歌词的承载方式。嵌入模式只占用任务栏中的一段空闲区，沉浸模式
// 覆盖当前任务栏客户区，AppBar 作为独立顶栏/底栏保留桌面工作区，
// 悬浮模式脱离任务栏，以置顶窗口显示在当前显示器的工作区内。
enum class TaskbarViewMode {
    Embedded,
    Immersive,
    AppBar,
    Floating,
};

enum class AppBarEdge {
    Top,
    Bottom,
};

// 悬浮模式外观：透明歌词条只显示歌词；胶囊保留封面与歌曲信息；歌词面板滚动显示多行歌词，
// 可倾斜出空间感。三者都可自由拖动。新增样式只能追加在末尾，保持持久化取值不变。
enum class FloatingStyle {
    LyricBar,
    Capsule,
    LyricPanel,
};

// 歌词面板的行排列：平行上下排开，或绕同一圆心呈扇形展开、随播放像指针一样转动。
// 新增方式只能追加在末尾，保持持久化取值不变。
enum class FloatingPanelArrangement {
    Parallel,
    Fan,
};

// 悬浮模式的偏好。位置保存窗口中心相对工作区的比例，跨分辨率与 DPI 后仍能还原；
// 胶囊开启贴边自动折叠后，横向胶囊贴住顶部或底部、竖向胶囊贴住左侧或右侧时折叠。
// 锁定后窗口鼠标穿透，只能从托盘菜单或设置解除。
struct FloatingLayout {
    FloatingStyle style = FloatingStyle::LyricBar;
    bool capsuleVertical = false;
    double barCenterX = 0.5;
    double barCenterY = 0.86;
    double capsuleCenterX = 0.5;
    double capsuleCenterY = 0.04;
    int barScalePercent = 100;
    int barBackgroundOpacity = 0;
    // 透明歌词条第二行（翻译/罗马音与双行歌词的下一行）相对默认字号的百分比，歌词条高度随之增加。
    int barSecondaryScalePercent = 100;
    // 透明歌词条第二行沿用主行的光晕与描边。
    bool barSecondaryEffects = false;
    int capsuleBackgroundOpacity = 92;
    bool capsuleAutoHide = false;
    // 与任务栏深浅色相反：浅色背景改为深色、深色背景改为浅色，文字与歌词配色随之反转。
    bool invertBackground = false;
    bool topmost = true;
    bool ignoreFullscreenRenderMode = false;
    bool locked = false;
    double panelCenterX = 0.5;
    double panelCenterY = 0.5;
    int panelScalePercent = 100;
    int panelVisibleLines = 5;
    // 歌词面板倾斜角（度）：pitch 正值上沿后仰，yaw 正值右沿后退。
    int panelPitch = 0;
    int panelYaw = 0;
    int panelBackgroundOpacity = 0;
    // 歌词面板未锁定时，鼠标停在歌曲信息上改为显示内嵌播放控件；面板不展开媒体卡片。
    bool panelControls = false;
    FloatingPanelArrangement panelArrangement = FloatingPanelArrangement::Parallel;
    // 扇形弯曲程度（百分比）：越大圆心越近，相邻行转角越大。
    int panelFanCurvature = 50;
    // 歌词面板景深模糊：远离焦点行的上下歌词随距离递增模糊；强度为百分比（10~100）。
    bool panelDepthBlur = false;
    int panelDepthBlurStrength = 50;
    bool operator==(const FloatingLayout&) const = default;
};

inline constexpr int kFloatingBarScaleMin = 50;
inline constexpr int kFloatingBarScaleMax = 200;
inline constexpr int kFloatingBarSecondaryScaleMin = 100;
inline constexpr int kFloatingBarSecondaryScaleMax = 135;
inline constexpr int kFloatingPanelScaleMin = 60;
inline constexpr int kFloatingPanelScaleMax = 160;
inline constexpr int kFloatingPanelLinesMin = 3;
inline constexpr int kFloatingPanelLinesMax = 9;
inline constexpr int kFloatingPanelTiltMax = 30;
inline constexpr int kFloatingPanelFanCurvatureMin = 10;
inline constexpr int kFloatingPanelFanCurvatureMax = 100;
inline constexpr int kFloatingPanelDepthBlurMin = 10;
inline constexpr int kFloatingPanelDepthBlurMax = 100;

// 歌词面板倾斜预设：正视、左侧斜放、右侧斜放、仰视、俯视，设置页按此顺序展示。
struct FloatingPanelTiltPreset {
    int pitch = 0;
    int yaw = 0;
};
inline constexpr std::array<FloatingPanelTiltPreset, 5> kFloatingPanelTiltPresets{{
    {0, 0},
    {0, 24},
    {0, -24},
    {22, 0},
    {-22, 0},
}};

// 内嵌模式歌词区长度占默认值的百分比：横向调宽度，竖向调高度。只改变放置的最大长度，
// 避让、压缩下限与迁移规则不变；下限保证缩到最小时仍不低于原有的标准最小长度。
inline constexpr int kEmbeddedLengthPercentDefault = 100;
inline constexpr int kEmbeddedWidthPercentMin = 60;
inline constexpr int kEmbeddedWidthPercentMax = 200;
inline constexpr int kEmbeddedVerticalLengthPercentMin = 70;
inline constexpr int kEmbeddedVerticalLengthPercentMax = 150;

enum class RenderMode {
    Normal = 0,
    Low = 1,
    Stopped = 2,
    Minimal = 3,
};
enum class MediaPopupBackground {
    Solid = 0,
    Mica = 1,
    MicaAlt = 2,
    Acrylic = 3,
    AlbumGlow = 4,
};

// 动态凝光背景使用的专辑调色板，按封面面积从大到小排列。
using AlbumPalette = std::array<COLORREF, 4>;

// 正式展示的语义场景，由展示帧、任务栏宿主与绘制组件共同使用。
enum class DisplayScene {
    NoPlayback,
    Idle,
    Searching,
    Lyrics,
    Message,
    Spectrum,
};

struct LyricAppearance {
    COLORREF played = RGB(49, 194, 124);
    COLORREF unplayed = RGB(49, 194, 124);
    int unplayedAlphaPct = 45;
    COLORREF glowColor = RGB(49, 194, 124);
    COLORREF outlineColor = RGB(0, 0, 0);
    bool glowOn = false;
    bool outlineOn = false;
    // 辅助歌词（翻译/罗马音）颜色；未自定义时沿用主题弱化色。
    COLORREF secondaryColor = RGB(49, 194, 124);
    bool secondaryCustom = false;
};
