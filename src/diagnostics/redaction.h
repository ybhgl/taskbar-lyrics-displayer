#pragma once

#include <nlohmann/json.hpp>

#include <string>

namespace diagnostics {

// 脱敏上下文：在运行期收集当前用户的路径根与账户/主机标识，
// 供配置快照与运行日志正文按最长前缀精确替换为占位符。
struct RedactionContext {
    std::wstring userProfile;
    std::wstring localAppData;
    std::wstring roamingAppData;
    std::wstring tempDir;
    std::wstring programFiles;
    std::wstring programFilesX86;
    std::wstring configDir;
    std::wstring installDir;
    std::wstring logDir;
    std::wstring userName;
    std::wstring computerName;
};

RedactionContext captureSystemRedactionContext(const std::wstring& configDir,
                                               const std::wstring& installDir,
                                               const std::wstring& logDir);

// 对本地路径做结构化脱敏：保留根前缀（环境变量/盘符/UNC 脱敏）与目录深度，
// 可选保留末尾文件名（例如 EXE 名称），隐藏用户目录与个人文件夹名。
std::string redactPath(const std::string& utf8Path, const RedactionContext& ctx,
                       bool keepLeafFileName = false);

// 对自定义 URL 脱敏：移除凭据、查询参数与敏感路径，仅保留协议与主机类别或短哈希。
std::string redactUrl(const std::string& url);

// 对运行日志正文脱敏：替换已知用户路径、用户名、主机名与常见凭据/Token 片段。
std::string redactLogText(const std::string& utf8Text, const RedactionContext& ctx);

// 对 AppSettings::toJson() 产出的配置做脱敏，保留所有非隐私排障字段。
nlohmann::json redactSettingsJson(const nlohmann::json& rawSettings, const RedactionContext& ctx,
                                  bool aiApiKeyConfigured, bool tickTickTokenConfigured);

} // namespace diagnostics
