#pragma once

#include "idle/idle_types.h"
#include "media/generic_smtc_filter.h"
#include "ui/fluent_dialog_surface.h"
#include "ui/settings/artwork.h"
#include "ui/settings/cache_info.h"
#include "ui/settings/ids.h"
#include "ui/settings/plugin_info.h"
#include "ui/settings/row.h"
#include "ui/settings/slider_editor.h"
#include "ui/settings_dialog.h"

#include <windows.h>

#include <span>

namespace settings_ui::row_painters {

/// 绘制单个设置行控件时由窗口借出的只读交互与样式上下文。
struct RowPaintContext {
    SettingsArtwork& artwork;
    SliderEditor& sliderEditor;
    COLORREF floatingCardBackgroundColor = RGB(255, 255, 255);
    std::span<const IdleAppInfo> idleApps;
    std::span<const GenericSmtcAppRule> genericSmtcRules;
    std::span<const GenericSmtcAppRule> customLocalLyricsPlayers;
    std::span<const GenericSmtcAppRule> aiTrackMatchFirstPlayers;
    UINT dpi = 96;
    bool idleAppDragging = false;
    int idleAppDragIndex = -1;
    int idleAppDropIndex = -1;
    int hoverId = 0;
    int hoverOption = -1;
    int pressedId = 0;
    int pressedOption = -1;
    int focusedId = 0;
    bool focusVisible = false;
    // 悬停过渡：当前目标的淡入进度与上一个目标的淡出进度，均为 0~1。
    float hoverAmount = 1.0f;
    int leaveId = 0;
    int leaveOption = -1;
    float leaveAmount = 0.0f;
    // 分段选择器滑块动画：segmentPosition 以选项序号为单位，仅对 segmentMotionId 生效。
    int segmentMotionId = 0;
    float segmentPosition = 0.0f;
    std::span<const SettingsPluginInfo> plugins;
    std::span<const SettingsCacheItem> cacheItems;
    std::span<const PlayerOpenRule> playerOpenRules;
    std::span<const SettingsPlaybackPriorityItem> playbackPriorities;
};

// 行级悬停权重（不区分选项）与选项级悬停权重。
float hoverWeight(const RowPaintContext& ctx, int id);
float hoverWeight(const RowPaintContext& ctx, int id, int option);

D2D1_RECT_F sliderValueRect(const Row& row);
D2D1_RECT_F sliderNumberRect(const Row& row);
D2D1_RECT_F playbackPriorityActionRect(D2D1_RECT_F removeRect, PlaybackPriorityAction action);

void drawButton(fluent::FluentDialogSurface::Painter& painter, const RowPaintContext& ctx,
                const Row& row);
// position 为滑块位置（0 关、1 开），小于 0 时按 row.checked 绘制。
void drawToggle(fluent::FluentDialogSurface::Painter& painter, const Row& row,
                float hover, bool focused, float position = -1.0f);
void drawSlider(fluent::FluentDialogSurface::Painter& painter, const RowPaintContext& ctx,
                const Row& row);
void drawRadio(fluent::FluentDialogSurface::Painter& painter, const RowPaintContext& ctx,
               Row& row);
void drawModeGrid(fluent::FluentDialogSurface::Painter& painter, const RowPaintContext& ctx,
                  Row& row);
void drawAppList(fluent::FluentDialogSurface::Painter& painter, const RowPaintContext& ctx,
                 const Row& row);
void drawPluginList(fluent::FluentDialogSurface::Painter& painter, const RowPaintContext& ctx,
                    const Row& row);
void drawCacheList(fluent::FluentDialogSurface::Painter& painter, const RowPaintContext& ctx,
                   const Row& row);
void drawInfo(fluent::FluentDialogSurface::Painter& painter, const Row& row);

} // namespace settings_ui::row_painters
