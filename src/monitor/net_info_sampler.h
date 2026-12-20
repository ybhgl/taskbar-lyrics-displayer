#pragma once

#include <cstdint>
#include <memory>
#include <string>

namespace system_monitor {

// 网卡连接详情：由独立轮询线程在后台采集，不阻塞主采样线程。
// Wi-Fi 详情（SSID/标准/频段/信道宽度）仅在打开网络详情时按需查询并缓存，
// 避免空闲轮询触发定位指示。公网 IP 与公网延迟受“公网探测”开关控制（默认关闭）。
struct NetworkConnectionInfo {
    std::wstring adapterId;
    bool available = false;
    std::wstring connectionType; // “WLAN” / “有线” / “其他”
    bool wifi = false;
    std::wstring ssid;
    std::wstring wifiStandard;
    std::wstring wifiBand;
    std::wstring wifiChannelWidth;
    uint64_t linkRxBitsPerSecond = 0;
    uint64_t linkTxBitsPerSecond = 0;
    std::wstring ipv6;
    std::wstring gateway;
    long long gatewayRttMs = -1;
    std::wstring publicIp;
    long long publicRttMs = -1;
    bool publicProbeEnabled = false;
};

class NetInfoSampler {
public:
    NetInfoSampler();
    ~NetInfoSampler();

    NetInfoSampler(const NetInfoSampler&) = delete;
    NetInfoSampler& operator=(const NetInfoSampler&) = delete;

    void start();
    void stop();
    void setAdapter(const std::wstring& adapterId);
    void setPublicProbeEnabled(bool enabled);
    void requestWifiDetails();
    NetworkConnectionInfo latest() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace system_monitor
