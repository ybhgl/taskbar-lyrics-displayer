#pragma once

#include <memory>
#include <string>

#include <windows.h>

// 伴听宠物的说话气泡：独立的非激活置顶小窗，带指向宠物的尾巴。只负责绘制、定位与淡入淡出，
// 说什么、何时说由宿主决定；悬停时不消失，点击立即收起。由任务栏宿主线程创建和使用。
class PetBubble {
public:
    PetBubble();
    ~PetBubble();

    PetBubble(const PetBubble&) = delete;
    PetBubble& operator=(const PetBubble&) = delete;

    bool create(HINSTANCE inst);
    void destroy();

    // anchor 为宠物所在的屏幕像素矩形；气泡放在其上方，上方放不下时放到下方，尾巴指向矩形中心。
    // 气泡已显示时原地换成新内容，不重复入场动画。
    void show(const std::wstring& text, const RECT& anchor, UINT dpi, bool animate,
              UINT durationMs);
    void hide(bool animate);
    bool isVisible() const;
    void resetRenderDevice();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
