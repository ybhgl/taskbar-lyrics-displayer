#include "monitor/battery/table_driver.h"

#include "monitor/battery/device_table.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <thread>

namespace system_monitor::battery_hid {
namespace {

using Clock = std::chrono::steady_clock;

void sleepMs(int milliseconds) {
    if (milliseconds > 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
}

enum class TableFail { None, Timeout, Refused, Offline, Failed };

struct Failure {
    TableFail kind = TableFail::None;
    std::wstring message;
};

enum class ParseOutcome { Reject, Accept, Failed };

void mergePart(TableReading& target, const TableReading& part) {
    if (part.hasCapacity) {
        target.hasCapacity = true;
        target.capacity = part.capacity;
    }
    if (part.hasCharging) {
        target.hasCharging = true;
        target.charging = part.charging;
    }
    if (part.hasVoltage) {
        target.hasVoltage = true;
        target.voltageMv = part.voltageMv;
    }
    for (const auto& [key, value] : part.state)
        target.state[key] = value;
}

ParseOutcome parseFrame(const TableParse& parse, const Bytes& frame, unsigned productId,
                        const TableReading& sofar, TableReading& part, Failure& failure) {
    part = TableReading{};
    if (!parse(frame, productId, sofar, part))
        return ParseOutcome::Reject;
    if (part.failed) {
        failure.kind = TableFail::Failed;
        failure.message = part.error.empty() ? L"device rejected the request" : part.error;
        return ParseOutcome::Failed;
    }
    return ParseOutcome::Accept;
}

struct ResolvedRequest {
    bool skip = false;
    bool has = false;
    Bytes bytes;
};

ResolvedRequest resolveRequest(const TableStep& step, const TableReading& sofar) {
    ResolvedRequest resolved;
    if (step.requestFn) {
        if (!step.requestFn(sofar, resolved.bytes)) {
            resolved.skip = true;
            return resolved;
        }
        resolved.has = true;
        return resolved;
    }
    resolved.bytes = step.request;
    resolved.has = !resolved.bytes.empty();
    return resolved;
}

// 默认步骤：写输出报告后轮询输入报告，按 100ms 分片直到超时或解析接受。
bool exchangeFrame(HidSession& session, const HidChannel& channel, const Bytes& request,
                   const TableParse& parse, unsigned productId, const TableReading& sofar,
                   TableReading& part, int timeoutMs, Failure& failure) {
    std::vector<Bytes> stale;
    session.readQueued(channel.path, stale);
    if (!session.write(channel.path, request)) {
        failure = {TableFail::Refused, L"Cannot write to hid device"};
        return false;
    }
    const auto deadline = Clock::now() + std::chrono::milliseconds(std::max(timeoutMs, 1));
    while (Clock::now() < deadline) {
        Bytes frame;
        const IoStatus status = session.read(channel.path, 100, frame);
        if (status == IoStatus::Error) {
            failure = {TableFail::Failed, L"could not read device"};
            return false;
        }
        if (status != IoStatus::Data)
            continue;
        const ParseOutcome outcome = parseFrame(parse, frame, productId, sofar, part, failure);
        if (outcome == ParseOutcome::Accept)
            return true;
        if (outcome == ParseOutcome::Failed)
            return false;
    }
    failure = {TableFail::Timeout, L"timeout waiting for battery response"};
    return false;
}

// via: 'feature' 发送特性报告后按 reportId 读取特性报告，尝试 tries 次。
bool featureRead(HidSession& session, const HidChannel& channel, const TableStep& step,
                 const ResolvedRequest& request, const TableParse& parse, unsigned productId,
                 const TableReading& sofar, TableReading& part, Failure& failure) {
    if (request.has && !session.sendFeature(channel.path, request.bytes)) {
        failure = {TableFail::Refused, L"Cannot write to hid device"};
        return false;
    }
    unsigned length = static_cast<unsigned>(std::max(step.length, 65));
    const unsigned reportId = static_cast<unsigned>(std::max(step.reportId, 0));
    for (int attempt = 0; attempt < std::max(step.tries, 1); ++attempt) {
        sleepMs(step.wait);
        Bytes frame;
        bool got = session.getFeature(channel.path, reportId, length, frame);
        if (!got) {
            if (step.length > 0 && length != static_cast<unsigned>(step.length)) {
                length = static_cast<unsigned>(step.length);
                if (request.has) {
                    Bytes again = request.bytes;
                    if (step.requestFn && step.requestFn(sofar, again)) {
                        // 动态请求每次重发重新生成
                    }
                    if (!session.sendFeature(channel.path, again)) {
                        failure = {TableFail::Refused, L"Cannot write to hid device"};
                        return false;
                    }
                    sleepMs(step.wait);
                }
                got = session.getFeature(channel.path, reportId, length, frame);
            }
            if (!got) {
                failure = {TableFail::Failed, L"could not read device"};
                return false;
            }
        }
        const ParseOutcome outcome = parseFrame(parse, frame, productId, sofar, part, failure);
        if (outcome == ParseOutcome::Accept)
            return true;
        if (outcome == ParseOutcome::Failed)
            return false;
    }
    failure = {TableFail::Timeout, L"timeout waiting for battery response"};
    return false;
}

// via: 'feature-input' 发送特性请求后监听输入报告。
bool featureThenInput(HidSession& session, const HidChannel& channel, const TableStep& step,
                      const ResolvedRequest& request, const TableParse& parse,
                      unsigned productId, const TableReading& sofar, TableReading& part,
                      Failure& failure) {
    std::vector<Bytes> stale;
    session.readQueued(channel.path, stale);
    if (request.has && !session.sendFeature(channel.path, request.bytes)) {
        failure = {TableFail::Refused, L"Cannot write to hid device"};
        return false;
    }
    const auto deadline = Clock::now() + std::chrono::milliseconds(std::max(step.timeoutMs, 1));
    while (Clock::now() < deadline) {
        Bytes frame;
        const IoStatus status = session.read(channel.path, 100, frame);
        if (status == IoStatus::Error) {
            failure = {TableFail::Failed, L"could not read device"};
            return false;
        }
        if (status != IoStatus::Data)
            continue;
        const ParseOutcome outcome = parseFrame(parse, frame, productId, sofar, part, failure);
        if (outcome == ParseOutcome::Accept)
            return true;
        if (outcome == ParseOutcome::Failed)
            return false;
    }
    failure = {TableFail::Timeout, L"timeout waiting for battery response"};
    return false;
}

bool noReply(HidSession& session, const HidChannel& channel, const TableStep& step,
             const ResolvedRequest& request, TableReading& part, Failure& failure) {
    part = TableReading{};
    if (request.has && !session.write(channel.path, request.bytes)) {
        failure = {TableFail::Refused, L"Cannot write to hid device"};
        return false;
    }
    sleepMs(step.wait);
    return true;
}

// reportIds：写被拒绝时依次换首字节报告 ID 重试。
bool exchangeTryingIds(HidSession& session, const HidChannel& channel, const TableStep& step,
                       const ResolvedRequest& request, const TableParse& parse,
                       unsigned productId, const TableReading& sofar, TableReading& part,
                       Failure& failure) {
    if (step.reportIds.empty()) {
        failure = {TableFail::Refused, L"Cannot write: no report id was taken"};
        return false;
    }
    Failure last;
    for (size_t i = 0; i < step.reportIds.size(); ++i) {
        Bytes framed = request.bytes;
        if (framed.empty())
            framed.push_back(0);
        framed[0] = static_cast<unsigned char>(step.reportIds[i] & 0xff);
        TableReading attemptPart;
        Failure attemptFailure;
        if (exchangeFrame(session, channel, framed, parse, productId, sofar, attemptPart,
                          step.timeoutMs, attemptFailure)) {
            part = std::move(attemptPart);
            return true;
        }
        last = attemptFailure;
        if (attemptFailure.kind != TableFail::Refused) {
            failure = attemptFailure;
            return false;
        }
        // 写被拒绝则换下一个报告 ID
    }
    failure = last.kind == TableFail::None ? Failure{TableFail::Refused, L"Cannot write: no report id was taken"}
                                           : last;
    return false;
}

bool runStep(HidSession& session, const HidChannel& channel, const TableStep& step,
             unsigned productId, const TableReading& sofar, TableReading& part, Failure& failure) {
    part = TableReading{};
    const ResolvedRequest request = resolveRequest(step, sofar);
    if (request.skip)
        return true; // 前面步骤已取得所需结果
    switch (step.via) {
    case StepVia::Feature:
        return featureRead(session, channel, step, request, step.parse, productId, sofar, part,
                           failure);
    case StepVia::FeatureInput:
        return featureThenInput(session, channel, step, request, step.parse, productId, sofar,
                                part, failure);
    case StepVia::NoReply:
        return noReply(session, channel, step, request, part, failure);
    case StepVia::Exchange:
        if (step.hasReportIds)
            return exchangeTryingIds(session, channel, step, request, step.parse, productId,
                                     sofar, part, failure);
        return exchangeFrame(session, channel, request.bytes, step.parse, productId, sofar, part,
                             step.timeoutMs, failure);
    }
    return false;
}

bool isNoLevelMessage(const std::wstring& message) {
    return message.find(L"no battery level") != std::wstring::npos;
}

bool runSteps(HidSession& session, const HidChannel& channel, const TableEntry& entry,
              const std::vector<TableStep>& steps, unsigned productId, TableReading& reading,
              Failure& failure) {
    reading = TableReading{};
    for (const auto& step : steps) {
        TableReading part;
        Failure stepFailure;
        if (!runStep(session, channel, step, productId, reading, part, stepFailure)) {
            failure = stepFailure;
            return false;
        }
        if (part.offline) {
            failure = {TableFail::Offline,
                       (entry.kind.empty() ? std::wstring(L"device") : entry.kind) + L" is off"};
            return false;
        }
        mergePart(reading, part);
    }
    if (!reading.hasCapacity) {
        failure = {TableFail::Failed, L"waiting for device to report"};
        return false;
    }
    return true;
}

bool readChannel(HidSession& session, const HidChannel& channel, const TableEntry& entry,
                 unsigned productId, TableReading& reading, Failure& failure) {
    Failure first;
    if (runSteps(session, channel, entry, entry.steps, productId, reading, first))
        return true;
    const bool refused = entry.fallbackOnRefusal && first.kind == TableFail::Refused;
    const bool timeout = first.kind == TableFail::Timeout;
    if (entry.hasFallback && !entry.fallbackSteps.empty() && (refused || timeout)) {
        TableReading fallbackReading;
        Failure second;
        if (runSteps(session, channel, entry, entry.fallbackSteps, productId, fallbackReading,
                     second)) {
            reading = std::move(fallbackReading);
            return true;
        }
        failure = second;
        return false;
    }
    failure = first;
    return false;
}

bool wakeDevice(HidSession& session, const LogicalDevice& device, const TableEntry& entry) {
    if (!entry.hasWake)
        return false;
    const HidChannel* picked = nullptr;
    for (const auto& rule : entry.wakeChannels) {
        for (const auto& channel : device.channels) {
            if (channelRuleMatches(rule, channel)) {
                picked = &channel;
                break;
            }
        }
        if (picked)
            break;
    }
    if (!picked)
        return false;
    thread_local std::map<std::wstring, Clock::time_point> lastWake;
    const auto now = Clock::now();
    const auto found = lastWake.find(picked->path);
    if (found != lastWake.end() && now - found->second < std::chrono::minutes(5))
        return false;
    lastWake[picked->path] = now;
    if (!session.write(picked->path, entry.wakeRequest))
        return false;
    sleepMs(entry.wakeWaitMs);
    return true;
}

} // namespace

bool tableDriverMatches(const LogicalDevice& device) {
    const TableEntry* entry = findTableEntry(device);
    return entry && !tableChannelsFor(device, *entry).empty();
}

BatteryReadResult readTableBattery(HidSession& session, const LogicalDevice& device) {
    BatteryReadResult result;
    result.status = ReadStatus::Unsupported;
    const TableEntry* entry = findTableEntry(device);
    if (!entry) {
        result.detail = L"unsupported device";
        return result;
    }
    const auto channels = tableChannelsFor(device, *entry);
    if (channels.empty()) {
        result.detail = L"no command channel";
        return result;
    }

    Failure lastFailure{TableFail::Timeout, L"timeout waiting for battery response"};
    const std::wstring kind = entry->kind.empty() ? std::wstring(L"device") : entry->kind;
    bool silent = false;
    bool terminal = false;
    for (int attempt = 0; attempt < 2; ++attempt) {
        for (const HidChannel* channel : channels) {
            TableReading reading;
            Failure failure;
            if (readChannel(session, *channel, *entry, device.productId, reading, failure)) {
                result.status = ReadStatus::Ok;
                if (reading.hasCapacity)
                    result.capacity = reading.capacity;
                if (reading.hasCharging)
                    result.charging = reading.charging;
                if (reading.hasVoltage)
                    result.voltageMv = static_cast<int>(std::lround(reading.voltageMv));
                return result;
            }
            lastFailure = failure;
            if (failure.kind == TableFail::Timeout)
                silent = true;
            if (failure.kind == TableFail::Offline || isNoLevelMessage(failure.message)) {
                terminal = true;
                break;
            }
        }
        if (attempt > 0 || !silent || !entry->hasWake || terminal)
            break;
        if (!wakeDevice(session, device, *entry))
            break;
    }

    if (lastFailure.kind == TableFail::Offline) {
        result.status = ReadStatus::Offline;
        result.detail = lastFailure.message;
    } else if (isNoLevelMessage(lastFailure.message)) {
        result.status = ReadStatus::NotAnswering;
        result.detail = lastFailure.message;
    } else if (silent && !entry->wired) {
        result.status = ReadStatus::NotAnswering;
        result.detail = kind + L" is not answering";
    } else {
        result.status = ReadStatus::Offline;
        result.detail = lastFailure.message.empty() ? (kind + L" is not answering")
                                                    : lastFailure.message;
    }
    return result;
}

} // namespace system_monitor::battery_hid
