#include "ui/resource_hover_panel.h"

#include "ui/popup_placement.h"

#include "logging/runtime_logger.h"
#include "ui/anchored_popup.h"
#include "ui/fluent_theme.h"
#include "ui/resource_format.h"
#include "ui/text_fit.h"
#include "util/com_release.h"

#include <d2d1_1.h>
#include <dwrite.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr wchar_t kWndClassName[] = L"QQMusicLyricResourceHoverPanel";
constexpr UINT_PTR kShowTimer = 1;
constexpr UINT_PTR kHideTimer = 2;
constexpr UINT_PTR kGlowTimerId = 4;
constexpr UINT_PTR kAnimTimerId = 5;
constexpr UINT kShowDelayMs = 280;
constexpr UINT kHideDelayMs = 220;

constexpr float kWidthDip = 360.0f;
constexpr float kPaddingDip = 16.0f;
constexpr float kHeaderHeightDip = 46.0f;
constexpr float kRowHeightDip = 24.0f;
constexpr float kSectionHeightDip = 28.0f;
constexpr float kDeviceRowHeightDip = 42.0f;
constexpr float kMaxHeightDip = 620.0f;
constexpr float kScrollStepDip = 48.0f;
constexpr float kQuickCellWidthDip = 78.0f;
constexpr float kQuickCellHeightDip = 100.0f;
constexpr float kQuickIconDip = 36.0f;
constexpr float kToggleWidthDip = 92.0f;
constexpr float kToggleHeightDip = 26.0f;
// 竖向任务栏的竖向侧栏头部：标题逐字竖排，切换按钮在标题下方竖排。
constexpr float kSideHeaderWidthDip = 50.0f;
constexpr float kSideMinHeightDip = 204.0f;
constexpr float kSideButtonWidthDip = 34.0f;
constexpr float kSideButtonHeightDip = 86.0f;

enum class HeaderSide {
    Top,
    Bottom,
    Left,
    Right,
};

std::wstring verticalText(const std::wstring& text) {
    std::wstring out;
    out.reserve(text.size() * 2);
    for (size_t i = 0; i < text.size(); ++i) {
        if (i > 0)
            out += L'\n';
        out += text[i];
    }
    return out;
}

struct ResourceRow {
    std::wstring left;
    std::wstring right;
    std::wstring detail; // 设备条目第二行（类型/地址等）
    std::wstring extra;  // 设备条目第三行（如网络上下行速度）
    bool section = false;
    bool device = false;
    int leftLines = 1;
    int rightLines = 0;
    int detailLines = 0;
    int extraLines = 0;
    float rightWidth = 0.0f;
    float rowHeight = kRowHeightDip;
};

struct PanelHit {
    D2D1_RECT_F rect{};
    int kind = -1; // 0 切换按钮，1 快捷应用
    size_t index = 0;
};

} // namespace

struct ResourceHoverPanel::Impl {
    HWND hwnd = nullptr;
    anchored_popup::Surface surface;
    bool visible = false;
    bool anchorHover = false;
    bool popupHover = false;
    bool showTimerRunning = false;

    bool anchorSet = false;
    POINT anchorPoint{};
    bool anchorVertical = false;
    bool anchorRight = false;
    // 标题栏所在边：横向任务栏贴任务栏一侧（卡片在上方→底部标题栏，下方→顶部），
    // 竖向任务栏改为靠任务栏一侧的竖向侧栏。
    HeaderSide headerSide = HeaderSide::Top;

    Page page = Page::QuickStart;
    bool quickStartEnabled = true;
    PopupCardTheme cardTheme;
    bool hasCardTheme = false;
    bool glowTimerRunning = false;
    int glowTimerIntervalMs = 0;
    bool closing = false;
    // 点击头部按钮后的页间过渡：退出动画结束后切到 pendingPage 并播进入动画。
    bool pageSwitchPending = false;
    Page pendingPage = Page::QuickStart;
    uint64_t closeStartMs = 0;
    float closeOffsetX = 0.0f;
    float closeOffsetY = 0.0f;
    int cardWidthPx_ = 0;
    int cardHeightPx_ = 0;
    std::vector<IdleAppInfo> apps;
    system_monitor::ResourceSnapshot snapshot;
    ResourceHardwareSelection selection;
    std::function<void(const std::wstring&)> onLaunchApp;
    std::function<void()> onSwitchCard;
    std::function<std::wstring()> switchCardLabel;

    IDWriteTextFormat* fmtTitle = nullptr;
    IDWriteTextFormat* fmtTitleV = nullptr;
    IDWriteTextFormat* fmtSection = nullptr;
    IDWriteTextFormat* fmtLabel = nullptr;
    IDWriteTextFormat* fmtValue = nullptr;
    IDWriteTextFormat* fmtButton = nullptr;
    IDWriteTextFormat* fmtButtonV = nullptr;
    IDWriteTextFormat* fmtApp = nullptr;
    IDWriteTextFormat* fmtLabelWrap = nullptr;
    IDWriteTextFormat* fmtValueWrap = nullptr;
    IDWriteTextFormat* fmtAppWrap = nullptr;
    float lineHeightDip = 18.0f;
    float appLineHeightDip = 15.0f;
    uint64_t fontRevision = 0;

    struct IconEntry {
        std::shared_ptr<const std::vector<uint8_t>> source;
        Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
    };
    std::vector<IconEntry> icons;
    uint64_t iconDeviceGeneration = 0;

    std::vector<PanelHit> hits;
    int hoverKind = -1;
    size_t hoverIndex = 0;
    std::vector<ResourceRow> resourceRows;
    float resourceScroll = 0.0f;
    float resourceScrollMax = 0.0f;

    float dip(int px) const { return surface.dip(px); }
    bool runShowTimer() const { return showTimerRunning; }

    Page effectivePage() const {
        if (page == Page::QuickStart && !quickStartEnabled)
            return Page::Resources;
        return page;
    }

    void releaseFormats() {
        releaseCom(fmtTitle);
        releaseCom(fmtTitleV);
        releaseCom(fmtSection);
        releaseCom(fmtLabel);
        releaseCom(fmtValue);
        releaseCom(fmtButton);
        releaseCom(fmtButtonV);
        releaseCom(fmtApp);
        releaseCom(fmtLabelWrap);
        releaseCom(fmtValueWrap);
        releaseCom(fmtAppWrap);
    }

    bool ensureFormats() {
        const uint64_t revision = fluent::uiFontRevision();
        if (fmtTitle && fmtTitleV && fmtSection && fmtLabel && fmtValue && fmtButton &&
            fmtButtonV && fmtApp && fmtLabelWrap && fmtValueWrap && fmtAppWrap &&
            fontRevision == revision)
            return true;
        releaseFormats();
        IDWriteFactory* dwrite = surface.dwrite();
        if (!dwrite)
            return false;
        const auto create = [&](float size, int weight, DWRITE_TEXT_ALIGNMENT alignment,
                                IDWriteTextFormat** out) {
            if (FAILED(fluent::createUiTextFormat(dwrite, size, weight, out)) || !*out)
                return false;
            (*out)->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            (*out)->SetTextAlignment(alignment);
            (*out)->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            fluent::applyUiFontFallback(*out);
            return true;
        };
        // 多行内容使用顶部对齐，避免 3 行限高时垂直居中裁掉首行。
        const auto createWrap = [&](float size, int weight, DWRITE_TEXT_ALIGNMENT alignment,
                                    IDWriteTextFormat** out) {
            if (FAILED(fluent::createUiTextFormat(dwrite, size, weight, out)) || !*out)
                return false;
            (*out)->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            (*out)->SetTextAlignment(alignment);
            (*out)->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            fluent::applyUiFontFallback(*out);
            return true;
        };
        const bool ok =
            create(fluent::font_sizes::subheading, 600, DWRITE_TEXT_ALIGNMENT_LEADING,
                   &fmtTitle) &&
            create(fluent::font_sizes::subheading, 600, DWRITE_TEXT_ALIGNMENT_CENTER,
                   &fmtTitleV) &&
            create(fluent::font_sizes::section, 600, DWRITE_TEXT_ALIGNMENT_LEADING,
                   &fmtSection) &&
            create(fluent::font_sizes::caption, 400, DWRITE_TEXT_ALIGNMENT_LEADING,
                   &fmtLabel) &&
            create(fluent::font_sizes::caption, 600, DWRITE_TEXT_ALIGNMENT_TRAILING,
                   &fmtValue) &&
            create(fluent::font_sizes::caption, 600, DWRITE_TEXT_ALIGNMENT_CENTER,
                   &fmtButton) &&
            create(fluent::font_sizes::caption, 600, DWRITE_TEXT_ALIGNMENT_CENTER,
                   &fmtButtonV) &&
            create(fluent::font_sizes::mediaPopup::idleApp, 400, DWRITE_TEXT_ALIGNMENT_CENTER,
                   &fmtApp) &&
            createWrap(fluent::font_sizes::caption, 400, DWRITE_TEXT_ALIGNMENT_LEADING,
                       &fmtLabelWrap) &&
            createWrap(fluent::font_sizes::caption, 600, DWRITE_TEXT_ALIGNMENT_TRAILING,
                       &fmtValueWrap) &&
            createWrap(fluent::font_sizes::mediaPopup::idleApp, 400,
                       DWRITE_TEXT_ALIGNMENT_CENTER, &fmtAppWrap);
        if (!ok) {
            releaseFormats();
            return false;
        }
        lineHeightDip = ui_text::lineHeight(dwrite, fmtLabelWrap);
        appLineHeightDip = ui_text::lineHeight(dwrite, fmtAppWrap);
        fontRevision = revision;
        return true;
    }

    void ensureIcons(ID2D1RenderTarget* rt) {
        if (!rt)
            return;
        if (iconDeviceGeneration != surface.deviceGeneration()) {
            icons.clear();
            iconDeviceGeneration = surface.deviceGeneration();
        }
        std::vector<IconEntry> next;
        next.reserve(apps.size());
        const auto props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            static_cast<float>(surface.dpi()), static_cast<float>(surface.dpi()));
        for (const auto& app : apps) {
            IconEntry entry;
            entry.source = app.iconPixels;
            if (entry.source && !entry.source->empty() && app.iconWidth > 0 &&
                app.iconHeight > 0 &&
                entry.source->size() >=
                    static_cast<size_t>(app.iconWidth) * app.iconHeight * 4) {
                for (const auto& existing : icons) {
                    if (existing.source == entry.source && existing.bitmap) {
                        entry.bitmap = existing.bitmap;
                        break;
                    }
                }
                if (!entry.bitmap) {
                    const auto size = D2D1::SizeU(app.iconWidth, app.iconHeight);
                    rt->CreateBitmap(size, entry.source->data(), app.iconWidth * 4, &props,
                                     &entry.bitmap);
                }
            }
            next.push_back(std::move(entry));
        }
        icons.swap(next);
    }

    std::vector<ResourceRow> buildResourceRows() const {
        using system_monitor::BatteryDeviceKind;
        using system_monitor::BatteryDeviceSample;
        std::vector<ResourceRow> rows;
        const auto addSection = [&](const wchar_t* title) {
            ResourceRow row;
            row.left = title;
            row.section = true;
            rows.push_back(std::move(row));
        };
        const auto addRow = [&](std::wstring left, std::wstring right) {
            ResourceRow row;
            row.left = std::move(left);
            row.right = std::move(right);
            rows.push_back(std::move(row));
        };
        const auto addDevice = [&](std::wstring name, std::wstring detail,
                                   std::wstring extra = {}) {
            ResourceRow row;
            row.left = std::move(name);
            row.detail = std::move(detail);
            row.extra = std::move(extra);
            row.device = true;
            rows.push_back(std::move(row));
        };

        addSection(L"处理器");
        {
            std::wstring right =
                snapshot.cpuAvailable ? resource_ui::formatPercent(snapshot.cpuPercent) : L"—";
            if (snapshot.cpuFrequencyAvailable) {
                right += L" · ";
                right += resource_ui::formatFrequency(true, snapshot.cpuFrequencyGHz);
            }
            addRow(L"使用率", std::move(right));
            if (snapshot.cpuDetails.logicalProcessors > 0) {
                addRow(L"核心",
                       std::to_wstring(snapshot.cpuDetails.physicalCores) + L" 物理 / " +
                           std::to_wstring(snapshot.cpuDetails.logicalProcessors) + L" 逻辑");
            }
        }

        addSection(L"内存");
        addRow(L"使用率",
               snapshot.memoryAvailable ? resource_ui::formatPercent(snapshot.memoryPercent)
                                        : L"—");
        if (snapshot.memoryDetails.totalBytes > 0) {
            addRow(L"已用 / 总计",
                   resource_ui::formatBytes(snapshot.memoryDetails.usedBytes) + L" / " +
                       resource_ui::formatBytes(snapshot.memoryDetails.totalBytes));
        }

        addSection(L"网络");
        if (snapshot.networks.empty()) {
            addRow(L"未检测到可用网卡", L"");
        } else {
            // 网络条目固定三行：网卡描述名 / 别名与 IP 等 / 上下行速度。
            for (const auto& adapter : snapshot.networks) {
                std::wstring title = !adapter.description.empty()
                                         ? adapter.description
                                         : (!adapter.name.empty() ? adapter.name : adapter.id);
                std::wstring detail;
                const auto appendPart = [&detail](const std::wstring& part,
                                                  const wchar_t* separator = L" · ") {
                    if (part.empty())
                        return;
                    if (!detail.empty())
                        detail += separator;
                    detail += part;
                };
                if (!adapter.name.empty() && adapter.name != title)
                    appendPart(adapter.name);
                if (!adapter.ipv4.empty())
                    appendPart(adapter.ipv4);
                else if (!adapter.ipv6.empty())
                    appendPart(adapter.ipv6);
                if (adapter.isDefaultRoute)
                    appendPart(L"默认出口");
                std::wstring speed = L"↓ " +
                                     resource_ui::formatRate(adapter.downloadBytesPerSecond) +
                                     L"   ↑ " +
                                     resource_ui::formatRate(adapter.uploadBytesPerSecond);
                addDevice(std::move(title), std::move(detail), std::move(speed));
            }
        }

        addSection(L"GPU");
        if (snapshot.gpus.empty()) {
            addRow(L"未检测到 GPU", L"");
        } else {
            for (const auto& gpu : snapshot.gpus) {
                std::wstring detail =
                    gpu.utilizationAvailable
                        ? L"利用率 " + resource_ui::formatPercent(gpu.utilizationPercent)
                        : L"利用率 —";
                if (gpu.dedicatedTotalBytes > 0) {
                    detail += L" · 显存 " + resource_ui::formatBytes(gpu.dedicatedUsedBytes) +
                              L" / " + resource_ui::formatBytes(gpu.dedicatedTotalBytes);
                }
                if (gpu.sharedUsedBytes > 0) {
                    detail += L" · 共享 " + resource_ui::formatBytes(gpu.sharedUsedBytes);
                }
                if (gpu.temperatureCelsius > 0.0)
                    detail += L" · " + resource_ui::formatTemperature(gpu.temperatureCelsius);
                if (gpu.coreClockMHz > 0.0)
                    detail += L" · " + resource_ui::formatClockMHz(gpu.coreClockMHz);
                if (gpu.powerWatts > 0.0)
                    detail += L" · " + resource_ui::formatPower(gpu.powerWatts,
                                                                gpu.powerLimitWatts);
                if (gpu.voltageMillivolts > 0.0)
                    detail += L" · " + resource_ui::formatVoltage(gpu.voltageMillivolts);
                addDevice(gpu.name.empty() ? gpu.id : gpu.name, std::move(detail));
            }
        }

        addSection(L"磁盘");
        if (snapshot.disks.empty()) {
            addRow(L"未检测到物理磁盘", L"");
        } else {
            for (const auto& disk : snapshot.disks) {
                std::wstring detail = disk.metricsAvailable
                                          ? L"利用率 " +
                                                resource_ui::formatPercent(disk.utilizationPercent)
                                          : L"利用率 —";
                if (disk.metricsAvailable) {
                    detail += L" · 读 " + resource_ui::formatRate(disk.readBytesPerSecond) +
                              L" · 写 " + resource_ui::formatRate(disk.writeBytesPerSecond);
                }
                addDevice(resource_ui::diskDisplayName(disk), std::move(detail));
            }
        }

        // 未勾选任何电池选项时不显示电池分组（与“暂不显示电池监控项”一致）。
        if (!selection.batteries.empty()) {
            addSection(L"电池");
            if (snapshot.batteryReadings.empty()) {
                addRow(L"未检测到已选电池", L"");
            } else {
                // 按设置里多选并排序后的顺序展示；断开/取消勾选的设备不出现。
                for (const auto& reading : snapshot.batteryReadings) {
                    const auto& battery = reading.sample;
                    std::wstring title =
                        reading.name.empty() ? std::wstring(L"电池") : reading.name;
                    std::wstring detail = resource_ui::batteryTypeLabel(battery);
                    detail += L" · ";
                    detail += battery.percent >= 0
                                  ? resource_ui::formatPercent(
                                        static_cast<double>(battery.percent))
                                  : L"—";
                    const std::wstring state = resource_ui::batteryStateLabel(battery);
                    if (!state.empty()) {
                        detail += L" · ";
                        detail += state;
                    }
                    addDevice(std::move(title), std::move(detail));
                }
            }
        }
        return rows;
    }

    void layoutResourceRows(float contentWidth) {
        contentWidth = std::max(1.0f, contentWidth);
        const bool formatsReady = ensureFormats();
        IDWriteFactory* dwrite = surface.dwrite();
        const float lh = lineHeightDip;
        for (auto& row : resourceRows) {
            if (row.section) {
                row.rowHeight = kSectionHeightDip;
                continue;
            }
            if (!formatsReady || !dwrite) {
                row.rowHeight = row.device ? (row.extra.empty() ? kDeviceRowHeightDip
                                                                : kDeviceRowHeightDip + 18.0f)
                                           : kRowHeightDip;
                continue;
            }
            if (row.device) {
                // 非标题内容自动换行，一行放不下最多折成三行，不使用省略号。
                row.leftLines = row.left.empty()
                                    ? 1
                                    : ui_text::wrappedLineCount(dwrite, fmtLabelWrap, row.left,
                                                                contentWidth, 3);
                row.detailLines =
                    row.detail.empty()
                        ? 0
                        : ui_text::wrappedLineCount(dwrite, fmtLabelWrap, row.detail,
                                                    contentWidth, 3);
                row.extraLines =
                    row.extra.empty()
                        ? 0
                        : ui_text::wrappedLineCount(dwrite, fmtLabelWrap, row.extra,
                                                    contentWidth, 3);
                row.rowHeight = 6.0f + lh * static_cast<float>(row.leftLines + row.detailLines +
                                                              row.extraLines);
            } else {
                // 左侧标签是标题，固定单行；右侧数值按最多 62% 宽度自动换行（最多三行）。
                row.leftLines = 1;
                if (row.right.empty()) {
                    row.rightWidth = 0.0f;
                    row.rightLines = 0;
                } else {
                    row.rightWidth = std::min(
                        contentWidth * 0.62f,
                        ui_text::measureWidth(dwrite, fmtValue, row.right) + 10.0f);
                    row.rightLines =
                        ui_text::wrappedLineCount(dwrite, fmtValueWrap, row.right,
                                                  std::max(1.0f, row.rightWidth), 3);
                }
                row.rowHeight =
                    std::max(kRowHeightDip, lh * static_cast<float>(row.rightLines) + 6.0f);
            }
        }
    }

    bool headerVertical() const {
        return headerSide == HeaderSide::Left || headerSide == HeaderSide::Right;
    }
    float contentWidthDip() const {
        const float side = headerVertical() ? kSideHeaderWidthDip : 0.0f;
        return std::max(1.0f, kWidthDip - side - 2.0f * kPaddingDip - 7.0f);
    }
    int quickColumns() const {
        const float regionWidth = kWidthDip - (headerVertical() ? kSideHeaderWidthDip : 0.0f);
        return std::clamp(static_cast<int>((regionWidth - 16.0f) / kQuickCellWidthDip), 1, 4);
    }
    // 内容区（卡片 DIP 坐标）：已扣除标题栏位置、左右内边距与滚动条预留。
    D2D1_RECT_F contentBox(float w, float h) const {
        float left = kPaddingDip;
        float right = w - kPaddingDip - 7.0f;
        float top = 4.0f;
        float bottom = h - 8.0f;
        switch (headerSide) {
        case HeaderSide::Top:
            top = kHeaderHeightDip + 4.0f;
            bottom = h;
            break;
        case HeaderSide::Bottom:
            top = 4.0f;
            bottom = h - kHeaderHeightDip;
            break;
        case HeaderSide::Left:
            left = kSideHeaderWidthDip + kPaddingDip;
            top = 12.0f;
            break;
        case HeaderSide::Right:
            right = w - kSideHeaderWidthDip - kPaddingDip - 7.0f;
            top = 12.0f;
            break;
        }
        return D2D1::RectF(left, top, right, std::max(top + 1.0f, bottom));
    }

    float contentHeightDip() {
        if (effectivePage() == Page::QuickStart) {
            resourceScroll = 0.0f;
            resourceScrollMax = 0.0f;
            const int columns = quickColumns();
            const size_t rows = apps.empty()
                                    ? 0
                                    : (apps.size() + static_cast<size_t>(columns) - 1) /
                                          static_cast<size_t>(columns);
            const float contentHeight =
                apps.empty() ? 96.0f
                             : static_cast<float>(rows) * kQuickCellHeightDip + 14.0f;
            if (anchorVertical)
                return std::max(kSideMinHeightDip, contentHeight + 16.0f);
            return kHeaderHeightDip + contentHeight;
        }
        resourceRows = buildResourceRows();
        layoutResourceRows(contentWidthDip());
        float rowsHeight = 0.0f;
        for (const auto& row : resourceRows)
            rowsHeight += row.rowHeight;
        if (anchorVertical) {
            const float fullHeight = 12.0f + rowsHeight + 12.0f;
            const float windowHeight =
                std::min(kMaxHeightDip, std::max(kSideMinHeightDip, fullHeight));
            const float viewHeight = std::max(0.0f, windowHeight - 20.0f);
            resourceScrollMax = std::max(0.0f, rowsHeight + 12.0f - viewHeight);
            resourceScroll = std::clamp(resourceScroll, 0.0f, resourceScrollMax);
            return windowHeight;
        }
        const float fullHeight = kHeaderHeightDip + 4.0f + rowsHeight + 12.0f;
        const float windowHeight =
            std::min(kMaxHeightDip, std::max(kHeaderHeightDip + 72.0f, fullHeight));
        const float viewHeight = std::max(0.0f, windowHeight - kHeaderHeightDip);
        resourceScrollMax = std::max(0.0f, rowsHeight + 12.0f - viewHeight);
        resourceScroll = std::clamp(resourceScroll, 0.0f, resourceScrollMax);
        return windowHeight;
    }

    void placeAndSize() {
        if (!hwnd || !anchorSet)
            return;
        const float s = surface.scale();
        const int pad = surface.shadowPaddingPx();
        if (anchorVertical)
            headerSide = anchorRight ? HeaderSide::Left : HeaderSide::Right;
        const float heightDip = contentHeightDip();
        const SIZE card{static_cast<LONG>(std::lround(kWidthDip * s)),
                        static_cast<LONG>(std::lround(heightDip * s))};
        // 以触发瞬间的光标为中心弹出，限制在光标所在显示器工作区内并保留安全边距。
        HMONITOR monitor = MonitorFromPoint(anchorPoint, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (!GetMonitorInfoW(monitor, &info))
            return;
        const POINT origin = popup_placement::centerOnPoint(
            anchorPoint, info.rcWork, card, static_cast<int>(std::lround(12.0f * s)));
        if (anchorVertical) {
            headerSide = origin.x >= anchorPoint.x ? HeaderSide::Left : HeaderSide::Right;
        } else {
            headerSide = origin.y + card.cy <= anchorPoint.y ? HeaderSide::Bottom
                                                             : HeaderSide::Top;
        }
        cardWidthPx_ = static_cast<int>(card.cx);
        cardHeightPx_ = static_cast<int>(card.cy);
        // 居中卡片位置保持不变，窗口向外扩出阴影留白。
        SetWindowPos(hwnd, HWND_TOPMOST, origin.x - pad, origin.y - pad, card.cx + pad * 2,
                     card.cy + pad * 2, SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    }

    bool render() {
        if (!hwnd || closing || !ensureFormats())
            return false;
        D2D1_SIZE_F size{};
        ID2D1RenderTarget* rt = surface.beginDraw(hwnd, size);
        if (!rt)
            return false;
        const float w = size.width;
        const float h = size.height;
        const auto& brushes = surface.brushes();
        const uint64_t deviceGeneration = surface.deviceGeneration();
        if (iconDeviceGeneration != deviceGeneration)
            icons.clear();
        hits.clear();

        const Page currentPage = effectivePage();
        const wchar_t* title = currentPage == Page::QuickStart ? L"快捷启动" : L"资源监视";
        const bool hasSwitchHandler = static_cast<bool>(onSwitchCard);
        const bool showToggle = hasSwitchHandler || quickStartEnabled;
        std::wstring toggleText = currentPage == Page::QuickStart ? L"资源监视" : L"快捷启动";
        if (hasSwitchHandler && switchCardLabel) {
            std::wstring label = switchCardLabel();
            if (!label.empty())
                toggleText = std::move(label);
        }
        const bool verticalHeader = headerVertical();
        const float sideX = headerSide == HeaderSide::Right ? w - kSideHeaderWidthDip : 0.0f;
        D2D1_RECT_F buttonRect{};
        D2D1_POINT_2F dividerA{};
        D2D1_POINT_2F dividerB{};
        if (!verticalHeader) {
            const bool bottomHeader = headerSide == HeaderSide::Bottom;
            const float headerTop = bottomHeader ? h - kHeaderHeightDip : 0.0f;
            const float titleRight =
                showToggle ? w - kPaddingDip - kToggleWidthDip - 8.0f : w - kPaddingDip;
            rt->DrawTextW(title, static_cast<UINT32>(wcslen(title)), fmtTitle,
                          D2D1::RectF(kPaddingDip, headerTop + 8.0f, titleRight,
                                      headerTop + kHeaderHeightDip - 2.0f),
                          brushes.text, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            if (showToggle) {
                buttonRect = D2D1::RectF(w - kPaddingDip - kToggleWidthDip, headerTop + 9.0f,
                                         w - kPaddingDip,
                                         headerTop + 9.0f + kToggleHeightDip);
            }
            const float dividerY =
                bottomHeader ? headerTop + 0.5f : kHeaderHeightDip - 1.0f;
            dividerA = D2D1::Point2F(kPaddingDip, dividerY);
            dividerB = D2D1::Point2F(w - kPaddingDip, dividerY);
        } else {
            // 竖向侧栏：标题逐字竖排，切换按钮在标题下方竖排。
            const std::wstring verticalTitle = verticalText(title);
            rt->DrawTextW(verticalTitle.c_str(), static_cast<UINT32>(verticalTitle.size()),
                          fmtTitleV,
                          D2D1::RectF(sideX, 8.0f, sideX + kSideHeaderWidthDip, 104.0f),
                          brushes.text, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            if (showToggle) {
                const float buttonX =
                    sideX + (kSideHeaderWidthDip - kSideButtonWidthDip) * 0.5f;
                buttonRect = D2D1::RectF(buttonX, 108.0f, buttonX + kSideButtonWidthDip,
                                         108.0f + kSideButtonHeightDip);
            }
            const float dividerX = headerSide == HeaderSide::Left
                                       ? kSideHeaderWidthDip - 0.5f
                                       : w - kSideHeaderWidthDip + 0.5f;
            dividerA = D2D1::Point2F(dividerX, 10.0f);
            dividerB = D2D1::Point2F(dividerX, h - 10.0f);
        }
        if (showToggle) {
            const float radius = verticalHeader ? 8.0f : kToggleHeightDip * 0.5f;
            rt->FillRoundedRectangle(D2D1::RoundedRect(buttonRect, radius, radius),
                                     brushes.accent);
            if (hoverKind == 0) {
                brushes.knob->SetOpacity(0.18f);
                rt->FillRoundedRectangle(D2D1::RoundedRect(buttonRect, radius, radius),
                                         brushes.knob);
                brushes.knob->SetOpacity(1.0f);
            }
            if (verticalHeader) {
                const std::wstring verticalLabel = verticalText(toggleText);
                rt->DrawTextW(verticalLabel.c_str(), static_cast<UINT32>(verticalLabel.size()),
                              fmtButtonV, buttonRect, brushes.knob,
                              D2D1_DRAW_TEXT_OPTIONS_CLIP);
            } else {
                rt->DrawTextW(toggleText.c_str(), static_cast<UINT32>(toggleText.size()),
                              fmtButton, buttonRect, brushes.knob,
                              D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
            hits.push_back({buttonRect, 0, 0});
        }

        brushes.stroke->SetOpacity(0.45f);
        rt->DrawLine(dividerA, dividerB, brushes.stroke, 1.0f / surface.scale());
        brushes.stroke->SetOpacity(1.0f);

        if (currentPage == Page::QuickStart) {
            const D2D1_RECT_F box = contentBox(w, h);
            if (apps.empty()) {
                const wchar_t* emptyText = L"尚未添加快捷启动应用";
                rt->DrawTextW(emptyText, static_cast<UINT32>(wcslen(emptyText)), fmtLabel,
                              D2D1::RectF(box.left, box.top, w - kPaddingDip, box.bottom),
                              brushes.secondary, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            } else {
                ensureIcons(rt);
                const int columns = quickColumns();
                const float regionLeft =
                    headerSide == HeaderSide::Left ? kSideHeaderWidthDip : 0.0f;
                const float regionRight =
                    headerSide == HeaderSide::Right ? w - kSideHeaderWidthDip : w;
                const float gridWidth =
                    static_cast<float>(columns) * kQuickCellWidthDip;
                const float gridLeft =
                    regionLeft + std::max(12.0f, (regionRight - regionLeft - gridWidth) * 0.5f);
                for (size_t i = 0; i < apps.size(); ++i) {
                    const size_t col = i % static_cast<size_t>(columns);
                    const size_t row = i / static_cast<size_t>(columns);
                    const float cellX =
                        gridLeft + static_cast<float>(col) * kQuickCellWidthDip;
                    const float cellY =
                        box.top + static_cast<float>(row) * kQuickCellHeightDip;
                    const D2D1_RECT_F cellRect =
                        D2D1::RectF(cellX, cellY, cellX + kQuickCellWidthDip,
                                    cellY + kQuickCellHeightDip - 4.0f);
                    if (hoverKind == 1 && hoverIndex == i) {
                        brushes.track->SetOpacity(0.10f);
                        rt->FillRoundedRectangle(
                            D2D1::RoundedRect(cellRect, 6.0f, 6.0f), brushes.track);
                        brushes.track->SetOpacity(1.0f);
                    }
                    const float iconX = cellX + (kQuickCellWidthDip - kQuickIconDip) * 0.5f;
                    const float iconY = cellY + 8.0f;
                    ID2D1Bitmap* bitmap = i < icons.size() ? icons[i].bitmap.Get() : nullptr;
                    if (bitmap) {
                        const D2D1_RECT_F iconRect =
                            D2D1::RectF(iconX, iconY, iconX + kQuickIconDip,
                                        iconY + kQuickIconDip);
                        rt->DrawBitmap(bitmap, &iconRect, 1.0f,
                                       D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    } else {
                        brushes.accent->SetOpacity(0.18f);
                        rt->FillRoundedRectangle(
                            D2D1::RoundedRect(D2D1::RectF(iconX, iconY, iconX + kQuickIconDip,
                                                          iconY + kQuickIconDip),
                                              8.0f, 8.0f),
                            brushes.accent);
                        brushes.accent->SetOpacity(1.0f);
                        std::wstring initial =
                            !apps[i].name.empty() ? apps[i].name.substr(0, 1) : L"?";
                        rt->DrawTextW(initial.c_str(), static_cast<UINT32>(initial.size()),
                                      fmtButton,
                                      D2D1::RectF(iconX, iconY, iconX + kQuickIconDip,
                                                  iconY + kQuickIconDip),
                                      brushes.text, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }
                    std::wstring label = !apps[i].name.empty()
                                             ? apps[i].name
                                             : (!apps[i].customName.empty() ? apps[i].customName
                                                                            : apps[i].path);
                    const float labelWidth = kQuickCellWidthDip - 6.0f;
                    const float labelTop = iconY + kQuickIconDip + 4.0f;
                    const int lines =
                        label.empty()
                            ? 0
                            : ui_text::wrappedLineCount(surface.dwrite(), fmtAppWrap, label,
                                                        labelWidth, 3);
                    if (lines > 0) {
                        const float labelH = appLineHeightDip * static_cast<float>(lines);
                        ui_text::drawWrapped(
                            surface.dwrite(), rt, label, fmtAppWrap,
                            D2D1::RectF(cellX + 3.0f, labelTop,
                                        cellX + kQuickCellWidthDip - 3.0f, labelTop + labelH),
                            apps[i].pathValid ? brushes.text : brushes.secondary, lines);
                    }
                    hits.push_back({cellRect, 1, i});
                }
            }
        } else {
            IDWriteFactory* dwrite = surface.dwrite();
            const D2D1_RECT_F box = contentBox(w, h);
            const float contentLeft = box.left;
            const float contentRight = box.right;
            const float contentWidth = std::max(1.0f, contentRight - contentLeft);
            const float lh = lineHeightDip;
            const D2D1_RECT_F clipRect =
                headerSide == HeaderSide::Top
                    ? D2D1::RectF(0.0f, kHeaderHeightDip, w, h)
                    : (headerSide == HeaderSide::Bottom
                           ? D2D1::RectF(0.0f, 0.0f, w, h - kHeaderHeightDip)
                           : D2D1::RectF(0.0f, 0.0f, w, h));
            rt->PushAxisAlignedClip(clipRect, D2D1_ANTIALIAS_MODE_ALIASED);
            float y = box.top - resourceScroll;
            for (const auto& row : resourceRows) {
                const float rowH = row.rowHeight;
                if (y + rowH < box.top - 1.0f) {
                    y += rowH;
                    continue;
                }
                if (y > box.bottom + 0.5f)
                    break;
                const D2D1_RECT_F rowRect =
                    D2D1::RectF(contentLeft, y, contentRight, y + rowH);
                if (row.section) {
                    // 分组标题固定单行，超长省略。
                    ui_text::draw(dwrite, rt, row.left, fmtSection, rowRect, brushes.accent);
                } else if (row.device) {
                    float lineTop = y + 3.0f;
                    const float leftH = lh * static_cast<float>(row.leftLines);
                    ui_text::drawWrapped(
                        dwrite, rt, row.left, fmtLabelWrap,
                        D2D1::RectF(contentLeft, lineTop, contentRight, lineTop + leftH),
                        brushes.text, row.leftLines);
                    lineTop += leftH;
                    if (row.detailLines > 0) {
                        const float detailH = lh * static_cast<float>(row.detailLines);
                        ui_text::drawWrapped(
                            dwrite, rt, row.detail, fmtLabelWrap,
                            D2D1::RectF(contentLeft, lineTop, contentRight, lineTop + detailH),
                            brushes.secondary, row.detailLines);
                        lineTop += detailH;
                    }
                    if (row.extraLines > 0) {
                        const float extraH = lh * static_cast<float>(row.extraLines);
                        ui_text::drawWrapped(
                            dwrite, rt, row.extra, fmtLabelWrap,
                            D2D1::RectF(contentLeft, lineTop, contentRight, lineTop + extraH),
                            brushes.secondary, row.extraLines);
                    }
                } else {
                    // 左侧标签（标题）单行省略；右侧数值可按宽度折成多行，不使用省略号。
                    const float leftRight = contentRight - row.rightWidth;
                    ui_text::draw(dwrite, rt, row.left, fmtLabel,
                                  D2D1::RectF(contentLeft, y,
                                              std::max(contentLeft + 1.0f, leftRight - 8.0f),
                                              y + rowH),
                                  brushes.text);
                    if (!row.right.empty() && row.rightLines > 0) {
                        const float rightH = lh * static_cast<float>(row.rightLines);
                        const float top = y + (rowH - rightH) * 0.5f;
                        ui_text::drawWrapped(
                            dwrite, rt, row.right, fmtValueWrap,
                            D2D1::RectF(leftRight, top, contentRight, top + rightH),
                            brushes.secondary, row.rightLines);
                    }
                }
                y += rowH;
            }
            if (resourceScrollMax > 0.0f) {
                const float trackX =
                    headerSide == HeaderSide::Right ? w - kSideHeaderWidthDip - 5.0f
                                                    : w - 5.0f;
                const float trackTop = box.top + 6.0f;
                const float trackBottom = box.bottom - 6.0f;
                const float viewH = box.bottom - box.top;
                const float totalH = viewH + resourceScrollMax;
                const float thumbH =
                    std::clamp((trackBottom - trackTop) * viewH / std::max(1.0f, totalH),
                               20.0f, trackBottom - trackTop);
                const float thumbTop =
                    trackTop + (trackBottom - trackTop - thumbH) *
                                   (resourceScroll / std::max(1.0f, resourceScrollMax));
                brushes.track->SetOpacity(0.08f);
                rt->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(trackX, trackTop, trackX + 3.0f, trackBottom),
                                      1.5f, 1.5f),
                    brushes.track);
                brushes.track->SetOpacity(0.35f);
                rt->FillRoundedRectangle(
                    D2D1::RoundedRect(
                        D2D1::RectF(trackX, thumbTop, trackX + 3.0f, thumbTop + thumbH), 1.5f,
                        1.5f),
                    brushes.track);
                brushes.track->SetOpacity(1.0f);
            }
            rt->PopAxisAlignedClip();
        }
        return surface.endDraw();
    }

    void applyCardTheme() {
        surface.setCardBackground(hasCardTheme ? cardTheme : PopupCardTheme{});
    }

    void updateGlowTimer() {
        if (!hwnd)
            return;
        const int interval =
            visible && !closing ? surface.cardAnimationIntervalMs() : 0;
        if (interval == glowTimerIntervalMs && (interval > 0) == glowTimerRunning)
            return;
        glowTimerRunning = interval > 0;
        glowTimerIntervalMs = interval;
        KillTimer(hwnd, kGlowTimerId);
        if (glowTimerRunning)
            SetTimer(hwnd, kGlowTimerId, static_cast<UINT>(interval), nullptr);
    }

    void scheduleHide() {
        if (!hwnd || !visible || closing || anchorHover || popupHover)
            return;
        SetTimer(hwnd, kHideTimer, kHideDelayMs, nullptr);
    }

    void hideImmediate() {
        if (!hwnd)
            return;
        KillTimer(hwnd, kShowTimer);
        KillTimer(hwnd, kHideTimer);
        KillTimer(hwnd, kAnimTimerId);
        showTimerRunning = false;
        closing = false;
        pageSwitchPending = false;
        anchorHover = false;
        popupHover = false;
        hoverKind = -1;
        hoverIndex = 0;
        visible = false;
        surface.hideWindow(hwnd);
        updateGlowTimer();
    }

    void hide() {
        if (!hwnd)
            return;
        KillTimer(hwnd, kShowTimer);
        KillTimer(hwnd, kHideTimer);
        showTimerRunning = false;
        anchorHover = false;
        popupHover = false;
        hoverKind = -1;
        hoverIndex = 0;
        if (!visible) {
            surface.clearCaptureExclusion(hwnd);
            updateGlowTimer();
            return;
        }
        if (closing) {
            // 页间切换途中被要求真正收起：取消待切页，让当前退场动画完成后隐藏。
            pageSwitchPending = false;
            return;
        }
        if (!surface.cardShadowEnabled()) {
            hideImmediate();
            return;
        }
        // 与媒体卡片一致的整卡滑出动画：始终朝触发任务栏一侧收回。
        const float travel = cardTravelPx();
        closeOffsetX = anchorVertical ? (anchorRight ? -travel : travel) : 0.0f;
        closeOffsetY = verticalRevealOffset(travel);
        if (!surface.animateCardTo(closeOffsetX, closeOffsetY,
                                   anchored_popup::Surface::kCloseAnimationMs)) {
            hideImmediate();
            return;
        }
        closing = true;
        closeStartMs = GetTickCount64();
        SetTimer(hwnd, kAnimTimerId, anchored_popup::Surface::kCloseAnimationMs, nullptr);
        updateGlowTimer();
    }

    void beginPageSwitch(Page next) {
        if (!hwnd || !visible || closing || !anchorSet || page == next)
            return;
        const float travel = cardTravelPx();
        closeOffsetX = anchorVertical ? (anchorRight ? -travel : travel) : 0.0f;
        closeOffsetY = verticalRevealOffset(travel);
        if (!surface.cardShadowEnabled() ||
            !surface.animateCardTo(closeOffsetX, closeOffsetY,
                                   anchored_popup::Surface::kCloseAnimationMs)) {
            page = next;
            hoverKind = -1;
            hoverIndex = 0;
            resourceScroll = 0.0f;
            resourceScrollMax = 0.0f;
            // 旧页已滑出，先撤掉旧画面再改窗口高度，避免放大后的窗口露出旧页残留。
            surface.clearRootContent();
            placeAndSize();
            render();
            updateGlowTimer();
            return;
        }
        closing = true;
        pageSwitchPending = true;
        pendingPage = next;
        closeStartMs = GetTickCount64();
        SetTimer(hwnd, kAnimTimerId, anchored_popup::Surface::kCloseAnimationMs, nullptr);
        updateGlowTimer();
    }

    float verticalRevealOffset(float travel) const {
        if (anchorVertical)
            return 0.0f;
        // 顶部任务栏时卡片在锚点下方、标题栏在卡片顶部，从上方任务栏一侧滑入/收回。
        return headerSide == HeaderSide::Top ? -travel : travel;
    }

    float cardTravelPx() const {
        const float s = surface.scale();
        const float gap = 6.0f * s;
        const float cardExtent = static_cast<float>(
            anchorVertical ? (cardWidthPx_ > 0 ? cardWidthPx_ : static_cast<int>(std::lround(kWidthDip * s)))
                           : (cardHeightPx_ > 0 ? cardHeightPx_
                                                : static_cast<int>(std::lround(160.0f * s))));
        return cardExtent + gap;
    }

    void showInternal() {
        if (!hwnd || !anchorSet || !anchorHover)
            return;
        surface.syncBackdrop(hwnd);
        if (closing) {
            // 退场途中重新进入：从当前进度处反向恢复，避免闪断。
            KillTimer(hwnd, kAnimTimerId);
            const float t = std::min(
                1.0f, static_cast<float>(GetTickCount64() - closeStartMs) /
                          static_cast<float>(anchored_popup::Surface::kCloseAnimationMs));
            const float progress = t * t * (3.0f - 2.0f * t);
            const int duration =
                std::max(1, static_cast<int>(anchored_popup::Surface::kOpenAnimationMs * t));
            closing = false;
            surface.setNextRevealAnimation(closeOffsetX * progress, closeOffsetY * progress,
                                           duration);
            placeAndSize();
            if (!render()) {
                closing = true;
                return;
            }
            updateGlowTimer();
            return;
        }
        placeAndSize();
        const float travel = cardTravelPx();
        const float fromX = anchorVertical ? (anchorRight ? -travel : travel) : 0.0f;
        const float fromY = verticalRevealOffset(travel);
        surface.setNextRevealAnimation(fromX, fromY, anchored_popup::Surface::kOpenAnimationMs);
        if (!render())
            return;
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        visible = true;
        updateGlowTimer();
    }

    void showNear(POINT point, bool verticalTaskbar, bool popupOnRight) {
        if (!hwnd)
            return;
        anchorPoint = point;
        anchorVertical = verticalTaskbar;
        anchorRight = popupOnRight;
        anchorSet = true;
        if (visible) {
            KillTimer(hwnd, kHideTimer);
            if (closing) {
                // 收起动画期间重新悬停：直接走反向恢复路径。
                anchorHover = true;
                showInternal();
                return;
            }
            placeAndSize();
            render();
            return;
        }
        if (!showTimerRunning) {
            showTimerRunning = true;
            SetTimer(hwnd, kShowTimer, kShowDelayMs, nullptr);
        }
    }

    void refreshLayout() {
        if (visible) {
            placeAndSize();
            render();
        }
    }

    void trackMouseLeave() {
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
    }

    bool hitTest(float x, float y, PanelHit& out) const {
        for (auto it = hits.rbegin(); it != hits.rend(); ++it) {
            const auto& r = it->rect;
            if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) {
                out = *it;
                return true;
            }
        }
        return false;
    }

    LRESULT handle(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        if (LRESULT result = 0; anchored_popup::handleFrameMessage(msg, wp, result))
            return result;
        switch (msg) {
        case WM_CREATE:
            return 0;
        case WM_MOUSEMOVE: {
            popupHover = true;
            KillTimer(hwnd, kHideTimer);
            trackMouseLeave();
            if (closing)
                return 0;
            const float x = surface.cardDip(GET_X_LPARAM(lp));
            const float y = surface.cardDip(GET_Y_LPARAM(lp));
            PanelHit hit;
            const bool found = hitTest(x, y, hit);
            const int nextKind = found ? hit.kind : -1;
            const size_t nextIndex = found && hit.kind == 1 ? hit.index : 0;
            if (nextKind != hoverKind || nextIndex != hoverIndex) {
                hoverKind = nextKind;
                hoverIndex = nextIndex;
                render();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            popupHover = false;
            if (hoverKind != -1) {
                hoverKind = -1;
                hoverIndex = 0;
                if (visible)
                    render();
            }
            scheduleHide();
            return 0;
        case WM_MOUSEWHEEL: {
            if (effectivePage() == Page::Resources && resourceScrollMax > 0.0f) {
                const int delta = GET_WHEEL_DELTA_WPARAM(wp);
                const float step =
                    static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA) * kScrollStepDip;
                const float next = std::clamp(resourceScroll - step, 0.0f, resourceScrollMax);
                if (next != resourceScroll) {
                    resourceScroll = next;
                    render();
                }
                return 0;
            }
            break;
        }
        case WM_LBUTTONDOWN: {
            if (closing)
                return 0;
            const float x = surface.cardDip(GET_X_LPARAM(lp));
            const float y = surface.cardDip(GET_Y_LPARAM(lp));
            PanelHit hit;
            if (!hitTest(x, y, hit))
                return 0;
            if (hit.kind == 0) {
                if (onSwitchCard) {
                    hoverKind = -1;
                    hoverIndex = 0;
                    onSwitchCard();
                    return 0;
                }
                page = effectivePage() == Page::QuickStart ? Page::Resources : Page::QuickStart;
                resourceScroll = 0.0f;
                hoverKind = -1;
                hoverIndex = 0;
                placeAndSize();
                render();
                InvalidateRect(h, nullptr, FALSE);
            } else if (hit.kind == 1 && hit.index < apps.size()) {
                const std::wstring path = apps[hit.index].path;
                hide();
                if (onLaunchApp && !path.empty())
                    onLaunchApp(path);
            }
            return 0;
        }
        case WM_TIMER:
            if (wp == kShowTimer) {
                KillTimer(hwnd, kShowTimer);
                showTimerRunning = false;
                if (anchorHover)
                    showInternal();
            } else if (wp == kHideTimer) {
                KillTimer(hwnd, kHideTimer);
                if (!anchorHover && !popupHover)
                    hide();
            } else if (wp == kAnimTimerId) {
                KillTimer(hwnd, kAnimTimerId);
                if (closing) {
                    if (pageSwitchPending) {
                        pageSwitchPending = false;
                        page = pendingPage;
                        hoverKind = -1;
                        hoverIndex = 0;
                        resourceScroll = 0.0f;
                        resourceScrollMax = 0.0f;
                        closing = false;
                        closeOffsetX = 0.0f;
                        closeOffsetY = 0.0f;
                        if (!anchorHover) {
                            hideImmediate();
                            break;
                        }
                        // 旧页已滑出，先撤掉旧画面再按新页尺寸重排窗口，避免放大后的窗口
                        // 在新卡片挂载前露出旧页残留；随后从新卡片高度处滑入。
                        surface.clearRootContent();
                        placeAndSize();
                        const float travel = cardTravelPx();
                        const float fromX =
                            anchorVertical ? (anchorRight ? -travel : travel) : 0.0f;
                        const float fromY = verticalRevealOffset(travel);
                        surface.setNextRevealAnimation(
                            fromX, fromY, anchored_popup::Surface::kOpenAnimationMs);
                        if (!render()) {
                            hideImmediate();
                            break;
                        }
                        updateGlowTimer();
                    } else {
                        hideImmediate();
                    }
                }
            } else if (wp == kGlowTimerId) {
                if (visible && !closing)
                    render();
            }
            return 0;
        case WM_DPICHANGED: {
            surface.setDpi(GetDpiForWindow(hwnd));
            surface.releaseResources();
            icons.clear();
            if (visible && !closing)
                refreshLayout();
            return 0;
        }
        case WM_SETTINGCHANGE:
        case WM_THEMECHANGED:
        case WM_DWMCOMPOSITIONCHANGED: {
            surface.syncBackdrop(hwnd);
            if (visible)
                render();
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(h, &ps);
            if (visible && !closing)
                render();
            EndPaint(h, &ps);
            return 0;
        }
        case WM_CLOSE:
            hide();
            return 0;
        case WM_DESTROY:
            KillTimer(h, kShowTimer);
            KillTimer(h, kHideTimer);
            KillTimer(h, kGlowTimerId);
            glowTimerRunning = false;
            glowTimerIntervalMs = 0;
            releaseFormats();
            icons.clear();
            surface.releaseAll();
            hwnd = nullptr;
            return 0;
        case WM_NCDESTROY:
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            hwnd = nullptr;
            break;
        default:
            break;
        }
        return DefWindowProcW(h, msg, wp, lp);
    }
};

ResourceHoverPanel::ResourceHoverPanel() : impl_(std::make_unique<Impl>()) {}

ResourceHoverPanel::~ResourceHoverPanel() {
    destroy();
}

bool ResourceHoverPanel::create(HINSTANCE inst) {
    if (impl_->hwnd)
        return true;
    impl_->hwnd = anchored_popup::createWindow(inst, kWndClassName,
                                               anchored_popup::windowProc<Impl>, impl_.get());
    if (!impl_->hwnd)
        return false;
    const UINT dpi = GetDpiForWindow(impl_->hwnd);
    impl_->surface.setDpi(dpi != 0 ? dpi : GetDpiForSystem());
    impl_->applyCardTheme();
    // 卡片主题由宿主创建后立即下发；未下发前不启用 DWM Acrylic 窗口底板，
    // 避免短暂套上系统圆角/边框或底板残留。
    if (impl_->surface.cardBackgroundEnabled())
        impl_->surface.syncBackdrop(impl_->hwnd);
    if (!impl_->surface.initialize()) {
        runtime_log::writef(L"[resource-hover] renderer initialization failed");
        destroy();
        return false;
    }
    return true;
}

void ResourceHoverPanel::destroy() {
    if (!impl_)
        return;
    impl_->hideImmediate();
    if (impl_->hwnd) {
        DestroyWindow(impl_->hwnd);
        impl_->hwnd = nullptr;
    }
    impl_->surface.releaseAll();
}

void ResourceHoverPanel::setResourceData(const system_monitor::ResourceSnapshot& snapshot,
                                        const ResourceHardwareSelection& selection) {
    impl_->snapshot = snapshot;
    impl_->selection = selection;
    if (impl_->visible && impl_->effectivePage() == Page::Resources)
        impl_->refreshLayout();
}

void ResourceHoverPanel::setQuickStartEnabled(bool enabled) {
    if (impl_->quickStartEnabled == enabled)
        return;
    impl_->quickStartEnabled = enabled;
    impl_->refreshLayout();
}

void ResourceHoverPanel::setQuickStartApps(const std::vector<IdleAppInfo>& apps) {
    bool changed = apps.size() != impl_->apps.size();
    if (!changed) {
        for (size_t i = 0; i < apps.size(); ++i) {
            if (impl_->apps[i].path != apps[i].path || impl_->apps[i].name != apps[i].name ||
                impl_->apps[i].customName != apps[i].customName ||
                impl_->apps[i].iconPixels != apps[i].iconPixels ||
                impl_->apps[i].pathValid != apps[i].pathValid) {
                changed = true;
                break;
            }
        }
    }
    if (!changed)
        return;
    impl_->apps = apps;
    impl_->icons.clear();
    if (impl_->visible && impl_->effectivePage() == Page::QuickStart)
        impl_->refreshLayout();
}

void ResourceHoverPanel::setLaunchAppCallback(std::function<void(const std::wstring&)> cb) {
    impl_->onLaunchApp = std::move(cb);
}

void ResourceHoverPanel::setSwitchCardHandler(std::function<void()> onSwitch,
                                              std::function<std::wstring()> nextLabel) {
    impl_->onSwitchCard = std::move(onSwitch);
    impl_->switchCardLabel = std::move(nextLabel);
    if (impl_->visible && !impl_->closing)
        impl_->render();
}

void ResourceHoverPanel::showNow(POINT anchorPoint, bool verticalTaskbar,
                                 bool popupOnRight) {
    if (!impl_->hwnd)
        return;
    if (impl_->pageSwitchPending) {
        // 外部重新显示打断页间切换：取消待切页并走正常显示流程。
        impl_->pageSwitchPending = false;
        impl_->closing = false;
        impl_->hideImmediate();
    }
    impl_->anchorPoint = anchorPoint;
    impl_->anchorVertical = verticalTaskbar;
    impl_->anchorRight = popupOnRight;
    impl_->anchorSet = true;
    impl_->anchorHover = true;
    if (impl_->hwnd) {
        KillTimer(impl_->hwnd, kHideTimer);
        KillTimer(impl_->hwnd, kShowTimer);
        impl_->showTimerRunning = false;
    }
    if (!impl_->visible || impl_->closing) {
        impl_->showInternal();
        return;
    }
    impl_->placeAndSize();
    impl_->render();
}

void ResourceHoverPanel::setCardTheme(const PopupCardTheme& theme) {
    if (impl_->hasCardTheme && impl_->cardTheme == theme)
        return;
    impl_->cardTheme = theme;
    impl_->hasCardTheme = true;
    impl_->applyCardTheme();
    if (impl_->hwnd) {
        impl_->surface.syncBackdrop(impl_->hwnd);
        if (impl_->visible && !impl_->closing)
            impl_->render();
        impl_->updateGlowTimer();
    }
}

void ResourceHoverPanel::showNear(POINT anchorPoint, bool verticalTaskbar,
                                  bool popupOnRight) {
    impl_->showNear(anchorPoint, verticalTaskbar, popupOnRight);
}

void ResourceHoverPanel::hide() {
    impl_->hide();
}

void ResourceHoverPanel::hideNow() {
    impl_->hideImmediate();
}

bool ResourceHoverPanel::isVisible() const {
    return impl_ && impl_->visible;
}

bool ResourceHoverPanel::holdsPointer(POINT screenPoint) const {
    return impl_ && impl_->visible && anchored_popup::holdsPointer(impl_->hwnd, screenPoint);
}

void ResourceHoverPanel::onAnchorEnter() {
    impl_->anchorHover = true;
    if (impl_->hwnd) {
        KillTimer(impl_->hwnd, kHideTimer);
        // 收起动画期间重新进入：反向恢复显示；页间切换的退出段不反向恢复旧页。
        if (impl_->closing && !impl_->pageSwitchPending)
            impl_->showInternal();
    }
}

void ResourceHoverPanel::onAnchorLeave() {
    impl_->anchorHover = false;
    if (impl_->hwnd) {
        KillTimer(impl_->hwnd, kShowTimer);
        impl_->showTimerRunning = false;
    }
    if (impl_->visible)
        impl_->scheduleHide();
}

ResourceHoverPanel::Page ResourceHoverPanel::page() const {
    return impl_->effectivePage();
}

void ResourceHoverPanel::switchPageAnimated(Page next) {
    if (impl_)
        impl_->beginPageSwitch(next);
}

void ResourceHoverPanel::setPage(Page page) {
    if (impl_->page == page)
        return;
    impl_->page = page;
    impl_->hoverKind = -1;
    impl_->resourceScroll = 0.0f;
    impl_->refreshLayout();
}
