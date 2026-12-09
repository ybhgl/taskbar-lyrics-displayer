#pragma once
#include "ui/settings/row.h"
#include "ui/settings_dialog.h"

namespace settings_ui {
std::vector<Row> createAiRows(const SettingsState& state);
void updateAiRows(std::vector<Row>& rows, const SettingsState& state);
bool handleAiCommand(int id, Row& row, std::vector<Row>& rows, SettingsState& state,
                     const SettingsActions& actions, int option = -1);
} // namespace settings_ui
