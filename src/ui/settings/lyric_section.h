#pragma once
#include "ui/settings/row.h"
#include "ui/settings_dialog.h"

namespace settings_ui {
// 当前配置的显示器为扇形歌词面板：歌词对齐不提供居中，保存的居中偏好按左对齐显示。
bool fanPanelAlignmentRestricted(const SettingsState& state);
// 当前配置的显示器为歌词面板：面板自行排布多行歌词，双行歌词置灰并保留保存的偏好。
bool panelDoubleLineRestricted(const SettingsState& state);
std::vector<Row> createLyricRows(const SettingsState& state);
void updateLyricRows(std::vector<Row>& rows, const SettingsState& state);
void updateCompactLyricRows(std::vector<Row>& rows, const SettingsState& state);
bool handleLyricCommand(int id, Row& row, std::vector<Row>& rows, SettingsState& state,
                        const SettingsActions& actions, int option = -1);
} // namespace settings_ui
