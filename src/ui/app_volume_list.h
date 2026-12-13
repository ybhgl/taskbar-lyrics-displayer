#pragma once

#include "media/app_volume_types.h"

#include <cstddef>
#include <optional>
#include <vector>

// 音量面板“其他应用”行的展示状态，任务栏音量浮窗与媒体卡片各持有一份。
// 合并宿主按值推送的快照，本地未被确认的请求优先于旧回写；冻结期间（指针停留或拖动）
// 保持行顺序与行数，只更新已有行的数值，会话消失的行置为不可用，解冻后按最新快照重排。
class AppVolumeList {
public:
    struct Row {
        OtherAppVolume app;
        uint64_t localRevision = 0; // 本行最近一次本地请求或已接收回写的版本
        bool present = true;        // 冻结期间对应应用已不在快照中时为 false
    };

    // 返回展示内容是否变化。
    bool apply(const AudioMixerState& state);
    bool setFrozen(bool frozen);
    // 解除冻结并按最新快照重排（窗口隐藏或面板关闭时）。
    void reset();

    bool enabled() const { return latest_.enabled; }
    bool frozen() const { return frozen_; }
    bool empty() const { return rows_.empty(); }
    const std::vector<Row>& rows() const { return rows_; }

    // 本地即时更新并生成请求；行不可用或数值未变时返回空。
    std::optional<OtherAppVolumeRequest> setPercent(std::size_t index, int percent);
    std::optional<OtherAppVolumeRequest> toggleMuted(std::size_t index);

private:
    bool rebuild();

    AudioMixerState latest_;
    std::vector<Row> rows_;
    bool frozen_ = false;
};
