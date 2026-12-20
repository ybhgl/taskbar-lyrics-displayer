#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// 电池 HID 协议引擎公共类型。参考 battery-hub 的 hid 目录：设备表条目为数据 + 解析回调，
// 由 table_driver 的通用步骤执行器（exchange/feature/feature-input/noReply）驱动。
namespace system_monitor::battery_hid {

using Bytes = std::vector<unsigned char>;

struct HidChannel {
    std::wstring path;
    unsigned usagePage = 0;
    unsigned usage = 0; // 0 表示 Windows 未给出 usage（对应设备表 usage: null）
    int interfaceNumber = -1;
};

// Lightspeed 接收器下配对设备的信息（对应 battery-hub lightspeed.js childOf）。
struct HidReceiverInfo {
    int slot = 0;
    unsigned wpid = 0;
    int kind = 0;
};

struct LogicalDevice {
    std::wstring id; // 十进制 "vid:pid:serial"
    unsigned vendorId = 0;
    unsigned productId = 0;
    std::wstring product;
    std::wstring manufacturer;
    std::wstring serial;
    std::wstring savedAs; // 卡片 id（vendor:product:serial），用于 tenths 接收器判定
    std::vector<HidChannel> channels;
    std::optional<HidReceiverInfo> receiver; // 由接收器展开得到的子设备
    bool expanded = false;                   // 接收器父设备（已展开）
    std::wstring deviceType;                 // 接收器子设备类型：keyboard / mouse
};

enum class ReadStatus { Ok, Offline, NotAnswering, Unsupported, Error };

struct BatteryReadResult {
    ReadStatus status = ReadStatus::NotAnswering;
    double capacity = -1.0; // 0-100，<0 未知
    std::optional<bool> charging;
    int voltageMv = -1;
    std::wstring detail;
};

// 设备表步骤累积读取结果（对应 JS runSteps 的 reading 对象）。
struct TableReading {
    bool offline = false;
    bool failed = false;
    std::wstring error;
    bool hasCapacity = false;
    double capacity = 0.0;
    bool hasCharging = false;
    bool charging = false;
    bool hasVoltage = false;
    double voltageMv = 0.0;
    // 跨步骤附加状态（对应以下划线开头的键，如 _nuphyMode）。
    std::map<std::string, double> state;

    double stateValue(const std::string& key, double fallback = 0.0) const {
        const auto it = state.find(key);
        return it == state.end() ? fallback : it->second;
    }
};

// 解析回调：f 为收到的报告（含报告 ID 字节）。返回 true 表示接受本帧（可能仅写入部分字段，
// offline=true 表示接收器答复设备已关机），返回 false 表示忽略继续等待。failed=true 表示
// 协议明确失败（对应 JS 抛错），执行器会立即中止。
using TableParse = std::function<bool(const Bytes&, unsigned productId, const TableReading& sofar,
                                      TableReading& out)>;

enum class StepVia { Exchange, Feature, FeatureInput, NoReply };

struct TableStep {
    Bytes request;
    // 动态请求（对应 request 为函数）：返回 false 表示本步跳过（request 为 null）。
    std::function<bool(const TableReading&, Bytes&)> requestFn;
    TableParse parse;
    StepVia via = StepVia::Exchange;
    int reportId = -1;
    int length = 0;
    int wait = 50;
    int tries = 4;
    int timeoutMs = 1500;
    bool hasReportIds = false;
    std::vector<int> reportIds;
};

struct ChannelRule {
    int usagePage = -1; // -1 未指定
    int usage = -1;     // -1 未指定；-2 匹配 Windows 未给出 usage 的集合
    int interfaceNumber = -1;
    std::wstring pathPattern; // ECMAScript 正则（忽略大小写），空为不限制
};

struct TableEntry {
    std::wstring name;
    std::wstring family;
    std::wstring kind; // mouse / keyboard / headset / controller / ...
    unsigned vendorId = 0;
    std::vector<unsigned> productIds;
    std::wstring productPatternSource; // 产品名正则（忽略大小写）
    bool wired = false;
    std::vector<ChannelRule> channels;
    bool hasChannelRules = false;
    std::vector<TableStep> steps;
    std::vector<TableStep> fallbackSteps;
    bool hasFallback = false;
    bool fallbackOnRefusal = false;
    bool hasWake = false;
    std::vector<ChannelRule> wakeChannels;
    Bytes wakeRequest;
    int wakeWaitMs = 200;
};

// ---- 通用数值与字节辅助（对应 exchange.js） ----

inline Bytes pad(std::initializer_list<int> bytes, size_t length) {
    Bytes out;
    out.reserve(std::max(length, bytes.size()));
    for (int value : bytes)
        out.push_back(static_cast<unsigned char>(value & 0xff));
    if (out.size() < length)
        out.resize(length, 0);
    return out;
}

inline Bytes pad(const Bytes& bytes, size_t length) {
    Bytes out = bytes;
    if (out.size() < length)
        out.resize(length, 0);
    return out;
}

inline Bytes concat(std::initializer_list<int> bytes) {
    Bytes out;
    out.reserve(bytes.size());
    for (int value : bytes)
        out.push_back(static_cast<unsigned char>(value & 0xff));
    return out;
}

inline double clampPercent(double value) { return std::min(100.0, std::max(0.0, value)); }

// 把 raw 线性映射到 0-100 并四舍五入（对应 scale(value,min,max)）。
inline double scaleValue(double value, double min, double max) {
    return std::round(std::min(100.0, std::max(0.0, (value - min) * 100.0 / (max - min))));
}

using VoltagePoint = std::pair<int, int>; // {mV, percent}

// 锂电池电压到电量：在给定曲线点之间线性插值（点按 mV 从高到低排列）。
inline double fromVoltage(int mv, const std::vector<VoltagePoint>& points) {
    if (points.empty())
        return 0.0;
    if (mv >= points.front().first)
        return points.front().second;
    for (size_t i = 1; i < points.size(); ++i) {
        const auto& [v, p] = points[i];
        if (mv >= v) {
            const auto& [hiV, hiP] = points[i - 1];
            return std::round(p + static_cast<double>(mv - v) * (hiP - p) / (hiV - v));
        }
    }
    return 0.0;
}

// ---- 解析回调常用返回助手（在 table_dsl 中使用） ----

inline bool acceptEmpty(TableReading&) { return true; }
inline bool acceptOffline(TableReading& out) {
    out.offline = true;
    return true;
}
inline bool acceptCapacity(TableReading& out, double capacity) {
    out.hasCapacity = true;
    out.capacity = capacity;
    return true;
}
inline bool acceptBattery(TableReading& out, double capacity, bool charging) {
    out.hasCapacity = true;
    out.capacity = capacity;
    out.hasCharging = true;
    out.charging = charging;
    return true;
}
inline bool acceptCharging(TableReading& out, bool charging) {
    out.hasCharging = true;
    out.charging = charging;
    return true;
}
inline bool acceptVoltage(TableReading& out, double millivolts) {
    out.hasVoltage = true;
    out.voltageMv = millivolts;
    return true;
}
inline bool acceptFailed(TableReading& out, const wchar_t* message) {
    out.failed = true;
    out.error = message;
    return true;
}

inline TableStep ex(Bytes request, TableParse parse, int timeoutMs = 1500) {
    TableStep step;
    step.request = std::move(request);
    step.parse = std::move(parse);
    step.timeoutMs = timeoutMs;
    return step;
}
inline TableStep ex(std::initializer_list<int> request, TableParse parse, int timeoutMs = 1500) {
    return ex(concat(request), std::move(parse), timeoutMs);
}
inline TableStep exPad(std::initializer_list<int> request, size_t length, TableParse parse,
                       int timeoutMs = 1500) {
    return ex(pad(request, length), std::move(parse), timeoutMs);
}
inline TableStep exFn(std::function<bool(const TableReading&, Bytes&)> requestFn, TableParse parse,
                      int timeoutMs = 1500) {
    TableStep step;
    step.requestFn = std::move(requestFn);
    step.parse = std::move(parse);
    step.timeoutMs = timeoutMs;
    return step;
}
inline TableStep feat(Bytes request, int reportId, int length, int wait, int tries,
                      TableParse parse) {
    TableStep step;
    step.via = StepVia::Feature;
    step.request = std::move(request);
    step.reportId = reportId;
    step.length = length;
    step.wait = wait;
    step.tries = tries;
    step.parse = std::move(parse);
    step.timeoutMs = 1500;
    return step;
}
inline TableStep featIn(Bytes request, TableParse parse, int timeoutMs = 1500) {
    TableStep step;
    step.via = StepVia::FeatureInput;
    step.request = std::move(request);
    step.parse = std::move(parse);
    step.timeoutMs = timeoutMs;
    return step;
}
inline TableStep silent(Bytes request, int wait, TableParse parse) {
    TableStep step;
    step.via = StepVia::NoReply;
    step.request = std::move(request);
    step.wait = wait;
    step.parse = std::move(parse);
    return step;
}
inline TableStep withReportIds(TableStep step, std::initializer_list<int> ids, int timeoutMs = 1500) {
    step.hasReportIds = true;
    step.reportIds.assign(ids.begin(), ids.end());
    step.timeoutMs = timeoutMs;
    return step;
}

inline ChannelRule ch(int usagePage = -1, int usage = -1, int interfaceNumber = -1,
                      const wchar_t* pathPattern = L"") {
    ChannelRule rule;
    rule.usagePage = usagePage;
    rule.usage = usage;
    rule.interfaceNumber = interfaceNumber;
    rule.pathPattern = pathPattern ? pathPattern : L"";
    return rule;
}

// 便于表条目书写的构造器。
struct TableBuilder {
    TableEntry entry;

    TableBuilder(const wchar_t* name, const wchar_t* kind, unsigned vendorId,
                 std::initializer_list<unsigned> productIds) {
        entry.name = name ? name : L"";
        entry.kind = kind ? kind : L"";
        entry.vendorId = vendorId;
        entry.productIds.assign(productIds.begin(), productIds.end());
    }
    TableBuilder(const wchar_t* name, const wchar_t* kind, unsigned vendorId,
                 std::vector<unsigned> productIds) {
        entry.name = name ? name : L"";
        entry.kind = kind ? kind : L"";
        entry.vendorId = vendorId;
        entry.productIds = std::move(productIds);
    }
    TableBuilder& family(const wchar_t* value) {
        entry.family = value ? value : L"";
        return *this;
    }
    TableBuilder& wired(bool value = true) {
        entry.wired = value;
        return *this;
    }
    TableBuilder& product(const wchar_t* regexSource) {
        entry.productPatternSource = regexSource ? regexSource : L"";
        return *this;
    }
    TableBuilder& chan(std::initializer_list<ChannelRule> rules) {
        entry.channels.assign(rules.begin(), rules.end());
        entry.hasChannelRules = true;
        return *this;
    }
    TableBuilder& steps(std::initializer_list<TableStep> value) {
        entry.steps.assign(value.begin(), value.end());
        return *this;
    }
    TableBuilder& steps(std::vector<TableStep> value) {
        entry.steps = std::move(value);
        return *this;
    }
    TableBuilder& fallback(std::initializer_list<TableStep> value, bool onRefusal = false) {
        entry.fallbackSteps.assign(value.begin(), value.end());
        entry.hasFallback = true;
        entry.fallbackOnRefusal = onRefusal;
        return *this;
    }
    TableBuilder& wake(Bytes request, const wchar_t* pathPattern, int waitMs = 200) {
        entry.hasWake = true;
        entry.wakeRequest = std::move(request);
        entry.wakeChannels = {ch(-1, -1, -1, pathPattern)};
        entry.wakeWaitMs = waitMs;
        return *this;
    }
    operator TableEntry() { return std::move(entry); }
};

} // namespace system_monitor::battery_hid
