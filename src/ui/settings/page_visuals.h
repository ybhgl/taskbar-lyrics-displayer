#pragma once

#include "ui/fluent_dialog_surface.h"
#include "ui/settings/artwork.h"
#include "ui/settings/sections.h"
#include "ui/settings_icons.h"

#include <string>

// 设置页的页面级视觉：页面顶部预览卡的文案与示意图。
// 只读取行数据和设置状态，不修改设置、不保存窗口指针。
namespace settings_ui::page_visuals {

bool pageHasHero(int page);
// 预览卡内承载的主开关；没有时为 0。
int heroMasterId(int page);

struct HeroSummary {
    std::wstring primary;
    std::wstring secondary;
};

// 不可用原因由组卡片顶部的提示条说明，这里只概括当前配置。
HeroSummary heroSummary(int page, const SettingsSections& sections);

void drawHeroArtwork(fluent::FluentDialogSurface::Painter& painter, SettingsArtwork& artwork,
                     int page, const SettingsSections& sections, const D2D1_RECT_F& panel);

} // namespace settings_ui::page_visuals
