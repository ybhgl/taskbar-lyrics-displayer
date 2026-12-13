#pragma once
#include "graphics/composition_renderer.h"
#include "model/display_types.h"

#include <d2d1.h>
#include <windows.h>

#include <optional>

namespace taskbar_detail {
// 淡化、擦除、封面翻转切歌转场：绘制新帧前保存上一帧画面，Present 前作为合成覆盖层
// 盖在新内容上，到时后先提交一帧带封面的根内容再撤层。只拥有覆盖层运行阶段、时长与
// 封面翻转区域；渲染器由宿主按次借入，封面内容、调用时机与重绘请求仍由宿主负责。
class SongOverlayTransition {
public:
    struct FlipCover {
        D2D1_RECT_F rect{}; // 窗口坐标（DIP）
        float radius = 0.0f;
    };

    bool active() const { return state_.has_value(); }
    bool pendingInstall() const { return state_ && !state_->installed; }
    // 封面翻转期间根内容不画封面，改为 recordCover 记录位置，由入场翻转层承载新封面。
    bool hidesCover() const { return state_ && state_->hideCover && !state_->finishing; }

    // 绘制新一帧之前调用；样式不使用旧画面或截取失败时返回 false，本次切歌直接替换内容。
    bool prepare(CompositionRenderer& renderer, SongTransitionStyle style);
    void recordCover(const D2D1_RECT_F& rect, float radius);
    // 待挂载且记录了封面时返回入场翻转层需要绘制的封面区域。
    std::optional<FlipCover> flipCover() const;
    // 新帧绘制完成、Present 之前挂载覆盖层；flipInReady 表示入场翻转层已绘制成功。
    // 返回 true 表示本帧省略了封面且不再翻转，宿主需要补画一帧。
    bool install(CompositionRenderer& renderer, bool vertical, float scale, bool flipInReady,
                 ULONGLONG now);
    // 每次 Present 成功后调用，确认收尾帧已经上屏。
    void onPresented();
    // 帧定时器推进；返回 true 表示宿主需要请求一帧（提交收尾帧或撤层后的画面）。
    bool advance(CompositionRenderer& renderer, ULONGLONG now);
    // 撤下覆盖层，随宿主下一次 Present 生效；返回 true 表示封面曾被省略，需要补画一帧。
    bool clear(CompositionRenderer& renderer);
    // 设备链已释放时只丢弃运行状态。
    void discard() { state_.reset(); }

private:
    struct State {
        SongTransitionStyle style = SongTransitionStyle::Crossfade;
        float durationMs = 0.0f;
        ULONGLONG startMs = 0;
        bool installed = false;
        bool hideCover = false;
        bool coverRecorded = false;
        D2D1_RECT_F cover{};
        float coverRadius = 0.0f;
        bool finishing = false;
        bool finishPresented = false;
    };
    std::optional<State> state_;
};
} // namespace taskbar_detail
