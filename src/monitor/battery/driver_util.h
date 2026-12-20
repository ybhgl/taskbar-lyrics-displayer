#pragma once

#include "monitor/battery/hid_io.h"
#include "monitor/battery/hid_types.h"

#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// 专用协议驱动公共工具：同步化 battery-hub 驱动里的 session.js / exchange.js 语义。
// 错误以 DriverError 抛出，上层按 kind / message 映射为 BatteryReadResult。
namespace system_monitor::battery_hid {

enum class DriverErrorKind {
    Timeout,      // 等待设备响应超时
    CannotWrite,  // 写输出/特性报告被拒绝（对应 JS "cannot write"）
    CannotRead,   // 读取失败（对应 JS "could not read"）
    CannotOpen,   // 无法打开设备路径（对应 JS "cannot open"）
    Offline,      // 设备明确离线（消息以 " is off" 结尾）
    Unsupported,  // 设备不受支持
    Other,
};

class DriverError : public std::runtime_error {
public:
    DriverError(DriverErrorKind errorKind, const std::string& message)
        : std::runtime_error(message), kind_(errorKind) {}
    DriverErrorKind kind() const noexcept { return kind_; }

private:
    DriverErrorKind kind_;
};

inline bool errorIsTimeout(const DriverError& error) {
    return error.kind() == DriverErrorKind::Timeout;
}
inline bool errorIsRefused(const DriverError& error) {
    return error.kind() == DriverErrorKind::CannotWrite;
}
inline bool errorIsReadFailure(const DriverError& error) {
    return error.kind() == DriverErrorKind::CannotRead ||
           error.kind() == DriverErrorKind::CannotOpen;
}
inline bool errorMessageEndsWith(const DriverError& error, std::string_view suffix) {
    const std::string_view text(error.what());
    return text.size() >= suffix.size() &&
           text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}
inline bool errorIsOff(const DriverError& error) { return errorMessageEndsWith(error, " is off"); }

[[noreturn]] void failDriver(DriverErrorKind kind, const std::string& message);

void sleepDriverMs(int milliseconds);
long long driverNowMs();
long long unixNowSeconds();

// 与 HidSession 对接：失败时按 battery-hub session.js 的语义抛错。
void writeOrFail(HidSession& session, const std::wstring& path, const Bytes& bytes);
void sendFeatureOrFail(HidSession& session, const std::wstring& path, const Bytes& bytes);
Bytes getFeatureOrFail(HidSession& session, const std::wstring& path, unsigned reportId,
                       unsigned length);
void readQueuedOrFail(HidSession& session, const std::wstring& path, std::vector<Bytes>& frames);
// 返回空表示超时；读错误抛 CannotRead。
Bytes readOrFail(HidSession& session, const std::wstring& path, unsigned timeoutMs);
// 只丢弃当前排队帧，不关心结果。
void drainInput(HidSession& session, const std::wstring& path);

// 对应 exchange.js：清掉旧帧后发送输出报告并轮询，直到 parse 接受；超时抛 Timeout。
template <typename T, typename Parse>
T exchangeRead(HidSession& session, const std::wstring& path, const Bytes& request, Parse&& parse,
               int timeoutMs = 1500) {
    drainInput(session, path);
    writeOrFail(session, path, request);
    const long long deadline = driverNowMs() + timeoutMs;
    while (driverNowMs() < deadline) {
        Bytes frame = readOrFail(session, path, 100);
        if (frame.empty())
            continue;
        std::optional<T> value = parse(frame);
        if (value)
            return std::move(*value);
    }
    failDriver(DriverErrorKind::Timeout, "timeout waiting for battery response");
}

// 数值/字节辅助（对应 exchange.js 的 scale / fromVoltage 已在 hid_types.h）。
std::string hexKey(unsigned vendorId, unsigned productId); // "vvvv:pppp" 小写十六进制

// 对应 PowerShell 辅助脚本的原生实现。
// HidD_SetOutputReport（USB 控制传输），不经过 WriteFile。
bool setOutputReportNative(const std::wstring& path, const Bytes& report);
// HidD_GetInputReport，失败返回 false。
bool getInputReportNative(const std::wstring& path, unsigned reportId, unsigned size, Bytes& out);
// 以只读权限打开集合并读取 listenMs 内到达的输入报告（对应 listen-input.ps1）。
std::vector<Bytes> listenReadOnly(const std::wstring& path, int listenMs);
// 写一个输出报告后反复以 HidD_GetInputReport 轮询输入报告（对应 input-report.ps1）。
// 打开或写入失败返回 false；成功则把收到的非空输入报告放进 reports。
bool inputReportExchange(const std::wstring& path, const Bytes& request, unsigned size,
                         unsigned inputReportId, int listenMs, std::vector<Bytes>& reports);

// 串口交换（对应 serial-exchange.ps1）：按 VID/PID 找到 COM 口，逐条发送请求帧并收集应答字节。
enum class SerialResult { Ok, NoPort, Busy, Error };
struct SerialConfig {
    std::wstring vendorHex;   // 4 位十六进制大写，如 L"373B"
    std::wstring productHex;  // 同上
    int baud = 9600;
    int frameLength = 64;
    int timeoutMs = 800;
    Bytes replyPrefix;        // 非空时按前缀匹配结束；空时按 64 字节帧回显前两字节判定
    int replyLength = 64;
    bool dtr = false;
};
SerialResult serialExchange(const SerialConfig& config, const std::vector<Bytes>& requests,
                            std::vector<Bytes>& responses);

} // namespace system_monitor::battery_hid
