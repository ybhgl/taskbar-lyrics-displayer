#pragma once

#include <map>
#include <string>
#include <vector>

namespace system_monitor::battery_hid {

// 对不提供硬件充电标志的设备，用近期电量趋势推断是否在充电
// （移植 battery-hub poller.js 的 inferCharging）。
// 规则：30 分钟窗口内上涨至少 2 个点且未回落视为充电；超过 20 分钟静默或单步跳变超过 5 个点
// （粗粒度 5 的倍数电平除外）会清空历史，避免把唤醒/重连恢复误判为充电。
class ChargingTrend {
public:
    static constexpr long long kWindowMs = 30 * 60 * 1000;
    static constexpr long long kGapMs = 20 * 60 * 1000;
    static constexpr int kMaxStep = 5;
    static constexpr int kMinRise = 2;

    bool infer(const std::wstring& id, int capacity, long long nowMs);
    void clear(const std::wstring& id);
    void clearAll();

private:
    struct Reading {
        int capacity = 0;
        long long at = 0;
    };
    std::map<std::wstring, std::vector<Reading>> trend_;
};

} // namespace system_monitor::battery_hid
