#pragma once

#include "ui/fluent_dialog_surface.h"
#include "ui/font_sizes.h"
#include "ui/settings_icons.h"

#include <windows.h>

#include <functional>
#include <span>
#include <string>

// 设置窗口与各对话框共用的 Fluent 外观：控件动效时钟、开关与分段选择、按钮表面、
// 自绘标题栏。只负责外观和窗口框架，不读取或保存任何应用配置。
namespace fluent {

inline constexpr UINT kHoverFadeMs = 110;
inline constexpr UINT kToggleMotionMs = 167;
inline constexpr UINT kSegmentMotionMs = 200;

D2D1_COLOR_F mixColor(D2D1_COLOR_F from, D2D1_COLOR_F to, float amount);
bool clientAnimationsEnabled();
float easeOutCubic(float progress);

// ---- 控件绘制 ----

// on 为滑块位置（0 关、1 开），hover 为悬停强度（0~1）。
void drawToggleSwitch(FluentDialogSurface::Painter& painter, const D2D1_RECT_F& rect, float on,
                      bool enabled, float hover, bool focused);

// Win11 Fluent 风格圆角复选框（只绘制方框与对勾；标签文字由调用方按行宽排布）。
void drawCheckBox(FluentDialogSurface::Painter& painter, const D2D1_RECT_F& boxRect, bool checked,
                  bool enabled, float hover, bool pressed, bool focused);

struct SegmentedState {
    int selected = -1;
    // 选中胶囊的位置，以选项序号为单位；小于 0 时停在 selected。
    float position = -1.0f;
    int pressed = -1;
    bool enabled = true;
    bool focused = false;
};

// 分段选择器第 index 个选项的完整命中区域。
D2D1_RECT_F segmentedOptionRect(const D2D1_RECT_F& track, size_t count, size_t index);
// 中性底轨上一块抬起的选中胶囊，胶囊下沿的短条使用强调色。
void drawSegmented(FluentDialogSurface::Painter& painter, const D2D1_RECT_F& track,
                   std::span<const std::wstring> options, const SegmentedState& state,
                   const std::function<float(int)>& hover,
                   const std::function<bool(int)>& optionEnabled = {});

// 普通或强调色按钮的底面、描边与焦点框；返回按钮文字应使用的颜色。
D2D1_COLOR_F drawButtonFace(FluentDialogSurface::Painter& painter, const D2D1_RECT_F& rect,
                            bool accent, bool enabled, float hover, bool pressed, bool focused);

// 强调色圆角色块加线性图标；图标颜色随强调色明暗取黑或白。
void drawIconTile(FluentDialogSurface::Painter& painter, settings_icon::Kind icon,
                  const D2D1_RECT_F& rect, float radius, float iconSize, float strokeWidth);

// ---- 控件动效 ----

// 悬停淡入淡出、开关滑块与分段选择滑块共用的帧时钟；系统关闭动画效果时直接到达终态。
// 动效只影响绘制，不改变命中测试和控件状态。
class ControlMotion {
public:
    explicit ControlMotion(UINT_PTR timerId) : timerId_(timerId) {}
    ControlMotion(const ControlMotion&) = delete;
    ControlMotion& operator=(const ControlMotion&) = delete;

    void attach(HWND hwnd, std::function<void()> invalidate);
    int hoverId() const { return hoverId_; }
    int hoverOption() const { return hoverOption_; }
    // 新目标淡入、旧目标从当前强度淡出；快速移回旧目标时从剩余强度继续。
    void setHover(int id, int option = -1);
    float hover(int id, int option = -1) const;
    // 开关状态改变后调用，from 为改变前的滑块位置。
    void beginToggle(int id, float from);
    float togglePosition(int id, bool checked) const;
    // 分段选择改变前调用，from 为当前胶囊位置。
    void beginSegment(int id, float from, int to);
    float segmentPosition(int id, int selected) const;
    // 属于本时钟的 WM_TIMER 返回 true。
    bool onTimer(WPARAM timer);
    void stop();

private:
    bool running() const;
    void startTimer();
    float hoverAmount() const;
    float leaveAmount() const;

    UINT_PTR timerId_ = 0;
    HWND hwnd_ = nullptr;
    std::function<void()> invalidate_;
    bool timerRunning_ = false;
    int hoverId_ = 0;
    int hoverOption_ = -1;
    ULONGLONG hoverStartMs_ = 0;
    int leaveId_ = 0;
    int leaveOption_ = -1;
    float leaveFrom_ = 0.0f;
    ULONGLONG leaveStartMs_ = 0;
    int toggleId_ = 0;
    float toggleFrom_ = 0.0f;
    ULONGLONG toggleStartMs_ = 0;
    int segmentId_ = 0;
    int segmentTo_ = -1;
    float segmentFrom_ = 0.0f;
    ULONGLONG segmentStartMs_ = 0;
};

// ---- 自绘标题栏 ----

// 启用 Mica 时把系统标题栏并入客户区：去掉 WS_SYSMENU 使 DWM 不再绘制标题栏按钮，
// 窗口图标、名称与最小化、最大化、关闭按钮由窗口绘制，标题栏右键与 Alt+空格补齐窗口菜单。
// 窗口过程须先把消息交给 handle()，返回 true 时直接返回 result。
class CaptionBar {
public:
    static constexpr float kHeight = 48.0f;
    static constexpr float kButtonWidth = 46.0f;
    // 标题栏下沿到内容的间距；与系统标题栏加页边距的总高度相当。
    static constexpr float kContentGap = 8.0f;
    using InteractiveFn = std::function<bool(float xDip, float yDip)>;

    CaptionBar() = default;
    CaptionBar(const CaptionBar&) = delete;
    CaptionBar& operator=(const CaptionBar&) = delete;

    // style 为窗口创建时的样式，决定显示哪些按钮；interactive 返回标题栏范围内
    // 由窗口自绘、需要响应鼠标的区域，这些区域不作为拖动区域。
    void attach(HWND hwnd, FluentDialogSurface& surface, DWORD style, DWORD exStyle,
                InteractiveFn interactive);
    // 标题栏左侧的窗口图标与名称，与窗口创建时的标题保持一致。
    void setTitle(settings_icon::Kind icon, std::wstring text);
    // 自定义标题栏只在 Mica 生效时启用；状态改变时改写样式并重算非客户区。
    void update(bool backdrop);
    bool active() const { return active_; }
    bool windowActive() const { return windowActive_; }
    float buttonsLeft() const;
    // 内容区顶边：启用时位于标题栏下方，未启用时使用 fallback（系统标题栏下的页边距）。
    float contentTop(float fallback) const { return active_ ? kHeight + kContentGap : fallback; }
    // 隐藏系统标题栏后客户区多出原标题栏高度，按实际最小客户区换算最小宽高比。
    float minClientAspectRatio(float minClientWidthDip, float minClientHeightDip) const;
    bool handle(UINT msg, WPARAM wp, LPARAM lp, LRESULT& result);
    // titleRight 为标题文字的右边界，小于等于 0 时延伸到标题栏按钮左侧。
    void paint(FluentDialogSurface::Painter& painter, float titleRight = 0.0f);

private:
    enum class Button { Minimize, Maximize, Close };
    static constexpr UINT_PTR kTimerId = 0x4C01;

    int buttonCount() const;
    Button buttonAt(int index) const;
    D2D1_RECT_F buttonRect(int index) const;
    int buttonForHit(WPARAM hit) const;
    LRESULT hitTest(WPARAM wp, LPARAM lp) const;
    void invalidateButtons() const;
    void run(Button button) const;
    void showSystemMenu(POINT screenPoint) const;
    void clearPointer();
    float clientWidthDip() const;

    HWND hwnd_ = nullptr;
    FluentDialogSurface* surface_ = nullptr;
    InteractiveFn interactive_;
    settings_icon::Kind titleIcon_ = settings_icon::Kind::None;
    std::wstring titleText_;
    DWORD style_ = 0;
    DWORD exStyle_ = 0;
    bool hasMinimize_ = false;
    bool hasMaximize_ = false;
    bool active_ = false;
    bool windowActive_ = true;
    int pressed_ = -1;
    ControlMotion motion_{kTimerId};
};

} // namespace fluent
