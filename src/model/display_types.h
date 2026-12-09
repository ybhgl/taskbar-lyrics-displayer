#pragma once
#include <windows.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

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
};

enum class LyricAlignment {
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

// 资源监视项标识与显示顺序。数组保存的是标识排列，而非各指标的开关状态。
enum class DockResourceMetric : int {
    Cpu = 0,
    Memory = 1,
    Upload = 2,
    Download = 3,
    Gpu = 4,
    CpuFrequency = 5,
};
inline constexpr size_t kDockResourceMetricCount = 6;
using DockResourceOrder = std::array<int, kDockResourceMetricCount>;

inline DockResourceOrder defaultDockResourceOrder() { return {0, 1, 2, 3, 4, 5}; }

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
    bool smallFont = false; // 性能监测用小一号字，块与块之间更紧凑
    bool hideLabels = false; // 隐藏指标标签，常态仅显示数值，翻页或悬停时短暂提示
    ResourcePlacement placement = ResourcePlacement::End; // 仅内嵌模式生效，Dock 固定在右侧
    DockResourceOrder order = defaultDockResourceOrder(); // 指标标识的显示顺序
    constexpr bool hasAnyMetric() const noexcept {
        return cpuUsage || memoryUsage || download || upload || gpuUsage || cpuFrequency;
    }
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

// 悬浮模式外观：透明歌词条只显示歌词；胶囊保留封面与歌曲信息。两者都可自由拖动。
enum class FloatingStyle {
    LyricBar,
    Capsule,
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
    int capsuleBackgroundOpacity = 92;
    bool capsuleAutoHide = false;
    // 与任务栏深浅色相反：浅色背景改为深色、深色背景改为浅色，文字与歌词配色随之反转。
    bool invertBackground = false;
    bool topmost = true;
    bool ignoreFullscreenRenderMode = false;
    bool locked = false;
    bool operator==(const FloatingLayout&) const = default;
};

inline constexpr int kFloatingBarScaleMin = 50;
inline constexpr int kFloatingBarScaleMax = 200;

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
    Solid,
    Frosted,
};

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
};
