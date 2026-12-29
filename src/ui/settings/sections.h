#pragma once
#include "ui/settings/row.h"
#include "ui/settings/ids.h"
#include "ui/settings_dialog.h"
#include <array>
#include <utility>
#include <vector>

namespace settings_ui {
// 提示文案片段：rowId 非 0 时由窗口替换为该设置的名称（必要时带页面名）。
struct NoticePart {
    std::wstring text;
    int rowId = 0;
};
using NoticeParts = std::vector<NoticePart>;

// 一次开关操作的连带结果：被连带改变的其他开关，以及开启后仍未满足的前提开关。
struct SettingsNotice {
    int sourceId = 0;
    bool sourceChecked = false;
    std::vector<std::pair<int, bool>> linked;
    int requiredId = 0;
    bool empty() const { return linked.empty() && requiredId == 0; }
};

// 设置页的行数据和绑定逻辑。窗口仅处理布局、焦点、编辑器及系统弹窗。
class SettingsSections {
public:
    static bool isIdleAppDragOption(int option) { return option >= kIdleAppDragOptionBase; }
    SettingsState state;
    SettingsActions actions;
    std::array<std::vector<Row>, kSettingsPageCount> rows;
    // 显示器作用域行不属于任何页面，由窗口显示在受当前配置显示器影响的页面标题右侧。
    std::vector<Row> scopeRows;
    Row* findRow(int id);
    const Row* findRow(int id) const;
    bool isScopeRow(int id) const;
    bool monitorScopeVisible(int page) const;
    bool scopeRowOnPage(int page, int id) const;
    bool minimalModeActive() const;
    bool backgroundWaveActive() const;
    // 任务栏内容背景为动态凝光时铺满沉浸与 Dock 视图，覆盖下方的背景模糊层。
    bool albumGlowCoversBackdrop() const;
    bool spectrumBackgroundAvailable() const;
    int idleTextMode() const;
    void create();
    void update(const SettingsState& s);
    void onCommand(int id, int option = -1);
    // 监控项顺序不挂在任何设置行上，用独立入口接收拖拽落位，避免被行查找拦截。
    void reorderDockResourceMetric(int metric, int targetIndex);
    void setResourceBatterySelection(std::vector<std::wstring> batteries,
                                     std::vector<std::wstring> order);
    // 取出最近一次开关操作产生的提示并清空。
    SettingsNotice takeNotice() { return std::exchange(notice_, {}); }
    // 设置项（option >= 0 时为其中的选项）当前不可用的原因；无已知原因时返回空。
    NoticeParts disabledReason(int id, int option = -1) const;
    void updateFloatingCardRowsEnabled();
    // 「封面与背景」页：封面、歌曲信息、进度背景、任务栏内容背景与动态背景的可用态。
    void updateCoverBackgroundRowsEnabled();
    // 「显示」页：伴听宠物的内嵌模式子开关只在总开关开启时可用。
    void updatePetRowsEnabled();
    void updateBackgroundAdjustmentPresentation();
    void updateImmersiveRowsEnabled();
    void updateMediaControlRowsEnabled();
    void updateIdleAppsRowHeight();
    void updateTickTickRows();
    void updatePluginRows();
    void updateIdleQuoteSourceRow();
    void updateIdleRowsEnabled();
    void updateBatteryAlertRowsEnabled();
    void updateCompactLyricRows();
    void updateCacheCleanupRow();
    void updateEmbeddedLengthRow();

private:
    bool rowOnPage(int page, int id) const;
    void handleCommand(int id, int option);
    void syncResourceHardwareRows(bool resourceExtrasEnabled);
    SettingsNotice notice_;
    Row& addRow(int page, int id, ControlKind kind, const wchar_t* text, const wchar_t* hint,
                float controlW, float height);
    Row& addToggle(int page, int id, const wchar_t* text, bool checked);
    Row& addRadio(int page, int id, const wchar_t* text, const wchar_t* hint,
                  std::vector<std::wstring> options, int selected, bool enabled, float height);
    Row& addModeGrid(int page, int id, const wchar_t* text, const wchar_t* hint,
                     std::vector<std::wstring> options, std::vector<std::wstring> optionHints,
                     int selected, bool enabled, float height);
    Row& addSlider(int page, int id, const wchar_t* text, int value, bool enabled,
                   const wchar_t* hint = nullptr, float height = kRowH);
    Row& addButton(int page, int id, const wchar_t* text, const wchar_t* hint,
                   const wchar_t* controlText, float height = kRowH);
    Row& addHeader(int page, const wchar_t* text);
    void createDisplayRows();
    void createMonitorScopeRows();
    void createTaskbarModeRows();
    void createResourceMonitorRows();
    void createIdleRows();
    void createCoverBackgroundRows();
    void createMediaControlRows();
    void createPlayerRows();
    void createFloatingCardRows();
    void createSongToastRows();
    void createPerformanceRows();
    bool onIdleCommand(int id, Row* row, int option);
    bool onSpectrumCommand(int id, Row* row);
    bool onFloatingCardCommand(int id, Row* row);
    bool onSongToastCommand(int id, Row* row);
    void syncIdleRows(const SettingsState& s);
    void syncDisplayRows(const SettingsState& s);
    void syncTaskbarModeRows(const SettingsState& s);
    void syncResourceMetricsRow(bool enabled, bool appBarEnabled);
    void syncBackgroundRows(const SettingsState& s);
    void syncMediaControlRows(const SettingsState& s);
    void syncPlayerRows(const SettingsState& s);
    void syncFloatingCardRows(const SettingsState& s);
    void syncSongToastRows(const SettingsState& s);
    void syncBatteryAlertRows(const SettingsState& s);
    void syncThemeFontRows(const SettingsState& s);
};
} // namespace settings_ui
