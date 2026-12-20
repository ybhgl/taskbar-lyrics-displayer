#pragma once

#include "monitor/battery/hid_types.h"

#include <memory>
#include <string>
#include <vector>

namespace system_monitor::battery_hid {

// 枚举当前在线 HID 设备并按 vendor:product:serial 分组为逻辑设备。
// 每次调用都会实际扫描 SetupAPI，供电池轮询线程周期调用。
std::vector<LogicalDevice> enumerateHidDevices();

enum class IoStatus { Data, Timeout, Error };

// 与 hidapi/node-hid 读取语义一致：设备未使用编号报文时 Windows 会在输入缓冲首字节填入
// 报文号 0x00，需要去掉后再交给各驱动与设备表解析器（它们均按去首字节后的帧编写）。
Bytes normalizeInputReport(Bytes frame);

// HID 句柄会话：按设备路径复用句柄，单线程（电池轮询线程）使用。
// 读超时经 CancelIoEx 取消并等待完成，避免遗留重叠 I/O；失败或拔插后自动丢弃句柄。
class HidSession {
public:
    HidSession();
    ~HidSession();
    HidSession(const HidSession&) = delete;
    HidSession& operator=(const HidSession&) = delete;

    // 确保句柄已打开并返回其代数（每次重新打开递增），对应 battery-hub session.acquire。
    unsigned long long acquire(const std::wstring& path);
    IoStatus read(const std::wstring& path, unsigned timeoutMs, Bytes& out);
    void readQueued(const std::wstring& path, std::vector<Bytes>& frames, size_t maxFrames = 64);
    bool write(const std::wstring& path, const Bytes& bytes);
    bool getFeature(const std::wstring& path, unsigned reportId, unsigned length, Bytes& out);
    bool sendFeature(const std::wstring& path, const Bytes& bytes);
    void drop(const std::wstring& path);
    void reset();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace system_monitor::battery_hid
