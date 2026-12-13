#pragma once

#include <windows.h>
#include <d2d1_1.h>
#include <wrl/client.h>

namespace taskbar_detail {

/// 呼吸光晕只随播放时长推进相位，暂停时停在当前亮度；叠放卡片只在切歌后前移一次。
class CoverEffectAnimation {
public:
    /// 返回本次是否推进了换卡动作（含收尾帧），供宿主补一帧。
    bool advance(ULONGLONG now, bool playing, bool glowAnimated);
    void startShuffle(ULONGLONG now);
    void stopShuffle();
    bool shuffling() const { return shuffleStartMs_ != 0; }
    float glowLevel() const;
    float shuffleProgress() const { return shuffleProgress_; }

private:
    float glowPhase_ = 0.0f;
    ULONGLONG tickMs_ = 0;
    ULONGLONG shuffleStartMs_ = 0;
    float shuffleProgress_ = 1.0f;
};

/// 叠放卡片在原封面槽内的几何：cards[0] 为承载封面的前卡，其余为后方色卡。
struct CoverStackLayout {
    D2D1_RECT_F cards[3]{};
    float alpha[3]{};
    float frontSize = 0.0f;
    float frontOpacity = 1.0f;
};

CoverStackLayout coverStackLayout(float coverX, float coverY, float coverSize, float progress);

/// 管理呼吸光晕、叠放卡片与进度环的绘制资源；封面位图与裁剪仍由宿主绘制。
class TaskbarCoverEffectRenderer {
public:
    void createBrushes(ID2D1DeviceContext* rt);
    void releaseResources();

    void drawGlow(ID2D1DeviceContext* rt, const D2D1_RECT_F& cover, float radius, float level,
                  COLORREF color, bool lightTheme) const;
    void drawStackBackCards(ID2D1DeviceContext* rt, const CoverStackLayout& layout, float radius,
                            COLORREF color, bool lightTheme) const;
    /// 进度环沿封面外侧圆角方形描边，从顶部中点顺时针推进；只用于显示。
    void drawProgressRing(ID2D1DeviceContext* rt, const D2D1_RECT_F& cover, float radius,
                          float fraction, float dpiScale, COLORREF color, bool lightTheme);
    /// 每次 render 开始时调用；本帧未画进度环时不再据其请求重绘。
    void beginFrame() { progressRingDrawn_ = false; }
    /// 上一帧画过进度环且当前进度已推进至少半个物理像素。
    bool progressRingOutdated(float fraction) const;

private:
    bool rebuildProgressRing(ID2D1DeviceContext* rt, const D2D1_RECT_F& ring, float radius,
                             float fraction);

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush_;
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> ringStroke_;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> ringPath_;
    D2D1_RECT_F ringRect_{};
    float ringRadius_ = 0.0f;
    float ringFraction_ = -1.0f;
    float ringPerimeterPx_ = 0.0f;
    bool progressRingDrawn_ = false;
};

} // namespace taskbar_detail
