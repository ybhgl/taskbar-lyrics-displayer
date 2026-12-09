#pragma once

#include <windows.h>

#include <functional>
#include <memory>
#include <string>

// 新手引导展示所需的只读状态，由 App 在播放会话或设置变化时重新推送。
struct OnboardingState {
    std::wstring playerName; // 已识别的播放器；空表示当前没有媒体会话
    std::wstring trackTitle;
    bool genericSmtcEnabled = false;
    int taskbarViewMode = 0; // 0 内嵌 1 沉浸 2 Dock 3 悬浮
    bool hasTaskbar = true;
    bool verticalTaskbar = false;
    std::wstring monitorLabel; // 多显示器时为当前配置的显示器，单显示器为空

    bool operator==(const OnboardingState&) const = default;
};

// 引导中的操作全部交给 App 执行，窗口不保存配置。
struct OnboardingActions {
    std::function<void(bool)> onGenericSmtcEnabled;
    std::function<void(int)> onTaskbarViewMode;
    std::function<void(int)> onPreset;
    std::function<void()> onOpenDocs;
    std::function<void()> onOpenSettings;
};

// 四步新手引导：识别播放器、选择展示模式、选择预设、使用提示。
class OnboardingDialog {
public:
    OnboardingDialog();
    ~OnboardingDialog();

    OnboardingDialog(const OnboardingDialog&) = delete;
    OnboardingDialog& operator=(const OnboardingDialog&) = delete;

    bool create(HINSTANCE inst, HWND parent, const OnboardingState& state,
                OnboardingActions actions);
    void show();
    void updateState(const OnboardingState& state);
    bool isOpen() const;
    HWND hwnd() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
