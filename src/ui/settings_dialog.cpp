#include "settings_dialog.h"
#include "ui/font_sizes.h"

#include "app_info.h"
#include "logging/runtime_logger.h"
#include "logging/ui_timing.h"
#include "ui/app_icon.h"
#include "ui/color_picker_dialog.h"
#include "ui/dialog_notify.h"
#include "ui/fluent_chrome.h"
#include "ui/fluent_controls.h"
#include "ui/fluent_dialog_surface.h"
#include "ui/fluent_menu.h"
#include "ui/fluent_theme.h"
#include "ui/media_control_icons.h"
#include "ui/settings/artwork.h"
#include "ui/settings/ids.h"
#include "ui/settings/page_visuals.h"
#include "ui/settings/row.h"
#include "ui/settings/row_painters.h"
#include "ui/settings/sections.h"
#include "ui/settings/section_labels.h"
#include "ui/settings/section_metrics.h"
#include "ui/settings/search_palette.h"
#include "ui/settings/slider_editor.h"
#include "ui/settings_icons.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <climits>
#include <cwctype>
#include <cwchar>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

using namespace settings_ui;

namespace {

constexpr int kFooterItemCount = 4;
constexpr int kFooterItemIds[kFooterItemCount] = {kIdOpenOnboarding, kIdOpenDocs, kIdOpenFeedback,
                                                  kIdOpenAbout};

bool isFooterItem(int id) {
    return id >= kIdOpenDocs && id <= kIdOpenOnboarding;
}
constexpr float kFooterItemH = 32.0f;
constexpr UINT_PTR kNavIndicatorTimer = 1;
constexpr UINT kNavIndicatorDurationMs = 180;
constexpr UINT kNavIndicatorFrameMs = USER_TIMER_MINIMUM;
constexpr UINT_PTR kContentScrollTimer = 2;
constexpr UINT_PTR kSearchLocateTimer = 3;
constexpr ULONGLONG kSearchLocateFadeMs = 800;
constexpr UINT_PTR kNoticeTimer = 6;
constexpr UINT kNoticeDurationMs = 5000;
constexpr UINT_PTR kMotionTimer = 7;
constexpr UINT_PTR kNavScrollTimer = 8;
constexpr UINT_PTR kIdleReleaseTimer = 9;
constexpr UINT kIdleReleaseMs = 20000;
using fluent::kHoverFadeMs;
using fluent::kSegmentMotionMs;
using fluent::kToggleMotionMs;
constexpr float kPageEnterSec = 0.18f;
constexpr float kPageEnterOffsetDip = 10.0f;
constexpr float kContentScrollFrequency = 28.0f;
// 应用列表卡片内嵌开关的键盘焦点 ID，不对应独立设置行。

constexpr float kWindowW = 1080.0f;
constexpr float kWindowH = 780.0f;
constexpr float kMinClientWidthDip = 780.0f;
constexpr float kMinClientHeightDip = 718.0f;
constexpr float kNavW = 176.0f;
constexpr float kContentMaxWidthDip = 1000.0f;
constexpr float kNavIconSize = 16.0f;
constexpr float kNavIconLeft = 18.0f;
constexpr float kNavItemH = 36.0f;
constexpr float kNavGroupLabelH = 28.0f;
constexpr float kNavIconTextGap = 10.0f;
// 启用 Mica 时标题栏并入客户区，标题栏按钮由共享的 CaptionBar 绘制和响应。
constexpr float kTitleBarH = fluent::CaptionBar::kHeight;
constexpr float kPageTitleH = fluent::font_sizes::settings::pageTitle + 10.0f;
constexpr float kGroupGap = 24.0f;
constexpr float kNestedIndent = 28.0f;
// 页面顶部预览卡：左侧示意图面板、中间状态文字、右侧可选的主开关。
constexpr float kHeroH = 120.0f;
constexpr float kHeroPad = 12.0f;
constexpr float kHeroPanelW = 176.0f;
constexpr float kHeroMasterW = 96.0f;
// 整组设置因前提不满足而不可用时，组卡片顶部显示的原因提示条。
constexpr int kIdGroupBanner = 4913;
// 设置说明文字中的跳转链接；命中时 option 为所在行的 id。
constexpr int kIdHintLink = 4914;
constexpr float kBannerPadX = 16.0f;
constexpr float kBannerPadY = 12.0f;
constexpr float kBannerIconSize = 16.0f;
constexpr float kBannerButtonW = 92.0f;
constexpr float kBannerButtonH = 28.0f;
constexpr float kTitleTopPadding = 12.0f;
constexpr float kTitleHintGap = 2.0f;
constexpr float kHintBottomPadding = 8.0f;
constexpr float kHintMeasureHeight = 10000.0f;
constexpr float kRowGap = 8.0f;
constexpr float kModeGridTopGap = 10.0f;
constexpr float kModeGridNoteGap = 12.0f;
constexpr float kSpectrumBackgroundArtworkMaxW = 144.0f;
constexpr float kSpectrumBackgroundArtworkMinW = 96.0f;
constexpr float kSpectrumBackgroundArtworkH = 34.0f;
constexpr float kSpectrumEffectArtworkH = 44.0f;
constexpr float kSpectrumBackgroundArtworkGap = 12.0f;
constexpr float kCoverEffectCardH = 72.0f;
constexpr float kSongToastPositionCardH = 92.0f;
constexpr float kHoverControlStyleCardH = 156.0f;
constexpr float kScrollBarWidth = 3.0f;
constexpr float kScrollBarHitWidth = 12.0f;
constexpr float kScrollBarInset = 8.0f;
constexpr float kScrollMinThumbHeight = 24.0f;
constexpr float kScrollWheelDip = 72.0f;
constexpr float kRowIconSize = 16.0f;
constexpr float kRowIconTextGap = 10.0f;
constexpr float kRowIconSlotW = kRowIconSize + kRowIconTextGap;
constexpr float kPageTitleIconSize = 32.0f;
constexpr float kPageTitleGlyphSize = 20.0f;
constexpr float kPageTitleIconTextGap = 12.0f;
constexpr float kIdleAppActionW = 58.0f;
constexpr float kIdleAppActionGap = 8.0f;
constexpr float kPluginActionW = 72.0f;
constexpr float kPluginToggleW = 40.0f;
constexpr float kPluginToggleGap = 16.0f;
constexpr float kIdleAppDragThreshold = 5.0f;
constexpr float kScopeSelectorMinW = 96.0f;
constexpr float kScopeGap = 12.0f;
constexpr float kScopeButtonPadX = 10.0f;
constexpr float kScopeIconTextGap = 8.0f;
constexpr float kScopeChevronW = 8.0f;
constexpr float kNoticeMinBesideW = 160.0f;

constexpr DWORD kDialogStyle = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_THICKFRAME;
constexpr DWORD kDialogExStyle = WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE;

// 导航按分组排列，顺序与页面序号无关；kNavGroupStart 为各组在 kNavOrder 中的起点。
constexpr int kNavOrder[kSettingsPageCount] = {
    0,             kTaskbarModePage, kCoverBackgroundPage, kFloatingCardPage, kMediaPopupPage,
    kSpectrumPage, kLyricsPage,      kResourceMonitorPage, kAiPage,           kSongToastPage,
    kIdlePage,     kPlayerPage,      kPerformancePage};
constexpr int kNavGroupCount = 3;
constexpr int kNavGroupStart[kNavGroupCount] = {0, 6, 11};
constexpr const wchar_t* kNavGroupLabels[kNavGroupCount] = {L"外观", L"内容", L"系统"};

int navSlotOf(int page) {
    for (int slot = 0; slot < kSettingsPageCount; ++slot) {
        if (kNavOrder[slot] == page)
            return slot;
    }
    return 0;
}

bool isScrollBar(int id) {
    return id == kIdNavScrollBar || id == kIdContentScrollBar;
}

bool isNavElement(int id) {
    return id == kIdNav || id == kIdNavScrollBar || isFooterItem(id);
}

struct ScrollBarGeometry {
    D2D1_RECT_F track{};
    D2D1_RECT_F thumb{};

    bool hit(float x, float y) const {
        const float center = (track.left + track.right) * 0.5f;
        return track.bottom > track.top && std::abs(x - center) <= kScrollBarHitWidth * 0.5f &&
               y >= track.top - 4.0f && y <= track.bottom + 4.0f;
    }
};

ScrollBarGeometry scrollBarGeometry(const D2D1_RECT_F& viewport, float left, float offset,
                                    float maxScroll) {
    const float height = viewport.bottom - viewport.top;
    const float top = viewport.top + kScrollBarInset;
    const float bottom = viewport.bottom - kScrollBarInset;
    const float trackHeight = bottom - top;
    if (maxScroll <= 0.0f || trackHeight <= 0.0f)
        return {};
    const float thumbHeight = std::clamp(trackHeight * height / (height + maxScroll),
                                         std::min(kScrollMinThumbHeight, trackHeight), trackHeight);
    const float thumbTop = top + offset / maxScroll * (trackHeight - thumbHeight);
    return {D2D1::RectF(left, top, left + kScrollBarWidth, bottom),
            D2D1::RectF(left, thumbTop, left + kScrollBarWidth, thumbTop + thumbHeight)};
}

using fluent::clientAnimationsEnabled;
using fluent::easeOutCubic;

float motionProgress(ULONGLONG startMs, UINT durationMs) {
    if (startMs == 0 || durationMs == 0)
        return 1.0f;
    const ULONGLONG elapsed = GetTickCount64() - startMs;
    return elapsed >= durationMs ? 1.0f
                                 : static_cast<float>(elapsed) / static_cast<float>(durationMs);
}

bool motionRunning(ULONGLONG startMs, UINT durationMs) {
    return startMs != 0 && GetTickCount64() - startMs < durationMs;
}

settings_icon::Kind iconForPage(int page) {
    switch (page) {
    case 0:
        return settings_icon::Kind::Display;
    case kTaskbarModePage:
        return settings_icon::Kind::Layout;
    case kCoverBackgroundPage:
        return settings_icon::Kind::Media;
    case kPerformancePage:
        return settings_icon::Kind::Performance;
    case kFloatingCardPage:
        return settings_icon::Kind::FloatingCard;
    case kMediaPopupPage:
        return settings_icon::Kind::PlayControls;
    case kPlayerPage:
        return settings_icon::Kind::PlayerDetect;
    case kSpectrumPage:
        return settings_icon::Kind::Spectrum;
    case kLyricsPage:
        return settings_icon::Kind::Lyrics;
    case kResourceMonitorPage:
        return settings_icon::Kind::Chip;
    case kAiPage:
        return settings_icon::Kind::Ai;
    case kSongToastPage:
        return settings_icon::Kind::SongSwitch;
    case kIdlePage:
        return settings_icon::Kind::Coffee;
    default:
        return settings_icon::Kind::None;
    }
}


} // namespace

struct SettingsDialog::Impl {
    SettingsArtwork artwork_;
    using ControlKind = settings_ui::ControlKind;
    using Row = settings_ui::Row;

    HINSTANCE inst = nullptr;
    HWND hwnd = nullptr;
    HWND notifyHwnd = nullptr;
    HWND contentWindow = nullptr;
    CompositionRenderer contentRenderer;
    fluent::FluentDialogSurface::TextCache contentTextCache;
    bool contentLayerReady = false;
    float contentCacheTop = 0.0f;
    float contentCacheHeight = 0.0f;
    int contentCachePixelWidth = 0;
    int contentCachePixelHeight = 0;
    bool hintHeightsDirty = true;
    bool backdrop = false;
    // 关闭收尾期间忽略缩放/移动触发的重排，只让窗口先缩到 1×1 再销毁。
    bool closing = false;
    bool idleResourcesReleased = false;
    // 仅在 Mica 生效时隐藏系统标题栏，标题栏按钮与窗口菜单由 CaptionBar 负责。
    fluent::CaptionBar caption_;
    bool customFrame() const { return caption_.active(); }
    SettingsSections sections_;
    Row* findRow(int id) { return sections_.findRow(id); }
    bool minimalModeActive() const { return sections_.minimalModeActive(); }
    void updateFloatingCardRowsEnabled() { sections_.updateFloatingCardRowsEnabled(); }
    bool backgroundWaveActive() const { return sections_.backgroundWaveActive(); }
    bool spectrumBackgroundAvailable() const { return sections_.spectrumBackgroundAvailable(); }
    void updateCoverBackgroundRowsEnabled() { sections_.updateCoverBackgroundRowsEnabled(); }
    void updateBackgroundAdjustmentPresentation() {
        sections_.updateBackgroundAdjustmentPresentation();
    }
    void updateImmersiveRowsEnabled() { sections_.updateImmersiveRowsEnabled(); }
    void updateIdleAppsRowHeight() { sections_.updateIdleAppsRowHeight(); }
    void updateTickTickRows() { sections_.updateTickTickRows(); }
    void updateIdleQuoteSourceRow() { sections_.updateIdleQuoteSourceRow(); }
    int idleTextMode() const { return sections_.idleTextMode(); }
    void updateIdleRowsEnabled() { sections_.updateIdleRowsEnabled(); }
    void updateCompactLyricRows() { sections_.updateCompactLyricRows(); }
    const Row* findRow(int id) const { return sections_.findRow(id); }
    void createControls() { sections_.create(); }
    void openResourceMetricsMenu(const Row& row) {
        const auto& s = sections_.state;
        const bool checked[settings_ui::kDockResourceMetricCount] = {
            s.dockResourceCpuUsage,      s.dockResourceMemoryUsage,
            s.dockResourceUpload,        s.dockResourceDownload,
            s.dockResourceGpuUsage,      s.dockResourceCpuFrequency,
            s.dockResourceDiskUsage,     s.dockResourceBatteryUsage,
        };
        static constexpr const wchar_t* kLabels[settings_ui::kDockResourceMetricCount] = {
            L"CPU 使用率", L"内存使用率", L"上行速度",
            L"下行速度",   L"GPU 使用率", L"CPU 频率",
            L"磁盘使用率", L"电池电量",
        };
        static constexpr const wchar_t* kExamples[settings_ui::kDockResourceMetricCount] = {
            L"CPU: 12%",      L"内存: 48%",  L"上行: 120KB/s",
            L"下行: 2.4MB/s", L"GPU: 7%",    L"频率: 3.6GHz",
            L"磁盘: 9%",      L"电池: 86%",
        };
        const DockResourceOrder order = isValidDockResourceOrder(s.dockResourceOrder)
                                            ? s.dockResourceOrder
                                            : defaultDockResourceOrder();
        std::vector<fluent::FluentMenuItem> items;
        items.reserve(settings_ui::kDockResourceMetricCount);
        for (size_t position = 0; position < settings_ui::kDockResourceMetricCount; ++position) {
            const int metric = order[position];
            fluent::FluentMenuItem item;
            item.id = metric;
            item.text = kLabels[metric];
            item.rightText = kExamples[metric];
            item.checked = checked[metric];
            // 行首勾选框负责显隐，行尾手柄负责排序，两个热区互不重叠。
            item.keepOpen = true;
            item.dragHandle = true;
            items.push_back(std::move(item));
        }

        POINT anchor{};
        if (hwnd && row.controlRect.right > row.controlRect.left) {
            const float scale = surface.dipScale();
            anchor.x = static_cast<LONG>(std::lround(row.controlRect.left * scale));
            anchor.y = static_cast<LONG>(std::lround((row.controlRect.bottom + 4.0f) * scale));
            ClientToScreen(hwnd, &anchor);
        } else {
            GetCursorPos(&anchor);
        }

        fluent::FluentMenu::show(
            hwnd, anchor, std::move(items),
            [this](int id) {
                if (!hwnd || !IsWindow(hwnd))
                    return;
                if (id >= 0 && id < static_cast<int>(settings_ui::kDockResourceMetricCount))
                    onCommand(kIdDockResourceMetrics, id);
            },
            [this](int id, int targetIndex) {
                if (!hwnd || !IsWindow(hwnd))
                    return;
                sections_.reorderDockResourceMetric(id, targetIndex);
                surface.invalidate();
            });
    }

    void openResourceBatteryMenu(const Row& row, int rowId) {
        (void)rowId;
        const auto& s = sections_.state;
        auto options = std::make_shared<std::vector<ResourceHardwareOption>>(
            orderedBatteryOptions(s.resourceHardwareCatalog, s.resourceHardwareSelection));
        // 菜单行 id 使用创建时的原始下标池：拖拽重排后菜单内 items 顺序变化，
        // 回调仍返回行自身固定 id，必须经池映射回稳定的选项 ID，不能按当前下标取。
        auto poolIds = std::make_shared<std::vector<std::wstring>>();
        poolIds->reserve(options->size());
        for (const auto& option : *options)
            poolIds->push_back(option.id);
        auto selected = std::make_shared<std::vector<std::wstring>>(
            s.resourceHardwareSelection.batteries);
        const auto apply = [this, options, selected]() {
            std::vector<std::wstring> order;
            order.reserve(options->size());
            for (const auto& option : *options)
                order.push_back(option.id);
            sections_.setResourceBatterySelection(*selected, std::move(order));
            if (hwnd)
                surface.invalidate();
        };
        std::vector<fluent::FluentMenuItem> items;
        items.reserve(options->size());
        for (size_t i = 0; i < options->size(); ++i) {
            fluent::FluentMenuItem item;
            item.id = static_cast<int>(i);
            item.text = (*options)[i].name.empty() ? (*options)[i].id : (*options)[i].name;
            item.checked = resourceSelectionContains(*selected, (*options)[i].id);
            // 与「显示监控项」一致：行首勾选框负责多选，行尾手柄负责排序。
            item.keepOpen = true;
            item.dragHandle = true;
            items.push_back(std::move(item));
        }

        POINT anchor{};
        if (hwnd && row.controlRect.right > row.controlRect.left) {
            const float scale = surface.dipScale();
            anchor.x = static_cast<LONG>(std::lround(row.controlRect.left * scale));
            anchor.y = static_cast<LONG>(std::lround((row.controlRect.bottom + 4.0f) * scale));
            ClientToScreen(hwnd, &anchor);
        } else {
            GetCursorPos(&anchor);
        }
        fluent::FluentMenu::show(
            hwnd, anchor, std::move(items),
            [apply, poolIds, selected](int id) {
                if (id < 0 || static_cast<size_t>(id) >= poolIds->size())
                    return;
                const std::wstring& optionId = (*poolIds)[static_cast<size_t>(id)];
                const auto it = std::find(selected->begin(), selected->end(), optionId);
                if (it == selected->end())
                    selected->push_back(optionId);
                else
                    selected->erase(it);
                apply();
            },
            [apply, options, poolIds](int id, int targetIndex) {
                if (id < 0 || static_cast<size_t>(id) >= poolIds->size())
                    return;
                const std::wstring& optionId = (*poolIds)[static_cast<size_t>(id)];
                const auto current = std::find_if(
                    options->begin(), options->end(),
                    [&optionId](const ResourceHardwareOption& option) {
                        return option.id == optionId;
                    });
                if (current == options->end())
                    return;
                const int target =
                    std::clamp(targetIndex, 0, static_cast<int>(options->size()) - 1);
                ResourceHardwareOption moved = std::move(*current);
                options->erase(current);
                options->insert(options->begin() + target, std::move(moved));
                apply();
            });
    }

    void openResourceHardwareMenu(const Row& row, int rowId, ResourceHardwareKind kind) {
        const auto& s = sections_.state;
        const std::vector<ResourceHardwareOption>* options = nullptr;
        const std::wstring* selected = nullptr;
        const wchar_t* autoHint = L"自动";
        switch (kind) {
        case ResourceHardwareKind::Gpu:
            options = &s.resourceHardwareCatalog.gpus;
            selected = &s.resourceHardwareSelection.gpu;
            autoHint = L"自动（占用最高）";
            break;
        case ResourceHardwareKind::Network:
            options = &s.resourceHardwareCatalog.networks;
            selected = &s.resourceHardwareSelection.network;
            autoHint = L"自动（默认出口）";
            break;
        case ResourceHardwareKind::Disk:
            options = &s.resourceHardwareCatalog.disks;
            selected = &s.resourceHardwareSelection.disk;
            autoHint = L"自动（全部磁盘平均）";
            break;
        case ResourceHardwareKind::Battery:
            break; // 电池使用独立的多选排序菜单 openResourceBatteryMenu
        }
        std::vector<fluent::FluentMenuItem> items;
        fluent::FluentMenuItem autoItem;
        autoItem.id = 0;
        autoItem.text = L"自动";
        autoItem.rightText = autoHint;
        autoItem.checked = selected && selected->empty();
        items.push_back(std::move(autoItem));
        bool selectedFound = selected && selected->empty();
        if (options) {
            for (size_t i = 0; i < options->size(); ++i) {
                fluent::FluentMenuItem item;
                item.id = static_cast<int>(i + 1);
                item.text = (*options)[i].name.empty() ? (*options)[i].id : (*options)[i].name;
                item.checked = selected && *selected == (*options)[i].id;
                if (item.checked)
                    selectedFound = true;
                items.push_back(std::move(item));
            }
        }
        if (selected && !selectedFound) {
            fluent::FluentMenuItem missing;
            missing.id = -1;
            missing.text = L"当前选择（未检测到）";
            missing.enabled = false;
            missing.checked = true;
            items.push_back(std::move(missing));
        }

        POINT anchor{};
        if (hwnd && row.controlRect.right > row.controlRect.left) {
            const float scale = surface.dipScale();
            anchor.x = static_cast<LONG>(std::lround(row.controlRect.left * scale));
            anchor.y = static_cast<LONG>(std::lround((row.controlRect.bottom + 4.0f) * scale));
            ClientToScreen(hwnd, &anchor);
        } else {
            GetCursorPos(&anchor);
        }
        fluent::FluentMenu::show(
            hwnd, anchor, std::move(items),
            [this, rowId](int id) {
                if (!hwnd || !IsWindow(hwnd) || id < 0)
                    return;
                onCommand(rowId, id);
            });
    }

    void onCommand(int id, int option = -1) {
        const auto* row = sections_.findRow(id);
        // 滑块数值变化不改变任何行的文字与提示高度，只重绘内容区，避免整页重新量测和整窗重绘。
        const bool slider = row && row->kind == ControlKind::Slider;
        if (!slider)
            hintHeightsDirty = true;
        if ((id == kIdSpectrumColor || id == kIdFloatingCardBackgroundColor) && row &&
            row->enabled) {
            openColorPicker(id);
            return;
        }
        if (id == kIdDockResourceMetrics && option < 0 && row && row->enabled) {
            openResourceMetricsMenu(*row);
            return;
        }
        if (row && row->enabled && option < 0) {
            if (id == kIdResourceHardwareGpu) {
                openResourceHardwareMenu(*row, id, ResourceHardwareKind::Gpu);
                return;
            }
            if (id == kIdResourceHardwareNetwork) {
                openResourceHardwareMenu(*row, id, ResourceHardwareKind::Network);
                return;
            }
            if (id == kIdResourceHardwareDisk) {
                openResourceHardwareMenu(*row, id, ResourceHardwareKind::Disk);
                return;
            }
            if (id == kIdResourceHardwareBattery) {
                openResourceBatteryMenu(*row, id);
                return;
            }
            if (id == kIdResourceBatteryPoll) {
                if (sections_.actions.onEditBatteryPoll)
                    sections_.actions.onEditBatteryPoll();
                return;
            }
        }
        const bool toggle = row && row->kind == ControlKind::Toggle;
        const bool checkedBefore = toggle && row->checked;
        const float toggleBefore = toggle ? currentTogglePosition(*row) : 0.0f;
        sections_.onCommand(id, option);
        if (const Row* after = toggle ? sections_.findRow(id) : nullptr;
            after && after->checked != checkedBefore)
            beginToggleMotion(id, toggleBefore);
        if (const SettingsNotice notice = sections_.takeNotice(); !notice.empty())
            showNotice(formatNotice(notice));
        if (!hwnd)
            return;
        if (slider) {
            const Row* updated = sections_.findRow(id);
            if (!updated || !renderContentRegion(updated->cardRect))
                invalidateContentArea();
        } else {
            surface.invalidate();
        }
    }

    void invalidateContentArea() {
        RECT dirty{};
        GetClientRect(hwnd, &dirty);
        const float scale = surface.dipScale();
        dirty.left = static_cast<LONG>(std::floor(contentViewportRect.left * scale));
        dirty.top = static_cast<LONG>(std::floor(contentViewportRect.top * scale));
        surface.invalidate(&dirty);
    }
    void cancelIdleRelease() {
        if (hwnd)
            KillTimer(hwnd, kIdleReleaseTimer);
    }

    void scheduleIdleRelease() {
        if (!hwnd || closing || idleResourcesReleased)
            return;
        SetTimer(hwnd, kIdleReleaseTimer, kIdleReleaseMs, nullptr);
    }

    // 最小化闲置超时后回收合成表面、主线程 D3D/D2D 设备链与文本排版缓存，恢复显示时懒重建。
    void releaseIdleResources() {
        cancelIdleRelease();
        if (!hwnd || closing || !IsIconic(hwnd) || idleResourcesReleased)
            return;
        stopContentScroll();
        stopNavIndicator();
        finishMotion();
        pageEnterPending = false;
        stopSearchLocateHighlight();
        navView.discardDeviceResources();
        contentRenderer.discard();
        contentTextCache.clear();
        contentLayerReady = false;
        contentCacheTop = contentCacheHeight = 0.0f;
        contentCachePixelWidth = contentCachePixelHeight = 0;
        surface.releaseResources();
        idleResourcesReleased = true;
        runtime_log::writef(L"[ui][settings] idle resources released while minimized");
    }

    void updateState(const SettingsState& s) {
        if (slider_.state().open)
            commitSliderEditor();
        resetIdleAppDrag();
        sections_.update(s);
        if (hwnd && IsIconic(hwnd)) {
            hintHeightsDirty = true;
            contentTextCache.clear();
            return;
        }
        // 状态同步会把部分行高重置为最小值；先按真实内容量测再排版，
        // 避免滚动位置被临时变矮的页面截断，量测完成后行高又恢复而形成上滑。
        measureContentRows();
        layout();
        surface.invalidate();
    }

    int activePage = 0;

    fluent::FluentDialogSurface surface;

    int searchLocatedId = 0;
    std::wstring noticeText;
    D2D1_RECT_F noticeRect{};
    ULONGLONG searchLocatedStartMs = 0;
    bool searchLocateFading = false;
    POINT searchLocateInitialCursorPt{LONG_MIN, LONG_MIN};
    std::unique_ptr<ColorPickerDialog> colorPicker;
    std::array<std::wstring, kSettingsPageCount> navItems{
        L"显示", L"展示模式", L"悬浮卡片", L"媒体控件", L"识别播放器", L"频谱", L"歌词",
        L"AI 辅助服务", L"切歌行为", L"性能与存储", L"封面与背景", L"资源监视",
        L"每日一言与更多"};
    std::array<std::wstring, kSettingsPageCount> pageTitles{
        L"显示", L"展示模式", L"悬浮卡片", L"媒体控件", L"识别播放器", L"频谱", L"歌词",
        L"AI 辅助服务", L"切歌行为", L"性能与存储", L"封面与背景", L"资源监视",
        L"每日一言与更多"};
    D2D1_RECT_F navRect{};
    D2D1_RECT_F navViewport{};
    float navMaxScroll = 0.0f;
    // 导航列表在合成层中滚动；顶部搜索框、滚动条、底部入口和版本号仍由根表面绘制。
    fluent::CompositedScrollView navView;
    ScrollBarGeometry navBar;
    std::array<D2D1_RECT_F, kSettingsPageCount> navItemRects{};
    std::array<D2D1_RECT_F, kNavGroupCount> navGroupLabelRects{};
    std::array<D2D1_RECT_F, kFooterItemCount> footerItemRects{};
    D2D1_RECT_F versionRect{};
    bool navIndicatorAnimating = false;
    ULONGLONG navIndicatorStartMs = 0;
    float navIndicatorFrom = 0.0f;
    float navIndicatorPosition = 0.0f;
    float navIndicatorStretch = 0.0f;
    float navIndicatorFromStretch = 0.0f;
    std::array<D2D1_RECT_F, kSettingsPageCount> pageTitleIconRects{};
    std::array<D2D1_RECT_F, kSettingsPageCount> pageTitleRects{};
    D2D1_RECT_F contentViewportRect{};
    // 当前页的预览卡几何；没有预览卡的页面保持为空矩形。
    D2D1_RECT_F heroRect{};
    D2D1_RECT_F heroPanelRect{};
    D2D1_RECT_F heroTextRect{};
    struct GroupBanner {
        size_t firstRow = 0;
        std::wstring text;
        int targetPage = -1;
        int targetId = 0;
        float height = 0.0f;
        D2D1_RECT_F rect{};
        D2D1_RECT_F textRect{};
        D2D1_RECT_F buttonRect{};
    };
    // 当前页整组不可用的提示条，由 updateGroupBanners 按行可用态推导，不单独保存状态。
    std::vector<GroupBanner> groupBanners;
    D2D1_RECT_F monitorScopeRect{};
    float monitorScopeSeparatorX = 0.0f;
    // 作用域控件按文字实测宽度排布；首次绘制前使用估算值。
    float scopeTitleTextW = 0.0f;
    float scopeSelectorW = 168.0f;
    float scopeToggleLabelW = 104.0f;
    float scopeSyncW = 112.0f;
    bool noticeCoversScope = false;
    ScrollBarGeometry contentBar;
    float contentHeight = 0.0f;
    float contentScroll = 0.0f;
    float contentPaintScroll = 0.0f;
    bool contentScrollAnimating = false;
    std::chrono::steady_clock::time_point contentScrollLastTick{};
    float contentScrollVelocity = 0.0f;
    float contentScrollTarget = 0.0f;
    float contentMaxScroll = 0.0f;
    float scrollDragOffset = 0.0f;
    bool idleAppDragging = false;
    int idleAppDragIndex = -1;
    int idleAppDropIndex = -1;
    float idleAppDragStartX = 0.0f;
    float idleAppDragStartY = 0.0f;

    int hoverId = 0;
    int hoverOption = -1;
    int pressedId = 0;
    int pressedOption = -1;
    int pressedDisabledId = 0;
    int pressedDisabledOption = -1;
    int focusedId = kIdNav;
    bool focusVisible = false;
    // 悬停淡入淡出、开关滑块和分段选择滑块共用一个帧时钟；页面进入动画交给合成器。
    ULONGLONG hoverStartMs = 0;
    int leaveId = 0;
    int leaveOption = -1;
    float leaveFrom = 0.0f;
    ULONGLONG leaveStartMs = 0;
    int toggleMotionId = 0;
    float toggleMotionFrom = 0.0f;
    ULONGLONG toggleMotionStartMs = 0;
    int segmentMotionId = 0;
    int segmentMotionTo = -1;
    float segmentMotionFrom = 0.0f;
    ULONGLONG segmentMotionStartMs = 0;
    bool motionTimerRunning = false;
    bool pageEnterPending = false;

    SliderEditor slider_{{hwnd, focusedId, contentViewportRect,
                          [this](int id) { return findRow(id); }, [this](int id) { onCommand(id); },
                          [this] { stopContentScroll(); }, [this] { surface.invalidate(); }}};

    void resetSliderCaret() { slider_.resetCaret(); }
    void hideSliderEditor() { slider_.hide(); }
    void cancelSliderEditor() { slider_.cancel(); }
    void commitSliderEditor() { slider_.commit(); }
    void layoutSliderEditor() { slider_.layout(); }
    void openSliderEditor(Row& row) { slider_.open(row); }
    void replaceSliderSelection(const std::wstring& inserted) {
        slider_.replaceSelection(inserted);
    }
    bool handleSliderEditKey(WPARAM key) { return slider_.handleKey(key); }
    void placeSliderCaret(float pointerX, bool extend) { slider_.placeCaret(pointerX, extend); }

    SettingsSearchPalette search_{{hwnd, inst, surface, sections_, pageTitles, focusVisible},
                                  [this] {
                                      stopSearchLocateHighlight();
                                      if (slider_.state().open)
                                          commitSliderEditor();
                                  },
                                  [this](const SettingsSearchResult& result) {
                                      revealSetting(result.page, result.id);
                                  }};
    bool searching() const { return search_.searching(); }
    void refreshSearch() { search_.refreshSearch(); }
    void openSearchPalette() { search_.openSearchPalette(); }
    void closeSearchPalette(bool focus, bool immediate = false) {
        search_.closeSearchPalette(focus, immediate);
    }
    void layoutSearchPalette() { search_.layoutSearchPalette(); }
    void advanceSearchPaletteAnimation() { search_.advanceSearchPaletteAnimation(); }

    static LRESULT CALLBACK contentWndProc(HWND window, UINT message, WPARAM wp, LPARAM lp) {
        if (message == WM_NCHITTEST)
            return HTTRANSPARENT;
        if (message == WM_ERASEBKGND)
            return 1;
        if (message == WM_PAINT) {
            PAINTSTRUCT paint{};
            BeginPaint(window, &paint);
            EndPaint(window, &paint);
            return 0;
        }
        return DefWindowProcW(window, message, wp, lp);
    }

    bool createContentWindow() {
        constexpr wchar_t className[] = L"QQMusicLyricSettingsContent";
        WNDCLASSW windowClass{};
        windowClass.lpfnWndProc = contentWndProc;
        windowClass.hInstance = inst;
        windowClass.lpszClassName = className;
        if (!RegisterClassW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            return false;
        contentWindow = CreateWindowExW(
            WS_EX_NOREDIRECTIONBITMAP, className, L"", WS_CHILD | WS_DISABLED | WS_VISIBLE,
            0, 0, 1, 1, hwnd, nullptr, inst, nullptr);
        return contentWindow != nullptr;
    }

    static LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        Impl* self = nullptr;
        if (msg == WM_NCCREATE) {
            self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            self->hwnd = h;
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<Impl*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        }
        if (msg == WM_NCDESTROY) {
            // 窗口销毁的最后一条消息：清除实例指针，并以真实句柄交给默认处理。
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            return DefWindowProcW(h, msg, wp, lp);
        }
        // WM_DESTROY 已置空实例句柄，其后的残余消息直接以真实句柄交给默认处理。
        if (self && self->hwnd)
            return self->handle(msg, wp, lp);
        return DefWindowProcW(h, msg, wp, lp);
    }

    static bool contains(const D2D1_RECT_F& rect, float x, float y) {
        return x >= rect.left && x <= rect.right && y >= rect.top && y <= rect.bottom;
    }

    static bool isIdleAppDragOption(int option) {
        return SettingsSections::isIdleAppDragOption(option);
    }

    void resetIdleAppDrag() {
        idleAppDragging = false;
        idleAppDragIndex = -1;
        idleAppDropIndex = -1;
        idleAppDragStartX = 0.0f;
        idleAppDragStartY = 0.0f;
    }

    bool updateIdleAppDropTarget(float x, float y) {
        const Row* row = findRow(kIdIdleApps);
        const size_t count = sections_.state.idleApps.size();
        if (!row || !row->enabled || count == 0) {
            idleAppDropIndex = -1;
            return false;
        }

        const float innerX = row->cardRect.left + 16.0f;
        const float innerRight = row->cardRect.right - 16.0f;
        const float listTop = row->cardRect.top + kIdleAppsListTop;
        const D2D1_RECT_F dropRect =
            D2D1::RectF(innerX, listTop - 4.0f, innerRight,
                        listTop + static_cast<float>(count) * kIdleAppItemH - 4.0f);
        if (!contains(dropRect, x, y)) {
            idleAppDropIndex = -1;
            return false;
        }

        const int index = static_cast<int>(std::floor(
            (y - listTop + kIdleAppItemH * 0.5f) / kIdleAppItemH));
        idleAppDropIndex = std::clamp(index, 0, static_cast<int>(count));
        return true;
    }



    static bool isOptionEnabled(const Row& row, size_t option) {
        return option >= row.optionEnabled.size() || row.optionEnabled[option];
    }





    void openColorPicker(int id) {
        if (colorPicker && colorPicker->isOpen()) {
            SetForegroundWindow(colorPicker->hwnd());
            return;
        }

        COLORREF initial = 0;
        const wchar_t* title = nullptr;
        if (id == kIdFloatingCardBackgroundColor) {
            initial = sections_.state.floatingCardBackgroundColor;
            title = L"悬浮卡片背景颜色";
        } else if (id == kIdSpectrumColor) {
            initial = sections_.state.spectrumColor;
            title = L"自定义频谱颜色";
        } else {
            return;
        }

        colorPicker = std::make_unique<ColorPickerDialog>();
        if (!colorPicker->create(inst, hwnd, initial, title)) {
            colorPicker.reset();
            return;
        }
        colorPicker->setApplyCallback([this, id](COLORREF color) {
            if (id == kIdFloatingCardBackgroundColor) {
                sections_.state.floatingCardBackgroundColor = color;
                if (sections_.actions.onFloatingCardBackgroundColor)
                    sections_.actions.onFloatingCardBackgroundColor(color);
            } else if (id == kIdSpectrumColor) {
                sections_.state.spectrumColor = color;
                if (sections_.actions.onSpectrumColor)
                    sections_.actions.onSpectrumColor(color);
            }
            if (auto* row = findRow(id))
                row->controlText = colorText(color);
            surface.invalidate();
        });
        colorPicker->show();
    }


    void updateScrollBarGeometry() {
        if (contentMaxScroll <= 0.0f) {
            contentBar = {};
            return;
        }
        RECT client{};
        GetClientRect(hwnd, &client);
        const float clientWidth = static_cast<float>(client.right - client.left) /
                                  surface.dipScale();
        const float trackLeft = clientWidth - kScrollBarInset - kScrollBarWidth;
        contentBar =
            scrollBarGeometry(contentViewportRect, trackLeft, contentScroll, contentMaxScroll);
    }

    void invalidateNav() {
        const float scale = surface.dipScale();
        const RECT dirty{0, static_cast<LONG>(std::floor(navRect.top * scale)),
                         static_cast<LONG>(std::floor(navRect.right * scale)),
                         static_cast<LONG>(std::ceil(navRect.bottom * scale))};
        surface.invalidate(&dirty);
    }

    // 列表区与滚动条区的像素分界；只失效滚动条时不重绘列表层。
    LONG navBarPixelLeft() const {
        return static_cast<LONG>(
            std::floor((navViewport.right - kScrollBarWidth) * surface.dipScale()));
    }

    void invalidateNavBar() {
        const float scale = surface.dipScale();
        const RECT dirty{navBarPixelLeft(), static_cast<LONG>(std::floor(navViewport.top * scale)),
                         static_cast<LONG>(std::ceil(navViewport.right * scale)),
                         static_cast<LONG>(std::ceil(navViewport.bottom * scale))};
        surface.invalidate(&dirty);
    }

    void updateNavBar() {
        navBar = scrollBarGeometry(navViewport, navViewport.right - kScrollBarWidth,
                                   navView.offset(), navMaxScroll);
    }

    // redraw 为 false 时只在缓存不再覆盖可见区域时重绘。
    void paintNavList(bool redraw) {
        navView.paint([this](fluent::FluentDialogSurface::Painter& painter, const D2D1_RECT_F&,
                             float position) { drawNavList(painter, position); },
                      redraw, redraw);
    }

    void setNavScroll(float offset) {
        navView.setOffset(offset);
        updateNavBar();
        paintNavList(false);
        invalidateNavBar();
    }

    void onNavScrolled() {
        updateNavBar();
        paintNavList(false);
        invalidateNavBar();
        // 指针静止时，滚动也会改变它下方的导航项。
        POINT point{};
        if (pressedId || search_.isOpen() || !GetCursorPos(&point) ||
            WindowFromPoint(point) != hwnd || !ScreenToClient(hwnd, &point))
            return;
        const float scale = surface.dipScale();
        const float x = point.x / scale;
        const float y = point.y / scale;
        if (contains(navViewport, x, y) || navBar.hit(x, y)) {
            int option = -1;
            const int hit = hitTest(x, y, &option);
            setHover(hit, option);
        }
    }

    void revealActiveNavItem() {
        const auto& item = navItemRects[activePage];
        // 回到分组首项时尽量把组名一起带入视口。
        float top = item.top;
        for (int group = 0; group < kNavGroupCount; ++group) {
            if (activePage == kNavOrder[kNavGroupStart[group]] &&
                item.bottom - navGroupLabelRects[group].top <= navViewport.bottom - navViewport.top) {
                top = navGroupLabelRects[group].top;
                break;
            }
        }
        float offset = navView.offset();
        if (top - offset < navViewport.top)
            offset = top - navViewport.top;
        else if (item.bottom - offset > navViewport.bottom)
            offset = item.bottom - navViewport.bottom;
        setNavScroll(offset);
    }

    bool contentCacheNeedsUpdate() const {
        if (!contentLayerReady)
            return true;
        const float viewHeight = contentViewportRect.bottom - contentViewportRect.top;
        const float target = contentScrollAnimating ? contentScrollTarget : contentScroll;
        const float first = std::min(contentScroll, target);
        const float last = std::max(contentScroll, target) + viewHeight;
        const float tolerance = 1.0f / surface.dipScale();
        return first < contentCacheTop - tolerance ||
               last > contentCacheTop + contentCacheHeight + tolerance;
    }

    struct ContentScrollSample {
        float offset;
        float velocity;
    };

    ContentScrollSample sampleContentScroll(std::chrono::steady_clock::time_point now) const {
        const float elapsed = std::chrono::duration<float>(now - contentScrollLastTick).count();
        const float target = std::clamp(contentScrollTarget, 0.0f, contentMaxScroll);
        const float displacement = contentScroll - target;
        const float coefficient = contentScrollVelocity + kContentScrollFrequency * displacement;
        const float decay = std::exp(-kContentScrollFrequency * elapsed);
        return {std::clamp(target + (displacement + coefficient * elapsed) * decay,
                           0.0f, contentMaxScroll),
                (contentScrollVelocity - kContentScrollFrequency * coefficient * elapsed) * decay};
    }

    void applyContentLayerScroll() {
        const float scale = surface.dipScale();
        if (contentScrollAnimating) {
            // 缓存绘制期间时钟仍在前进；用同一条曲线采样，不从绘制前的位置重启动画。
            const auto sample = sampleContentScroll(std::chrono::steady_clock::now());
            contentRenderer.animateRootScroll((contentCacheTop - sample.offset) * scale,
                std::round((contentCacheTop - contentScrollTarget) * scale),
                -sample.velocity * scale, kContentScrollFrequency);
        } else {
            contentRenderer.setRootOffsetY(std::round((contentCacheTop - contentScroll) * scale));
        }
    }

    void stopContentScroll() {
        if (hwnd)
            KillTimer(hwnd, kContentScrollTimer);
        contentScrollAnimating = false;
        contentScrollVelocity = 0.0f;
        contentScrollTarget = contentScroll;
        const float viewHeight = contentViewportRect.bottom - contentViewportRect.top;
        if (contentLayerReady && contentCacheHeight > viewHeight * 2.0f + 2.0f) {
            // 长距离滚动结束后，释放为本次动画临时扩大的像素缓冲。
            renderContentLayer();
        } else if (contentLayerReady) {
            applyContentLayerScroll();
            contentRenderer.commit();
        }
    }

    void applyContentScroll(float offset) {
        const float next = std::clamp(offset, 0.0f, contentMaxScroll);
        contentScroll = next;
        const float scale = surface.dipScale();
        const float paintScroll = std::round(next * scale) / scale;
        const float displacement = contentPaintScroll - paintScroll;
        if (displacement == 0.0f)
            return;
        contentPaintScroll = paintScroll;
        const auto shift = [displacement](D2D1_RECT_F& rect) {
            if (rect.right > rect.left && rect.bottom > rect.top) {
                rect.top += displacement;
                rect.bottom += displacement;
            }
        };
        for (auto& row : sections_.rows[activePage]) {
            for (auto* rect : {&row.cardRect, &row.iconRect, &row.labelRect, &row.valueRect,
                               &row.hintRect, &row.controlRect, &row.artworkRect,
                               &row.addAppRect})
                shift(*rect);
            for (auto* rects : {&row.appItemRects, &row.appEditRects, &row.appDeleteRects,
                                &row.appToggleRects, &row.optionRects, &row.hintLinkRects}) {
                for (auto& rect : *rects)
                    shift(rect);
            }
        }
        for (auto* rect : {&heroRect, &heroPanelRect, &heroTextRect})
            shift(*rect);
        for (auto& banner : groupBanners) {
            for (auto* rect : {&banner.rect, &banner.textRect, &banner.buttonRect})
                shift(*rect);
        }
        updateScrollBarGeometry();
        layoutSliderEditor();
        if (contentCacheNeedsUpdate()) {
            renderContentLayer();
        } else if (!contentScrollAnimating) {
            applyContentLayerScroll();
            contentRenderer.commit();
        }
        RECT dirty{};
        GetClientRect(hwnd, &dirty);
        dirty.left = static_cast<LONG>(std::floor((contentBar.track.left - kScrollBarHitWidth) * scale));
        dirty.top = static_cast<LONG>(std::floor(contentViewportRect.top * surface.dipScale()));
        surface.invalidate(&dirty);
    }

    void setContentScroll(float offset) {
        stopContentScroll();
        applyContentScroll(offset);
    }

    void advanceContentScroll() {
        if (!contentScrollAnimating)
            return;
        const auto now = std::chrono::steady_clock::now();
        const auto sample = sampleContentScroll(now);
        contentScrollLastTick = now;
        contentScrollTarget = std::clamp(contentScrollTarget, 0.0f, contentMaxScroll);
        contentScrollVelocity = sample.velocity;
        applyContentScroll(sample.offset);
        if (std::fabs(sample.offset - contentScrollTarget) < 0.1f &&
            std::fabs(contentScrollVelocity) < 2.0f) {
            applyContentScroll(contentScrollTarget);
            stopContentScroll();
        }
    }

    void scrollFromPointer(float y) {
        const bool nav = pressedId == kIdNavScrollBar;
        const auto& bar = nav ? navBar : contentBar;
        const float trackHeight = bar.track.bottom - bar.track.top;
        const float thumbHeight = bar.thumb.bottom - bar.thumb.top;
        const float usable = trackHeight - thumbHeight;
        if (usable <= 0.0f)
            return;
        const float ratio = std::clamp((y - scrollDragOffset - bar.track.top) / usable, 0.0f, 1.0f);
        if (nav) {
            setNavScroll(ratio * navMaxScroll);
        } else {
            setContentScroll(ratio * contentMaxScroll);
        }
    }

    void scrollBy(float delta, bool smooth = false) {
        if (contentMaxScroll <= 0.0f)
            return;
        BOOL animations = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0);
        if (!smooth || !animations) {
            setContentScroll(contentScroll + delta);
            return;
        }
        advanceContentScroll();
        const bool continuing = contentScrollAnimating &&
                                delta * (contentScrollTarget - contentScroll) > 0.0f;
        const float target = std::clamp(
            (continuing ? contentScrollTarget : contentScroll) + delta,
            0.0f, contentMaxScroll);
        if (std::fabs(target - contentScroll) < 0.01f) {
            stopContentScroll();
            return;
        }
        if (delta * contentScrollVelocity < 0.0f)
            contentScrollVelocity = 0.0f;
        contentScrollTarget = target;
        contentScrollLastTick = std::chrono::steady_clock::now();
        if (!contentScrollAnimating) {
            if (SetTimer(hwnd, kContentScrollTimer, USER_TIMER_MINIMUM, nullptr))
                contentScrollAnimating = true;
            else
                setContentScroll(target);
        }
        if (contentScrollAnimating) {
            if (slider_.state().open)
                commitSliderEditor();
            if (!contentLayerReady) {
                surface.invalidate();
                UpdateWindow(hwnd);
            }
            if (contentCacheNeedsUpdate()) {
                renderContentLayer();
            } else {
                applyContentLayerScroll();
                contentRenderer.commit();
            }
        }
    }

    void stopSearchLocateHighlight() {
        searchLocatedId = 0;
        searchLocatedStartMs = 0;
        searchLocateFading = false;
        searchLocateInitialCursorPt = {LONG_MIN, LONG_MIN};
        if (hwnd)
            KillTimer(hwnd, kSearchLocateTimer);
    }

    // 提示中的设置名：去掉开头的「开启」「启用」；不在当前页且与上一处引用不同页时带上页面名。
    std::wstring noticeRowName(int id, int& lastPage) const {
        const auto format = [&](const Row& row, int page) {
            std::wstring name = row.text;
            for (const wchar_t* prefix : {L"开启", L"启用"}) {
                if (name.size() > 2 && name.starts_with(prefix)) {
                    name.erase(0, 2);
                    name.erase(0, name.find_first_not_of(L' '));
                }
            }
            name = L"「" + name + L"」";
            const bool showPage = page != activePage && page != lastPage;
            lastPage = page;
            return showPage ? pageTitles[page] + L"页的" + name : name;
        };
        for (int page = 0; page < kSettingsPageCount; ++page) {
            for (const auto& row : sections_.rows[page]) {
                if (row.id == id)
                    return format(row, page);
            }
        }
        // 作用域栏在当前页可见时按当前页引用，否则指向其完整入口「展示模式」页。
        for (const auto& row : sections_.scopeRows) {
            if (row.id == id)
                return format(row, sections_.scopeRowOnPage(activePage, id) ? activePage
                                                                           : kTaskbarModePage);
        }
        return {};
    }

    std::wstring formatNotice(const SettingsNotice& notice) const {
        int lastPage = activePage;
        std::wstring turnedOn;
        std::wstring turnedOff;
        const std::wstring source = noticeRowName(notice.sourceId, lastPage);
        for (const auto& [id, checked] : notice.linked)
            (checked ? turnedOn : turnedOff) += noticeRowName(id, lastPage);
        std::wstring text;
        if (!notice.linked.empty()) {
            text = (notice.sourceChecked ? L"开启" : L"关闭") + source + L"后，已同时";
            if (!turnedOff.empty())
                text += L"关闭" + turnedOff;
            if (!turnedOn.empty())
                text += (turnedOff.empty() ? L"开启" : L"，并开启") + turnedOn;
        }
        if (notice.requiredId != 0) {
            if (!text.empty())
                text += L"；";
            text += source + L"需要开启" + noticeRowName(notice.requiredId, lastPage) +
                    L"后才会生效";
        }
        return text;
    }

    std::wstring formatNoticeParts(const NoticeParts& parts) const {
        int lastPage = activePage;
        std::wstring text;
        for (const auto& part : parts)
            text += part.rowId != 0 ? noticeRowName(part.rowId, lastPage) : part.text;
        return text;
    }

    // 点击不可用的设置项或选项时说明原因；没有已知原因时退回该项自身的说明文字。
    void explainDisabled(int id, int option) {
        const Row* row = findRow(id);
        if (!row)
            return;
        int lastPage = activePage;
        const bool optionTarget = option >= 0 && option < static_cast<int>(row->options.size());
        const std::wstring subject =
            optionTarget ? L"「" + row->options[static_cast<size_t>(option)] + L"」"
                         : noticeRowName(id, lastPage);
        std::wstring reason = formatNoticeParts(sections_.disabledReason(id, option));
        if (reason.empty() && !optionTarget && row->showHint) {
            reason = row->hint;
            while (!reason.empty() && reason.back() == L'。')
                reason.pop_back();
        }
        showNotice(reason.empty() ? subject + L"当前不可用" : reason);
    }

    // 命中不可用的设置卡片，或可用单选项中被禁用的选项。
    int disabledTargetAt(float x, float y, int& option) const {
        option = -1;
        for (const auto& row : sections_.scopeRows) {
            if (!noticeCoversScope && !row.enabled &&
                sections_.scopeRowOnPage(activePage, row.id) && contains(row.cardRect, x, y))
                return row.id;
        }
        if (!contains(contentViewportRect, x, y))
            return 0;
        for (const auto& row : sections_.rows[activePage]) {
            if (row.kind == ControlKind::Header || row.kind == ControlKind::Info ||
                !contains(row.cardRect, x, y))
                continue;
            if (!row.enabled)
                return row.id;
            if (row.kind != ControlKind::Radio && row.kind != ControlKind::ModeGrid)
                return 0;
            for (size_t i = 0; i < row.optionRects.size(); ++i) {
                if (contains(row.optionRects[i], x, y) && !isOptionEnabled(row, i)) {
                    option = static_cast<int>(i);
                    return row.id;
                }
            }
            return 0;
        }
        return 0;
    }

    void showNotice(std::wstring text) {
        if (!hwnd || text.empty())
            return;
        noticeText = std::move(text);
        SetTimer(hwnd, kNoticeTimer, kNoticeDurationMs, nullptr);
        surface.invalidate();
    }

    void hideNotice() {
        if (hwnd)
            KillTimer(hwnd, kNoticeTimer);
        noticeCoversScope = false;
        if (noticeText.empty())
            return;
        noticeText.clear();
        // 描边骑在矩形边缘并带抗锯齿，重绘区域需向外扩展，否则会残留边框像素。
        constexpr float kNoticeDirtyMargin = 2.0f;
        const float scale = surface.dipScale();
        const RECT dirty{
            static_cast<LONG>(std::floor((noticeRect.left - kNoticeDirtyMargin) * scale)),
            static_cast<LONG>(std::floor((noticeRect.top - kNoticeDirtyMargin) * scale)),
            static_cast<LONG>(std::ceil((noticeRect.right + kNoticeDirtyMargin) * scale)),
            static_cast<LONG>(std::ceil((noticeRect.bottom + kNoticeDirtyMargin) * scale))};
        noticeRect = {};
        surface.invalidate(&dirty);
    }

    // 提示放在页面标题行右侧，不遮挡设置内容；放不下一行时最多换成两行。
    // 标题行有显示器控件时排在控件右侧，空间不足两行时临时覆盖控件，点击提示即可关闭。
    void drawNotice(fluent::FluentDialogSurface::Painter& painter) {
        noticeRect = {};
        noticeCoversScope = false;
        if (noticeText.empty())
            return;
        const auto& p = painter.colors();
        const D2D1_RECT_F& title = pageTitleRects[activePage];
        auto* format = painter.textFormat(fluent::font_sizes::caption, 400);
        const float titleW =
            painter.measureTextWidth(pageTitles[activePage], pageTitleFormat(painter));
        if (!format)
            return;
        constexpr float kPadX = 12.0f;
        constexpr float kPadY = 6.0f;
        float noticeLeft = title.left + titleW + 24.0f;
        const float fullTextW = std::ceil(painter.measureTextWidth(noticeText, format)) + 1.0f;
        const float noticeRight = title.right;
        if (monitorScopeRect.right > monitorScopeRect.left) {
            const float besideLeft = monitorScopeRect.right + 16.0f;
            const float besideW = noticeRight - besideLeft - kPadX * 2.0f;
            if (besideW >= kNoticeMinBesideW && fullTextW <= besideW * 2.0f)
                noticeLeft = besideLeft;
            else
                noticeCoversScope = true;
        }
        const float available = noticeRight - noticeLeft - 24.0f;
        if (available < 80.0f) {
            noticeCoversScope = false;
            return;
        }
        const float maxTop = customFrame() ? kTitleBarH : 6.0f;
        const float maxBottom = contentViewportRect.top - 4.0f;
        const float textW = std::min(fullTextW, available);
        auto* layout = painter.textLayout(noticeText, format, textW,
                                          std::max(1.0f, maxBottom - maxTop - kPadY * 2.0f));
        if (!layout)
            return;
        DWRITE_TEXT_METRICS metrics{};
        layout->GetMetrics(&metrics);
        const float centerY = (title.top + title.bottom) * 0.5f;
        const float boxH = std::min(std::max(30.0f, metrics.height + kPadY * 2.0f),
                                    maxBottom - maxTop);
        const float top = std::clamp(centerY - boxH * 0.5f, maxTop, maxBottom - boxH);
        noticeRect = D2D1::RectF(noticeRight - textW - kPadX * 2.0f, top, noticeRight, top + boxH);
        if (noticeCoversScope)
            noticeRect.left = std::min(noticeRect.left, monitorScopeRect.left - 4.0f);
        layout->SetMaxHeight(boxH - kPadY * 2.0f);
        layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        const bool dark = fluent::isDarkMode();
        if (noticeCoversScope)
            painter.fillRoundRect(p.windowBg, noticeRect, 6.0f);
        painter.fillRoundRect(
            D2D1::ColorF(p.accent.r, p.accent.g, p.accent.b, dark ? 0.18f : 0.10f), noticeRect,
            6.0f);
        painter.strokeRoundRect(
            D2D1::ColorF(p.accent.r, p.accent.g, p.accent.b, dark ? 0.36f : 0.26f), noticeRect,
            1.0f, 6.0f);
        painter.drawTextLayout(layout, D2D1::Point2F(noticeRight - kPadX - textW, top + kPadY),
                               p.text,
                               static_cast<D2D1_DRAW_TEXT_OPTIONS>(
                                   D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT |
                                   D2D1_DRAW_TEXT_OPTIONS_CLIP));
    }

    void startSearchLocateHighlight(int rowId) {
        stopSearchLocateHighlight();
        if (rowId == 0)
            return;
        searchLocatedId = rowId;
        searchLocatedStartMs = 0;
        searchLocateFading = false;
        POINT cursor{};
        if (hwnd && GetCursorPos(&cursor) && ScreenToClient(hwnd, &cursor))
            searchLocateInitialCursorPt = cursor;
    }

    bool pointerOverLocatedRow(float pointerX, float pointerY) const {
        if (searchLocatedId == 0 || !contains(contentViewportRect, pointerX, pointerY))
            return false;
        const Row* located = findRow(searchLocatedId);
        return located && contains(located->cardRect, pointerX, pointerY);
    }

    void beginSearchLocateFade() {
        if (searchLocatedId == 0 || searchLocateFading)
            return;
        BOOL clientAnimations = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &clientAnimations, 0);
        if (!clientAnimations || !hwnd) {
            stopSearchLocateHighlight();
            renderContentLayer();
            return;
        }
        searchLocateFading = true;
        searchLocatedStartMs = GetTickCount64();
        SetTimer(hwnd, kSearchLocateTimer, kNavIndicatorFrameMs, nullptr);
    }

    float searchLocatedAlpha() const {
        if (searchLocatedId == 0)
            return 0.0f;
        if (!searchLocateFading)
            return 1.0f;
        if (searchLocatedStartMs == 0)
            return 0.0f;
        const ULONGLONG fadeElapsed = GetTickCount64() - searchLocatedStartMs;
        if (fadeElapsed >= kSearchLocateFadeMs)
            return 0.0f;
        const float progress =
            static_cast<float>(fadeElapsed) / static_cast<float>(kSearchLocateFadeMs);
        const float remaining = 1.0f - std::clamp(progress, 0.0f, 1.0f);
        return remaining * remaining * (3.0f - 2.0f * remaining);
    }

    // 说明文字中的链接以强调色加下划线绘制，并记下每段链接的命中区域；
    // 行不可用时按普通说明绘制，不可点击。
    void drawHintWithLink(fluent::FluentDialogSurface::Painter& painter, Row& row) {
        const auto& p = painter.colors();
        row.hintLinkRects.clear();
        auto* format = painter.textFormat(fluent::font_sizes::caption, 400);
        const float width = row.hintRect.right - row.hintRect.left;
        const float height = row.hintRect.bottom - row.hintRect.top;
        auto* layout = painter.textLayout(row.hint, format, width, height);
        if (!layout)
            return;
        const size_t start = row.hintLinkText.empty() ? std::wstring::npos
                                                      : row.hint.find(row.hintLinkText);
        if (row.enabled && start != std::wstring::npos) {
            const DWRITE_TEXT_RANGE range{static_cast<UINT32>(start),
                                          static_cast<UINT32>(row.hintLinkText.size())};
            layout->SetUnderline(TRUE, range);
            if (auto* linkBrush = painter.createBrush(p.accent))
                layout->SetDrawingEffect(linkBrush, range);
            UINT32 count = 0;
            layout->HitTestTextRange(range.startPosition, range.length, row.hintRect.left,
                                     row.hintRect.top, nullptr, 0, &count);
            if (count > 0) {
                std::vector<DWRITE_HIT_TEST_METRICS> metrics(count);
                if (SUCCEEDED(layout->HitTestTextRange(range.startPosition, range.length,
                                                       row.hintRect.left, row.hintRect.top,
                                                       metrics.data(), count, &count))) {
                    for (UINT32 i = 0; i < count; ++i) {
                        const auto& m = metrics[i];
                        row.hintLinkRects.push_back(
                            D2D1::RectF(m.left, m.top, m.left + m.width, m.top + m.height));
                    }
                }
            }
        }
        painter.drawTextLayout(layout, D2D1::Point2F(row.hintRect.left, row.hintRect.top),
                               row.enabled ? p.textSecondary : p.disabled);
    }

    float measureTextHeight(fluent::FluentDialogSurface::Painter& painter,
                            const std::wstring& text, float width, float textSize) const {
        if (text.empty() || width <= 0.0f)
            return 0.0f;

        auto* format = painter.textFormat(textSize, 400);
        auto* textLayout = painter.textLayout(text, format, width, kHintMeasureHeight);
        if (!textLayout)
            return 0.0f;

        DWRITE_TEXT_METRICS metrics{};
        if (FAILED(textLayout->GetMetrics(&metrics)))
            return 0.0f;
        return static_cast<float>(std::ceil(std::max(0.0f, metrics.height)));
    }

    float measureHintHeight(fluent::FluentDialogSurface::Painter& painter,
                            const Row& row) const {
        if (!row.showHint || row.hint.empty())
            return 0.0f;
        return measureTextHeight(painter, row.hint, row.hintRect.right - row.hintRect.left,
                                 fluent::font_sizes::caption);
    }

    static bool isSpectrumEffectRow(int id) {
        return id >= kIdSpectrumEffectFirst && id < kIdSpectrumEffectFirst + kSpectrumEffectCount;
    }

    static bool isLyricEffectRow(int id) {
        return id >= kIdLyricEffectFirst && id < kIdLyricEffectFirst + kLyricEffectCount;
    }

    // 字体行在标题下方显示当前字体。
    static bool hasValueLine(const Row& row) {
        return row.id == kIdPickFont || row.id == kIdPickUiFont;
    }

    // 预览卡承载的主开关；分组标题的 id 为 0，必须先排除没有主开关的页面。
    bool isHeroMaster(const Row& row) const {
        const int id = page_visuals::heroMasterId(activePage);
        return id != 0 && row.id == id;
    }

    Row* heroMasterRow() {
        const int id = page_visuals::heroMasterId(activePage);
        return id != 0 ? findRow(id) : nullptr;
    }

    static bool isSegmentedChoice(const Row& row) {
        return row.kind == ControlKind::Radio && row.id != kIdCoverEffect &&
               row.id != kIdSpectrumStyle && row.id != kIdInterludeIndicatorStyle &&
               row.id != kIdHoverControlStyle && row.id != kIdSongToastPosition &&
               row.id != kIdBatteryAlertPosition &&
               row.id != kIdIdleQuoteBackground;
    }

    void updateHintHeights(fluent::FluentDialogSurface::Painter& painter) {
        bool changed = false;
        for (auto& row : sections_.rows[activePage]) {
            if (row.kind == ControlKind::Header || isHeroMaster(row))
                continue;
            float labelW = row.labelRect.right - row.labelRect.left;
            if (isSegmentedChoice(row)) {
                const float availableWidth = std::max(
                    0.0f, contentViewportRect.right - contentViewportRect.left -
                              32.0f - kRowIconSlotW - (row.nested ? kNestedIndent : 0.0f));
                float optionWidth = 0.0f;
                auto* optionFormat = painter.textFormat(fluent::font_sizes::label, 400, false, true);
                for (const auto& option : row.options)
                    optionWidth = std::max(optionWidth,
                        painter.measureTextWidth(option, optionFormat));
                const float controlWidth =
                    std::max(64.0f, std::ceil(optionWidth) + 24.0f) *
                    static_cast<float>(row.options.size());
                const float textWidth = std::max(
                    painter.measureTextWidth(row.text,
                        painter.textFormat(fluent::font_sizes::body, 400, false, true)),
                    row.showHint ? painter.measureTextWidth(row.hint,
                        painter.textFormat(fluent::font_sizes::caption, 400, false, true)) : 0.0f);
                const bool inlineChoice =
                    std::ceil(textWidth) + fluent::metrics::pagePadding + controlWidth <=
                    availableWidth;
                if (row.choiceInline != inlineChoice ||
                    std::fabs(row.controlW - controlWidth) > 0.5f) {
                    row.choiceInline = inlineChoice;
                    row.controlW = controlWidth;
                    changed = true;
                }
                labelW = inlineChoice
                             ? availableWidth - controlWidth - fluent::metrics::pagePadding
                             : availableWidth;
            }
            const float measuredTitleHeight =
                measureTextHeight(painter, row.text, labelW, fluent::font_sizes::body);
            const float titleHeight =
                std::max(kTitleMinHeight, measuredTitleHeight);
            const float measuredValueHeight =
                hasValueLine(row)
                    ? measureTextHeight(painter, row.valueText, labelW, fluent::font_sizes::label)
                    : 0.0f;
            const float valueHeight =
                hasValueLine(row) && !row.valueText.empty()
                    ? std::max(kTitleMinHeight, measuredValueHeight)
                    : 0.0f;
            float requiredHeight = row.minHeight;
            if (isSegmentedChoice(row)) {
                const float hintHeight = row.showHint
                    ? measureTextHeight(painter, row.hint, labelW, fluent::font_sizes::caption) : 0.0f;
                const float controlBlockHeight = row.choiceInline
                    ? 0.0f : kModeGridTopGap + fluent::metrics::controlHeight;
                requiredHeight = std::max(
                    requiredHeight, kTitleTopPadding + titleHeight +
                                        (hintHeight > 0.0f ? kTitleHintGap + hintHeight : 0.0f) +
                                        controlBlockHeight + kHintBottomPadding);
            } else if (hasValueLine(row)) {
                const float hintHeight =
                    row.showHint
                        ? measureTextHeight(painter, row.hint, labelW, fluent::font_sizes::caption)
                        : 0.0f;
                const float valueBlockHeight =
                    valueHeight > 0.0f ? kTitleHintGap + valueHeight : 0.0f;
                const float hintBlockHeight =
                    hintHeight > 0.0f ? kTitleHintGap + hintHeight : 0.0f;
                requiredHeight = std::max(
                    requiredHeight, kTitleTopPadding + titleHeight + valueBlockHeight +
                                        hintBlockHeight + kHintBottomPadding);
            } else if (row.kind == ControlKind::Info) {
                const float hintHeight =
                    row.showHint && !row.hint.empty() ? measureHintHeight(painter, row) : 0.0f;
                const float headerBottom =
                    kTitleTopPadding + titleHeight +
                    (hintHeight > 0.0f ? kTitleHintGap + hintHeight : 0.0f);
                const float panelH = infoPanelHeight(row.infoLines.size());
                const float bodyH = panelH > 0.0f ? kInfoPanelTopGap + panelH : 0.0f;
                requiredHeight =
                    std::max(requiredHeight, headerBottom + bodyH + kInfoPanelBottomPad);
            } else if (row.showHint && !row.hint.empty()) {
                const float hintHeight = measureHintHeight(painter, row);
                if (hintHeight > 0.0f) {
                    if (row.kind == ControlKind::ModeGrid) {
                        // ModeGrid 的提示文字在卡片网格下方，行高必须包含
                        // 网格和提示的完整高度，否则多行提示会溢出卡片底边。
                        const float gridH = kModeGridCardH * 2.0f + kModeGridGap;
                        requiredHeight = std::max(
                            requiredHeight, kTitleTopPadding + titleHeight + kModeGridTopGap +
                                                gridH + kModeGridNoteGap + hintHeight +
                                                kHintBottomPadding);
                    } else if (row.id == kIdIdleQuoteBackground) {
                        const float gridH = kIdleQuoteBackgroundCardH * 2.0f +
                                            kIdleQuoteBackgroundCardGap;
                        requiredHeight = std::max(
                            requiredHeight, kTitleTopPadding + titleHeight + kModeGridTopGap +
                                                gridH + kModeGridNoteGap + hintHeight +
                                                kHintBottomPadding);
                    } else if (row.id == kIdHoverControlStyle) {
                        requiredHeight = std::max(
                            requiredHeight, kTitleTopPadding + titleHeight + kModeGridTopGap +
                                                kHoverControlStyleCardH + kModeGridNoteGap +
                                                hintHeight + kHintBottomPadding);
                    } else if (row.id == kIdInterludeIndicatorStyle) {
                        requiredHeight = std::max(
                            requiredHeight, kTitleTopPadding + titleHeight + kModeGridTopGap +
                                                kInterludeStyleCardH + kModeGridNoteGap +
                                                hintHeight + kHintBottomPadding);
                    } else {
                        requiredHeight = std::max(
                            requiredHeight, kTitleTopPadding + titleHeight + kTitleHintGap +
                                                hintHeight + kHintBottomPadding);
                    }
                }
            } else if (measuredTitleHeight > 0.0f) {
                requiredHeight = std::max(requiredHeight, kTitleTopPadding + titleHeight +
                                                           kHintBottomPadding);
            }
            if (std::fabs(row.titleHeight - titleHeight) > 0.5f ||
                std::fabs(row.valueHeight - valueHeight) > 0.5f ||
                std::fabs(row.height - requiredHeight) > 0.5f) {
                row.titleHeight = titleHeight;
                row.valueHeight = valueHeight;
                row.height = requiredHeight;
                changed = true;
            }
        }
        if (updateGroupBanners(painter))
            changed = true;
        if (changed)
            layout();
    }

    // 以分组标题分隔的连续设置行为一组；预览卡承载的主开关不计入任何组。
    template <typename Visit>
    void forEachGroup(const std::vector<Row>& pageRows, Visit visit) const {
        const auto grouped = [&](const Row& row) {
            return row.kind != ControlKind::Header && !isHeroMaster(row);
        };
        for (size_t first = 0; first < pageRows.size();) {
            if (!grouped(pageRows[first])) {
                ++first;
                continue;
            }
            size_t end = first + 1;
            while (end < pageRows.size() && grouped(pageRows[end]))
                ++end;
            visit(first, end);
            first = end;
        }
    }

    int pageOfRow(int id) const {
        if (id == 0)
            return -1;
        if (sections_.isScopeRow(id))
            return sections_.scopeRowOnPage(activePage, id) ? activePage : kTaskbarModePage;
        for (int page = 0; page < kSettingsPageCount; ++page) {
            for (const auto& row : sections_.rows[page]) {
                if (row.id == id)
                    return page;
            }
        }
        return -1;
    }

    // 整组设置均不可用且原因指向其他页面（或没有可跳转的设置）时，在组顶部说明原因；
    // 依赖本页上级设置的情况用户可直接看到，不重复提示。返回提示条是否变化。
    bool updateGroupBanners(fluent::FluentDialogSurface::Painter& painter) {
        std::vector<GroupBanner> next;
        const auto& pageRows = sections_.rows[activePage];
        const float contentW = contentViewportRect.right - contentViewportRect.left;
        forEachGroup(pageRows, [&](size_t first, size_t end) {
            size_t reasonRow = end;
            for (size_t i = first; i < end; ++i) {
                if (pageRows[i].kind == ControlKind::Info)
                    continue;
                if (pageRows[i].enabled)
                    return;
                if (reasonRow == end)
                    reasonRow = i;
            }
            if (reasonRow == end)
                return;
            const NoticeParts parts = sections_.disabledReason(pageRows[reasonRow].id);
            if (parts.empty())
                return;
            int targetId = 0;
            for (const auto& part : parts) {
                if (part.rowId != 0) {
                    targetId = part.rowId;
                    break;
                }
            }
            const int targetPage = pageOfRow(targetId);
            if (targetId != 0 && targetPage == activePage)
                return;
            GroupBanner banner;
            banner.firstRow = first;
            banner.text = formatNoticeParts(parts);
            banner.targetId = targetPage >= 0 ? targetId : 0;
            banner.targetPage = targetPage;
            if (banner.text.empty() ||
                std::any_of(next.begin(), next.end(),
                            [&](const GroupBanner& shown) { return shown.text == banner.text; }))
                return;
            const float textW =
                contentW - kBannerPadX * 2.0f - kBannerIconSize - 10.0f -
                (banner.targetId != 0 ? kBannerButtonW + 16.0f : 0.0f);
            const float textH =
                measureTextHeight(painter, banner.text, std::max(40.0f, textW),
                                  fluent::font_sizes::label);
            banner.height = std::max(kBannerButtonH, textH) + kBannerPadY * 2.0f;
            next.push_back(std::move(banner));
        });
        const bool same =
            next.size() == groupBanners.size() &&
            std::equal(next.begin(), next.end(), groupBanners.begin(),
                       [](const GroupBanner& a, const GroupBanner& b) {
                           return a.firstRow == b.firstRow && a.text == b.text &&
                                  a.targetId == b.targetId &&
                                  std::fabs(a.height - b.height) <= 0.5f;
                       });
        if (same)
            return false;
        groupBanners = std::move(next);
        return true;
    }

    const GroupBanner* bannerForRow(size_t index) const {
        for (const auto& banner : groupBanners) {
            if (banner.firstRow == index)
                return &banner;
        }
        return nullptr;
    }

    // 切到设置所在页面，滚动到该行并短暂高亮；搜索结果与提示条跳转共用。
    void revealSetting(int page, int id) {
        showPage(page);
        surface.invalidate();
        UpdateWindow(hwnd);
        bool scopeFocus = false;
        if (auto* row = findRow(id); row && sections_.isScopeRow(id)) {
            // 作用域栏不在滚动内容中，直接以焦点框标出。
            scopeFocus = row->enabled;
            focusedId = row->enabled ? id : kIdNav;
        } else if (row) {
            setContentScroll(contentScroll + row->cardRect.top - contentViewportRect.top - 12.0f);
            startSearchLocateHighlight(id);
            focusedId = row->enabled ? id : kIdNav;
        }
        SetFocus(hwnd);
        focusVisible = scopeFocus;
        surface.invalidate();
    }

    // 显示器控件紧跟页面标题文字，从左向右依次为显示器选择、显示开关和同步按钮；
    // 空间不足时只压缩选择按钮并省略文字。各行 cardRect 即其可点击区域。
    void layoutMonitorScope() {
        monitorScopeRect = D2D1::RectF(0, 0, 0, 0);
        monitorScopeSeparatorX = 0.0f;
        if (!sections_.monitorScopeVisible(activePage))
            return;
        const D2D1_RECT_F& title = pageTitleRects[activePage];
        const float centerY = (title.top + title.bottom) * 0.5f;
        const float top = centerY - fluent::metrics::controlHeight * 0.5f;
        const float bottom = top + fluent::metrics::controlHeight;
        Row* selector = findRow(kIdTaskbarMonitor);
        Row* toggle = findRow(kIdMonitorEnabled);
        Row* sync = findRow(kIdApplyMonitorToAll);
        if (selector && !sections_.scopeRowOnPage(activePage, selector->id))
            selector = nullptr;
        if (toggle && !sections_.scopeRowOnPage(activePage, toggle->id))
            toggle = nullptr;
        if (sync && !sections_.scopeRowOnPage(activePage, sync->id))
            sync = nullptr;
        const float left = title.left + scopeTitleTextW + 16.0f;
        float trailingW = 0.0f;
        if (toggle)
            trailingW += kScopeGap * 2.0f + scopeToggleLabelW + kScopeIconTextGap + toggle->controlW;
        if (sync)
            trailingW += kScopeGap + scopeSyncW;
        float x = left;
        if (selector) {
            const float width = std::max(kScopeSelectorMinW,
                                         std::min(scopeSelectorW, title.right - left - trailingW));
            selector->controlRect = D2D1::RectF(x, top, x + width, bottom);
            selector->cardRect = selector->controlRect;
            x = selector->controlRect.right;
        }
        if (toggle) {
            monitorScopeSeparatorX = std::round(x + kScopeGap);
            const float labelLeft = monitorScopeSeparatorX + kScopeGap;
            toggle->labelRect =
                D2D1::RectF(labelLeft, top, labelLeft + scopeToggleLabelW, bottom);
            const float toggleLeft = toggle->labelRect.right + kScopeIconTextGap;
            toggle->controlRect = D2D1::RectF(toggleLeft, centerY - 10.0f,
                                              toggleLeft + toggle->controlW, centerY + 10.0f);
            toggle->cardRect = D2D1::RectF(labelLeft, top, toggle->controlRect.right, bottom);
            x = toggle->controlRect.right;
        }
        if (sync) {
            const float syncLeft = x + kScopeGap;
            sync->controlRect = D2D1::RectF(syncLeft, top, syncLeft + scopeSyncW, bottom);
            sync->cardRect = sync->controlRect;
            x = sync->controlRect.right;
        }
        monitorScopeRect = D2D1::RectF(left, top, x, bottom);
    }

    // 按实测文字宽度更新控件尺寸；宽度变化时只重排标题行，不影响内容区布局。
    void measureMonitorScope(fluent::FluentDialogSurface::Painter& painter) {
        auto* format = painter.textFormat(fluent::font_sizes::label, 400, false, true);
        if (!format)
            return;
        const auto measure = [&](int id) {
            const Row* row = findRow(id);
            if (!row)
                return 0.0f;
            return std::ceil(painter.measureTextWidth(
                id == kIdMonitorEnabled ? row->text : row->controlText, format));
        };
        const float titleW = std::ceil(painter.measureTextWidth(
            pageTitles[activePage], pageTitleFormat(painter)));
        const float selectorW = kScopeButtonPadX * 2.0f + kRowIconSize + kScopeIconTextGap +
                                measure(kIdTaskbarMonitor) + kScopeIconTextGap + kScopeChevronW;
        const float toggleLabelW = measure(kIdMonitorEnabled);
        const float syncW = kScopeButtonPadX * 2.0f + kRowIconSize + kScopeIconTextGap +
                            measure(kIdApplyMonitorToAll);
        const auto differs = [](float a, float b) { return std::fabs(a - b) > 0.5f; };
        if (!differs(titleW, scopeTitleTextW) && !differs(selectorW, scopeSelectorW) &&
            !differs(toggleLabelW, scopeToggleLabelW) && !differs(syncW, scopeSyncW))
            return;
        scopeTitleTextW = titleW;
        scopeSelectorW = selectorW;
        scopeToggleLabelW = toggleLabelW;
        scopeSyncW = syncW;
        layoutMonitorScope();
    }

    void layout() {
        hintHeightsDirty = true;
        contentTextCache.clear();
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const float s = surface.dipScale();
        const float w = std::max(0.0f, static_cast<float>(rc.right - rc.left) / s);
        const float h = std::max(0.0f, static_cast<float>(rc.bottom - rc.top) / s);

        const float titleBarH = customFrame() ? kTitleBarH : 0.0f;
        const float captionButtonsLeft = caption_.buttonsLeft();
        if (customFrame()) {
            // 搜索框在标题栏中居中，并避开左侧窗口标题和右侧系统按钮。
            const float triggerW = std::clamp(std::round(w * 0.34f), 260.0f, 420.0f);
            float triggerLeft = std::round((w - triggerW) * 0.5f);
            triggerLeft = std::min(triggerLeft, captionButtonsLeft - 16.0f - triggerW);
            triggerLeft = std::max(triggerLeft, 120.0f);
            search_.setTriggerRect(D2D1::RectF(triggerLeft, 8.0f, triggerLeft + triggerW, 40.0f));
        } else {
            search_.setTriggerRect(D2D1::RectF(16.0f, 14.0f, 12.0f + kNavW - 4.0f, 48.0f));
        }
        const float navTop = customFrame() ? titleBarH + 4.0f : 58.0f;
        navRect = D2D1::RectF(12.0f, navTop, 12.0f + kNavW, std::max(navTop, h - 12.0f));
        float navY = navRect.top;
        for (int group = 0; group < kNavGroupCount; ++group) {
            navGroupLabelRects[group] = D2D1::RectF(navRect.left + kNavIconLeft, navY,
                                                    navRect.right - 12.0f, navY + kNavGroupLabelH);
            navY += kNavGroupLabelH;
            const int end =
                group + 1 < kNavGroupCount ? kNavGroupStart[group + 1] : kSettingsPageCount;
            for (int slot = kNavGroupStart[group]; slot < end; ++slot) {
                navItemRects[kNavOrder[slot]] =
                    D2D1::RectF(navRect.left, navY, navRect.right, navY + kNavItemH);
                navY += kNavItemH;
            }
        }
        for (int i = 0; i < kSettingsPageCount; ++i) {
            pageTitleIconRects[i] = D2D1::RectF(0, 0, 0, 0);
            pageTitleRects[i] = D2D1::RectF(0, 0, 0, 0);
        }

        const float contentLeft = 12.0f + kNavW + 16.0f;
        const float footerTop = h - 24.0f - kFooterItemCount * kFooterItemH - 20.0f;
        // 导航项和选中指示条共用未滚动的坐标。底部入口、版本和顶部搜索框固定。
        const float navBottom = std::max(navTop, footerTop - 8.0f);
        const bool navResized = navTop != navViewport.top || navBottom != navViewport.bottom;
        navViewport = D2D1::RectF(navRect.left, navTop, navRect.right, navBottom);
        navMaxScroll = std::max(0.0f, navY - navBottom);
        navView.layout(navViewport, navY - navTop, surface.dpi());
        updateNavBar();
        if (navResized)
            revealActiveNavItem();
        for (int index = 0; index < kFooterItemCount; ++index) {
            footerItemRects[index] = D2D1::RectF(
                navRect.left + 4.0f, footerTop + index * kFooterItemH,
                navRect.right - 4.0f, footerTop + (index + 1) * kFooterItemH);
        }
        versionRect = D2D1::RectF(navRect.left + kNavIconLeft, h - 36.0f,
                                  navRect.right - 12.0f, h - 16.0f);
        const float availableContentW = std::max(20.0f, w - contentLeft - 24.0f);
        const float contentW = std::min(availableContentW, kContentMaxWidthDip);
        // 内容达到最大宽度后，在导航栏右侧的可用区域内居中。
        const float contentX = contentLeft + (availableContentW - contentW) * 0.5f;
        const float pageTitleTop = customFrame() ? titleBarH + 2.0f : 12.0f;
        const float pageTitleIconTop = pageTitleTop + (kPageTitleH - kPageTitleIconSize) * 0.5f;
        pageTitleIconRects[activePage] =
            D2D1::RectF(contentX, pageTitleIconTop, contentX + kPageTitleIconSize,
                        pageTitleIconTop + kPageTitleIconSize);
        pageTitleRects[activePage] =
            D2D1::RectF(contentX + kPageTitleIconSize + kPageTitleIconTextGap, pageTitleTop,
                        contentX + contentW, pageTitleTop + kPageTitleH);
        const auto clearGeometry = [](Row& row) {
            row.cardRect = D2D1::RectF(0, 0, 0, 0);
            row.iconRect = D2D1::RectF(0, 0, 0, 0);
            row.labelRect = D2D1::RectF(0, 0, 0, 0);
            row.valueRect = D2D1::RectF(0, 0, 0, 0);
            row.hintRect = D2D1::RectF(0, 0, 0, 0);
            row.controlRect = D2D1::RectF(0, 0, 0, 0);
            row.artworkRect = D2D1::RectF(0, 0, 0, 0);
            row.addAppRect = D2D1::RectF(0, 0, 0, 0);
            row.appItemRects.clear();
            row.appEditRects.clear();
            row.appDeleteRects.clear();
            row.appToggleRects.clear();
            row.optionRects.clear();
            row.hintLinkRects.clear();
        };
        const float contentTop = pageTitleTop + kPageTitleH + 12.0f;
        for (auto& row : sections_.scopeRows)
            clearGeometry(row);
        layoutMonitorScope();
        const float contentBottom = std::max(contentTop, h - 12.0f);
        contentViewportRect =
            D2D1::RectF(contentX, contentTop, contentX + contentW, contentBottom);
        if (contentWindow) {
            const int left = static_cast<int>(std::floor(contentViewportRect.left * s));
            const int top = static_cast<int>(std::floor(contentViewportRect.top * s));
            const int right = static_cast<int>(std::ceil(contentViewportRect.right * s));
            const int bottom = static_cast<int>(std::ceil(contentViewportRect.bottom * s));
            SetWindowPos(contentWindow, nullptr, left, top, std::max(1, right - left),
                         std::max(1, bottom - top), SWP_NOZORDER | SWP_NOACTIVATE);
        }
        contentLayerReady = false;

        float contentEnd = contentTop;
        auto& pageRows = sections_.rows[activePage];
        const bool hero = page_visuals::pageHasHero(activePage);
        if (hero)
            contentEnd += kHeroH + kGroupGap;
        for (size_t i = 0; i < pageRows.size(); ++i) {
            auto& row = pageRows[i];
            // 同组设置连续排列，仅在标题和分组之间留白。
            row.gapAfter = row.kind == ControlKind::Header ? kRowGap : 0.0f;
            if (i + 1 < pageRows.size() && pageRows[i + 1].kind == ControlKind::Header)
                row.gapAfter = kGroupGap;
            if (isHeroMaster(row))
                continue;
            if (const GroupBanner* banner = bannerForRow(i))
                contentEnd += banner->height;
            contentEnd += row.height + row.gapAfter;
        }
        if (!sections_.rows[activePage].empty())
            contentEnd -= sections_.rows[activePage].back().gapAfter;
        contentHeight = std::max(0.0f, contentEnd - contentTop);
        const float viewportHeight =
            std::max(0.0f, contentViewportRect.bottom - contentViewportRect.top);
        contentMaxScroll = std::max(0.0f, contentHeight - viewportHeight);
        contentScroll = std::clamp(contentScroll, 0.0f, contentMaxScroll);
        contentPaintScroll = std::round(contentScroll * surface.dipScale()) / surface.dipScale();
        updateScrollBarGeometry();

        float y = contentTop - contentPaintScroll;
        for (auto& page : sections_.rows) {
            for (auto& row : page)
                clearGeometry(row);
        }
        heroRect = heroPanelRect = heroTextRect = D2D1::RectF(0, 0, 0, 0);
        if (hero) {
            heroRect = D2D1::RectF(contentX, y, contentX + contentW, y + kHeroH);
            heroPanelRect = D2D1::RectF(heroRect.left + kHeroPad, heroRect.top + kHeroPad,
                                        heroRect.left + kHeroPad + kHeroPanelW,
                                        heroRect.bottom - kHeroPad);
            float textRight = heroRect.right - 20.0f;
            if (Row* master = heroMasterRow()) {
                // 主开关以整张预览卡为卡片区域，只有开关本身响应点击。
                const float centerY = (heroRect.top + heroRect.bottom) * 0.5f;
                master->cardRect = heroRect;
                master->controlRect = D2D1::RectF(heroRect.right - 20.0f - master->controlW,
                                                  centerY - 12.0f, heroRect.right - 20.0f,
                                                  centerY + 12.0f);
                master->labelRect = D2D1::RectF(master->controlRect.left - 8.0f - 32.0f,
                                                centerY - 12.0f, master->controlRect.left - 8.0f,
                                                centerY + 12.0f);
                textRight = heroRect.right - 20.0f - kHeroMasterW;
            }
            heroTextRect = D2D1::RectF(heroPanelRect.right + 20.0f, heroRect.top + kHeroPad,
                                       std::max(heroPanelRect.right + 60.0f, textRight),
                                       heroRect.bottom - kHeroPad);
            y += kHeroH + kGroupGap;
        }

        for (size_t index = 0; index < pageRows.size(); ++index) {
            auto& row = pageRows[index];
            if (isHeroMaster(row))
                continue;
            const float rowH = row.height;
            if (row.kind == ControlKind::Header) {
                // 分组标题无卡片，文字贴内容区左缘、垂直居中
                row.labelRect = D2D1::RectF(contentX + 4.0f, y, contentX + contentW,
                                            y + rowH);
                y += rowH + row.gapAfter;
                continue;
            }
            for (auto& banner : groupBanners) {
                if (banner.firstRow != index)
                    continue;
                banner.rect = D2D1::RectF(contentX, y, contentX + contentW, y + banner.height);
                const float textLeft = contentX + kBannerPadX + kBannerIconSize + 10.0f;
                float textRight = contentX + contentW - kBannerPadX;
                banner.buttonRect = D2D1::RectF(0, 0, 0, 0);
                if (banner.targetId != 0) {
                    const float centerY = y + banner.height * 0.5f;
                    banner.buttonRect = D2D1::RectF(
                        textRight - kBannerButtonW, centerY - kBannerButtonH * 0.5f, textRight,
                        centerY + kBannerButtonH * 0.5f);
                    textRight = banner.buttonRect.left - 16.0f;
                }
                banner.textRect = D2D1::RectF(textLeft, y + kBannerPadY,
                                              std::max(textLeft + 40.0f, textRight),
                                              y + banner.height - kBannerPadY);
                y += banner.height;
            }
            row.cardRect = D2D1::RectF(contentX, y, contentX + contentW, y + rowH);
            const float innerX = contentX + 16.0f + (row.nested ? kNestedIndent : 0.0f);
            const float innerRight = contentX + contentW - 16.0f;
            const float labelX = innerX + kRowIconSlotW;
            const auto placeIcon = [&](float titleTop) {
                const float iconTop = titleTop +
                                      (row.titleHeight - kRowIconSize) * 0.5f;
                row.iconRect = D2D1::RectF(innerX, iconTop, innerX + kRowIconSize,
                                           iconTop + kRowIconSize);
            };
            if (row.id == kIdIdleApps) {
                const float titleTop = y + kTitleTopPadding;
                placeIcon(titleTop);
                const float toggleLeft = innerRight - kIdleAppNamesToggleW;
                const float toggleLabelRight = toggleLeft - kIdleAppNamesToggleGap;
                const float toggleLabelLeft = toggleLabelRight - kIdleAppNamesToggleLabelW;
                row.labelRect = D2D1::RectF(labelX, titleTop,
                                            std::max(labelX, toggleLabelLeft - kIdleAppNamesToggleGap),
                                            titleTop + row.titleHeight);
                row.controlRect = D2D1::RectF(toggleLeft, titleTop, innerRight,
                                              titleTop + row.titleHeight);
                const float hintTop = titleTop + row.titleHeight + kTitleHintGap;
                row.hintRect = D2D1::RectF(labelX, hintTop, innerRight,
                                           hintTop + 30.0f);
                const float listTop = y + kIdleAppsListTop;
                const size_t count = sections_.state.idleApps.size();
                row.appItemRects.reserve(count);
                row.appEditRects.reserve(count);
                row.appDeleteRects.reserve(count);
                for (size_t i = 0; i < count; ++i) {
                    const float itemTop = listTop + static_cast<float>(i) * kIdleAppItemH;
                    row.appItemRects.push_back(
                        D2D1::RectF(innerX, itemTop, innerRight, itemTop + 44.0f));
                    row.appEditRects.push_back(
                        D2D1::RectF(innerRight - 2.0f * kIdleAppActionW -
                                        kIdleAppActionGap - 12.0f,
                                    itemTop + 10.0f,
                                    innerRight - kIdleAppActionW - kIdleAppActionGap - 12.0f,
                                    itemTop + 40.0f));
                    row.appDeleteRects.push_back(
                        D2D1::RectF(innerRight - kIdleAppActionW - 12.0f, itemTop + 10.0f,
                                    innerRight - 12.0f, itemTop + 40.0f));
                }
                row.addAppRect = D2D1::RectF(
                    innerX + (innerRight - innerX - 132.0f) * 0.5f,
                    y + rowH - 44.0f,
                    innerX + (innerRight - innerX + 132.0f) * 0.5f,
                    y + rowH - 12.0f);
                y += rowH + row.gapAfter;
                continue;
            }
            if (row.id == kIdPlugins) {
                const float titleTop = y + kTitleTopPadding;
                placeIcon(titleTop);
                row.labelRect = D2D1::RectF(labelX, titleTop, innerRight,
                                            titleTop + row.titleHeight);
                const float hintTop = titleTop + row.titleHeight + kTitleHintGap;
                row.hintRect = D2D1::RectF(labelX, hintTop, innerRight, hintTop + 30.0f);
                const float listTop = y + kIdleAppsListTop;
                const size_t count = sections_.state.plugins.size();
                row.appItemRects.reserve(count);
                row.appDeleteRects.reserve(count);
                row.appToggleRects.reserve(count);
                for (size_t i = 0; i < count; ++i) {
                    const float itemTop = listTop + static_cast<float>(i) * kIdleAppItemH;
                    const float actionLeft = innerRight - kPluginActionW - 12.0f;
                    const float toggleRight = actionLeft - kPluginToggleGap;
                    row.appItemRects.push_back(
                        D2D1::RectF(innerX, itemTop, innerRight, itemTop + 44.0f));
                    row.appDeleteRects.push_back(
                        D2D1::RectF(actionLeft, itemTop + 7.0f, innerRight - 12.0f,
                                    itemTop + 37.0f));
                    row.appToggleRects.push_back(
                        D2D1::RectF(toggleRight - kPluginToggleW, itemTop + 12.0f, toggleRight,
                                    itemTop + 32.0f));
                }
                y += rowH + row.gapAfter;
                continue;
            }
            if (row.id == kIdCacheList) {
                const float titleTop = y + kTitleTopPadding;
                placeIcon(titleTop);
                row.labelRect = D2D1::RectF(labelX, titleTop, innerRight,
                                            titleTop + row.titleHeight);
                const float hintTop = titleTop + row.titleHeight + kTitleHintGap;
                row.hintRect = D2D1::RectF(labelX, hintTop, innerRight, hintTop + 30.0f);
                const float listTop = y + kIdleAppsListTop;
                const auto& items = sections_.state.cacheItems;
                row.appItemRects.reserve(items.size());
                row.appDeleteRects.reserve(items.size());
                float itemTop = listTop;
                for (size_t i = 0; i < items.size(); ++i) {
                    if (i > 0 && items[i].protectedAsset && !items[i - 1].protectedAsset)
                        itemTop += kCacheProtectedGap;
                    const float actionLeft = innerRight - kPluginActionW - 12.0f;
                    row.appItemRects.push_back(
                        D2D1::RectF(innerX, itemTop, innerRight, itemTop + 44.0f));
                    row.appDeleteRects.push_back(
                        D2D1::RectF(actionLeft, itemTop + 7.0f, innerRight - 12.0f,
                                    itemTop + 37.0f));
                    itemTop += kIdleAppItemH;
                }
                y += rowH + row.gapAfter;
                continue;
            }
            if (row.id == kIdGenericSmtcApps || row.id == kIdCustomLocalLyricsPlayers ||
                row.id == kIdAiTrackMatchFirstPlayers || row.id == kIdPlayerOpenRules ||
                row.id == kIdPlaybackPriority) {
                const float titleTop = y + kTitleTopPadding;
                placeIcon(titleTop);
                row.labelRect = D2D1::RectF(labelX, titleTop, innerRight,
                                            titleTop + row.titleHeight);
                const float hintTop = titleTop + row.titleHeight + kTitleHintGap;
                row.hintRect = D2D1::RectF(labelX, hintTop, innerRight, hintTop + 30.0f);
                const float listTop = y + kIdleAppsListTop;
                const size_t count =
                    row.id == kIdAiTrackMatchFirstPlayers
                        ? sections_.state.aiTrackMatchFirstPlayers.size()
                    : row.id == kIdPlayerOpenRules
                        ? sections_.state.playerOpenRules.size()
                    : row.id == kIdPlaybackPriority
                        ? sections_.state.playbackPriorities.size()
                    : row.id == kIdCustomLocalLyricsPlayers
                        ? (sections_.state.customLocalLyricsScope == 1
                               ? sections_.state.customLocalLyricsPlayers.size()
                               : 0)
                        : (sections_.state.genericSmtcFilterMode == 0
                               ? 0
                               : sections_.state.genericSmtcRules.size());
                row.appItemRects.reserve(count);
                row.appDeleteRects.reserve(count);
                for (size_t i = 0; i < count; ++i) {
                    const float itemTop = listTop + static_cast<float>(i) * kIdleAppItemH;
                    row.appItemRects.push_back(
                        D2D1::RectF(innerX, itemTop, innerRight, itemTop + 44.0f));
                    row.appDeleteRects.push_back(
                        D2D1::RectF(innerRight - kIdleAppActionW - 12.0f, itemTop + 10.0f,
                                    innerRight - 12.0f, itemTop + 40.0f));
                }
                row.addAppRect = D2D1::RectF(
                    innerX + (innerRight - innerX - 132.0f) * 0.5f,
                    y + rowH - 44.0f,
                    innerX + (innerRight - innerX + 132.0f) * 0.5f,
                    y + rowH - 12.0f);
                y += rowH + row.gapAfter;
                continue;
            }
            if (row.id == kIdCoverEffect) {
                const float titleTop = y + kTitleTopPadding;
                placeIcon(titleTop);
                row.labelRect = D2D1::RectF(labelX, titleTop, innerRight,
                                            titleTop + row.titleHeight);

                const float gridTop = titleTop + row.titleHeight + kModeGridTopGap;
                const float gridRows = static_cast<float>((row.options.size() + 1) / 2);
                row.controlRect = D2D1::RectF(
                    innerX, gridTop, innerRight,
                    gridTop + kCoverEffectCardH * gridRows +
                        kCoverEffectCardGap * std::max(0.0f, gridRows - 1.0f));
                if (row.showHint) {
                    const float hintTop = row.controlRect.bottom + kModeGridNoteGap;
                    row.hintRect = D2D1::RectF(labelX, hintTop, innerRight,
                                              y + rowH - kHintBottomPadding);
                }
                y += rowH + row.gapAfter;
                continue;
            }
            if (row.id == kIdIdleQuoteBackground) {
                const float titleTop = y + kTitleTopPadding;
                placeIcon(titleTop);
                row.labelRect = D2D1::RectF(labelX, titleTop, innerRight,
                                            titleTop + row.titleHeight);

                const float gridTop = titleTop + row.titleHeight + kModeGridTopGap;
                const float gridH = kIdleQuoteBackgroundCardH * 2.0f +
                                    kIdleQuoteBackgroundCardGap;
                row.controlRect = D2D1::RectF(innerX, gridTop, innerRight, gridTop + gridH);
                if (row.showHint) {
                    const float hintTop = row.controlRect.bottom + kModeGridNoteGap;
                    row.hintRect = D2D1::RectF(labelX, hintTop, innerRight,
                                              y + rowH - kHintBottomPadding);
                }
                y += rowH + row.gapAfter;
                continue;
            }
            if (row.id == kIdHoverControlStyle) {
                const float titleTop = y + kTitleTopPadding;
                placeIcon(titleTop);
                row.labelRect = D2D1::RectF(labelX, titleTop, innerRight,
                                            titleTop + row.titleHeight);

                const float gridTop = titleTop + row.titleHeight + kModeGridTopGap;
                row.controlRect = D2D1::RectF(
                    innerX, gridTop, innerRight, gridTop + kHoverControlStyleCardH);
                if (row.showHint) {
                    const float hintTop = row.controlRect.bottom + kModeGridNoteGap;
                    row.hintRect = D2D1::RectF(labelX, hintTop, innerRight,
                                              y + rowH - kHintBottomPadding);
                }
                y += rowH + row.gapAfter;
                continue;
            }
            if (row.id == kIdSongToastPosition || row.id == kIdBatteryAlertPosition) {
                const float titleTop = y + kTitleTopPadding;
                placeIcon(titleTop);
                row.labelRect = D2D1::RectF(labelX, titleTop, innerRight,
                                            titleTop + row.titleHeight);

                const float gridTop = titleTop + row.titleHeight + kModeGridTopGap;
                row.controlRect = D2D1::RectF(
                    innerX, gridTop, innerRight,
                    gridTop + kSongToastPositionCardH * 2.0f + kSongToastPositionCardGap);
                y += rowH + row.gapAfter;
                continue;
            }
            if (row.id == kIdSpectrumStyle) {
                const float titleTop = y + kTitleTopPadding;
                placeIcon(titleTop);
                row.labelRect = D2D1::RectF(labelX, titleTop, innerRight,
                                            titleTop + row.titleHeight);

                const float gridTop = titleTop + row.titleHeight + kModeGridTopGap;
                row.controlRect = D2D1::RectF(
                    innerX, gridTop, innerRight,
                    gridTop + kSpectrumStyleCardH * 2.0f + kSpectrumStyleCardGap);
                y += rowH + row.gapAfter;
                continue;
            }
            if (row.id == kIdInterludeIndicatorStyle) {
                const float titleTop = y + kTitleTopPadding;
                placeIcon(titleTop);
                row.labelRect = D2D1::RectF(labelX, titleTop, innerRight,
                                            titleTop + row.titleHeight);

                const float gridTop = titleTop + row.titleHeight + kModeGridTopGap;
                row.controlRect = D2D1::RectF(innerX, gridTop, innerRight,
                                              gridTop + kInterludeStyleCardH);
                if (row.showHint) {
                    const float hintTop = row.controlRect.bottom + kModeGridNoteGap;
                    row.hintRect = D2D1::RectF(labelX, hintTop, innerRight,
                                               y + rowH - kHintBottomPadding);
                }
                y += rowH + row.gapAfter;
                continue;
            }
            if (row.id == kIdSpectrumBackground || row.id == kIdSpectrumGradient ||
                isSpectrumEffectRow(row.id) || isLyricEffectRow(row.id)) {
                const float controlX = innerRight - row.controlW;
                const float controlH = 24.0f;
                const float availableW = std::max(0.0f, controlX - innerX);
                const float artworkW = std::min(
                    kSpectrumBackgroundArtworkMaxW,
                    std::max(kSpectrumBackgroundArtworkMinW, availableW * 0.42f));
                const float artworkRight = controlX - kSpectrumBackgroundArtworkGap;
                const float artworkLeft = std::max(innerX, artworkRight - artworkW);
                const float labelRight = std::max(labelX + 20.0f,
                                                  artworkLeft - kSpectrumBackgroundArtworkGap);
                const float titleTop = row.showHint ? y + kTitleTopPadding
                                                    : y + (rowH - row.titleHeight) * 0.5f;
                placeIcon(titleTop);
                row.labelRect = D2D1::RectF(labelX, titleTop, labelRight,
                                            titleTop + row.titleHeight);
                if (row.showHint) {
                    row.hintRect = D2D1::RectF(labelX,
                        titleTop + row.titleHeight + kTitleHintGap, labelRight,
                        y + rowH - kHintBottomPadding);
                }
                const float artworkH = isSpectrumEffectRow(row.id) || isLyricEffectRow(row.id) ||
                                               row.id == kIdSpectrumGradient
                                           ? kSpectrumEffectArtworkH : kSpectrumBackgroundArtworkH;
                const float artworkTop = y + (rowH - artworkH) * 0.5f;
                row.artworkRect = D2D1::RectF(artworkLeft, artworkTop, artworkRight,
                                              artworkTop + artworkH);
                const float controlY = y + (rowH - controlH) * 0.5f;
                row.controlRect = D2D1::RectF(controlX, controlY,
                                              controlX + row.controlW, controlY + controlH);
                y += rowH + row.gapAfter;
                continue;
            }
            if (row.kind == ControlKind::ModeGrid) {
                const float titleTop = y + kTitleTopPadding;
                placeIcon(titleTop);
                row.labelRect = D2D1::RectF(labelX, titleTop, innerRight,
                                            titleTop + row.titleHeight);

                const float gridTop = titleTop + row.titleHeight + kModeGridTopGap;
                const float gridH = kModeGridCardH * 2.0f + kModeGridGap;
                const float gridBottom = gridTop + gridH;
                row.controlRect = D2D1::RectF(innerX, gridTop, innerRight, gridBottom);

                if (row.showHint) {
                    const float hintTop = gridBottom + kModeGridNoteGap;
                    row.hintRect = D2D1::RectF(labelX, hintTop, innerRight,
                                              y + rowH - kHintBottomPadding);
                }
                y += rowH + row.gapAfter;
                continue;
            }
            if (row.kind == ControlKind::Info) {
                const float titleTop = y + kTitleTopPadding;
                placeIcon(titleTop);
                row.labelRect = D2D1::RectF(labelX, titleTop, innerRight,
                                            titleTop + row.titleHeight);
                const float panelH = infoPanelHeight(row.infoLines.size());
                const float panelBottom = y + rowH - kInfoPanelBottomPad;
                const float panelTop = panelH > 0.0f ? panelBottom - panelH : panelBottom;
                if (row.showHint) {
                    const float hintTop = titleTop + row.titleHeight + kTitleHintGap;
                    const float hintBottom =
                        panelH > 0.0f ? std::max(hintTop, panelTop - kInfoPanelTopGap)
                                      : y + rowH - kHintBottomPadding;
                    row.hintRect = D2D1::RectF(labelX, hintTop, innerRight, hintBottom);
                }
                row.controlRect = panelH > 0.0f
                                      ? D2D1::RectF(innerX, panelTop, innerRight, panelBottom)
                                      : D2D1::RectF(0, 0, 0, 0);
                y += rowH + row.gapAfter;
                continue;
            }

            if (isSegmentedChoice(row)) {
                const float labelRight = row.choiceInline
                    ? innerRight - row.controlW - fluent::metrics::pagePadding : innerRight;
                const float titleTop = row.choiceInline && !row.showHint
                    ? y + (rowH - row.titleHeight) * 0.5f : y + kTitleTopPadding;
                placeIcon(titleTop);
                row.labelRect = D2D1::RectF(labelX, titleTop, labelRight,
                                            titleTop + row.titleHeight);
                const float hintTop = row.labelRect.bottom + kTitleHintGap;
                const float controlTop = row.choiceInline
                    ? y + (rowH - fluent::metrics::controlHeight) * 0.5f
                    : y + rowH - kHintBottomPadding - fluent::metrics::controlHeight;
                row.hintRect = D2D1::RectF(labelX, hintTop, labelRight,
                    row.choiceInline ? y + rowH - kHintBottomPadding
                                     : controlTop - kModeGridTopGap);
                row.controlRect = D2D1::RectF(
                    row.choiceInline ? innerRight - row.controlW : labelX, controlTop, innerRight,
                    controlTop + fluent::metrics::controlHeight);
                y += rowH + row.gapAfter;
                continue;
            }

            const float controlX = innerRight - row.controlW;
            const float labelW = std::max(20.0f, controlX - labelX - 12.0f);
            const float controlH = row.kind == ControlKind::Button
                                       ? fluent::metrics::controlHeight
                                       : 24.0f;
            if (hasValueLine(row)) {
                // 没有说明文字时，标题与当前值作为一个整体垂直居中。
                const float valueBlock =
                    row.valueHeight > 0.0f ? kTitleHintGap + row.valueHeight : 0.0f;
                const float titleTop =
                    row.showHint ? y + kTitleTopPadding
                                 : y + (rowH - row.titleHeight - valueBlock) * 0.5f;
                placeIcon(titleTop);
                row.labelRect = D2D1::RectF(labelX, titleTop, labelX + labelW,
                                            titleTop + row.titleHeight);
                const float valueTop = titleTop + row.titleHeight + kTitleHintGap;
                row.valueRect = D2D1::RectF(labelX, valueTop, labelX + labelW,
                                            valueTop + row.valueHeight);
                const float hintTop = valueTop + row.valueHeight +
                                      (row.valueHeight > 0.0f ? kTitleHintGap : 0.0f);
                row.hintRect = D2D1::RectF(labelX, hintTop, labelX + labelW,
                                           y + rowH - kHintBottomPadding);
            } else if (row.showHint) {
                const float titleTop = y + kTitleTopPadding;
                placeIcon(titleTop);
                row.labelRect = D2D1::RectF(labelX, titleTop, labelX + labelW,
                                            titleTop + row.titleHeight);
                // 提示区域从标题实际高度之后开始，避免窄窗口下标题换行后侵入提示文字。
                const float hintTop = titleTop + row.titleHeight + kTitleHintGap;
                row.hintRect = D2D1::RectF(labelX, hintTop, labelX + labelW,
                                           y + rowH - kHintBottomPadding);
            } else {
                const float titleTop = y + (rowH - row.titleHeight) / 2.0f;
                placeIcon(titleTop);
                row.labelRect = D2D1::RectF(labelX, titleTop, labelX + labelW,
                                            titleTop + row.titleHeight);
            }
            const float controlY = y + (rowH - controlH) / 2.0f;
            row.controlRect = D2D1::RectF(controlX, controlY,
                                          controlX + row.controlW,
                                          controlY + controlH);
            y += rowH + row.gapAfter;
        }
        layoutSliderEditor();
        if (search_.isOpen() || search_.animating())
            layoutSearchPalette();
    }

    float navItemCenterY(int page) const {
        return (navItemRects[page].top + navItemRects[page].bottom) * 0.5f;
    }

    float hoverAmount() const { return motionProgress(hoverStartMs, kHoverFadeMs); }

    float leaveAmount() const {
        return leaveId == 0 ? 0.0f
                            : leaveFrom * (1.0f - motionProgress(leaveStartMs, kHoverFadeMs));
    }

    float hoverWeight(int id, int option) const {
        if (id == 0)
            return 0.0f;
        if (hoverId == id && hoverOption == option)
            return hoverAmount();
        return leaveId == id && leaveOption == option ? leaveAmount() : 0.0f;
    }

    // 悬停目标变化时，新目标淡入、旧目标从当前强度淡出；快速移回旧目标时从剩余强度继续。
    void setHover(int id, int option) {
        if (id == hoverId && option == hoverOption)
            return;
        const bool navOnly = (hoverId == 0 || isNavElement(hoverId)) &&
                             (leaveId == 0 || isNavElement(leaveId)) &&
                             (id == 0 || isNavElement(id));
        const bool animate = hwnd && clientAnimationsEnabled();
        const float resumed = id == leaveId && option == leaveOption ? leaveAmount() : 0.0f;
        if (animate && hoverId != 0) {
            leaveId = hoverId;
            leaveOption = hoverOption;
            leaveFrom = hoverAmount();
            leaveStartMs = GetTickCount64();
        } else {
            leaveId = 0;
            leaveOption = -1;
            leaveFrom = 0.0f;
            leaveStartMs = 0;
        }
        hoverId = id;
        hoverOption = option;
        hoverStartMs = animate && id != 0
                           ? GetTickCount64() -
                                 static_cast<ULONGLONG>(resumed * static_cast<float>(kHoverFadeMs))
                           : 0;
        if (animate)
            startMotionTimer();
        if (navOnly)
            invalidateNav();
        else
            surface.invalidate();
    }

    float togglePosition(const Row& row) const {
        if (toggleMotionId == 0 || row.id != toggleMotionId)
            return -1.0f;
        const float target = row.checked ? 1.0f : 0.0f;
        return toggleMotionFrom + (target - toggleMotionFrom) *
                                      easeOutCubic(motionProgress(toggleMotionStartMs,
                                                                  kToggleMotionMs));
    }

    float currentTogglePosition(const Row& row) const {
        const float position = togglePosition(row);
        return position >= 0.0f ? position : (row.checked ? 1.0f : 0.0f);
    }

    void beginToggleMotion(int id, float from) {
        if (!hwnd || !clientAnimationsEnabled()) {
            toggleMotionId = 0;
            return;
        }
        toggleMotionId = id;
        toggleMotionFrom = from;
        toggleMotionStartMs = GetTickCount64();
        startMotionTimer();
    }

    float segmentPosition(const Row& row) const {
        const float selected = static_cast<float>(row.selected);
        if (segmentMotionId == 0 || row.id != segmentMotionId || segmentMotionTo != row.selected)
            return selected;
        return segmentMotionFrom + (selected - segmentMotionFrom) *
                                       easeOutCubic(motionProgress(segmentMotionStartMs,
                                                                   kSegmentMotionMs));
    }

    // 单选类设置的统一选中入口：分段选择器的滑块从当前位置滑向新选项。
    void selectOption(Row& row, int option) {
        if (option == row.selected)
            return;
        if (isSegmentedChoice(row) && row.selected >= 0 && hwnd && clientAnimationsEnabled()) {
            segmentMotionFrom = segmentPosition(row);
            segmentMotionId = row.id;
            segmentMotionTo = option;
            segmentMotionStartMs = GetTickCount64();
            startMotionTimer();
        }
        row.selected = option;
        onCommand(row.id);
    }

    bool motionActive() const {
        return motionRunning(hoverStartMs, kHoverFadeMs) ||
               (leaveId != 0 && motionRunning(leaveStartMs, kHoverFadeMs)) ||
               (toggleMotionId != 0 && motionRunning(toggleMotionStartMs, kToggleMotionMs)) ||
               (segmentMotionId != 0 && motionRunning(segmentMotionStartMs, kSegmentMotionMs));
    }

    void startMotionTimer() {
        if (!hwnd || motionTimerRunning)
            return;
        motionTimerRunning = SetTimer(hwnd, kMotionTimer, kNavIndicatorFrameMs, nullptr) != 0;
        if (!motionTimerRunning)
            finishMotion();
    }

    // 结束全部帧动画并回到终态；调用方负责之后的重绘。
    void finishMotion() {
        if (hwnd && motionTimerRunning)
            KillTimer(hwnd, kMotionTimer);
        motionTimerRunning = false;
        hoverStartMs = 0;
        leaveId = 0;
        leaveOption = -1;
        leaveFrom = 0.0f;
        leaveStartMs = 0;
        toggleMotionId = 0;
        segmentMotionId = 0;
        segmentMotionTo = -1;
    }

    void advanceMotion() {
        // 只有导航项在过渡时只重绘导航区，避免每帧重绘内容合成层。
        const bool hoverOnly = toggleMotionId == 0 && segmentMotionId == 0;
        const bool navOnly = hoverOnly && (hoverId == 0 || isNavElement(hoverId)) &&
                             (leaveId == 0 || isNavElement(leaveId));
        if (!motionActive())
            finishMotion();
        if (navOnly)
            invalidateNav();
        else
            surface.invalidate();
        UpdateWindow(hwnd);
    }

    void stopNavIndicator() {
        if (hwnd)
            KillTimer(hwnd, kNavIndicatorTimer);
        navIndicatorAnimating = false;
        navIndicatorPosition = navItemCenterY(activePage);
        navIndicatorStretch = 0.0f;
    }

    void advanceNavIndicator() {
        if (!navIndicatorAnimating)
            return;
        const float progress = std::clamp(
            static_cast<float>(GetTickCount64() - navIndicatorStartMs) /
                static_cast<float>(kNavIndicatorDurationMs),
            0.0f, 1.0f);
        if (progress >= 1.0f) {
            stopNavIndicator();
            return;
        }
        float lower = 0.0f;
        float upper = 1.0f;
        for (int iteration = 0; iteration < 16; ++iteration) {
            const float parameter = (lower + upper) * 0.5f;
            const float inverse = 1.0f - parameter;
            const float sample = 3.0f * inverse * inverse * parameter * 0.77f +
                                 3.0f * inverse * parameter * parameter * 0.175f +
                                 parameter * parameter * parameter;
            if (sample < progress)
                lower = parameter;
            else
                upper = parameter;
        }
        const float parameter = (lower + upper) * 0.5f;
        const float eased = parameter * parameter * (3.0f - 2.0f * parameter);
        navIndicatorPosition =
            navIndicatorFrom + (navItemCenterY(activePage) - navIndicatorFrom) * eased;
        navIndicatorStretch = navIndicatorFromStretch * (1.0f - eased) +
                              8.0f * 4.0f * eased * (1.0f - eased);
    }

    void showPage(int page) {
        stopSearchLocateHighlight();
        if (page < 0 || page >= kSettingsPageCount)
            return;
        if (page == activePage) {
            revealActiveNavItem();
            invalidateNav();
            return;
        }
        hideNotice();
        stopContentScroll();
        if (slider_.state().open)
            commitSliderEditor();
        advanceNavIndicator();
        navIndicatorFrom = navIndicatorAnimating ? navIndicatorPosition
                                                 : navItemCenterY(activePage);
        navIndicatorFromStretch = navIndicatorStretch;
        activePage = page;
        const bool animations = clientAnimationsEnabled();
        if (animations && hwnd && IsWindowVisible(hwnd) &&
            SetTimer(hwnd, kNavIndicatorTimer, kNavIndicatorFrameMs, nullptr)) {
            navIndicatorAnimating = true;
            navIndicatorStartMs = GetTickCount64();
        } else {
            stopNavIndicator();
        }
        finishMotion();
        pageEnterPending = animations && hwnd && IsWindowVisible(hwnd);
        hoverId = 0;
        hoverOption = -1;
        pressedId = 0;
        pressedOption = -1;
        focusedId = kIdNav;
        contentScroll = 0.0f;
        groupBanners.clear();
        layout();
        revealActiveNavItem();
        if (activePage == kPerformancePage && sections_.actions.onRefreshCacheUsage)
            sections_.actions.onRefreshCacheUsage();
        if (hwnd)
            surface.invalidate();
    }

    void drawNav(fluent::FluentDialogSurface::Painter& painter) {
        const auto& p = painter.colors();
        // 导航融入窗口底色，右侧设置卡片承担主要的表面层级。
        const bool triggerHovered = hoverId == kIdSettingsSearch;
        const bool triggerPressed = pressedId == kIdSettingsSearch;
        const bool triggerActive = triggerPressed || search_.isOpen();
        const D2D1_COLOR_F triggerFill =
            triggerActive
                ? p.listSelected
                : (triggerHovered
                       ? p.listHover
                       : D2D1::ColorF(p.listHover.r, p.listHover.g, p.listHover.b,
                                      p.listHover.a * 0.85f));
        const D2D1_RECT_F& trigger = search_.triggerRect();
        painter.fillRoundRect(triggerFill, trigger, 6.0f);
        if (focusedId == kIdSettingsSearch && focusVisible) {
            painter.strokeRoundRect(p.accent, trigger, 1.5f, 6.0f);
        } else {
            painter.strokeRoundRect(triggerHovered || search_.isOpen() ? p.controlStroke
                                                                       : p.cardStroke,
                                    trigger, 1.0f, 6.0f);
        }
        const float triggerCenterY = (trigger.top + trigger.bottom) * 0.5f;
        const float triggerIconLeft = trigger.left + 14.0f;
        const D2D1_RECT_F searchIconRect = D2D1::RectF(
            triggerIconLeft, triggerCenterY - kNavIconSize * 0.5f,
            triggerIconLeft + kNavIconSize, triggerCenterY + kNavIconSize * 0.5f);
        if (auto* triggerIconBrush =
                painter.brush(triggerHovered || search_.isOpen() ? p.accent : p.textSecondary)) {
            settings_icon::draw(painter.target(), settings_icon::Kind::Search, searchIconRect,
                                triggerIconBrush, 1.3f);
        }
        const D2D1_RECT_F shortcutBadgeRect =
            D2D1::RectF(trigger.right - 48.0f, triggerCenterY - 9.5f,
                        trigger.right - 7.0f, triggerCenterY + 9.5f);
        painter.fillRoundRect(p.listHover, shortcutBadgeRect, 4.0f);
        painter.strokeRoundRect(p.cardStroke, shortcutBadgeRect, 1.0f, 4.0f);
        painter.drawText(L"Ctrl+F", painter.textFormat(fluent::font_sizes::settings::shortcut, 500, true, true),
                         shortcutBadgeRect, p.textSecondary);
        painter.drawText(L"搜索设置", painter.textFormat(fluent::font_sizes::settings::searchTrigger, 400, false, true),
                         D2D1::RectF(triggerIconLeft + kNavIconSize + 10.0f,
                                     trigger.top, shortcutBadgeRect.left - 6.0f, trigger.bottom),
                         triggerHovered || search_.isOpen() ? p.text : p.textSecondary);

        // 选中指示条随列表层绘制；根表面也推进一次，保证列表层未就绪时指示条计时器仍能结束。
        advanceNavIndicator();
        drawScrollBar(painter, navBar, kIdNavScrollBar);

        const wchar_t* footerLabels[] = {L"新手引导", L"文档中心", L"问题反馈", L"关于与更新"};
        const settings_icon::Kind footerIcons[] = {
            settings_icon::Kind::Guide, settings_icon::Kind::Book,
            settings_icon::Kind::Feedback, settings_icon::Kind::Info};
        for (int index = 0; index < kFooterItemCount; ++index) {
            const int id = kFooterItemIds[index];
            const auto& rect = footerItemRects[index];
            if (pressedId == id && hoverId == id) {
                painter.fillRoundRect(p.controlPressed, rect, 6.0f);
            } else if (const float hover = hoverWeight(id, -1); hover > 0.0f) {
                D2D1_COLOR_F hoverFill = p.listHover;
                hoverFill.a *= hover;
                painter.fillRoundRect(hoverFill, rect, 6.0f);
            }
            if (focusedId == id && focusVisible)
                painter.strokeRoundRect(p.accent, rect, 1.5f, 6.0f);
            const float iconTop = (rect.top + rect.bottom - kNavIconSize) * 0.5f;
            if (auto* brush = painter.brush(p.textSecondary))
                settings_icon::draw(painter.target(), footerIcons[index],
                    D2D1::RectF(navRect.left + kNavIconLeft, iconTop,
                                navRect.left + kNavIconLeft + kNavIconSize,
                                iconTop + kNavIconSize), brush);
            painter.drawText(footerLabels[index], painter.textFormat(fluent::font_sizes::settings::navigationFooter, 400, false, true),
                D2D1::RectF(navRect.left + kNavIconLeft + kNavIconSize + kNavIconTextGap,
                            rect.top, rect.right - 8.0f, rect.bottom), p.textSecondary);
        }
        painter.drawText(std::wstring(L"版本 ") + app_info::kVersion,
                         painter.textFormat(fluent::font_sizes::smallText, 400, false, true), versionRect,
                         p.textSecondary);
    }

    // 由导航合成层调用；position 为本次缓存对应的滚动位置。
    void drawNavList(fluent::FluentDialogSurface::Painter& painter, float position) {
        const auto& p = painter.colors();
        auto* target = painter.target();
        D2D1_MATRIX_3X2_F previous;
        target->GetTransform(&previous);
        target->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, -position) * previous);
        auto* groupFormat = painter.textFormat(fluent::font_sizes::settings::navigationGroup, 600,
                                               false, true);
        for (int group = 0; group < kNavGroupCount; ++group) {
            painter.drawText(kNavGroupLabels[group], groupFormat,
                             D2D1::RectF(navGroupLabelRects[group].left,
                                         navGroupLabelRects[group].top + 4.0f,
                                         navGroupLabelRects[group].right,
                                         navGroupLabelRects[group].bottom),
                             p.textSecondary);
        }
        auto* format = painter.textFormat(fluent::font_sizes::body, 400, false, true);
        for (int i = 0; i < kSettingsPageCount; ++i) {
            const bool selected = i == activePage;
            const D2D1_RECT_F itemFace =
                D2D1::RectF(navItemRects[i].left + 4.0f, navItemRects[i].top + 2.0f,
                            navItemRects[i].right - 4.0f, navItemRects[i].bottom - 2.0f);
            if (selected) {
                painter.fillRoundRect(p.listSelected, itemFace);
            } else if (const float hover = hoverWeight(kIdNav, i); hover > 0.0f) {
                D2D1_COLOR_F hoverFill = p.listHover;
                hoverFill.a *= hover;
                painter.fillRoundRect(hoverFill, itemFace);
            }
            if (selected && focusedId == kIdNav && focusVisible)
                painter.strokeRoundRect(p.accent, itemFace, 1.5f);
            const auto icon = iconForPage(i);
            if (icon != settings_icon::Kind::None) {
                const float centerY = (navItemRects[i].top + navItemRects[i].bottom) * 0.5f;
                const D2D1_RECT_F iconRect = D2D1::RectF(
                    navItemRects[i].left + kNavIconLeft, centerY - kNavIconSize * 0.5f,
                    navItemRects[i].left + kNavIconLeft + kNavIconSize,
                    centerY + kNavIconSize * 0.5f);
                if (auto* iconBrush = painter.brush(selected ? p.accent : p.textSecondary))
                    settings_icon::draw(painter.target(), icon, iconRect, iconBrush);
            }
            painter.drawText(navItems[i], format,
                             D2D1::RectF(navItemRects[i].left + kNavIconLeft + kNavIconSize +
                                             kNavIconTextGap,
                                         navItemRects[i].top,
                                         navItemRects[i].right - 12.0f, navItemRects[i].bottom),
                             p.text);
        }
        advanceNavIndicator();
        const float centerY =
            navIndicatorAnimating ? navIndicatorPosition : navItemCenterY(activePage);
        const float halfHeight = 8.0f + navIndicatorStretch * 0.5f;
        painter.fillRoundRect(
            p.accent,
            D2D1::RectF(navRect.left + 7.0f, centerY - halfHeight,
                        navRect.left + 10.0f, centerY + halfHeight),
            1.5f);
        target->SetTransform(previous);
    }

    row_painters::RowPaintContext rowPaintContext() {
        const std::span<const GenericSmtcAppRule> visibleGenericRules =
            sections_.state.genericSmtcFilterMode == 0
                ? std::span<const GenericSmtcAppRule>{}
                : std::span<const GenericSmtcAppRule>{sections_.state.genericSmtcRules};
        const std::span<const GenericSmtcAppRule> visibleCustomLocalPlayers =
            sections_.state.customLocalLyricsScope == 1
                ? std::span<const GenericSmtcAppRule>{sections_.state.customLocalLyricsPlayers}
                : std::span<const GenericSmtcAppRule>{};
        row_painters::RowPaintContext ctx{
            artwork_,
            slider_,
            sections_.state.floatingCardBackgroundColor,
            sections_.state.idleApps,
            visibleGenericRules,
            visibleCustomLocalPlayers,
            std::span<const GenericSmtcAppRule>{sections_.state.aiTrackMatchFirstPlayers},
            surface.dpi(),
            idleAppDragging,
            idleAppDragIndex,
            idleAppDropIndex,
            hoverId,
            hoverOption,
            pressedId,
            pressedOption,
            focusedId,
            focusVisible,
        };
        ctx.hoverAmount = hoverAmount();
        ctx.plugins = sections_.state.plugins;
        ctx.cacheItems = sections_.state.cacheItems;
        ctx.playerOpenRules = sections_.state.playerOpenRules;
        ctx.playbackPriorities = sections_.state.playbackPriorities;
        ctx.leaveId = leaveId;
        ctx.leaveOption = leaveOption;
        ctx.leaveAmount = leaveAmount();
        if (const Row* row = segmentMotionId != 0 ? findRow(segmentMotionId) : nullptr) {
            ctx.segmentMotionId = row->id;
            ctx.segmentPosition = segmentPosition(*row);
        }
        return ctx;
    }

    void drawScrollBar(fluent::FluentDialogSurface::Painter& painter,
                       const ScrollBarGeometry& bar, int id) {
        if (bar.thumb.bottom <= bar.thumb.top)
            return;
        const auto& p = painter.colors();
        const bool active = hoverId == id || pressedId == id;
        painter.fillRoundRect(active ? p.accent : p.textSecondary, bar.thumb,
                              kScrollBarWidth * 0.5f);
    }

    void drawSettingGroups(fluent::FluentDialogSurface::Painter& painter) {
        const auto& p = painter.colors();
        const auto& pageRows = sections_.rows[activePage];
        forEachGroup(pageRows, [&](size_t first, size_t end) {
            const auto& top = pageRows[first].cardRect;
            const auto& bottom = pageRows[end - 1].cardRect;
            const GroupBanner* banner = bannerForRow(first);
            const auto group = D2D1::RectF(top.left, banner ? banner->rect.top : top.top,
                                           top.right, bottom.bottom);
            {
                painter.fillRoundRect(p.cardFill, group, fluent::metrics::cardRadius);
                if (banner)
                    drawGroupBanner(painter, *banner, group);
                painter.strokeRoundRect(p.cardStroke, group, 1.0f, fluent::metrics::cardRadius);
                if (auto* brush = painter.brush(p.separator)) {
                    for (size_t i = first + 1; i < end; ++i) {
                        // 父项与首个子设置之间不分隔；子设置之间的分隔线从缩进处开始。
                        if (pageRows[i].nested && !pageRows[i - 1].nested)
                            continue;
                        const float inset = pageRows[i].nested ? 16.0f + kNestedIndent : 16.0f;
                        const float y = pageRows[i].cardRect.top;
                        painter.target()->DrawLine(
                            D2D1::Point2F(group.left + inset, y),
                            D2D1::Point2F(group.right - 16.0f, y), brush, 1.0f);
                    }
                }
                if (auto* brush = painter.brush(p.controlStroke)) {
                    // 子设置左侧的引导线从父项图标下方延伸到最后一个子设置。
                    const float guideX =
                        std::round(group.left + 16.0f + kRowIconSize * 0.5f) + 0.5f;
                    for (size_t i = first + 1; i < end; ++i) {
                        if (!pageRows[i].nested)
                            continue;
                        const auto& card = pageRows[i].cardRect;
                        const auto& parentIcon = pageRows[i - 1].iconRect;
                        const bool firstChild = !pageRows[i - 1].nested;
                        const bool lastChild = i + 1 >= end || !pageRows[i + 1].nested;
                        const float guideTop = firstChild && parentIcon.bottom > parentIcon.top
                                                   ? parentIcon.bottom + 6.0f
                                                   : card.top;
                        const float guideBottom = lastChild ? card.bottom - 16.0f : card.bottom;
                        if (guideBottom > guideTop)
                            painter.target()->DrawLine(D2D1::Point2F(guideX, guideTop),
                                                       D2D1::Point2F(guideX, guideBottom), brush,
                                                       1.0f);
                    }
                }
            }
        });
    }

    // 提示条占据组卡片顶部：淡强调色底、信息图标、原因文字和可选的跳转按钮。
    void drawGroupBanner(fluent::FluentDialogSurface::Painter& painter, const GroupBanner& banner,
                         const D2D1_RECT_F& group) {
        const auto& p = painter.colors();
        const bool dark = fluent::isDarkMode();
        // 只在提示条范围内填充整张组卡片的圆角形状，使上沿圆角与卡片一致、下沿保持平直。
        painter.target()->PushAxisAlignedClip(banner.rect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        painter.fillRoundRect(D2D1::ColorF(p.accent.r, p.accent.g, p.accent.b,
                                           dark ? 0.16f : 0.08f),
                              group, fluent::metrics::cardRadius);
        painter.target()->PopAxisAlignedClip();
        if (auto* brush = painter.brush(p.separator))
            painter.target()->DrawLine(D2D1::Point2F(group.left, banner.rect.bottom),
                                       D2D1::Point2F(group.right, banner.rect.bottom), brush,
                                       1.0f);
        const float iconTop = banner.textRect.top +
                              ((banner.textRect.bottom - banner.textRect.top) - kBannerIconSize) *
                                  0.5f;
        const float iconLeft = banner.rect.left + kBannerPadX;
        if (auto* brush = painter.brush(p.accent))
            settings_icon::draw(painter.target(), settings_icon::Kind::Info,
                                D2D1::RectF(iconLeft, iconTop, iconLeft + kBannerIconSize,
                                            iconTop + kBannerIconSize),
                                brush, 1.3f);
        painter.drawText(banner.text, painter.textFormat(fluent::font_sizes::label, 400),
                         banner.textRect, p.text);
        if (banner.targetId == 0)
            return;
        const int index = static_cast<int>(&banner - groupBanners.data());
        const bool pressed = pressedId == kIdGroupBanner && pressedOption == index &&
                             hoverId == kIdGroupBanner && hoverOption == index;
        const D2D1_COLOR_F fill =
            pressed ? p.controlPressed
                    : fluent::mixColor(p.controlFill, p.controlHover,
                                             hoverWeight(kIdGroupBanner, index));
        painter.fillRoundRect(fill, banner.buttonRect);
        painter.strokeRoundRect(p.controlStroke, banner.buttonRect);
        painter.drawText(L"前往设置",
                         painter.textFormat(fluent::font_sizes::label, 400, true, true),
                         banner.buttonRect, p.text);
    }

    void drawHero(fluent::FluentDialogSurface::Painter& painter) {
        if (heroRect.right <= heroRect.left)
            return;
        const auto& p = painter.colors();
        const bool dark = fluent::isDarkMode();
        const D2D1_COLOR_F color = p.accent;
        painter.fillRoundRect(p.cardFill, heroRect, fluent::metrics::cardRadius);
        // 叠一层极淡的页面色，与普通设置卡片拉开层次。
        painter.fillRoundRect(D2D1::ColorF(color.r, color.g, color.b, dark ? 0.10f : 0.05f),
                              heroRect, fluent::metrics::cardRadius);
        painter.strokeRoundRect(p.cardStroke, heroRect, 1.0f, fluent::metrics::cardRadius);
        painter.fillRoundRect(D2D1::ColorF(color.r, color.g, color.b, dark ? 0.18f : 0.09f),
                              heroPanelRect, 6.0f);
        page_visuals::drawHeroArtwork(painter, artwork_, activePage, sections_, heroPanelRect);

        const auto summary = page_visuals::heroSummary(activePage, sections_);
        const float centerY = (heroTextRect.top + heroTextRect.bottom) * 0.5f;
        auto* primaryFormat = painter.textFormat(fluent::font_sizes::subheading, 600, false, true);
        const bool hasSecondary = !summary.secondary.empty();
        const D2D1_RECT_F primaryRect =
            hasSecondary ? D2D1::RectF(heroTextRect.left, centerY - 26.0f, heroTextRect.right,
                                       centerY - 2.0f)
                         : D2D1::RectF(heroTextRect.left, centerY - 12.0f, heroTextRect.right,
                                       centerY + 12.0f);
        if (primaryFormat)
            painter.drawTrimmedText(summary.primary, primaryFormat, primaryRect, p.text);
        if (hasSecondary) {
            auto* secondaryFormat = painter.textFormat(fluent::font_sizes::caption, 400);
            if (auto* layout = secondaryFormat
                                   ? painter.textLayout(summary.secondary, secondaryFormat,
                                                        heroTextRect.right - heroTextRect.left,
                                                        36.0f)
                                   : nullptr) {
                layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                painter.drawTextLayout(
                    layout, D2D1::Point2F(heroTextRect.left, centerY + 2.0f), p.textSecondary,
                    static_cast<D2D1_DRAW_TEXT_OPTIONS>(D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT |
                                                        D2D1_DRAW_TEXT_OPTIONS_CLIP));
            }
        }
        const Row* master = heroMasterRow();
        if (!master || master->controlRect.right <= master->controlRect.left)
            return;
        painter.drawText(master->checked ? L"开" : L"关",
                         painter.textFormat(fluent::font_sizes::body, 400, true, true),
                         master->labelRect, master->enabled ? p.text : p.disabled);
        row_painters::drawToggle(painter, *master, hoverWeight(master->id, -1),
                                 focusedId == master->id && focusVisible, togglePosition(*master));
    }

    void paint(fluent::FluentDialogSurface::Painter& painter, float, float,
               bool navOnly = false, bool contentOnly = false, bool scrollBarOnly = false) {
        if (scrollBarOnly) {
            drawScrollBar(painter, contentBar, kIdContentScrollBar);
            return;
        }
        const auto& p = painter.colors();
        if (!contentOnly) {
            drawTitleBar(painter);
            drawNav(painter);
        }
        if (navOnly)
            return;
        if (!contentOnly) {
            if (const auto icon = iconForPage(activePage);
                icon != settings_icon::Kind::None) {
                fluent::drawIconTile(painter, icon,
                                           pageTitleIconRects[activePage], 8.0f,
                                           kPageTitleGlyphSize, 1.6f);
            }
            painter.drawText(pageTitles[activePage], pageTitleFormat(painter),
                             pageTitleRects[activePage], p.text);
            drawMonitorScope(painter);
            drawNotice(painter);
        }

        renderContentLayer();
        drawScrollBar(painter, contentBar, kIdContentScrollBar);
    }

    static IDWriteTextFormat* pageTitleFormat(fluent::FluentDialogSurface::Painter& painter) {
        return painter.textFormat(fluent::font_sizes::settings::pageTitle, 600);
    }

    void drawTitleBar(fluent::FluentDialogSurface::Painter& painter) {
        caption_.paint(painter, search_.triggerRect().left - 12.0f);
    }

    void drawMonitorScope(fluent::FluentDialogSurface::Painter& painter) {
        if (!sections_.monitorScopeVisible(activePage))
            return;
        measureMonitorScope(painter);
        const auto& p = painter.colors();
        auto* format = painter.textFormat(fluent::font_sizes::label, 400, false, true);
        if (monitorScopeSeparatorX > 0.0f) {
            if (auto* brush = painter.brush(p.separator)) {
                const float centerY = (monitorScopeRect.top + monitorScopeRect.bottom) * 0.5f;
                painter.target()->DrawLine(D2D1::Point2F(monitorScopeSeparatorX + 0.5f, centerY - 8.0f),
                                           D2D1::Point2F(monitorScopeSeparatorX + 0.5f, centerY + 8.0f),
                                           brush, 1.0f);
            }
        }
        for (const auto& row : sections_.scopeRows) {
            if (!sections_.scopeRowOnPage(activePage, row.id) ||
                row.cardRect.right <= row.cardRect.left)
                continue;
            const D2D1_COLOR_F textColor = row.enabled ? p.text : p.disabled;
            const D2D1_COLOR_F mutedColor = row.enabled ? p.textSecondary : p.disabled;
            if (row.kind == ControlKind::Toggle) {
                if (format)
                    painter.drawTrimmedText(row.text, format, row.labelRect, mutedColor);
                row_painters::drawToggle(painter, row, hoverWeight(row.id, -1),
                                         focusedId == row.id && focusVisible,
                                         togglePosition(row));
                continue;
            }
            drawScopeButton(painter, row, format, textColor, mutedColor);
        }
    }

    // 轻量按钮：静止时无底色，悬停和按下时才显示填充；选择按钮带下拉箭头。
    void drawScopeButton(fluent::FluentDialogSurface::Painter& painter, const Row& row,
                         IDWriteTextFormat* format, D2D1_COLOR_F textColor,
                         D2D1_COLOR_F mutedColor) {
        const auto& p = painter.colors();
        const D2D1_RECT_F& rect = row.controlRect;
        if (row.enabled && pressedId == row.id && hoverId == row.id)
            painter.fillRoundRect(p.controlPressed, rect);
        else if (row.enabled && hoverId == row.id)
            painter.fillRoundRect(p.listHover, rect);
        if (row.enabled && focusedId == row.id && focusVisible)
            painter.strokeRoundRect(p.accent,
                                    D2D1::RectF(rect.left + 1.0f, rect.top + 1.0f,
                                                rect.right - 1.0f, rect.bottom - 1.0f),
                                    1.5f, fluent::metrics::controlRadius - 1.0f);
        const float centerY = (rect.top + rect.bottom) * 0.5f;
        const float iconLeft = rect.left + kScopeButtonPadX;
        const auto icon = row.id == kIdApplyMonitorToAll ? settings_icon::Kind::Sync
                                                         : settings_icon::Kind::Display;
        if (auto* iconBrush = painter.brush(mutedColor))
            settings_icon::draw(painter.target(), icon,
                                D2D1::RectF(iconLeft, centerY - kRowIconSize * 0.5f,
                                            iconLeft + kRowIconSize, centerY + kRowIconSize * 0.5f),
                                iconBrush);
        const bool chevron = row.id == kIdTaskbarMonitor;
        const float textRight = rect.right - kScopeButtonPadX -
                                (chevron ? kScopeChevronW + kScopeIconTextGap : 0.0f);
        const float textLeft = iconLeft + kRowIconSize + kScopeIconTextGap;
        if (format && textRight > textLeft)
            painter.drawTrimmedText(row.controlText, format,
                                    D2D1::RectF(textLeft, rect.top, textRight, rect.bottom),
                                    textColor);
        if (!chevron)
            return;
        if (auto* brush = painter.brush(mutedColor)) {
            const float right = rect.right - kScopeButtonPadX;
            const float left = right - kScopeChevronW;
            const float mid = (left + right) * 0.5f;
            painter.target()->DrawLine(D2D1::Point2F(left, centerY - 2.0f),
                                       D2D1::Point2F(mid, centerY + 2.0f), brush, 1.25f);
            painter.target()->DrawLine(D2D1::Point2F(mid, centerY + 2.0f),
                                       D2D1::Point2F(right, centerY - 2.0f), brush, 1.25f);
        }
    }

    void paintContent(fluent::FluentDialogSurface::Painter& painter,
                      const D2D1_RECT_F& drawRegion) {
        const auto& p = painter.colors();
        if (heroRect.bottom >= drawRegion.top - 1.0f && heroRect.top <= drawRegion.bottom + 1.0f)
            drawHero(painter);
        drawSettingGroups(painter);
        const float locatedAlpha = searchLocatedAlpha();
        if (const auto* located = findRow(searchLocatedId);
            located && searchLocatedId != 0 && locatedAlpha > 0.004f) {
            const bool dark = fluent::isDarkMode();
            const D2D1_RECT_F highlightRect = D2D1::RectF(
                located->cardRect.left + 4.0f, located->cardRect.top + 3.0f,
                located->cardRect.right - 4.0f, located->cardRect.bottom - 3.0f);
            painter.fillRoundRect(
                D2D1::ColorF(p.accent.r, p.accent.g, p.accent.b,
                             (dark ? 0.14f : 0.085f) * locatedAlpha),
                highlightRect, 6.0f);
            painter.strokeRoundRect(
                D2D1::ColorF(p.accent.r, p.accent.g, p.accent.b,
                             (dark ? 0.28f : 0.18f) * locatedAlpha),
                highlightRect, 1.0f, 6.0f);
            const float indicatorCenterY =
                located->iconRect.bottom > located->iconRect.top
                    ? (located->iconRect.top + located->iconRect.bottom) * 0.5f
                    : (located->cardRect.top + located->cardRect.bottom) * 0.5f;
            painter.fillRoundRect(
                D2D1::ColorF(p.accent.r, p.accent.g, p.accent.b, locatedAlpha),
                D2D1::RectF(located->cardRect.left + 7.5f, indicatorCenterY - 9.0f,
                            located->cardRect.left + 10.5f, indicatorCenterY + 9.0f),
                1.5f);
        }
        for (auto& row : sections_.rows[activePage]) {
            // 预览卡内的主开关已由 drawHero 绘制。
            if (isHeroMaster(row))
                continue;
            const auto& bounds = row.kind == ControlKind::Header ? row.labelRect : row.cardRect;
            if (bounds.bottom < drawRegion.top - 1.0f || bounds.top > drawRegion.bottom + 1.0f)
                continue;
            if (row.kind == ControlKind::Header) {
                painter.drawText(row.text, painter.textFormat(fluent::font_sizes::section, 600), row.labelRect,
                                 p.text);
                continue;
            }
            const auto icon = iconForRow(row.id);
            if (icon != settings_icon::Kind::None) {
                D2D1_COLOR_F iconColor = row.enabled ? p.textSecondary : p.disabled;
                if (row.enabled && row.id == searchLocatedId && locatedAlpha > 0.004f) {
                    const float inverseAlpha = 1.0f - locatedAlpha;
                    iconColor = D2D1::ColorF(
                        iconColor.r * inverseAlpha + p.accent.r * locatedAlpha,
                        iconColor.g * inverseAlpha + p.accent.g * locatedAlpha,
                        iconColor.b * inverseAlpha + p.accent.b * locatedAlpha,
                        iconColor.a * inverseAlpha + p.accent.a * locatedAlpha);
                }
                if (auto* iconBrush = painter.brush(iconColor))
                    settings_icon::draw(painter.target(), icon, row.iconRect, iconBrush);
            }
            painter.drawText(row.text, painter.textFormat(fluent::font_sizes::body, 400), row.labelRect,
                             row.enabled ? p.text : p.disabled);
            if (hasValueLine(row) && !row.valueText.empty())
                painter.drawText(row.valueText, painter.textFormat(fluent::font_sizes::label, 600),
                                 row.valueRect, row.enabled ? p.accent : p.disabled);
            if (row.showHint && row.hintLinkId != 0)
                drawHintWithLink(painter, row);
            else if (row.showHint)
                painter.drawText(row.hint, painter.textFormat(fluent::font_sizes::caption, 400), row.hintRect,
                                 row.enabled ? p.textSecondary : p.disabled);
            const auto rowCtx = rowPaintContext();
            if (row.id == kIdPlugins) {
                row_painters::drawPluginList(painter, rowCtx, row);
                continue;
            }
            if (row.id == kIdCacheList) {
                row_painters::drawCacheList(painter, rowCtx, row);
                continue;
            }
            if (row.kind == ControlKind::AppList) {
                row_painters::drawAppList(painter, rowCtx, row);
                continue;
            }
            if (row.kind == ControlKind::Info) {
                row_painters::drawInfo(painter, row);
                continue;
            }
            if (row.id == kIdSpectrumBackground)
                artwork_.drawSpectrumBackgroundArtwork(painter, row.artworkRect, row.enabled);
            else if (row.id == kIdSpectrumGradient)
                artwork_.drawSpectrumEffectArtwork(painter, row.artworkRect, SpectrumEffect::Glow,
                                           row.enabled, true);
            else if (isSpectrumEffectRow(row.id))
                artwork_.drawSpectrumEffectArtwork(painter, row.artworkRect,
                    kSpectrumEffects[row.id - kIdSpectrumEffectFirst], row.enabled);
            else if (isLyricEffectRow(row.id))
                artwork_.drawLyricEffectArtwork(painter, row.artworkRect,
                    static_cast<LyricEffect>(row.id - kIdLyricEffectFirst), row.enabled);
            if (row.kind == ControlKind::Toggle)
                row_painters::drawToggle(painter, row, row_painters::hoverWeight(rowCtx, row.id),
                                         focusedId == row.id && focusVisible,
                                         togglePosition(row));
            else if (row.kind == ControlKind::Radio)
                row_painters::drawRadio(painter, rowCtx, row);
            else if (row.kind == ControlKind::ModeGrid)
                row_painters::drawModeGrid(painter, rowCtx, row);
            else if (row.kind == ControlKind::Slider)
                row_painters::drawSlider(painter, rowCtx, row);
            else
                row_painters::drawButton(painter, rowCtx, row);
        }
    }

    // 量测当前页各行文字高度，行高变化时由 updateHintHeights 重新排版。
    // 量测只使用 DirectWrite，不需要绑定或开始绘制目标表面。
    bool measureContentRows() {
        if (!contentWindow || !contentRenderer.initialize())
            return false;
        fluent::FluentDialogSurface::Painter measurer(nullptr, contentRenderer.dwrite(),
                                                     &contentTextCache);
        updateHintHeights(measurer);
        hintHeightsDirty = false;
        return true;
    }

    void renderContentLayer() {
        if (!contentWindow)
            return;
        if (contentTextCache.layouts.size() > 512)
            contentTextCache.layouts.clear();
        // 局部重绘和滚动也可能首次提交内容；先完成量测，再计算缓存几何。
        if (hintHeightsDirty && !measureContentRows())
            return;
        const auto started = runtime_log::uiTimeMs();
        const float scale = surface.dipScale();
        const float left = std::floor(contentViewportRect.left * scale) / scale;
        const float top = std::floor(contentViewportRect.top * scale) / scale;
        const int width = static_cast<int>(std::ceil(contentViewportRect.right * scale) -
                                           std::floor(contentViewportRect.left * scale));
        const float viewHeight = std::max(1.0f, contentViewportRect.bottom - contentViewportRect.top);
        const float totalHeight = std::max(viewHeight, contentHeight + 2.0f);
        const float targetScroll = contentScrollAnimating ? contentScrollTarget : contentScroll;
        // 静止时缓存两屏；动画时覆盖起点、终点及预绘范围，避免合成器滑出缓存。
        const float cacheHeight = std::min(totalHeight,
            viewHeight * 2.0f + std::fabs(targetScroll - contentScroll));
        const float cacheTop = std::floor(std::clamp(
            std::min(contentScroll, targetScroll) - viewHeight * 0.5f,
            0.0f, totalHeight - cacheHeight) * scale) / scale;
        const int height = std::max(1, static_cast<int>(std::ceil(cacheHeight * scale)));
        contentRenderer.setDpi(surface.dpi());
        auto* target = contentRenderer.beginSurfaceDraw(contentWindow, std::max(1, width), height);
        if (!target) {
            contentLayerReady = false;
            return;
        }
        const auto bound = runtime_log::uiTimeMs();
        D2D1_MATRIX_3X2_F surfaceTransform;
        target->GetTransform(&surfaceTransform);
        target->SetTransform(D2D1::Matrix3x2F::Translation(-left,
            contentPaintScroll - top - cacheTop) * surfaceTransform);
        {
            fluent::FluentDialogSurface::Painter painter(target, contentRenderer.dwrite(),
                                                        &contentTextCache);
            paintContent(painter, D2D1::RectF(left, top + cacheTop - contentPaintScroll,
                contentViewportRect.right, top + cacheTop + height / scale - contentPaintScroll));
        }
        const auto painted = runtime_log::uiTimeMs();
        const bool drawnSuccessfully = contentRenderer.endSurfaceDraw(target);
        const auto drawn = runtime_log::uiTimeMs();
        if (!drawnSuccessfully) {
            contentRenderer.discard();
            contentLayerReady = false;
            return;
        }
        contentCacheTop = cacheTop;
        contentCacheHeight = height / scale;
        contentCachePixelWidth = std::max(1, width);
        contentCachePixelHeight = height;
        if (pageEnterPending && !contentScrollAnimating) {
            // 切换页面后新内容自下方淡入；位移与透明度由合成器执行，不逐帧重绘内容。
            pageEnterPending = false;
            const float restY = std::round((contentCacheTop - contentScroll) * scale);
            if (!contentRenderer.animateRoot(
                    0.0f, 0.0f, restY + std::round(kPageEnterOffsetDip * scale), restY, 0.0f,
                    1.0f, kPageEnterSec, CompositionRenderer::RootAnimationCurve::EaseOutCubic))
                applyContentLayerScroll();
        } else {
            applyContentLayerScroll();
        }
        // 表面像素、缓存原点和滚动动画在同一合成事务中生效。
        contentLayerReady = contentRenderer.commit();
        const auto presented = runtime_log::uiTimeMs();
        if (presented - started >= 24) {
            runtime_log::writef(
                L"[ui][settings-content] page=%d size=%dx%d bind=%llums paint=%llums "
                L"end-draw=%llums present=%llums cache-top=%.1f content-height=%.1f",
                activePage, width, height,
                static_cast<unsigned long long>(bound - started),
                static_cast<unsigned long long>(painted - bound),
                static_cast<unsigned long long>(drawn - painted),
                static_cast<unsigned long long>(presented - drawn),
                contentCacheTop, contentHeight);
        }
        if (!contentLayerReady)
            contentRenderer.discard();
    }

    // 只重画内容缓存中与 region（窗口 DIP 坐标）相交的部分，供滑块拖动等高频的单行变化使用。
    // 缓存几何、文字量测或表面尚未就绪时返回 false，由调用方走整层重绘。
    bool renderContentRegion(const D2D1_RECT_F& region) {
        if (!contentWindow || !contentLayerReady || hintHeightsDirty || contentCacheNeedsUpdate())
            return false;
        const float scale = surface.dipScale();
        const float left = std::floor(contentViewportRect.left * scale) / scale;
        const float top = std::floor(contentViewportRect.top * scale) / scale;
        const int width = static_cast<int>(std::ceil(contentViewportRect.right * scale) -
                                           std::floor(contentViewportRect.left * scale));
        if (std::max(1, width) != contentCachePixelWidth || contentCachePixelHeight <= 0)
            return false;
        // 窗口 DIP 坐标到缓存表面像素：与整层重绘使用的平移一致。
        const float originY = top + contentCacheTop - contentPaintScroll;
        constexpr float kEdgeMargin = 2.0f; // 覆盖分组描边与分隔线的抗锯齿像素
        const RECT update{
            static_cast<LONG>(std::floor((region.left - kEdgeMargin - left) * scale)),
            static_cast<LONG>(std::floor((region.top - kEdgeMargin - originY) * scale)),
            static_cast<LONG>(std::ceil((region.right + kEdgeMargin - left) * scale)),
            static_cast<LONG>(std::ceil((region.bottom + kEdgeMargin - originY) * scale))};
        if (update.right <= 0 || update.bottom <= 0 || update.left >= contentCachePixelWidth ||
            update.top >= contentCachePixelHeight)
            return true; // 区域不在缓存内，下次整层重绘时自然带上新状态
        contentRenderer.setDpi(surface.dpi());
        auto* target = contentRenderer.beginSurfaceDraw(contentWindow, contentCachePixelWidth,
                                                        contentCachePixelHeight, &update);
        if (!target)
            return false;
        D2D1_MATRIX_3X2_F surfaceTransform;
        target->GetTransform(&surfaceTransform);
        target->SetTransform(D2D1::Matrix3x2F::Translation(-left, -originY) * surfaceTransform);
        {
            fluent::FluentDialogSurface::Painter painter(target, contentRenderer.dwrite(),
                                                        &contentTextCache);
            paintContent(painter, D2D1::RectF(left + update.left / scale,
                                              originY + update.top / scale,
                                              left + update.right / scale,
                                              originY + update.bottom / scale));
        }
        if (!contentRenderer.endSurfaceDraw(target) || !contentRenderer.commit()) {
            contentRenderer.discard();
            contentLayerReady = false;
            return false;
        }
        return true;
    }

    int hitTest(float x, float y, int* option = nullptr) const {
        if (option)
            *option = -1;
        if (contains(search_.triggerRect(), x, y))
            return kIdSettingsSearch;
        for (int index = 0; index < kFooterItemCount; ++index) {
            if (contains(footerItemRects[index], x, y))
                return kFooterItemIds[index];
        }
        if (navBar.hit(x, y))
            return kIdNavScrollBar;
        if (contains(navViewport, x, y)) {
            for (int i = 0; i < kSettingsPageCount; ++i) {
                if (contains(navItemRects[i], x, y + navView.offset())) {
                    if (option)
                        *option = i;
                    return kIdNav;
                }
            }
        }
        if (contentBar.hit(x, y))
            return kIdContentScrollBar;
        for (const auto& row : sections_.scopeRows) {
            if (!noticeCoversScope && row.enabled &&
                sections_.scopeRowOnPage(activePage, row.id) && contains(row.cardRect, x, y))
                return row.id;
        }
        if (!contains(contentViewportRect, x, y))
            return 0;
        for (size_t index = 0; index < groupBanners.size(); ++index) {
            if (groupBanners[index].targetId != 0 &&
                contains(groupBanners[index].buttonRect, x, y)) {
                if (option)
                    *option = static_cast<int>(index);
                return kIdGroupBanner;
            }
        }
        for (const auto& row : sections_.rows[activePage]) {
            if (!row.enabled || row.hintLinkId == 0)
                continue;
            for (const auto& rect : row.hintLinkRects) {
                if (contains(rect, x, y)) {
                    if (option)
                        *option = row.id;
                    return kIdHintLink;
                }
            }
        }
        for (const auto& row : sections_.rows[activePage]) {
            if (!row.enabled || row.kind == ControlKind::Info)
                continue;
            if (row.id == kIdPlugins) {
                const auto& plugins = sections_.state.plugins;
                for (size_t i = 0; i < plugins.size(); ++i) {
                    if (i < row.appDeleteRects.size() && contains(row.appDeleteRects[i], x, y)) {
                        if (!pluginActionEnabled(plugins[i]))
                            return 0;
                        if (option)
                            *option = static_cast<int>(i);
                        return row.id;
                    }
                    if (i < row.appToggleRects.size() && contains(row.appToggleRects[i], x, y)) {
                        if (!pluginToggleEnabled(plugins[i]))
                            return 0;
                        if (option)
                            *option = kPluginToggleOptionBase + static_cast<int>(i);
                        return row.id;
                    }
                }
                continue;
            }
            if (row.id == kIdCacheList) {
                const auto& items = sections_.state.cacheItems;
                for (size_t i = 0; i < items.size(); ++i) {
                    if (i < row.appDeleteRects.size() && contains(row.appDeleteRects[i], x, y)) {
                        if (!cacheItemActionEnabled(items[i]))
                            return 0;
                        if (option)
                            *option = static_cast<int>(i);
                        return row.id;
                    }
                }
                continue;
            }
            if (row.kind == ControlKind::AppList) {
                if (row.id == kIdPlaybackPriority) {
                    const size_t count = sections_.state.playbackPriorities.size();
                    for (size_t i = 0; i < row.appDeleteRects.size(); ++i) {
                        for (const auto action : kPlaybackPriorityActions) {
                            const auto rect = row_painters::playbackPriorityActionRect(row.appDeleteRects[i], action);
                            if (playbackPriorityActionEnabled(i, count, action) && contains(rect, x, y)) {
                                if (option)
                                    *option = playbackPriorityOption(i, action);
                                return row.id;
                            }
                        }
                    }
                    if (contains(row.addAppRect, x, y))
                        return row.id;
                    continue;
                }
                if (row.id == kIdGenericSmtcApps || row.id == kIdCustomLocalLyricsPlayers ||
                    row.id == kIdAiTrackMatchFirstPlayers || row.id == kIdPlayerOpenRules) {
                    const size_t listSize =
                        row.id == kIdAiTrackMatchFirstPlayers
                            ? sections_.state.aiTrackMatchFirstPlayers.size()
                        : row.id == kIdPlayerOpenRules
                            ? sections_.state.playerOpenRules.size()
                        : row.id == kIdCustomLocalLyricsPlayers
                            ? sections_.state.customLocalLyricsPlayers.size()
                            : sections_.state.genericSmtcRules.size();
                    for (size_t i = 0; i < row.appDeleteRects.size(); ++i) {
                        if (contains(row.appDeleteRects[i], x, y)) {
                            if (option)
                                *option = static_cast<int>(i);
                            return row.id;
                        }
                    }
                    if (listSize < kMaxGenericSmtcRules &&
                        contains(row.addAppRect, x, y))
                        return row.id;
                    continue;
                }
                if (contains(row.controlRect, x, y)) {
                    if (option)
                        *option = kIdleAppNamesOption;
                    return row.id;
                }
                for (size_t i = 0; i < row.appEditRects.size(); ++i) {
                    if (contains(row.appEditRects[i], x, y)) {
                        if (option)
                            *option = kIdleAppEditOptionBase + static_cast<int>(i);
                        return row.id;
                    }
                }
                for (size_t i = 0; i < row.appDeleteRects.size(); ++i) {
                    if (contains(row.appDeleteRects[i], x, y)) {
                        if (option)
                            *option = static_cast<int>(i);
                        return row.id;
                    }
                }
                for (size_t i = 0; i < row.appItemRects.size(); ++i) {
                    if (contains(row.appItemRects[i], x, y)) {
                        if (option)
                            *option = kIdleAppDragOptionBase + static_cast<int>(i);
                        return row.id;
                    }
                }
                if (sections_.state.idleApps.size() < kMaxIdleApps &&
                    contains(row.addAppRect, x, y))
                    return row.id;
                continue;
            }
            bool inControl = contains(row.controlRect, x, y);
            if (row.id == kIdSpectrumBackground || row.id == kIdSpectrumGradient ||
                isSpectrumEffectRow(row.id) || isLyricEffectRow(row.id))
                inControl = inControl || contains(row.artworkRect, x, y);
            if (row.id == kIdIdleQuoteBackground && !row.optionRects.empty())
                inControl = inControl || contains(row.optionRects.front(), x, y);
            if (!inControl)
                continue;
            if (option && (row.kind == ControlKind::Radio || row.kind == ControlKind::ModeGrid)) {
                for (size_t i = 0; i < row.optionRects.size(); ++i) {
                    if (contains(row.optionRects[i], x, y)) {
                        if (!isOptionEnabled(row, i))
                            return 0;
                        *option = static_cast<int>(i);
                        break;
                    }
                }
            }
            return row.id;
        }
        return 0;
    }

    std::vector<int> focusOrder() const {
        std::vector<int> order{kIdSettingsSearch, kIdNav};
        order.insert(order.end(), std::begin(kFooterItemIds), std::end(kFooterItemIds));
        for (const auto& row : sections_.scopeRows) {
            if (row.enabled && sections_.scopeRowOnPage(activePage, row.id))
                order.push_back(row.id);
        }
        for (const auto& row : sections_.rows[activePage]) {
            if (row.enabled && row.id == kIdIdleApps) {
                order.push_back(kIdIdleAppNames);
                order.push_back(row.id);
            } else if (row.enabled && row.kind != ControlKind::Header &&
                       row.kind != ControlKind::Info) {
                order.push_back(row.id);
            }
        }
        return order;
    }

    void focusStep(int direction) {
        advanceContentScroll();
        stopContentScroll();
        const auto order = focusOrder();
        if (order.empty())
            return;
        auto it = std::find(order.begin(), order.end(), focusedId);
        int index = it == order.end() ? (direction > 0 ? -1 : 0)
                                      : static_cast<int>(it - order.begin());
        index = (index + direction + static_cast<int>(order.size())) % order.size();
        focusedId = order[index];
        focusVisible = true;
        if (focusedId == kIdNav)
            revealActiveNavItem();
        // 焦点跟随分组后的真实行位置，避免 Tab 导航停在可视区域之外。
        // 显示器作用域栏固定在滚动区域之外，聚焦时不滚动内容。
        if (const Row* row = findRow(focusedId == kIdIdleAppNames ? kIdIdleApps : focusedId);
            row && !sections_.isScopeRow(row->id)) {
            const float viewHeight = contentViewportRect.bottom - contentViewportRect.top;
            if (row->cardRect.top < contentViewportRect.top || row->height > viewHeight)
                setContentScroll(contentScroll + row->cardRect.top - contentViewportRect.top);
            else if (row->cardRect.bottom > contentViewportRect.bottom)
                setContentScroll(contentScroll + row->cardRect.bottom - contentViewportRect.bottom);
        }
        surface.invalidate();
    }

    void updateSliderFromPointer(Row& row, float x) {
        const float left = row.controlRect.left;
        const float right = row.controlRect.right - kSliderValueW;
        const float ratio = std::clamp((x - left) / std::max(1.0f, right - left), 0.0f, 1.0f);
        const int value = row.minValue + static_cast<int>(std::lround(
                                                   ratio * (row.maxValue - row.minValue)));
        if (value == row.value)
            return;
        row.value = std::clamp(value, row.minValue, row.maxValue);
        onCommand(row.id);
    }

    void updateFontDescription(const std::wstring& description) {
        sections_.state.fontDesc = description;
        if (auto* row = findRow(kIdPickFont)) {
            row->valueText = description;
            row->hint = kFontSettingNotice;
            row->showHint = true;
            row->minHeight = kRowTallH;
            row->height = row->minHeight;
            if (hwnd && IsIconic(hwnd)) {
                hintHeightsDirty = true;
                contentTextCache.clear();
                return;
            }
            layout();
            surface.invalidate();
        }
    }

    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp) {
        if (LRESULT result = 0; caption_.handle(msg, wp, lp, result))
            return result;
        switch (msg) {
        case WM_TIMER:
            if (wp == kMotionTimer) {
                advanceMotion();
                return 0;
            }
            if (wp == kSliderCaretTimer) {
                if (slider_.state().open) {
                    slider_.blink();
                    surface.invalidate();
                }
                return 0;
            }
            if (navView.tick(wp)) {
                UpdateWindow(hwnd);
                return 0;
            }
            if (wp == kContentScrollTimer) {
                advanceContentScroll();
                UpdateWindow(hwnd);
                return 0;
            }
            if (wp == kSearchLocateTimer) {
                if (searchLocatedAlpha() <= 0.004f) {
                    stopSearchLocateHighlight();
                    renderContentLayer();
                    return 0;
                }
                renderContentLayer();
                return 0;
            }
            if (wp == kSearchPaletteAnimTimer) {
                advanceSearchPaletteAnimation();
                return 0;
            }
            if (wp == kNoticeTimer) {
                hideNotice();
                return 0;
            }
            if (wp == kNavIndicatorTimer) {
                const float scale = surface.dipScale();
                const RECT dirty{
                    static_cast<LONG>(std::floor((navRect.left + 6.0f) * scale)),
                    static_cast<LONG>(std::floor(navRect.top * scale)),
                    static_cast<LONG>(std::ceil((navRect.left + 11.0f) * scale)),
                    static_cast<LONG>(std::ceil(navRect.bottom * scale))};
                surface.invalidate(&dirty);
                UpdateWindow(hwnd);
                return 0;
            }
            if (wp == kIdleReleaseTimer) {
                releaseIdleResources();
                return 0;
            }
            break;
        case WM_CREATE:
            search_.resetResults();
            noticeText.clear();
            searchLocatedId = 0;
            searchLocatedStartMs = 0;
            searchLocateFading = false;
            searchLocateInitialCursorPt = {LONG_MIN, LONG_MIN};
            backdrop = fluent::styleDialogWindow(hwnd, false);
            surface.initialize(hwnd, backdrop, true);
            if (!createContentWindow())
                return -1;
            if (!navView.create(hwnd, kNavScrollTimer,
                                [this](float, bool) { onNavScrolled(); }, &contentRenderer))
                return -1;
            createControls();
            caption_.attach(hwnd, surface, kDialogStyle, kDialogExStyle,
                            [this](float x, float y) {
                                return contains(search_.triggerRect(), x, y);
                            });
            caption_.setTitle(settings_icon::Kind::Settings, L"设置");
            layout();
            caption_.update(backdrop);
            return 0;
        case WM_MOVE:
            if (closing)
                return 0;
            if (search_.isOpen() || search_.animating())
                layoutSearchPalette();
            return 0;
        case WM_SIZE:
            if (closing)
                return 0;
            if (wp == SIZE_MINIMIZED) {
                closeSearchPalette(false, true);
                scheduleIdleRelease();
                return 0;
            }
            cancelIdleRelease();
            if (idleResourcesReleased) {
                idleResourcesReleased = false;
                // 最小化空闲回收隐藏了导航滚动子窗；若窗口尺寸未变，layout() 不会重新显窗，需显式恢复。
                navView.setVisible(navViewport.right > navViewport.left &&
                                   navViewport.bottom > navViewport.top);
            }
            stopContentScroll();
            layout();
            surface.invalidate();
            return 0;
        case WM_GETMINMAXINFO:
            if (closing) {
                auto* info = reinterpret_cast<MINMAXINFO*>(lp);
                info->ptMinTrackSize.x = 1;
                info->ptMinTrackSize.y = 1;
                return 0;
            }
            fluent::setDialogMinimumTrackSize(hwnd, reinterpret_cast<MINMAXINFO*>(lp),
                                               kDialogStyle, kDialogExStyle,
                                               kMinClientWidthDip, kMinClientHeightDip);
            return 0;
        case WM_SIZING:
            if (closing)
                return TRUE;
            fluent::enforceDialogMinimumAspectRatio(hwnd, wp, reinterpret_cast<RECT*>(lp),
                                                     caption_.minClientAspectRatio(
                                                         kMinClientWidthDip, kMinClientHeightDip));
            return TRUE;
        case WM_DPICHANGED: {
            if (closing)
                return 0;
            stopContentScroll();
            stopNavIndicator();
            fluent::applyDialogDpiChange(hwnd, wp, reinterpret_cast<RECT*>(lp), kDialogStyle,
                                         kDialogExStyle, kMinClientWidthDip,
                                         kMinClientHeightDip);
            layout();
            surface.invalidate();
            return 0;
        }
        case WM_SETTINGCHANGE:
        case WM_THEMECHANGED:
            stopContentScroll();
            stopNavIndicator();
            backdrop = fluent::restyleDialogWindow(hwnd, backdrop, false);
            surface.setBackdrop(backdrop);
            caption_.update(backdrop);
            search_.refreshTheme();
            if (IsIconic(hwnd)) {
                hintHeightsDirty = true;
                contentTextCache.clear();
                return 0;
            }
            layout();
            surface.invalidate();
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            if (closing || IsIconic(hwnd)) {
                EndPaint(hwnd, &ps);
                return 0;
            }
            // 标题栏条带内只有窗口标题、搜索框和标题栏按钮，与导航区一样不必重绘内容层。
            const bool titleBarOnly =
                customFrame() &&
                ps.rcPaint.bottom <= static_cast<LONG>(std::ceil(kTitleBarH * surface.dipScale()));
            const bool navOnly =
                titleBarOnly ||
                ps.rcPaint.right <=
                    static_cast<LONG>(std::floor(navRect.right * surface.dipScale()));
            const bool contentOnly =
                ps.rcPaint.left >= static_cast<LONG>(
                    std::floor(contentViewportRect.left * surface.dipScale())) &&
                ps.rcPaint.top >= static_cast<LONG>(
                    std::floor(contentViewportRect.top * surface.dipScale()));
            const bool scrollBarOnly = contentOnly && contentLayerReady &&
                                      ps.rcPaint.left >= static_cast<LONG>(
                                          std::ceil(contentViewportRect.right * surface.dipScale()));
            surface.paint(hdc, backdrop,
                          [this, navOnly, contentOnly, scrollBarOnly](
                              fluent::FluentDialogSurface::Painter& painter, float w, float h) {
                              paint(painter, w, h, navOnly, contentOnly, scrollBarOnly);
                          });
            {
                // 导航列表层不随根表面失效自动更新；只失效滚动条时跳过列表重绘。
                const float scale = surface.dipScale();
                const RECT navList{static_cast<LONG>(std::floor(navViewport.left * scale)),
                                   static_cast<LONG>(std::floor(navViewport.top * scale)),
                                   navBarPixelLeft(),
                                   static_cast<LONG>(std::ceil(navViewport.bottom * scale))};
                RECT overlap{};
                if (IntersectRect(&overlap, &ps.rcPaint, &navList))
                    paintNavList(true);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            if (closing)
                return 1;
            surface.eraseBackground(reinterpret_cast<HDC>(wp), backdrop);
            return 1;
        case WM_MOUSEMOVE: {
            advanceContentScroll();
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            const float s = surface.dipScale();
            if (slider_.state().open && slider_.state().selecting && GetCapture() == hwnd) {
                placeSliderCaret(GET_X_LPARAM(lp) / s, true);
                return 0;
            }
            if (isScrollBar(pressedId)) {
                scrollFromPointer(GET_Y_LPARAM(lp) / s);
                setHover(pressedId, -1);
                return 0;
            }
            const float pointerX = GET_X_LPARAM(lp) / s;
            const float pointerY = GET_Y_LPARAM(lp) / s;
            if (idleAppDragging) {
                updateIdleAppDropTarget(pointerX, pointerY);
                hoverId = 0;
                hoverOption = -1;
                surface.invalidate();
                return 0;
            }
            if (pressedId == kIdIdleApps && isIdleAppDragOption(pressedOption)) {
                const float dx = pointerX - idleAppDragStartX;
                const float dy = pointerY - idleAppDragStartY;
                if (dx * dx + dy * dy >= kIdleAppDragThreshold * kIdleAppDragThreshold) {
                    const int index = pressedOption - kIdleAppDragOptionBase;
                    if (index >= 0 &&
                        static_cast<size_t>(index) < sections_.state.idleApps.size()) {
                        idleAppDragging = true;
                        idleAppDragIndex = index;
                        pressedId = 0;
                        pressedOption = -1;
                        updateIdleAppDropTarget(pointerX, pointerY);
                        hoverId = 0;
                        hoverOption = -1;
                        surface.invalidate();
                        return 0;
                    }
                }
            }
            if (pressedId != 0) {
                Row* row = findRow(pressedId);
                if (row && row->kind == ControlKind::Slider && row->enabled) {
                    const float pointerX = GET_X_LPARAM(lp) / s;
                    const float pointerY = GET_Y_LPARAM(lp) / s;
                    if (!contains(row_painters::sliderValueRect(*row), pointerX, pointerY))
                        updateSliderFromPointer(*row, pointerX);
                    return 0;
                }
            }
            int option = -1;
            const int id = hitTest(GET_X_LPARAM(lp) / s, GET_Y_LPARAM(lp) / s, &option);
            if (searchLocatedId != 0 && !searchLocateFading) {
                const POINT currentCursorPt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                if (currentCursorPt.x != searchLocateInitialCursorPt.x ||
                    currentCursorPt.y != searchLocateInitialCursorPt.y) {
                    searchLocateInitialCursorPt = {LONG_MIN, LONG_MIN};
                    if (pointerOverLocatedRow(pointerX, pointerY))
                        beginSearchLocateFade();
                }
            }
            setHover(id, option);
            return 0;
        }
        case WM_MOUSELEAVE:
            if (!isScrollBar(pressedId))
                setHover(0, -1);
            surface.invalidate();
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT && hoverId == kIdHintLink) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            break;
        case WM_LBUTTONDBLCLK: {
            const float s = surface.dipScale();
            const float pointerX = GET_X_LPARAM(lp) / s;
            const float pointerY = GET_Y_LPARAM(lp) / s;
            Row* row = findRow(hitTest(pointerX, pointerY));
            if (row && row->kind == ControlKind::Slider && row->enabled &&
                contains(row_painters::sliderValueRect(*row), pointerX, pointerY))
                openSliderEditor(*row);
            return 0;
        }
        case WM_LBUTTONDOWN: {
            const bool suppressSearchTrigger = search_.consumeTriggerSuppression();
            // 按下时停住导航列表，命中位置与屏幕上的列表保持一致。
            if (navView.animating())
                setNavScroll(navView.offset());
            advanceContentScroll();
            stopContentScroll();
            SetFocus(hwnd);
            focusVisible = false;
            const float s = surface.dipScale();
            resetIdleAppDrag();
            int option = -1;
            const float pointerX = GET_X_LPARAM(lp) / s;
            const float pointerY = GET_Y_LPARAM(lp) / s;
            if (noticeCoversScope && contains(noticeRect, pointerX, pointerY)) {
                hideNotice();
                pressedId = 0;
                pressedOption = -1;
                return 0;
            }
            if (pointerOverLocatedRow(pointerX, pointerY))
                beginSearchLocateFade();
            pressedId = hitTest(pointerX, pointerY, &option);
            pressedOption = option;
            pressedDisabledId =
                pressedId == 0 ? disabledTargetAt(pointerX, pointerY, pressedDisabledOption) : 0;
            if (pressedId == kIdSettingsSearch && suppressSearchTrigger) {
                pressedId = 0;
                pressedOption = -1;
                surface.invalidate();
                return 0;
            }
            if (pressedId == kIdIdleApps && isIdleAppDragOption(pressedOption)) {
                const int index = pressedOption - kIdleAppDragOptionBase;
                if (index >= 0 && static_cast<size_t>(index) < sections_.state.idleApps.size()) {
                    idleAppDragIndex = index;
                    idleAppDragStartX = pointerX;
                    idleAppDragStartY = pointerY;
                }
            }
            Row* pressedRow = findRow(pressedId);
            const bool numberHit = pressedRow && pressedRow->kind == ControlKind::Slider &&
                pressedRow->enabled &&
                contains(row_painters::sliderValueRect(*pressedRow), pointerX, pointerY);
            if (slider_.state().open && (!numberHit || pressedId != slider_.state().rowId))
                commitSliderEditor();
            if (numberHit) {
                if (slider_.state().open) {
                    placeSliderCaret(pointerX, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
                    slider_.setSelecting(true);
                    SetCapture(hwnd);
                } else {
                    openSliderEditor(*pressedRow);
                }
                pressedId = 0;
                pressedOption = -1;
                return 0;
            }
            if (pressedRow && pressedRow->kind == ControlKind::Slider && pressedRow->enabled)
                updateSliderFromPointer(*pressedRow, pointerX);
            if (pressedId != 0 && !isScrollBar(pressedId) &&
                pressedId != kIdGroupBanner && pressedId != kIdHintLink)
                focusedId = pressedId == kIdIdleApps && option == kIdleAppNamesOption
                                 ? kIdIdleAppNames
                                 : pressedId;
            if (isScrollBar(pressedId)) {
                const auto& thumb = pressedId == kIdNavScrollBar ? navBar.thumb : contentBar.thumb;
                scrollDragOffset = pointerY >= thumb.top && pointerY <= thumb.bottom
                                       ? pointerY - thumb.top
                                       : (thumb.bottom - thumb.top) * 0.5f;
                scrollFromPointer(pointerY);
            }
            if (pressedId != 0)
                SetCapture(hwnd);
            surface.invalidate();
            return 0;
        }
        case WM_LBUTTONUP: {
            if (slider_.state().selecting) {
                slider_.setSelecting(false);
                if (GetCapture() == hwnd)
                    ReleaseCapture();
                return 0;
            }
            const float s = surface.dipScale();
            if (idleAppDragging) {
                const int fromIndex = idleAppDragIndex;
                const int toIndex = idleAppDropIndex;
                const bool validDrop =
                    fromIndex >= 0 &&
                    static_cast<size_t>(fromIndex) < sections_.state.idleApps.size() &&
                    toIndex >= 0 && toIndex <= static_cast<int>(sections_.state.idleApps.size());
                resetIdleAppDrag();
                pressedId = 0;
                pressedOption = -1;
                if (GetCapture() == hwnd)
                    ReleaseCapture();
                if (validDrop && sections_.actions.onReorderIdleApps)
                    sections_.actions.onReorderIdleApps(fromIndex, toIndex);
                surface.invalidate();
                return 0;
            }
            int option = -1;
            const int hit = hitTest(GET_X_LPARAM(lp) / s, GET_Y_LPARAM(lp) / s, &option);
            const int pressed = pressedId;
            const int pressedOptionValue = pressedOption;
            const int pressedDisabled = std::exchange(pressedDisabledId, 0);
            const int pressedDisabledOptionValue = std::exchange(pressedDisabledOption, -1);
            pressedId = 0;
            pressedOption = -1;
            if (GetCapture() == hwnd)
                ReleaseCapture();
            if (isScrollBar(pressed)) {
                setHover(hit, option);
                surface.invalidate();
                return 0;
            }
            if (pressed == 0 && pressedDisabled != 0) {
                int disabledOption = -1;
                if (disabledTargetAt(GET_X_LPARAM(lp) / s, GET_Y_LPARAM(lp) / s,
                                     disabledOption) == pressedDisabled &&
                    disabledOption == pressedDisabledOptionValue)
                    explainDisabled(pressedDisabled, disabledOption);
                return 0;
            }
            if (pressed == kIdNav && hit == kIdNav && option == pressedOptionValue && option >= 0)
                showPage(option);
            else if (pressed == kIdGroupBanner && hit == kIdGroupBanner &&
                     option == pressedOptionValue && option >= 0 &&
                     option < static_cast<int>(groupBanners.size())) {
                // 先复制目标：跳转会切换页面并重新推导提示条。
                const GroupBanner banner = groupBanners[static_cast<size_t>(option)];
                if (banner.targetId != 0 && banner.targetPage >= 0)
                    revealSetting(banner.targetPage, banner.targetId);
                return 0;
            }
            else if (pressed == kIdHintLink && hit == kIdHintLink &&
                     option == pressedOptionValue) {
                const Row* source = findRow(option);
                const int targetId = source ? source->hintLinkId : 0;
                const int targetPage = pageOfRow(targetId);
                if (targetPage >= 0)
                    revealSetting(targetPage, targetId);
                return 0;
            }
            else if (pressed == kIdSettingsSearch && hit == kIdSettingsSearch)
                openSearchPalette();
            else if (isFooterItem(pressed) && pressed == hit)
                onCommand(pressed);
            else if (pressed != 0 && pressed == hit) {
                Row* row = findRow(pressed);
                if (row && row->enabled) {
                    if (row->kind == ControlKind::Radio || row->kind == ControlKind::ModeGrid) {
                        if (pressedOptionValue >= 0 && pressedOptionValue == option &&
                            pressedOptionValue != row->selected &&
                            isOptionEnabled(*row, static_cast<size_t>(pressedOptionValue))) {
                            selectOption(*row, pressedOptionValue);
                        }
                    } else if (row->kind == ControlKind::AppList) {
                        if (pressedOptionValue == option)
                            onCommand(pressed, pressedOptionValue);
                    } else if (row->kind == ControlKind::Slider) {
                        onCommand(pressed);
                    } else {
                        onCommand(pressed);
                    }
                }
            }
            surface.invalidate();
            return 0;
        }
        case WM_CAPTURECHANGED:
            slider_.setSelecting(false);
            pressedId = 0;
            pressedOption = -1;
            pressedDisabledId = 0;
            pressedDisabledOption = -1;
            resetIdleAppDrag();
            surface.invalidate();
            return 0;
        case WM_MOUSEWHEEL: {
            POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &point);
            const float s = surface.dipScale();
            const float x = point.x / s;
            const float y = point.y / s;
            const float delta = -static_cast<float>(GET_WHEEL_DELTA_WPARAM(wp)) /
                                WHEEL_DELTA * kScrollWheelDip;
            if (navMaxScroll > 0.0f && (contains(navViewport, x, y) || navBar.hit(x, y))) {
                if (!pressedId)
                    navView.scrollBy(delta);
            } else if (contains(contentViewportRect, x, y) && contentMaxScroll > 0.0f) {
                scrollBy(delta, true);
            }
            return 0;
        }
        case WM_GETDLGCODE:
            return DLGC_WANTALLKEYS | DLGC_WANTTAB;
        case WM_CHAR:
            if (slider_.state().open && ((wp >= L'0' && wp <= L'9') || wp == L'-'))
                replaceSliderSelection(std::wstring(1, static_cast<wchar_t>(wp)));
            return 0;
        case WM_KEYDOWN:
            if (slider_.state().open && handleSliderEditKey(wp))
                return 0;
            if (wp == 'F' && (GetKeyState(VK_CONTROL) & 0x8000)) {
                openSearchPalette();
                return 0;
            }
            if (wp == VK_TAB) {
                focusStep((GetKeyState(VK_SHIFT) & 0x8000) ? -1 : 1);
                return 0;
            }
            if (wp == VK_ESCAPE) {
                destroy();
                return 0;
            }
            if (wp == VK_UP || wp == VK_DOWN) {
                if (focusedId == kIdSettingsSearch && wp == VK_DOWN) {
                    focusedId = kIdNav;
                    focusVisible = true;
                    revealActiveNavItem();
                    surface.invalidate();
                } else if (focusedId == kIdNav) {
                    const int slot = (navSlotOf(activePage) + (wp == VK_DOWN ? 1 : -1) +
                                      kSettingsPageCount) %
                                     kSettingsPageCount;
                    showPage(kNavOrder[slot]);
                } else if (Row* row = findRow(focusedId);
                           row && row->kind == ControlKind::ModeGrid && row->enabled &&
                               row->options.size() >= 4) {
                    int next = row->selected;
                    if (wp == VK_UP && row->selected >= 2)
                        next -= 2;
                    else if (wp == VK_DOWN && row->selected < 2)
                        next += 2;
                    if (next != row->selected && next >= 0 && next < 4) {
                        row->selected = next;
                        onCommand(row->id);
                    }
                } else if (Row* row = findRow(focusedId);
                           row && row->id == kIdIdleQuoteBackground && row->enabled &&
                               row->options.size() >= 5) {
                    int next = row->selected;
                    if (wp == VK_DOWN) {
                        if (next == 0)
                            next = 1;
                        else if (next == 1)
                            next = 3;
                        else if (next == 2)
                            next = 4;
                    } else {
                        if (next == 3)
                            next = 1;
                        else if (next == 4)
                            next = 2;
                        else if (next == 1 || next == 2)
                            next = 0;
                    }
                    if (next != row->selected) {
                        row->selected = next;
                        onCommand(row->id);
                    }
                }
                return 0;
            }
            if (wp == VK_PRIOR || wp == VK_NEXT || wp == VK_HOME || wp == VK_END) {
                if (wp == VK_PRIOR)
                    scrollBy(-std::max(0.0f, contentViewportRect.bottom -
                                             contentViewportRect.top - kRowGap));
                else if (wp == VK_NEXT)
                    scrollBy(std::max(0.0f, contentViewportRect.bottom -
                                      contentViewportRect.top - kRowGap));
                else if (wp == VK_HOME)
                    setContentScroll(0.0f);
                else
                    setContentScroll(contentMaxScroll);
                return 0;
            }
            if (wp == VK_LEFT || wp == VK_RIGHT) {
                Row* row = findRow(focusedId);
                if (row && row->kind == ControlKind::Slider && row->enabled) {
                    const int direction = wp == VK_LEFT ? -1 : 1;
                    row->value = std::clamp(row->value + direction, row->minValue,
                                            row->maxValue);
                    onCommand(row->id);
                } else if (row && (row->kind == ControlKind::Radio ||
                                   row->kind == ControlKind::ModeGrid) &&
                           row->enabled && !row->options.empty()) {
                    int direction = wp == VK_LEFT ? -1 : 1;
                    int next = row->selected;
                    if (row->kind == ControlKind::ModeGrid && row->options.size() >= 4) {
                        const int column = row->selected % 2;
                        if (direction < 0 && column > 0)
                            --next;
                        else if (direction > 0 && column == 0)
                            ++next;
                    } else {
                        const int optionCount = static_cast<int>(row->options.size());
                        for (int attempt = 0; attempt < optionCount; ++attempt) {
                            next = (next + direction + optionCount) % optionCount;
                            if (isOptionEnabled(*row, static_cast<size_t>(next)))
                                break;
                        }
                    }
                    if (next != row->selected &&
                        isOptionEnabled(*row, static_cast<size_t>(next))) {
                        selectOption(*row, next);
                    }
                }
                return 0;
            }
            if (wp == VK_SPACE || wp == VK_RETURN) {
                if (focusedId == kIdSettingsSearch) {
                    openSearchPalette();
                } else if (isFooterItem(focusedId)) {
                    onCommand(focusedId);
                } else if (focusedId == kIdIdleAppNames) {
                    onCommand(kIdIdleAppNames);
                } else if (focusedId != kIdNav) {
                    Row* row = findRow(focusedId);
                    if (row && row->enabled && row->kind != ControlKind::Radio)
                        onCommand(focusedId);
                }
                return 0;
            }
            break;
        case WM_SETFOCUS:
            surface.invalidate();
            return 0;
        case WM_KILLFOCUS:
            commitSliderEditor();
            focusVisible = false;
            surface.invalidate();
            return 0;
        case kMsgColorPickerClosed:
            if (colorPicker && !colorPicker->isOpen())
                colorPicker.reset();
            return 0;
        case WM_COMMAND:
            if (HIWORD(wp) == BN_CLICKED || HIWORD(wp) == LBN_SELCHANGE)
                onCommand(LOWORD(wp));
            return 0;
        case WM_CLOSE:
            destroy();
            return 0;
        case WM_DESTROY:
            // 销毁期间只结束时钟；不再为临时扩大的缓存提交收缩帧。
            contentLayerReady = false;
            cancelIdleRelease();
            idleResourcesReleased = false;
            KillTimer(hwnd, kNoticeTimer);
            noticeText.clear();
            KillTimer(hwnd, kSliderCaretTimer);
            navView.reset();
            stopContentScroll();
            stopNavIndicator();
            finishMotion();
            pageEnterPending = false;
            stopSearchLocateHighlight();
            KillTimer(hwnd, kSearchPaletteAnimTimer);
            search_.destroy();
            contentRenderer.releaseAll();
            contentTextCache.clear();
            contentLayerReady = false;
            contentCacheTop = contentCacheHeight = 0.0f;
            contentWindow = nullptr;
            surface.discard();
            hwnd = nullptr;
            if (notifyHwnd)
                PostMessageW(notifyHwnd, kMsgDialogClosed,
                             static_cast<WPARAM>(DialogKind::Settings), 0);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    void destroy() {
        fluent::FluentMenu::dismiss();
        closeSearchPalette(false, true);
        search_.destroy();
        if (slider_.state().open)
            cancelSliderEditor();
        if (colorPicker) {
            colorPicker->destroy();
            colorPicker.reset();
        }
        if (hwnd) {
            // 系统隐藏/销毁可见顶层窗口时会按窗口像素面积临时分配约 3 倍大小
            // 的合成快照（1080p 窗口约 16–20 MB，持续约 0.6 秒）。先把窗口缩到
            // 1×1 并移出屏幕，让这次系统分配小到可以忽略；随后的销毁仍走正常路径。
            closing = true;
            SetWindowPos(hwnd, nullptr, -32000, -32000, 1, 1,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
    }
};

SettingsDialog::SettingsDialog() : impl_(std::make_unique<Impl>()) {}

SettingsDialog::~SettingsDialog() {
    if (impl_ && impl_->hwnd)
        impl_->destroy();
}

bool SettingsDialog::create(HINSTANCE inst, HWND parent, const SettingsState& state,
                            SettingsActions actions) {
    impl_->notifyHwnd = parent;
    impl_->inst = inst;
    impl_->sections_.state = state;
    impl_->sections_.actions = std::move(actions);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = Impl::wndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"QQMusicLyricSettingsDialog";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = app_icon::windowIcon();
    RegisterClassExW(&wc);

    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    UINT dpi = GetDpiForSystem();
    float s = fluent::dipScale(dpi);
    RECT rc{0, 0, static_cast<LONG>(std::lround(kWindowW * s)),
            static_cast<LONG>(std::lround(kWindowH * s))};
    AdjustWindowRectExForDpi(&rc, kDialogStyle, FALSE, kDialogExStyle, dpi);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    int x = work.left + ((work.right - work.left) - w) / 2;
    int y = work.top + ((work.bottom - work.top) - h) / 2;

    impl_->hwnd = CreateWindowExW(kDialogExStyle, L"QQMusicLyricSettingsDialog", L"设置",
                                  kDialogStyle, x, y, w, h, nullptr, nullptr, inst,
                                  impl_.get());
    if (impl_->hwnd) {
        fluent::ensureDialogMinimumSize(impl_->hwnd, kDialogStyle, kDialogExStyle,
                                         kMinClientWidthDip, kMinClientHeightDip);
        app_icon::applyWindowIcon(impl_->hwnd);
    }
    return impl_->hwnd != nullptr;
}

void SettingsDialog::updateState(const SettingsState& state) {
    if (impl_->hwnd)
        impl_->updateState(state);
}

void SettingsDialog::updateFontDescription(const std::wstring& description) {
    if (impl_->hwnd)
        impl_->updateFontDescription(description);
}

void SettingsDialog::show() {
    if (impl_->hwnd) {
        ShowWindow(impl_->hwnd, SW_SHOW);
        SetForegroundWindow(impl_->hwnd);
        SetFocus(impl_->hwnd);
    }
}

void SettingsDialog::revealSetting(int id) {
    if (!impl_->hwnd)
        return;
    for (int page = 0; page < kSettingsPageCount; ++page) {
        const auto& rows = impl_->sections_.rows[page];
        if (std::any_of(rows.begin(), rows.end(), [id](const Row& row) { return row.id == id; })) {
            impl_->revealSetting(page, id);
            return;
        }
    }
}

void SettingsDialog::destroy() {
    impl_->destroy();
}

bool SettingsDialog::isOpen() const {
    return impl_->hwnd != nullptr && IsWindow(impl_->hwnd);
}

HWND SettingsDialog::hwnd() const {
    return impl_->hwnd;
}
