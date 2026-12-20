#pragma once

#include "model/display_types.h"

#include <windows.h>

// 任务栏宿主下发给贴任务栏浮窗（资源监视悬停浮窗、资源详情弹窗）的卡片背景主题。
// 语义与应用「悬浮卡片背景 / 卡片字体颜色动态变化」设置保持一致。
struct PopupCardTheme {
    bool enabled = false; // false 时保持原有 Acrylic/窗口底色回退行为
    MediaPopupBackground mode = MediaPopupBackground::Solid;
    COLORREF color = RGB(255, 255, 255);
    bool colorCustomized = false;
    bool followAlbum = false;
    bool albumColorAvailable = false;
    COLORREF albumColor = RGB(49, 194, 124);
    AlbumPalette albumPalette{};
    bool albumPaletteAvailable = false;
    bool autoTextContrast = true;
    bool flowEnabled = true; // 动态凝光是否流动（低渲染模式关闭）
    bool operator==(const PopupCardTheme&) const = default;
};
