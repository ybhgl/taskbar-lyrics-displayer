#pragma once

#include "monitor/resource_types.h"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace system_monitor {

// 按进程网络流量：使用未文档化的 SRUM 实时统计接口（srumapi.dll），
// 需管理员权限；注册失败时列表为空，不影响其他采样。
class ProcessNetSampler {
public:
    ProcessNetSampler();
    ~ProcessNetSampler();

    ProcessNetSampler(const ProcessNetSampler&) = delete;
    ProcessNetSampler& operator=(const ProcessNetSampler&) = delete;

    void reset();
    std::vector<ProcessUsageSample> sample(
        const std::unordered_map<uint32_t, std::wstring>& pidNames);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace system_monitor
