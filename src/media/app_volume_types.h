#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// 音量请求共用的递增版本：多个窗口和显示线程共用，防止旧请求或旧回写覆盖新操作。
inline uint64_t nextAppVolumeRevision() {
    static std::atomic<uint64_t> revision{0};
    return revision.fetch_add(1, std::memory_order_relaxed) + 1;
}

// 当前音乐应用的独立音量状态；请求版本仅用于运行期回写，不保存到配置。
struct AppVolumeState {
    bool available = false;
    int percent = 0; // 0-100
    bool muted = false;
    uint64_t requestRevision = 0;
};

struct AppVolumeRequest {
    int percent = 0;
    uint64_t revision = 0;

    static AppVolumeRequest create(int percent) {
        return {percent, nextAppVolumeRevision()};
    }
};

// 当前音乐应用以外、正在使用默认输出设备的应用（按应用分组，同一应用的多个会话合为一项）。
struct OtherAppVolume {
    std::wstring key; // 分组键：打包应用为包族名，桌面应用为可执行文件完整路径
    std::wstring name;
    std::shared_ptr<const std::vector<uint8_t>> iconPixels; // 预乘 BGRA
    unsigned iconWidth = 0;
    unsigned iconHeight = 0;
    bool active = false; // 当前正在发声
    int percent = 0;     // 0-100
    bool muted = false;
    uint64_t requestRevision = 0;

    bool operator==(const OtherAppVolume&) const = default;
};

// 音量面板中“其他应用”的运行期快照；enabled 对应设置项，关闭时 apps 为空。
struct AudioMixerState {
    bool enabled = false;
    std::vector<OtherAppVolume> apps;

    bool operator==(const AudioMixerState&) const = default;
};

// 调整其他应用的音量或静音；percent 与 muted 一并写入该应用的全部会话。
struct OtherAppVolumeRequest {
    std::wstring key;
    int percent = 0;
    bool muted = false;
    uint64_t revision = 0;

    static OtherAppVolumeRequest create(std::wstring key, int percent, bool muted) {
        return {std::move(key), percent, muted, nextAppVolumeRevision()};
    }
};
