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

/// 管理呼吸光晕与叠放卡片的画刷；封面位图与裁剪仍由宿主绘制。
class TaskbarCoverEffectRenderer {
public:
    void createBrushes(ID2D1DeviceContext* rt);
    void releaseResources();

    void drawGlow(ID2D1DeviceContext* rt, const D2D1_RECT_F& cover, float radius, float level,
                  COLORREF color, bool lightTheme) const;
    void drawStackBackCards(ID2D1DeviceContext* rt, const CoverStackLayout& layout, float radius,
                            COLORREF color, bool lightTheme) const;

private:
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush_;
};

} // namespace taskbar_detail
