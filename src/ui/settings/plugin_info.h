#pragma once

#include <string>

// 设置页插件列表中一项插件的只读快照，由 App 按插件文件与运行状态填充。
struct SettingsPluginInfo {
    std::wstring id;           // 插件标识，与插件版本资源中的 PluginId 一致
    std::wstring name;
    std::wstring description;  // 未安装时的用途说明
    std::wstring version;      // 已安装插件的版本号
    std::wstring status;       // 已安装时的运行状态说明
    std::wstring actionStatus; // 最近一次安装或卸载的结果，非空时替代其他说明
    bool bundled = false;      // 程序目录中附带了可用的插件文件
    bool installed = false;
    bool enabled = false;
    bool busy = false;         // 正在卸载
};

namespace settings_ui {

// 列表项第二行文字：缺少附带文件、操作结果、运行状态、用途说明依次优先。
inline std::wstring pluginItemDetail(const SettingsPluginInfo& plugin) {
    if (!plugin.installed && !plugin.bundled)
        return L"程序目录中缺少插件文件，请重新安装本软件。";
    if (!plugin.actionStatus.empty())
        return plugin.actionStatus;
    if (!plugin.installed)
        return plugin.description;
    const std::wstring status = plugin.status.empty() ? L"已安装" : plugin.status;
    return plugin.version.empty() ? status : plugin.version + L" · " + status;
}

inline bool pluginActionEnabled(const SettingsPluginInfo& plugin) {
    return !plugin.busy && (plugin.installed || plugin.bundled);
}

inline bool pluginToggleEnabled(const SettingsPluginInfo& plugin) {
    return plugin.installed && !plugin.busy;
}

} // namespace settings_ui
