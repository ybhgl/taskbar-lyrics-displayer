#pragma once

#include "media/audio_target.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

// 单个应用的独立音量控制（对应音量合成器中该应用的一格，不影响系统主音量）。
// 通过 WASAPI 音频会话枚举匹配目标进程，读写其 ISimpleAudioVolume。
// 开启 setTrackOthers 后同时维护默认输出设备上其他应用的会话（排除系统声音与本进程），
// 按应用分组读写，供音量面板的“其他应用”使用。
// 所有方法必须在同一线程（UI 线程）调用；ChangedCallback 在 COM 工作线程触发，
// 调用方需自行转发到 UI 线程。
class AppVolumeController {
public:
    using ChangedCallback = std::function<void()>; // 音量/静音/会话可用性可能已变化

    // 其他应用的一组会话（同一包族或同一可执行文件）。
    struct OtherSessionGroup {
        std::wstring key;         // 分组键，与 setOtherVolume 对应
        std::wstring exePath;     // 可执行文件完整路径，无法读取时为空
        std::wstring displayName; // 会话自报的展示名，可能为空
        bool active = false;
        int percent = 0;
        bool muted = false;
    };

    AppVolumeController();
    ~AppVolumeController();

    AppVolumeController(const AppVolumeController&) = delete;
    AppVolumeController& operator=(const AppVolumeController&) = delete;

    // 目标音频会话匹配条件（桌面进程文件名与可选的 UWP/MSIX PackageFamilyName）。空目标表示不可控。
    void setTarget(AudioSessionTarget target);
    // 目标进程可执行文件名列表（如 QQMusic.exe；网易云为 cloudmusic.exe + NeteaseBridge.exe）。
    void setTargetProcessNames(std::vector<std::wstring> processNames);
    void setChangedCallback(ChangedCallback cb);
    // 是否维护其他应用的会话；关闭时只跟踪目标应用。
    void setTrackOthers(bool on);

    // 无匹配会话时返回 false；percent 为 0-100。
    bool query(int& percent, bool& muted);
    // 设置音量（0-100）并解除静音；无匹配会话返回 false。
    bool setVolumePercent(int percent);
    bool setMuted(bool muted);

    // 其他应用按首次出现顺序返回；未开启 setTrackOthers 时为空。
    std::vector<OtherSessionGroup> queryOthers();
    // 设置某个其他应用全部会话的音量（0-100）与静音；无匹配会话返回 false。
    bool setOtherVolume(const std::wstring& key, int percent, bool muted);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
