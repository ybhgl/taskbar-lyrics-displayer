#include "ui/resource_detail_popup.h"

#include "logging/runtime_logger.h"
#include "ui/anchored_popup.h"
#include "ui/card_timing.h"
#include "ui/fluent_theme.h"
#include "ui/platform_icon.h"
#include "ui/popup_placement.h"
#include "ui/resource_detail_tab.h"
#include "ui/resource_format.h"
#include "ui/settings_icons.h"
#include "ui/text_fit.h"
#include "util/com_release.h"

#include <d2d1_1.h>
#include <dwrite.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <cwchar>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

constexpr wchar_t kWndClassName[] = L"QQMusicLyricResourceDetailPopup";
constexpr UINT_PTR kHideTimer = 1;
constexpr UINT_PTR kCopyNoticeTimer = 2;
constexpr UINT_PTR kGlowTimerId = 4;
constexpr UINT_PTR kOutsidePollTimer = 5;
constexpr UINT_PTR kAnimTimerId = 3;
constexpr UINT_PTR kMoveFrameTimerId = 6;
constexpr UINT kHideDelayMs = 300;
constexpr UINT kCopyNoticeMs = 1200;
constexpr UINT kOutsidePollMs = 20;
constexpr UINT kOutsidePollArmMs = 150;
constexpr UINT kDismissOutsideMsg = WM_APP + 41;

// 完全沿用资源监视参考项目的紧凑 360 DIP 布局：20/16/20/4 内边距，块间距 12。
constexpr float kWidthDip = 360.0f;
constexpr float kPaddingX = 20.0f;
constexpr float kPaddingTop = 16.0f;
constexpr float kPaddingBottom = 4.0f;
constexpr float kStackGap = 12.0f;
constexpr float kTitleBarHeightDip = 32.0f;
constexpr float kHeaderHeightDip = 36.0f;
constexpr float kChartBlockDip = 124.0f;
constexpr float kChartInsetDip = 4.0f;
constexpr float kCoreBlockDip = 80.0f;
constexpr float kTabsHeightDip = 30.0f;
constexpr float kTabsContentGapDip = 8.0f;
constexpr float kInfoLineHeightDip = 19.0f;
constexpr float kInfoRowGapDip = 8.0f;
constexpr float kProcessHeaderDip = 18.0f;
constexpr float kProcessHeaderGapDip = 6.0f;
constexpr float kProcessListHeightDip = 216.0f;
constexpr float kProcessRowHeightDip = 26.0f;
constexpr float kProcessIconDip = 16.0f;
constexpr float kPinButtonDip = 28.0f;
constexpr float kCloseButtonDip = 46.0f;
constexpr float kCompositionBarDip = 10.0f;
constexpr float kTabGapDip = 22.0f;

using resource_detail_ui::DetailKind;

struct DetailHit {
    D2D1_RECT_F rect{};
    int kind = -1; // 0 固定按钮，1 关闭按钮，2 分页签，3 可复制文本
    size_t index = 0;
    std::wstring copyText;
};

struct InfoCell {
    std::wstring label;
    std::wstring value;
    std::wstring copyText;
    float weight = 1.0f;
};

struct InfoRow {
    std::vector<InfoCell> cells;
};

struct ProcessRowContent {
    std::wstring name;
    std::wstring imagePath;
    std::wstring primary;
    std::wstring secondary;
};

struct MemorySegment {
    std::wstring label;
    uint64_t bytes = 0;
    int tone = 0; // 0 使用中 1 已修改 2 备用 3 可用
};

struct DetailContent {
    DetailKind kind = DetailKind::Cpu;
    std::wstring title = L"CPU";
    std::wstring headline = L"—";
    std::wstring rateUp;
    std::wstring rateDown;
    std::wstring placeholder;
    std::vector<std::wstring> tabs;
    std::vector<InfoRow> infoRows;
    std::vector<double> corePercents;
    std::vector<MemorySegment> memorySegments;
    std::vector<ProcessRowContent> processRows;
    std::wstring processHint;
    bool hasProcessList = false;
    bool dualChart = false;
    float chartMax = 100.0f;
    const system_monitor::ResourceHistory* primaryHistory = nullptr;
    const system_monitor::ResourceHistory* secondaryHistory = nullptr;
};

bool copyTextToClipboard(HWND hwnd, const std::wstring& text) {
    if (!OpenClipboard(hwnd))
        return false;
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (memory) {
        void* locked = GlobalLock(memory);
        if (locked) {
            memcpy(locked, text.c_str(), bytes);
            GlobalUnlock(memory);
            if (SetClipboardData(CF_UNICODETEXT, memory))
                memory = nullptr;
        }
        if (memory)
            GlobalFree(memory);
    }
    CloseClipboard();
    return true;
}

settings_icon::Kind detailIconKind(DetailKind kind) {
    using Kind = settings_icon::Kind;
    switch (kind) {
    case DetailKind::Cpu:
        return Kind::Performance;
    case DetailKind::Memory:
        return Kind::Layers;
    case DetailKind::Gpu:
        return Kind::Shapes;
    case DetailKind::Disk:
        return Kind::Drive;
    case DetailKind::Network:
        return Kind::Globe;
    case DetailKind::Battery:
        return Kind::Battery;
    }
    return Kind::Performance;
}

std::wstring formatLastUpdatedClock(int64_t unixMs) {
    if (unixMs <= 0)
        return L"—";
    const std::time_t seconds = static_cast<std::time_t>(unixMs / 1000);
    std::tm local{};
    if (localtime_s(&local, &seconds) != 0)
        return L"—";
    wchar_t text[32]{};
    swprintf_s(text, L"%02d:%02d:%02d", local.tm_hour, local.tm_min, local.tm_sec);
    return text;
}

std::wstring formatRtt(bool probeEnabled, long long ms) {
    if (!probeEnabled)
        return L"未开启";
    if (ms < 0)
        return L"—";
    if (ms == 0)
        return L"<1 ms";
    return std::to_wstring(ms) + L" ms";
}

std::wstring formatBitsPerSec(uint64_t bps) {
    wchar_t text[40]{};
    if (bps >= 1000000000ULL) {
        const double value = static_cast<double>(bps) / 1.0e9;
        swprintf_s(text, L"%.2f Gbps", value);
        std::wstring result = text;
        // 去掉多余的 0，如 1.00 -> 1
        while (result.size() > 4 && result[result.size() - 5] == L'0' && result.ends_with(L"0 Gbps"))
            result.erase(result.size() - 6, 1);
        return result;
    }
    if (bps >= 1000000ULL) {
        const double value = static_cast<double>(bps) / 1.0e6;
        swprintf_s(text, L"%.1f Mbps", value);
        return text;
    }
    if (bps >= 1000ULL) {
        swprintf_s(text, L"%.0f Kbps", static_cast<double>(bps) / 1000.0);
        return text;
    }
    return std::to_wstring(bps) + L" bps";
}

std::wstring formatLinkRate(uint64_t rxBps, uint64_t txBps) {
    if (rxBps == 0 && txBps == 0)
        return L"—";
    if (rxBps == txBps)
        return formatBitsPerSec(rxBps);
    return formatBitsPerSec(rxBps) + L"/" + formatBitsPerSec(txBps);
}

std::wstring formatUptimeCompact(uint64_t seconds) {
    const uint64_t days = seconds / 86400;
    const uint64_t hours = (seconds % 86400) / 3600;
    const uint64_t minutes = (seconds % 3600) / 60;
    const uint64_t secs = seconds % 60;
    wchar_t text[64]{};
    if (days > 0)
        swprintf_s(text, L"%llu天 %02llu:%02llu:%02llu",
                   static_cast<unsigned long long>(days),
                   static_cast<unsigned long long>(hours),
                   static_cast<unsigned long long>(minutes),
                   static_cast<unsigned long long>(secs));
    else
        swprintf_s(text, L"%llu:%02llu:%02llu", static_cast<unsigned long long>(hours),
                   static_cast<unsigned long long>(minutes),
                   static_cast<unsigned long long>(secs));
    return text;
}

std::wstring formatRateFromHistoryValue(float megabytesPerSecond) {
    const double bytes =
        std::max(0.0, static_cast<double>(megabytesPerSecond)) * 1024.0 * 1024.0;
    return resource_ui::formatRate(static_cast<uint64_t>(std::llround(bytes)));
}

std::wstring formatBytesValue(uint64_t bytes, bool available) {
    return available ? resource_ui::formatBytes(bytes) : L"—";
}

} // namespace

struct ResourceDetailPopup::Impl {
    HWND hwnd = nullptr;
    anchored_popup::Surface surface;
    bool visible = false;
    bool pinned = false;
    bool anchorHover = false;
    bool popupHover = false;
    bool anchorSet = false;
    RECT anchorRect{};
    POINT anchorPoint{};
    bool anchorVertical = false;
    bool anchorRight = false;
    // 卡片中心位于触发光标下方时为 true（例如顶部任务栏），滑入/滑出方向随之翻转。
    bool popupBelowAnchor = false;
    RECT prePinRect{};
    bool hasPrePinRect = false;

    bool dragging = false;
    bool moveFrameRunning = false;
    bool pendingDragMove = false;
    POINT pendingDragPos{};
    POINT appliedDragPos{};
    POINT dragCursor{};
    RECT dragWindowRect{};

    DetailKind kind = DetailKind::Cpu;
    size_t activeTab = 0;
    float tabScrollOffset = 0.0f;
    float tabScrollMax = 0.0f;
    D2D1_RECT_F tabStripRect{};
    bool hasTabStripRect = false;
    PopupCardTheme cardTheme;
    bool hasCardTheme = false;
    PopupCardTheme appliedCardTheme;
    bool appliedCardThemeValid = false;
    bool glowTimerRunning = false;
    int glowTimerIntervalMs = 0;
    bool closing = false;
    uint64_t closeStartMs = 0;
    float closeOffsetX = 0.0f;
    float closeOffsetY = 0.0f;
    // 不同资源详情之间切换：滑出动画结束后切到 pendingMetric 并滑入。
    bool contentSwitchPending = false;
    DockResourceMetric pendingMetric = DockResourceMetric::Cpu;
    std::wstring pendingPreferredDeviceId;
    int cardWidthPx_ = 0;
    int cardHeightPx_ = 0;
    bool outsidePollRunning = false;
    uint64_t outsidePollArmAt = 0;
    system_monitor::ResourceSnapshot snapshot;
    ResourceHardwareSelection selection;

    IDWriteTextFormat* fmtTitle = nullptr;
    IDWriteTextFormat* fmtHeaderValue = nullptr;
    IDWriteTextFormat* fmtHeaderRate = nullptr;
    IDWriteTextFormat* fmtLabel = nullptr;
    IDWriteTextFormat* fmtValue = nullptr;
    IDWriteTextFormat* fmtColumn = nullptr;
    IDWriteTextFormat* fmtSection = nullptr;
    IDWriteTextFormat* fmtTab = nullptr;
    IDWriteTextFormat* fmtTitleBar = nullptr;
    IDWriteTextFormat* fmtButton = nullptr;
    IDWriteTextFormat* fmtSmall = nullptr;
    IDWriteTextFormat* fmtIconChar = nullptr;
    uint64_t fontRevision = 0;
    // 进程真实图标缓存：按可执行文件路径索引，随设备代次重建释放，失败时回退首字母。
    std::unordered_map<std::wstring, Microsoft::WRL::ComPtr<ID2D1Bitmap>> processIcons;
    uint64_t processIconDeviceGeneration = 0;

    std::vector<DetailHit> hits;
    int hoverKind = -1;
    size_t hoverIndex = 0;
    DetailContent content;
    std::wstring copiedValue;
    uint64_t copyNoticeUntilMs = 0;

    float dip(int px) const { return surface.dip(px); }

    void releaseFormats() {
        releaseCom(fmtTitle);
        releaseCom(fmtHeaderValue);
        releaseCom(fmtHeaderRate);
        releaseCom(fmtLabel);
        releaseCom(fmtValue);
        releaseCom(fmtColumn);
        releaseCom(fmtSection);
        releaseCom(fmtTab);
        releaseCom(fmtTitleBar);
        releaseCom(fmtButton);
        releaseCom(fmtSmall);
        releaseCom(fmtIconChar);
    }

    bool ensureFormats() {
        const uint64_t revision = fluent::uiFontRevision();
        if (fmtTitle && fmtHeaderValue && fmtHeaderRate && fmtLabel && fmtValue && fmtColumn &&
            fmtSection && fmtTab && fmtTitleBar && fmtButton && fmtSmall && fmtIconChar &&
            fontRevision == revision)
            return true;
        releaseFormats();
        IDWriteFactory* dwrite = surface.dwrite();
        if (!dwrite)
            return false;
        const auto create = [&](float size, int weight, DWRITE_TEXT_ALIGNMENT alignment,
                                DWRITE_PARAGRAPH_ALIGNMENT paragraph,
                                IDWriteTextFormat** out) {
            if (FAILED(fluent::createUiTextFormat(dwrite, size, weight, out)) || !*out)
                return false;
            (*out)->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            (*out)->SetTextAlignment(alignment);
            (*out)->SetParagraphAlignment(paragraph);
            fluent::applyUiFontFallback(*out);
            return true;
        };
        const bool ok =
            create(22.0f, 600, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                   &fmtTitle) &&
            create(22.0f, 600, DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                   &fmtHeaderValue) &&
            create(14.0f, 400, DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                   &fmtHeaderRate) &&
            create(13.0f, 400, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                   &fmtLabel) &&
            create(13.0f, 400, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                   &fmtValue) &&
            create(13.0f, 400, DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                   &fmtColumn) &&
            create(14.0f, 600, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                   &fmtSection) &&
            create(14.0f, 600, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                   &fmtTab) &&
            create(13.0f, 400, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                   &fmtTitleBar) &&
            create(13.0f, 600, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                   &fmtButton) &&
            create(12.0f, 400, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                   &fmtSmall) &&
            create(9.0f, 600, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                   &fmtIconChar);
        if (!ok) {
            releaseFormats();
            return false;
        }
        fontRevision = revision;
        return true;
    }

    void clearProcessIcons() { processIcons.clear(); }

    ID2D1Bitmap* processIconFor(const std::wstring& path, ID2D1RenderTarget* rt) {
        if (!rt || path.empty())
            return nullptr;
        if (processIconDeviceGeneration != surface.deviceGeneration()) {
            processIcons.clear();
            processIconDeviceGeneration = surface.deviceGeneration();
        }
        const auto found = processIcons.find(path);
        if (found != processIcons.end())
            return found->second.Get();
        Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
        std::vector<BYTE> pixels;
        UINT width = 0;
        UINT height = 0;
        if (platform_icon::readExeIconPixels(path, pixels, width, height) && width > 0 &&
            height > 0 && pixels.size() >= static_cast<size_t>(width) * height * 4) {
            const auto props = D2D1::BitmapProperties(
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                static_cast<float>(surface.dpi()), static_cast<float>(surface.dpi()));
            rt->CreateBitmap(D2D1::SizeU(width, height), pixels.data(), width * 4, &props,
                             &bitmap);
        }
        auto [it, inserted] = processIcons.emplace(path, std::move(bitmap));
        return it->second.Get();
    }

    std::vector<std::wstring> tabsForKind(DetailKind value) const {
        std::vector<std::wstring> result;
        if (value == DetailKind::Gpu) {
            for (size_t i = 0; i < snapshot.gpus.size(); ++i) {
                const auto& gpu = snapshot.gpus[i];
                result.push_back(gpu.name.empty() ? L"GPU " + std::to_wstring(i + 1) : gpu.name);
            }
        } else if (value == DetailKind::Disk) {
            for (const auto& disk : snapshot.disks)
                result.push_back(resource_ui::diskDisplayName(disk));
        } else if (value == DetailKind::Network && snapshot.networks.size() > 1) {
            for (size_t i = 0; i < snapshot.networks.size(); ++i) {
                const auto& adapter = snapshot.networks[i];
                result.push_back(!adapter.description.empty()
                                     ? adapter.description
                                     : (!adapter.name.empty() ? adapter.name : adapter.id));
            }
        } else if (value == DetailKind::Battery && snapshot.batteryReadings.size() > 1) {
            for (const auto& reading : snapshot.batteryReadings)
                result.push_back(reading.name.empty() ? L"电池" : reading.name);
        }
        return result;
    }

    // 按当前设备数量夹取活动页签索引：设备隐藏/移除时上一次的 activeTab 可能已越界。
    size_t activeDeviceIndex(size_t deviceCount) const {
        if (deviceCount == 0)
            return 0;
        return std::min(activeTab, deviceCount - 1);
    }

    bool shouldShowTabs() const {
        if (content.tabs.empty())
            return false;
        if (kind == DetailKind::Gpu || kind == DetailKind::Disk)
            return true;
        return content.tabs.size() > 1;
    }

    static InfoCell makeCell(std::wstring label, std::wstring value, float weight = 1.0f,
                             std::wstring copyText = {}) {
        InfoCell cell;
        cell.label = std::move(label);
        cell.value = std::move(value);
        cell.weight = weight;
        cell.copyText = std::move(copyText);
        return cell;
    }

    static void addInfo(std::vector<InfoRow>& rows, std::initializer_list<InfoCell> cells) {
        InfoRow row;
        row.cells.assign(cells.begin(), cells.end());
        rows.push_back(std::move(row));
    }

    float infoRowsHeight(size_t count) const {
        if (count == 0)
            return 0.0f;
        return static_cast<float>(count) * kInfoLineHeightDip +
               static_cast<float>(count - 1) * kInfoRowGapDip;
    }

    DetailContent buildContent() const {
        DetailContent out;
        out.kind = kind;
        switch (kind) {
        case DetailKind::Cpu: {
            out.title = L"CPU";
            out.headline = snapshot.cpuAvailable
                               ? resource_ui::formatPercent(snapshot.cpuPercent)
                               : L"—";
            out.primaryHistory = &snapshot.cpuHistory;
            out.chartMax = 100.0f;
            out.corePercents = snapshot.cpuDetails.corePercent;
            const auto& cpu = snapshot.cpuDetails;
            out.infoRows.clear();
            // 第一行：速度 / 进程 / 线程；第二行：句柄 / 运行时间。
            addInfo(out.infoRows,
                    {makeCell(L"速度",
                              resource_ui::formatFrequency(snapshot.cpuFrequencyAvailable,
                                                           snapshot.cpuFrequencyGHz)),
                     makeCell(L"进程", cpu.processCount > 0
                                           ? std::to_wstring(cpu.processCount)
                                           : std::wstring(L"—")),
                     makeCell(L"线程", cpu.threadCount > 0
                                           ? std::to_wstring(cpu.threadCount)
                                           : std::wstring(L"—"))});
            addInfo(out.infoRows,
                    {makeCell(L"句柄", cpu.handleCount > 0
                                           ? std::to_wstring(cpu.handleCount)
                                           : std::wstring(L"—")),
                     makeCell(L"运行时间", formatUptimeCompact(cpu.uptimeSeconds), 2.0f)});
            out.hasProcessList = true;
            out.processHint = L"暂无进程 CPU 数据";
            for (const auto& process : snapshot.cpuProcesses) {
                ProcessRowContent row;
                row.name = process.name;
                row.imagePath = process.imagePath;
                row.primary = resource_ui::formatPercent(process.cpuPercent);
                out.processRows.push_back(std::move(row));
            }
            break;
        }
        case DetailKind::Memory: {
            out.title = L"内存";
            out.headline = snapshot.memoryAvailable
                               ? resource_ui::formatPercent(snapshot.memoryPercent)
                               : L"—";
            out.primaryHistory = &snapshot.memoryHistory;
            out.chartMax = 100.0f;
            const auto& memory = snapshot.memoryDetails;
            if (memory.totalBytes > 0) {
                const uint64_t modified = std::min(memory.modifiedBytes, memory.usedBytes);
                const uint64_t inUse = memory.usedBytes - modified;
                const uint64_t standby = std::min(memory.standbyBytes, memory.availableBytes);
                const uint64_t freeBytes = memory.availableBytes - standby;
                out.memorySegments = {
                    {L"使用中", inUse, 0},
                    {L"已修改", modified, 1},
                    {L"备用", standby, 2},
                    {L"可用", freeBytes, 3},
                };
            }
            std::wstring inUseText = formatBytesValue(memory.usedBytes, memory.totalBytes > 0);
            if (memory.compressedBytes > 0)
                inUseText += L" (" + resource_ui::formatBytes(memory.compressedBytes) + L")";
            addInfo(out.infoRows, {makeCell(L"使用中(已压缩)", std::move(inUseText))});
            addInfo(out.infoRows,
                    {makeCell(L"可用", formatBytesValue(memory.availableBytes,
                                                        memory.totalBytes > 0)),
                     makeCell(L"已提交",
                              resource_ui::formatBytes(memory.committedBytes) + L" / " +
                                  resource_ui::formatBytes(memory.commitLimitBytes),
                              2.0f)});
            addInfo(out.infoRows,
                    {makeCell(L"已缓存",
                              formatBytesValue(memory.cachedBytes + memory.modifiedBytes,
                                               memory.totalBytes > 0)),
                     makeCell(L"分页池", formatBytesValue(memory.pagedPoolBytes,
                                                          memory.totalBytes > 0)),
                     makeCell(L"非分页池", formatBytesValue(memory.nonPagedBytes,
                                                            memory.totalBytes > 0))});
            out.hasProcessList = true;
            out.processHint = L"暂无进程内存数据";
            for (const auto& process : snapshot.memoryProcesses) {
                ProcessRowContent row;
                row.name = process.name;
                row.imagePath = process.imagePath;
                row.primary = resource_ui::formatBytes(process.privateWorkingSetBytes);
                out.processRows.push_back(std::move(row));
            }
            break;
        }
        case DetailKind::Gpu: {
            out.title = L"GPU";
            out.tabs = tabsForKind(kind);
            out.chartMax = 100.0f;
            if (snapshot.gpus.empty()) {
                out.primaryHistory = &snapshot.gpuHistory;
                out.headline = L"—";
                out.placeholder = L"未检测到 GPU";
                out.processHint = L"暂无进程 GPU 数据";
                break;
            }
            const size_t gpuDeviceIndex = activeDeviceIndex(snapshot.gpus.size());
            const auto& gpu = snapshot.gpus[gpuDeviceIndex];
            // 图表跟随当前页签的显卡，而不是任务栏所选显卡。
            out.primaryHistory = &gpu.utilizationHistory;
            out.headline = gpu.utilizationAvailable
                               ? resource_ui::formatPercent(gpu.utilizationPercent)
                               : L"—";
            addInfo(out.infoRows, {makeCell(L"名称", gpu.name.empty() ? gpu.id : gpu.name)});
            addInfo(out.infoRows,
                    {makeCell(L"利用率", gpu.utilizationAvailable
                                             ? resource_ui::formatPercent(
                                                   gpu.utilizationPercent)
                                             : L"—"),
                     makeCell(L"温度", resource_ui::formatTemperature(gpu.temperatureCelsius))});
            addInfo(out.infoRows,
                    {makeCell(L"核心频率", resource_ui::formatClockMHz(gpu.coreClockMHz)),
                     makeCell(L"显存频率", resource_ui::formatClockMHz(gpu.memoryClockMHz))});
            addInfo(out.infoRows,
                    {makeCell(L"功耗", resource_ui::formatPower(gpu.powerWatts,
                                                                gpu.powerLimitWatts)),
                     makeCell(L"电压", resource_ui::formatVoltage(gpu.voltageMillivolts))});
            addInfo(out.infoRows,
                    {makeCell(L"专用 GPU 内存",
                              gpu.dedicatedTotalBytes > 0
                                  ? resource_ui::formatBytes(gpu.dedicatedUsedBytes) + L" / " +
                                        resource_ui::formatBytes(gpu.dedicatedTotalBytes)
                                  : L"—")});
            addInfo(out.infoRows,
                    {makeCell(L"共享 GPU 内存",
                              gpu.sharedTotalBytes > 0
                                  ? resource_ui::formatBytes(gpu.sharedUsedBytes) + L" / " +
                                        resource_ui::formatBytes(gpu.sharedTotalBytes)
                                  : L"—")});
            out.hasProcessList = true;
            out.processHint = L"暂无进程 GPU 数据";
            const std::vector<system_monitor::ProcessUsageSample>* gpuProcesses =
                &snapshot.gpuProcesses;
            if (gpuDeviceIndex < snapshot.gpuProcessesByAdapter.size())
                gpuProcesses = &snapshot.gpuProcessesByAdapter[gpuDeviceIndex];
            for (const auto& process : *gpuProcesses) {
                ProcessRowContent row;
                row.name = process.name;
                row.imagePath = process.imagePath;
                row.primary =
                    process.gpuEngineName.empty() ? std::wstring(L"—") : process.gpuEngineName;
                row.secondary = resource_ui::formatPercent(process.gpuPercent);
                out.processRows.push_back(std::move(row));
            }
            break;
        }
        case DetailKind::Disk: {
            out.title = L"磁盘";
            out.tabs = tabsForKind(kind);
            out.chartMax = 100.0f;
            if (snapshot.disks.empty()) {
                out.primaryHistory = &snapshot.diskHistory;
                out.headline = L"—";
                out.placeholder = L"未检测到物理磁盘";
                out.processHint = L"暂无进程磁盘数据";
                break;
            }
            const auto& disk = snapshot.disks[activeDeviceIndex(snapshot.disks.size())];
            // 图表跟随当前页签的磁盘。
            out.primaryHistory = &disk.utilizationHistory;
            out.headline = disk.metricsAvailable
                               ? resource_ui::formatPercent(disk.utilizationPercent)
                               : L"—";
            addInfo(out.infoRows,
                    {makeCell(L"名称", disk.name.empty() ? L"磁盘 " + std::to_wstring(disk.index)
                                                          : disk.name)});
            addInfo(out.infoRows,
                    {makeCell(L"类型", resource_ui::diskKindName(disk.kind)),
                     makeCell(L"利用率", disk.metricsAvailable
                                             ? resource_ui::formatPercent(
                                                   disk.utilizationPercent)
                                             : L"—")});
            addInfo(out.infoRows,
                    {makeCell(L"读取速度", resource_ui::formatRate(disk.readBytesPerSecond)),
                     makeCell(L"写入速度", resource_ui::formatRate(disk.writeBytesPerSecond))});
            {
                wchar_t response[32]{};
                swprintf_s(response, L"%.1f ms", std::max(0.0, disk.responseTimeMs));
                addInfo(out.infoRows, {makeCell(L"平均响应时间", response)});
            }
            addInfo(out.infoRows,
                    {makeCell(L"容量", disk.sizeBytes > 0
                                           ? resource_ui::formatBytes(disk.sizeBytes)
                                           : std::wstring(L"—")),
                     makeCell(L"盘符", disk.driveLetters.empty() ? std::wstring(L"—")
                                                                 : disk.driveLetters)});
            out.hasProcessList = true;
            out.processHint = L"暂无进程磁盘数据";
            for (const auto& process : snapshot.diskProcesses) {
                ProcessRowContent row;
                row.name = process.name;
                row.imagePath = process.imagePath;
                row.primary = resource_ui::formatRate(process.diskReadBytesPerSecond);
                row.secondary = resource_ui::formatRate(process.diskWriteBytesPerSecond);
                out.processRows.push_back(std::move(row));
            }
            break;
        }
        case DetailKind::Network: {
            out.title = L"网络";
            out.tabs = tabsForKind(kind);
            out.dualChart = true;
            if (snapshot.networks.empty()) {
                out.primaryHistory = &snapshot.downloadHistory;
                out.secondaryHistory = &snapshot.uploadHistory;
                out.chartMax = 0.1f;
                out.placeholder = L"未检测到可用网卡";
                out.processHint = L"暂无进程网络数据";
                break;
            }
            const auto& adapter = snapshot.networks[activeDeviceIndex(snapshot.networks.size())];
            // 双图跟随当前页签的网卡。
            out.primaryHistory = &adapter.downloadHistory;
            out.secondaryHistory = &adapter.uploadHistory;
            float upMax = 0.1f;
            float downMax = 0.1f;
            for (size_t i = 0; i < adapter.uploadHistory.count; ++i)
                upMax = std::max(upMax, adapter.uploadHistory.values[i]);
            for (size_t i = 0; i < adapter.downloadHistory.count; ++i)
                downMax = std::max(downMax, adapter.downloadHistory.values[i]);
            out.chartMax = std::max(upMax, downMax) * 1.15f;
            out.rateUp = L"↑ " + resource_ui::formatRate(adapter.uploadBytesPerSecond);
            out.rateDown = L"↓ " + resource_ui::formatRate(adapter.downloadBytesPerSecond);
            std::wstring connection =
                adapter.connectionType.empty() ? std::wstring(L"未连接") : adapter.connectionType;
            if (!adapter.ssid.empty())
                connection += L" (" + adapter.ssid + L")";
            const uint64_t rx = adapter.linkRxBitsPerSecond != 0
                                    ? adapter.linkRxBitsPerSecond
                                    : adapter.linkSpeedBitsPerSecond;
            const uint64_t tx = adapter.linkTxBitsPerSecond != 0
                                    ? adapter.linkTxBitsPerSecond
                                    : adapter.linkSpeedBitsPerSecond;
            addInfo(out.infoRows,
                    {makeCell(L"连接", connection),
                     makeCell(L"速率", formatLinkRate(rx, tx))});
            if (adapter.wifi) {
                std::wstring band = adapter.wifiBand;
                if (!adapter.wifiChannelWidth.empty()) {
                    if (!band.empty())
                        band += L" (" + adapter.wifiChannelWidth + L")";
                    else
                        band = adapter.wifiChannelWidth;
                }
                addInfo(out.infoRows,
                        {makeCell(L"标准", adapter.wifiStandard.empty()
                                               ? std::wstring(L"—")
                                               : adapter.wifiStandard),
                         makeCell(L"频段", band.empty() ? std::wstring(L"—") : band)});
            }
            std::wstring localLabel = L"本机 IPv4";
            std::wstring localValue = adapter.ipv4;
            std::wstring localCopy = adapter.ipv4;
            if (localValue.empty() && !adapter.ipv6.empty()) {
                localLabel = L"本机 IPv6";
                localValue = adapter.ipv6;
                localCopy = adapter.ipv6;
            }
            std::wstring publicValue;
            std::wstring publicCopy;
            if (!adapter.publicProbeEnabled) {
                publicValue = L"未开启";
            } else if (adapter.publicIp.empty()) {
                publicValue = L"获取中…";
            } else {
                publicValue = adapter.publicIp;
                publicCopy = adapter.publicIp;
            }
            addInfo(out.infoRows,
                    {makeCell(localLabel, localValue.empty() ? std::wstring(L"—") : localValue,
                              1.0f, localCopy),
                     makeCell(L"公网 IPv4", publicValue, 1.0f, publicCopy)});
            if (!adapter.ipv4.empty() && !adapter.ipv6.empty()) {
                addInfo(out.infoRows,
                        {makeCell(L"本机 IPv6", adapter.ipv6, 1.0f, adapter.ipv6)});
            }
            if (!adapter.gateway.empty()) {
                addInfo(out.infoRows,
                        {makeCell(L"默认网关", adapter.gateway, 1.0f, adapter.gateway)});
            }
            addInfo(out.infoRows,
                    {makeCell(L"本地延迟",
                              formatRtt(true, adapter.gatewayRttMs)),
                     makeCell(L"公网延迟",
                              formatRtt(adapter.publicProbeEnabled, adapter.publicRttMs))});
            out.hasProcessList = true;
            out.processHint = L"暂无进程网络数据";
            for (const auto& process : snapshot.networkProcesses) {
                ProcessRowContent row;
                row.name = process.name;
                row.imagePath = process.imagePath;
                row.primary = resource_ui::formatRate(process.networkUpBytesPerSecond);
                row.secondary = resource_ui::formatRate(process.networkDownBytesPerSecond);
                out.processRows.push_back(std::move(row));
            }
            break;
        }
        case DetailKind::Battery: {
            out.title = L"电池";
            out.tabs = tabsForKind(kind);
            if (snapshot.batteryReadings.empty()) {
                out.headline = L"—";
                out.placeholder = selection.batteries.empty() ? L"未选择电池" : L"未检测到已选电池";
                break;
            }
            const auto& reading =
                snapshot.batteryReadings[activeDeviceIndex(snapshot.batteryReadings.size())];
            const auto& battery = reading.sample;
            out.headline = battery.percent >= 0
                               ? resource_ui::formatPercent(
                                     static_cast<double>(battery.percent))
                               : L"—";
            out.primaryHistory = &reading.history;
            out.chartMax = 100.0f;
            addInfo(out.infoRows,
                    {makeCell(L"品牌", battery.brand.empty() ? L"—" : battery.brand),
                     makeCell(L"类型", resource_ui::batteryTypeLabel(battery))});
            addInfo(out.infoRows,
                    {makeCell(L"型号", battery.name.empty() ? L"—" : battery.name, 1.0f,
                              battery.name)});
            addInfo(out.infoRows,
                    {makeCell(L"状态", resource_ui::batteryStateLabel(battery)),
                     makeCell(L"电压", battery.voltageMv > 0
                                           ? std::to_wstring(battery.voltageMv) + L" mV"
                                           : std::wstring(L"—"))});
            addInfo(out.infoRows,
                    {makeCell(L"健康度",
                              battery.designedCapacityMWh > 0 &&
                                      battery.fullChargedCapacityMWh > 0
                                  ? resource_ui::formatPercent(
                                        static_cast<double>(battery.fullChargedCapacityMWh) *
                                        100.0 /
                                        static_cast<double>(battery.designedCapacityMWh))
                                  : std::wstring(L"—")),
                     makeCell(L"循环次数", battery.cycleCount > 0
                                               ? std::to_wstring(battery.cycleCount)
                                               : std::wstring(L"—"))});
            addInfo(out.infoRows,
                    {makeCell(L"设计容量",
                              battery.designedCapacityMWh > 0
                                  ? std::to_wstring(battery.designedCapacityMWh) + L" mWh"
                                  : std::wstring(L"—")),
                     makeCell(L"满充容量",
                              battery.fullChargedCapacityMWh > 0
                                  ? std::to_wstring(battery.fullChargedCapacityMWh) + L" mWh"
                                  : std::wstring(L"—"))});
            addInfo(out.infoRows,
                    {makeCell(L"剩余容量",
                              battery.remainingCapacityMWh > 0
                                  ? std::to_wstring(battery.remainingCapacityMWh) + L" mWh"
                                  : std::wstring(L"—"))});
            addInfo(out.infoRows,
                    {makeCell(L"最后刷新",
                              formatLastUpdatedClock(battery.lastUpdatedUnixMs))});
            break;
        }
        }
        return out;
    }

    // 单个「标签：值」在 13 DIP 字号下的完整显示宽度；用于判断一行能否并排显示两个条目。
    float inlineCellWidth(const InfoCell& cell) const {
        IDWriteFactory* dwrite = surface.dwrite();
        if (!dwrite || !fmtLabel || !fmtValue)
            return 0.0f;
        const std::wstring label = cell.label + L"：";
        return ui_text::measureWidth(dwrite, fmtLabel, label) +
               ui_text::measureWidth(dwrite, fmtValue, cell.value) + 2.0f;
    }

    // 按内容宽度动态排版：并排的两个条目若任一项在分配宽度内显示不完，就拆成两行各占一行；
    // 能完整显示的保持同一行（如「标准」与「频段」）。
    std::vector<InfoRow> layoutInfoRows(std::vector<InfoRow> rows) const {
        const float totalWidth = kWidthDip - 2.0f * kPaddingX;
        constexpr float gap = 10.0f;
        std::vector<InfoRow> out;
        out.reserve(rows.size());
        for (auto& row : rows) {
            if (row.cells.size() <= 1) {
                out.push_back(std::move(row));
                continue;
            }
            float totalWeight = 0.0f;
            for (const auto& cell : row.cells)
                totalWeight += std::max(0.01f, cell.weight);
            const float usable =
                totalWidth - gap * static_cast<float>(row.cells.size() - 1);
            bool fits = true;
            for (const auto& cell : row.cells) {
                const float weight = std::max(0.01f, cell.weight);
                const float allocated = usable * (weight / totalWeight);
                if (inlineCellWidth(cell) > allocated + 0.5f) {
                    fits = false;
                    break;
                }
            }
            if (fits) {
                out.push_back(std::move(row));
            } else {
                for (auto& cell : row.cells) {
                    InfoRow single;
                    single.cells.push_back(std::move(cell));
                    out.push_back(std::move(single));
                }
            }
        }
        return out;
    }

    void refreshContent() {
        content = buildContent();
        if (content.tabs.empty())
            activeTab = 0;
        else if (activeTab >= content.tabs.size())
            activeTab = content.tabs.size() - 1;
        if (ensureFormats())
            content.infoRows = layoutInfoRows(std::move(content.infoRows));
        // 在非绘制阶段限制图标缓存规模，避免长期运行累积已不再出现的进程图标。
        if (processIcons.size() >= 96)
            processIcons.clear();
    }

    float processBlockHeight() const {
        if (!content.hasProcessList)
            return 0.0f;
        return kProcessHeaderDip + kProcessHeaderGapDip + kProcessListHeightDip;
    }

    float contentHeight() const {
        float y = kPaddingTop;
        y += kHeaderHeightDip;
        y += kStackGap + kChartBlockDip;
        if (kind == DetailKind::Cpu) {
            if (!content.corePercents.empty())
                y += kStackGap + kCoreBlockDip;
            y += kStackGap + infoRowsHeight(content.infoRows.size());
        } else if (kind == DetailKind::Memory) {
            y += kStackGap + kCompositionBarDip;
            y += kStackGap + infoRowsHeight(content.infoRows.size());
        } else {
            if (!content.placeholder.empty()) {
                y += kStackGap + 72.0f;
            } else {
                if (shouldShowTabs())
                    y += kStackGap + kTabsHeightDip + kTabsContentGapDip;
                else
                    y += kStackGap;
                y += infoRowsHeight(content.infoRows.size());
            }
        }
        if (content.hasProcessList)
            y += kStackGap + processBlockHeight();
        y += kPaddingBottom;
        return y;
    }

    void clampWindowToWorkArea(int& x, int& y, int width, int height) const {
        HMONITOR monitor = MonitorFromPoint(
            POINT{x + width / 2, y + height / 2}, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (!monitor || !GetMonitorInfoW(monitor, &info))
            return;
        const RECT& work = info.rcWork;
        const int edge = static_cast<int>(std::lround(12.0f * surface.scale()));
        const int minX = static_cast<int>(work.left) + edge;
        const int maxX = std::max(minX, static_cast<int>(work.right) - edge - width);
        const int minY = static_cast<int>(work.top) + edge;
        const int maxY = std::max(minY, static_cast<int>(work.bottom) - edge - height);
        x = std::clamp(x, minX, maxX);
        y = std::clamp(y, minY, maxY);
    }

    void placeAndSize(bool keepPinnedOrigin = true) {
        if (!hwnd || !anchorSet)
            return;
        const float s = surface.scale();
        const int pad = surface.shadowPaddingPx();
        const float bodyHeight = contentHeight();
        const float totalHeight = bodyHeight + (pinned ? kTitleBarHeightDip : 0.0f);
        const int cardW = static_cast<int>(std::lround(kWidthDip * s));
        const int cardH = static_cast<int>(std::lround(totalHeight * s));
        cardWidthPx_ = cardW;
        cardHeightPx_ = cardH;
        const int widthPx = cardW + pad * 2;
        const int heightPx = cardH + pad * 2;
        if (pinned) {
            RECT current{};
            const bool hasCurrent = GetWindowRect(hwnd, &current) != FALSE;
            int x = hasCurrent ? current.left : 0;
            int y = hasCurrent ? current.top : 0;
            if (!keepPinnedOrigin && hasPrePinRect) {
                x = prePinRect.left;
                y = prePinRect.top;
                clampWindowToWorkArea(x, y, widthPx, heightPx);
            }
            // 固定后的位置由用户拖动决定：数据刷新、页签切换和尺寸变化都保持当前
            // 左上角，即使窗口已被拖出屏幕/工作区，也不自动夹回安全范围。
            popupBelowAnchor = y + pad + cardH / 2 > anchorPoint.y;
            if (hasCurrent && x == current.left && y == current.top &&
                widthPx == current.right - current.left &&
                heightPx == current.bottom - current.top)
                return;
            SetWindowPos(hwnd, HWND_TOPMOST, x, y, widthPx, heightPx,
                         SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        } else if (!keepPinnedOrigin && hasPrePinRect) {
            int x = prePinRect.left;
            int y = prePinRect.top;
            clampWindowToWorkArea(x, y, widthPx, heightPx);
            popupBelowAnchor = y + pad + cardH / 2 > anchorPoint.y;
            SetWindowPos(hwnd, HWND_TOPMOST, x, y, widthPx, heightPx,
                         SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        } else {
            const SIZE card{cardW, cardH};
            // 以点击光标为中心弹出，限制在光标所在显示器工作区内并保留安全边距。
            HMONITOR monitor = MonitorFromPoint(anchorPoint, MONITOR_DEFAULTTONEAREST);
            MONITORINFO info{};
            info.cbSize = sizeof(info);
            if (!GetMonitorInfoW(monitor, &info))
                return;
            const POINT origin = popup_placement::centerOnPoint(
                anchorPoint, info.rcWork, card, static_cast<int>(std::lround(12.0f * s)));
            popupBelowAnchor = origin.y + cardH / 2 > anchorPoint.y;
            // 卡片保持居中位置，窗口向外扩出阴影留白。
            SetWindowPos(hwnd, HWND_TOPMOST, origin.x - pad, origin.y - pad, widthPx, heightPx,
                         SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        }
    }

    void fillTopRoundedRect(ID2D1RenderTarget* rt, const D2D1_RECT_F& rect, float radius,
                            ID2D1Brush* brush) const {
        if (!rt || !brush)
            return;
        ID2D1Factory* factory = nullptr;
        rt->GetFactory(&factory);
        if (!factory) {
            rt->FillRectangle(rect, brush);
            return;
        }
        ID2D1PathGeometry* geometry = nullptr;
        if (FAILED(factory->CreatePathGeometry(&geometry)) || !geometry) {
            factory->Release();
            rt->FillRectangle(rect, brush);
            return;
        }
        ID2D1GeometrySink* sink = nullptr;
        if (SUCCEEDED(geometry->Open(&sink)) && sink) {
            const float r = std::min({radius, (rect.right - rect.left) * 0.5f,
                                      (rect.bottom - rect.top) * 0.5f});
            sink->BeginFigure(D2D1::Point2F(rect.left, rect.bottom),
                              D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(D2D1::Point2F(rect.left, rect.top + r));
            sink->AddArc(D2D1::ArcSegment(
                D2D1::Point2F(rect.left + r, rect.top), D2D1::SizeF(r, r), 0.0f,
                D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sink->AddLine(D2D1::Point2F(rect.right - r, rect.top));
            sink->AddArc(D2D1::ArcSegment(
                D2D1::Point2F(rect.right, rect.top + r), D2D1::SizeF(r, r), 0.0f,
                D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sink->AddLine(D2D1::Point2F(rect.right, rect.bottom));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(sink->Close()))
                rt->FillGeometry(geometry, brush);
            sink->Release();
        }
        geometry->Release();
        factory->Release();
    }

    void drawUsageChart(ID2D1RenderTarget* rt, const D2D1_RECT_F& blockRect,
                        const system_monitor::ResourceHistory* history, float maxValue) const {
        if (!history)
            return;
        const auto& brushes = surface.brushes();
        const float strokeWidth = 1.0f / surface.scale();
        const D2D1_RECT_F rect =
            D2D1::RectF(blockRect.left, blockRect.top + kChartInsetDip, blockRect.right,
                        blockRect.bottom - kChartInsetDip);
        // 背景与网格。
        for (int i = 1; i <= 3; ++i) {
            const float y = rect.top + (rect.bottom - rect.top) * static_cast<float>(i) / 4.0f;
            brushes.stroke->SetOpacity(0.18f);
            rt->DrawLine(D2D1::Point2F(rect.left, y), D2D1::Point2F(rect.right, y),
                         brushes.stroke, 0.75f * strokeWidth);
        }
        for (int i = 1; i <= 3; ++i) {
            const float x = rect.left + (rect.right - rect.left) * static_cast<float>(i) / 4.0f;
            brushes.stroke->SetOpacity(0.14f);
            rt->DrawLine(D2D1::Point2F(x, rect.top), D2D1::Point2F(x, rect.bottom),
                         brushes.stroke, 0.75f * strokeWidth);
        }
        brushes.stroke->SetOpacity(1.0f);

        if (history->count >= 2) {
            const float width = rect.right - rect.left;
            const float height = rect.bottom - rect.top;
            const float unit = std::max(1.0f, static_cast<float>(system_monitor::kResourceHistoryCapacity - 1));
            const size_t firstSlot = system_monitor::kResourceHistoryCapacity - history->count;
            const auto pointAt = [&](size_t i) {
                const float x =
                    rect.left + width * static_cast<float>(firstSlot + i) / unit;
                const float fraction =
                    std::clamp(history->values[i] / std::max(1.0f, maxValue), 0.0f, 1.0f);
                return D2D1::Point2F(x, rect.bottom - height * fraction);
            };
            ID2D1PathGeometry* area = nullptr;
            ID2D1Factory* factory = nullptr;
            rt->GetFactory(&factory);
            if (factory && SUCCEEDED(factory->CreatePathGeometry(&area)) && area) {
                ID2D1GeometrySink* sink = nullptr;
                if (SUCCEEDED(area->Open(&sink)) && sink) {
                    const auto first = pointAt(0);
                    sink->BeginFigure(D2D1::Point2F(first.x, rect.bottom),
                                      D2D1_FIGURE_BEGIN_FILLED);
                    sink->AddLine(first);
                    D2D1_POINT_2F previous = first;
                    for (size_t i = 1; i < history->count; ++i) {
                        const auto point = pointAt(i);
                        sink->AddLine(point);
                        previous = point;
                    }
                    sink->AddLine(D2D1::Point2F(previous.x, rect.bottom));
                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    if (SUCCEEDED(sink->Close())) {
                        brushes.accent->SetOpacity(48.0f / 255.0f);
                        rt->FillGeometry(area, brushes.accent);
                        brushes.accent->SetOpacity(1.0f);
                    }
                    sink->Release();
                }
                area->Release();
            }
            if (factory)
                factory->Release();
            D2D1_POINT_2F previous = pointAt(0);
            for (size_t i = 1; i < history->count; ++i) {
                const D2D1_POINT_2F point = pointAt(i);
                rt->DrawLine(previous, point, brushes.accent, 1.5f);
                previous = point;
            }
        } else {
            ui_text::draw(surface.dwrite(), rt, L"正在采样…", fmtSmall,
                          D2D1::RectF(rect.left + 10.0f, rect.top, rect.right - 10.0f,
                                      rect.bottom),
                          brushes.secondary);
        }
        brushes.stroke->SetOpacity(0.42f);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(rect, 6.0f, 6.0f), brushes.stroke,
                                 1.0f * strokeWidth);
        brushes.stroke->SetOpacity(1.0f);
    }

    void drawNetChart(ID2D1RenderTarget* rt, const D2D1_RECT_F& blockRect) const {
        const auto& brushes = surface.brushes();
        const float strokeWidth = 1.0f / surface.scale();
        const D2D1_RECT_F rect =
            D2D1::RectF(blockRect.left, blockRect.top + kChartInsetDip, blockRect.right,
                        blockRect.bottom - kChartInsetDip);
        const float width = rect.right - rect.left;
        const float height = rect.bottom - rect.top;
        const float midY = (rect.top + rect.bottom) * 0.5f;
        for (int i = 1; i <= 3; ++i) {
            const float x = rect.left + width * static_cast<float>(i) / 4.0f;
            brushes.stroke->SetOpacity(0.14f);
            rt->DrawLine(D2D1::Point2F(x, rect.top), D2D1::Point2F(x, rect.bottom),
                         brushes.stroke, 0.75f * strokeWidth);
        }
        brushes.stroke->SetOpacity(0.18f);
        rt->DrawLine(D2D1::Point2F(rect.left, rect.top + height * 0.25f),
                     D2D1::Point2F(rect.right, rect.top + height * 0.25f), brushes.stroke,
                     0.75f * strokeWidth);
        rt->DrawLine(D2D1::Point2F(rect.left, rect.top + height * 0.75f),
                     D2D1::Point2F(rect.right, rect.top + height * 0.75f), brushes.stroke,
                     0.75f * strokeWidth);
        brushes.stroke->SetOpacity(0.45f);
        rt->DrawLine(D2D1::Point2F(rect.left, midY), D2D1::Point2F(rect.right, midY),
                     brushes.stroke, 1.0f * strokeWidth);
        brushes.stroke->SetOpacity(1.0f);

        const auto maxOf = [](const system_monitor::ResourceHistory* history) {
            float value = 0.0f;
            if (history)
                for (size_t i = 0; i < history->count; ++i)
                    value = std::max(value, history->values[i]);
            return value;
        };
        const float upMax = maxOf(content.secondaryHistory);
        const float downMax = maxOf(content.primaryHistory);
        const bool dark = surface.darkTheme();
        const D2D1_COLOR_F upColor =
            dark ? D2D1::ColorF(0x3F / 255.0f, 0xB9 / 255.0f, 0x50 / 255.0f)
                 : D2D1::ColorF(0x0A / 255.0f, 0x8C / 255.0f, 0x4B / 255.0f);
        const auto drawSeries = [&](const system_monitor::ResourceHistory* history,
                                    float peak, bool up) {
            if (!history || history->count < 2)
                return;
            const float scale = peak > 0.0f ? peak : 1.0f;
            const float unit = std::max(
                1.0f, static_cast<float>(system_monitor::kResourceHistoryCapacity - 1));
            const size_t firstSlot = system_monitor::kResourceHistoryCapacity - history->count;
            const auto pointAt = [&](size_t i) {
                const float x =
                    rect.left + width * static_cast<float>(firstSlot + i) / unit;
                const float fraction = std::clamp(history->values[i] / scale, 0.0f, 1.0f);
                const float y = up ? midY - fraction * (midY - rect.top)
                                   : midY + fraction * (rect.bottom - midY);
                return D2D1::Point2F(x, y);
            };
            const D2D1_COLOR_F baseColor = up ? upColor : brushes.accent->GetColor();
            // 面积填充：数据折线与中线围成。
            ID2D1PathGeometry* area = nullptr;
            ID2D1Factory* factory = nullptr;
            rt->GetFactory(&factory);
            ID2D1SolidColorBrush* fillBrush = nullptr;
            if (factory && SUCCEEDED(factory->CreatePathGeometry(&area)) && area &&
                SUCCEEDED(rt->CreateSolidColorBrush(
                    D2D1::ColorF(baseColor.r, baseColor.g, baseColor.b, 48.0f / 255.0f),
                    D2D1::BrushProperties(), &fillBrush)) &&
                fillBrush) {
                ID2D1GeometrySink* sink = nullptr;
                if (SUCCEEDED(area->Open(&sink)) && sink) {
                    const auto first = pointAt(0);
                    sink->BeginFigure(D2D1::Point2F(first.x, midY),
                                      D2D1_FIGURE_BEGIN_FILLED);
                    sink->AddLine(first);
                    D2D1_POINT_2F previous = first;
                    for (size_t i = 1; i < history->count; ++i) {
                        const auto point = pointAt(i);
                        sink->AddLine(point);
                        previous = point;
                    }
                    sink->AddLine(D2D1::Point2F(previous.x, midY));
                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    if (SUCCEEDED(sink->Close())) {
                        rt->PushAxisAlignedClip(
                            D2D1::RectF(rect.left, rect.top, rect.right, rect.bottom),
                            D2D1_ANTIALIAS_MODE_ALIASED);
                        rt->FillGeometry(area, fillBrush);
                        rt->PopAxisAlignedClip();
                    }
                    sink->Release();
                }
            }
            if (fillBrush)
                fillBrush->Release();
            if (area)
                area->Release();
            if (factory)
                factory->Release();
            ID2D1SolidColorBrush* lineBrush = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(baseColor, D2D1::BrushProperties(), &lineBrush)) &&
                lineBrush) {
                D2D1_POINT_2F previous = pointAt(0);
                for (size_t i = 1; i < history->count; ++i) {
                    const D2D1_POINT_2F point = pointAt(i);
                    rt->DrawLine(previous, point, lineBrush, 1.5f);
                    previous = point;
                }
                lineBrush->Release();
            }
        };
        drawSeries(content.secondaryHistory, upMax, true);
        drawSeries(content.primaryHistory, downMax, false);

        // 两端峰值标注。
        const std::wstring upLabel = L"↑ 峰值 " + formatRateFromHistoryValue(upMax);
        const std::wstring downLabel = L"↓ 峰值 " + formatRateFromHistoryValue(downMax);
        ui_text::draw(surface.dwrite(), rt, upLabel, fmtSmall,
                      D2D1::RectF(rect.left + 6.0f, rect.top + 2.0f, rect.right - 6.0f,
                                  rect.top + 16.0f),
                      brushes.secondary);
        ui_text::draw(surface.dwrite(), rt, downLabel, fmtSmall,
                      D2D1::RectF(rect.left + 6.0f, rect.bottom - 16.0f, rect.right - 6.0f,
                                  rect.bottom - 2.0f),
                      brushes.secondary);
        brushes.stroke->SetOpacity(0.42f);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(rect, 6.0f, 6.0f), brushes.stroke,
                                 1.0f * strokeWidth);
        brushes.stroke->SetOpacity(1.0f);
    }

    void drawCoreBars(ID2D1RenderTarget* rt, const D2D1_RECT_F& blockRect) const {
        const auto& brushes = surface.brushes();
        const size_t count = content.corePercents.size();
        if (count == 0)
            return;
        const float inset = 4.0f;
        const D2D1_RECT_F rect = D2D1::RectF(
            blockRect.left, blockRect.top + inset, blockRect.right, blockRect.bottom - inset);
        const float width = rect.right - rect.left;
        const float height = rect.bottom - rect.top;
        const float slot = width / static_cast<float>(count);
        const float barWidth = std::clamp(slot - 4.0f, 2.0f, 16.0f);
        const float radius = std::min({4.0f, barWidth * 0.5f, height * 0.5f});
        for (size_t i = 0; i < count; ++i) {
            const float center = rect.left + (static_cast<float>(i) + 0.5f) * slot;
            const float left = center - barWidth * 0.5f;
            brushes.track->SetOpacity(0.10f);
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(left, rect.top, left + barWidth, rect.bottom),
                                  radius, radius),
                brushes.track);
            brushes.track->SetOpacity(1.0f);
            const float fraction =
                std::clamp(static_cast<float>(content.corePercents[i]) / 100.0f, 0.0f, 1.0f);
            const float barHeight = height * fraction;
            if (barHeight > 0.0f) {
                brushes.accent->SetOpacity(128.0f / 255.0f);
                rt->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(left, rect.bottom - barHeight,
                                                  left + barWidth, rect.bottom),
                                      radius, radius),
                    brushes.accent);
                brushes.accent->SetOpacity(1.0f);
            }
        }
    }

    void drawMemoryComposition(ID2D1RenderTarget* rt, const D2D1_RECT_F& rect) const {
        const auto& brushes = surface.brushes();
        const float strokeWidth = 1.0f / surface.scale();
        const float radius = std::min(3.0f, (rect.bottom - rect.top) * 0.5f);
        brushes.track->SetOpacity(0.08f);
        rt->FillRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), brushes.track);
        brushes.track->SetOpacity(1.0f);
        uint64_t total = 0;
        for (const auto& segment : content.memorySegments)
            total += segment.bytes;
        if (total > 0) {
            rt->PushAxisAlignedClip(rect, D2D1_ANTIALIAS_MODE_ALIASED);
            float x = rect.left;
            const float width = rect.right - rect.left;
            for (const auto& segment : content.memorySegments) {
                const float segW = width * static_cast<float>(
                                               static_cast<double>(segment.bytes) /
                                               static_cast<double>(total));
                if (segW <= 0.0f)
                    continue;
                const D2D1_RECT_F segRect =
                    D2D1::RectF(x, rect.top, x + segW, rect.bottom);
                if (segment.tone == 1) {
                    // 已修改使用固定的暖黄色，与参考项目一致。
                    ID2D1SolidColorBrush* modifiedBrush = nullptr;
                    const D2D1_COLOR_F col =
                        surface.darkTheme() ? D2D1::ColorF(0.97f, 0.71f, 0.0f)
                                            : D2D1::ColorF(0.93f, 0.60f, 0.0f);
                    if (SUCCEEDED(rt->CreateSolidColorBrush(col, D2D1::BrushProperties(), &modifiedBrush)) &&
                        modifiedBrush) {
                        rt->FillRectangle(segRect, modifiedBrush);
                        modifiedBrush->Release();
                    }
                } else if (segment.tone == 2) {
                    brushes.accent->SetOpacity(0.12f);
                    rt->FillRectangle(segRect, brushes.accent);
                    brushes.accent->SetOpacity(1.0f);
                } else if (segment.tone == 3) {
                    // 可用部分保留为轨道底色，不额外覆盖。
                } else {
                    rt->FillRectangle(segRect, brushes.accent);
                }
                x += segW;
            }
            rt->PopAxisAlignedClip();
        }
        brushes.stroke->SetOpacity(0.34f);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), brushes.stroke,
                                 1.0f * strokeWidth);
        brushes.stroke->SetOpacity(1.0f);
    }

    struct InlineContext {
        IDWriteFactory* dwrite = nullptr;
        ID2D1RenderTarget* rt = nullptr;
        const anchored_popup::Surface::Brushes* brushes = nullptr;
        bool copyNoticeVisible = false;
    };

    void drawInlineKV(const InlineContext& ctx, const InfoCell& cell, const D2D1_RECT_F& rect,
                      size_t rowIndex, size_t cellIndex) {
        if (cell.value.empty() && cell.label.empty())
            return;
        const std::wstring label = cell.label + L"：";
        const float labelWidth =
            std::min(rect.right - rect.left, ui_text::measureWidth(ctx.dwrite, fmtLabel, label) + 1.0f);
        ui_text::draw(ctx.dwrite, ctx.rt, label, fmtLabel,
                      D2D1::RectF(rect.left, rect.top, rect.left + labelWidth, rect.bottom),
                      ctx.brushes->secondary);
        const D2D1_RECT_F valueRect =
            D2D1::RectF(rect.left + labelWidth, rect.top, rect.right, rect.bottom);
        const bool copyable = !cell.copyText.empty();
        const bool copied = copyable && ctx.copyNoticeVisible &&
                            cell.copyText == copiedValue;
        const bool hovered = copyable && hoverKind == 3 && hoverIndex == rowIndex * 8 + cellIndex;
        const std::wstring text = copied ? std::wstring(L"已复制") : cell.value;
        ui_text::draw(ctx.dwrite, ctx.rt, text, fmtValue, valueRect,
                      copied || hovered ? ctx.brushes->accent : ctx.brushes->text);
        if (copyable) {
            hits.push_back({valueRect, 3, rowIndex * 8 + cellIndex, cell.copyText});
        }
    }

    void drawInfoRowsImpl(const InlineContext& ctx, float left, float right, float& y) {
        const float totalWidth = right - left;
        for (size_t rowIndex = 0; rowIndex < content.infoRows.size(); ++rowIndex) {
            const auto& row = content.infoRows[rowIndex];
            float totalWeight = 0.0f;
            for (const auto& cell : row.cells)
                totalWeight += std::max(0.01f, cell.weight);
            const float gap = 10.0f;
            const float usable = totalWidth - gap * static_cast<float>(
                                                  row.cells.empty() ? 0 : row.cells.size() - 1);
            float x = left;
            for (size_t cellIndex = 0; cellIndex < row.cells.size(); ++cellIndex) {
                const auto& cell = row.cells[cellIndex];
                const float weight = std::max(0.01f, cell.weight);
                const float width = usable * (weight / totalWeight);
                const D2D1_RECT_F rect =
                    D2D1::RectF(x, y, x + width, y + kInfoLineHeightDip);
                drawInlineKV(ctx, cell, rect, rowIndex, cellIndex);
                x += width + gap;
            }
            y += kInfoLineHeightDip + kInfoRowGapDip;
        }
    }

    void drawTabsAndStrip(ID2D1RenderTarget* rt, float left, float right, float y,
                          IDWriteFactory* dwrite) {
        hasTabStripRect = false;
        tabScrollMax = 0.0f;
        if (!shouldShowTabs())
            return;
        std::vector<float> widths(content.tabs.size(), 0.0f);
        std::vector<float> offsets(content.tabs.size(), 0.0f);
        float total = 0.0f;
        for (size_t i = 0; i < content.tabs.size(); ++i) {
            offsets[i] = total;
            widths[i] = std::clamp(
                ui_text::measureWidth(dwrite, fmtTab, content.tabs[i]) + 2.0f, 24.0f, 180.0f);
            total += widths[i] + (i + 1 < content.tabs.size() ? kTabGapDip : 0.0f);
        }
        const float viewport = right - left;
        tabScrollMax = std::max(0.0f, total - viewport);
        const size_t selected = std::min(activeTab, content.tabs.size() - 1);
        if (tabScrollMax > 0.0f) {
            const float selLeft = offsets[selected];
            const float selRight = selLeft + widths[selected];
            if (selRight - tabScrollOffset > viewport)
                tabScrollOffset = selRight - viewport;
            if (selLeft - tabScrollOffset < 0.0f)
                tabScrollOffset = selLeft;
        }
        tabScrollOffset = std::clamp(tabScrollOffset, 0.0f, tabScrollMax);
        tabStripRect = D2D1::RectF(left, y, right, y + kTabsHeightDip);
        hasTabStripRect = true;
        const auto& brushes = surface.brushes();
        rt->PushAxisAlignedClip(tabStripRect, D2D1_ANTIALIAS_MODE_ALIASED);
        for (size_t i = 0; i < content.tabs.size(); ++i) {
            const float tabLeft = left + offsets[i] - tabScrollOffset;
            const float tabRight = tabLeft + widths[i];
            if (tabRight < left || tabLeft > right)
                continue;
            const D2D1_RECT_F rect =
                D2D1::RectF(tabLeft, y, tabRight, y + kTabsHeightDip);
            const bool isSelected = i == activeTab;
            const bool hovered = hoverKind == 2 && hoverIndex == i;
            ui_text::draw(dwrite, rt, content.tabs[i], fmtTab,
                          D2D1::RectF(tabLeft, y, tabRight, y + kTabsHeightDip - 4.0f),
                          isSelected ? brushes.accent
                                     : (hovered ? brushes.text : brushes.secondary));
            if (isSelected) {
                rt->FillRectangle(
                    D2D1::RectF(tabLeft, y + kTabsHeightDip - 2.5f, tabRight,
                                y + kTabsHeightDip - 0.5f),
                    brushes.accent);
            }
            const D2D1_RECT_F clipped =
                D2D1::RectF(std::max(tabLeft, left), y, std::min(tabRight, right),
                            y + kTabsHeightDip);
            if (clipped.right > clipped.left)
                hits.push_back({clipped, 2, i});
        }
        rt->PopAxisAlignedClip();
    }

    void drawProcessSection(ID2D1RenderTarget* rt, float left, float right, float top,
                            IDWriteFactory* dwrite) {
        if (!content.hasProcessList)
            return;
        const auto& brushes = surface.brushes();
        ui_text::draw(dwrite, rt, L"高占用进程", fmtSection,
                      D2D1::RectF(left, top, right - 180.0f, top + kProcessHeaderDip),
                      brushes.secondary);
        // 列头与各页面数值列对齐。
        const bool twoColumns = kind == DetailKind::Disk || kind == DetailKind::Gpu ||
                                kind == DetailKind::Network;
        if (kind == DetailKind::Cpu) {
            ui_text::draw(dwrite, rt, L"用量", fmtColumn,
                          D2D1::RectF(right - 56.0f, top, right, top + kProcessHeaderDip),
                          brushes.secondary);
        } else if (kind == DetailKind::Memory) {
            ui_text::draw(dwrite, rt, L"内存", fmtColumn,
                          D2D1::RectF(right - 72.0f, top, right, top + kProcessHeaderDip),
                          brushes.secondary);
        } else if (kind == DetailKind::Disk) {
            ui_text::draw(dwrite, rt, L"读取", fmtColumn,
                          D2D1::RectF(right - 158.0f, top, right - 86.0f,
                                      top + kProcessHeaderDip),
                          brushes.secondary);
            ui_text::draw(dwrite, rt, L"写入", fmtColumn,
                          D2D1::RectF(right - 72.0f, top, right, top + kProcessHeaderDip),
                          brushes.secondary);
        } else if (kind == DetailKind::Gpu) {
            ui_text::draw(dwrite, rt, L"负载类型", fmtColumn,
                          D2D1::RectF(right - 152.0f, top, right - 56.0f,
                                      top + kProcessHeaderDip),
                          brushes.secondary);
            ui_text::draw(dwrite, rt, L"用量", fmtColumn,
                          D2D1::RectF(right - 56.0f, top, right, top + kProcessHeaderDip),
                          brushes.secondary);
        } else if (kind == DetailKind::Network) {
            ui_text::draw(dwrite, rt, L"↑上传", fmtColumn,
                          D2D1::RectF(right - 158.0f, top, right - 86.0f,
                                      top + kProcessHeaderDip),
                          brushes.secondary);
            ui_text::draw(dwrite, rt, L"↓下载", fmtColumn,
                          D2D1::RectF(right - 72.0f, top, right, top + kProcessHeaderDip),
                          brushes.secondary);
        }
        const float listTop = top + kProcessHeaderDip + kProcessHeaderGapDip;
        const D2D1_RECT_F listRect =
            D2D1::RectF(left, listTop, right, listTop + kProcessListHeightDip);
        if (content.processRows.empty()) {
            const std::wstring hint =
                content.processHint.empty() ? std::wstring(L"暂无进程数据") : content.processHint;
            ui_text::draw(dwrite, rt, hint, fmtSmall,
                          D2D1::RectF(left, listTop + 10.0f, right, listTop + 40.0f),
                          brushes.secondary, DWRITE_WORD_WRAPPING_WRAP);
            return;
        }
        rt->PushAxisAlignedClip(listRect, D2D1_ANTIALIAS_MODE_ALIASED);
        const size_t count = std::min<size_t>(content.processRows.size(), 8);
        for (size_t i = 0; i < count; ++i) {
            const auto& process = content.processRows[i];
            const float rowTop = listTop + 5.0f + static_cast<float>(i) * kProcessRowHeightDip;
            const D2D1_RECT_F iconRect =
                D2D1::RectF(left, rowTop + 5.0f, left + kProcessIconDip, rowTop + 5.0f + kProcessIconDip);
            if (ID2D1Bitmap* processIcon = processIconFor(process.imagePath, rt)) {
                rt->DrawBitmap(processIcon, iconRect, 1.0f,
                               D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            } else {
                brushes.accent->SetOpacity(0.18f);
                rt->FillRoundedRectangle(D2D1::RoundedRect(iconRect, 4.0f, 4.0f), brushes.accent);
                brushes.accent->SetOpacity(1.0f);
                if (!process.name.empty()) {
                    const std::wstring initial = process.name.substr(0, 1);
                    ui_text::draw(dwrite, rt, initial, fmtIconChar, iconRect, brushes.accent);
                }
            }
            const float valuesStart =
                twoColumns ? right - (kind == DetailKind::Gpu ? 152.0f : 158.0f) : right - 72.0f;
            const float nameRight = (kind == DetailKind::Cpu) ? right - 56.0f : valuesStart;
            ui_text::draw(dwrite, rt, process.name, fmtLabel,
                          D2D1::RectF(left + kProcessIconDip + 8.0f, rowTop,
                                      std::max(left + kProcessIconDip + 9.0f, nameRight - 8.0f),
                                      rowTop + kProcessRowHeightDip),
                          brushes.text);
            if (kind == DetailKind::Cpu) {
                ui_text::draw(dwrite, rt, process.primary, fmtColumn,
                              D2D1::RectF(right - 56.0f, rowTop, right,
                                          rowTop + kProcessRowHeightDip),
                              brushes.text);
            } else if (kind == DetailKind::Memory) {
                ui_text::draw(dwrite, rt, process.primary, fmtColumn,
                              D2D1::RectF(right - 72.0f, rowTop, right,
                                          rowTop + kProcessRowHeightDip),
                              brushes.text);
            } else if (kind == DetailKind::Disk || kind == DetailKind::Network) {
                ui_text::draw(dwrite, rt, process.primary, fmtColumn,
                              D2D1::RectF(right - 158.0f, rowTop, right - 86.0f,
                                          rowTop + kProcessRowHeightDip),
                              brushes.text);
                ui_text::draw(dwrite, rt, process.secondary, fmtColumn,
                              D2D1::RectF(right - 72.0f, rowTop, right,
                                          rowTop + kProcessRowHeightDip),
                              brushes.text);
            } else if (kind == DetailKind::Gpu) {
                ui_text::draw(dwrite, rt, process.primary, fmtColumn,
                              D2D1::RectF(right - 152.0f, rowTop, right - 56.0f,
                                          rowTop + kProcessRowHeightDip),
                              brushes.secondary);
                ui_text::draw(dwrite, rt, process.secondary, fmtColumn,
                              D2D1::RectF(right - 56.0f, rowTop, right,
                                          rowTop + kProcessRowHeightDip),
                              brushes.text);
            }
        }
        rt->PopAxisAlignedClip();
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
        const float strokeWidth = 1.0f / surface.scale();
        IDWriteFactory* dwrite = surface.dwrite();
        hits.clear();

        const float left = kPaddingX;
        const float right = w - kPaddingX;

        // 固定后的 32 DIP 标题栏带（Mica 风格浅色底 + 分隔线 + 应用名 + 关闭按钮）。
        if (pinned) {
            brushes.track->SetOpacity(0.055f);
            fillTopRoundedRect(rt, D2D1::RectF(0.0f, 0.0f, w, kTitleBarHeightDip), 8.0f,
                               brushes.track);
            brushes.track->SetOpacity(1.0f);
            ui_text::draw(dwrite, rt, L"Windows 任务栏歌词", fmtTitleBar,
                          D2D1::RectF(12.0f, 0.0f, w - kCloseButtonDip - 4.0f,
                                      kTitleBarHeightDip),
                          brushes.text);
            const D2D1_RECT_F closeRect =
                D2D1::RectF(w - kCloseButtonDip, 0.0f, w, kTitleBarHeightDip);
            if (hoverKind == 1) {
                ID2D1SolidColorBrush* red = nullptr;
                if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(0xE8 / 255.0f,
                                                                     0x11 / 255.0f,
                                                                     0x23 / 255.0f),
                                                        D2D1::BrushProperties(), &red)) &&
                    red) {
                    rt->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(closeRect.left + 4.0f, 2.0f,
                                                      closeRect.right - 6.0f,
                                                      closeRect.bottom - 2.0f),
                                          4.0f, 4.0f),
                        red);
                    red->Release();
                }
            }
            ui_text::draw(dwrite, rt, L"✕", fmtButton, closeRect,
                          hoverKind == 1 ? brushes.knob : brushes.text);
            hits.push_back({closeRect, 1, 0});
            brushes.stroke->SetOpacity(0.35f);
            rt->DrawLine(D2D1::Point2F(0.0f, kTitleBarHeightDip),
                         D2D1::Point2F(w, kTitleBarHeightDip), brushes.stroke, strokeWidth);
            brushes.stroke->SetOpacity(1.0f);
        }

        float y = (pinned ? kTitleBarHeightDip : 0.0f) + kPaddingTop;

        // 页面头部：24 图标 + 22 标题 + 内置固定按钮 + 右侧大号实时值。
        {
            const D2D1_RECT_F iconRect =
                D2D1::RectF(left, y + (kHeaderHeightDip - 24.0f) * 0.5f, left + 24.0f,
                            y + (kHeaderHeightDip + 24.0f) * 0.5f);
            settings_icon::draw(rt, detailIconKind(kind), iconRect, brushes.text, 1.25f);
            const float titleLeft = left + 24.0f + 8.0f;
            ui_text::draw(dwrite, rt, content.title, fmtTitle,
                          D2D1::RectF(titleLeft, y, right - 80.0f, y + kHeaderHeightDip),
                          brushes.text);
            const float titleWidth =
                ui_text::measureWidth(dwrite, fmtTitle, content.title);
            const float pinLeft = titleLeft + titleWidth + 4.0f;
            const D2D1_RECT_F pinRect =
                D2D1::RectF(pinLeft, y + (kHeaderHeightDip - kPinButtonDip) * 0.5f,
                            pinLeft + kPinButtonDip,
                            y + (kHeaderHeightDip + kPinButtonDip) * 0.5f);
            if (hoverKind == 0 || pinned) {
                brushes.accent->SetOpacity(pinned ? 0.16f : 0.10f);
                rt->FillRoundedRectangle(D2D1::RoundedRect(pinRect, 4.0f, 4.0f),
                                         brushes.accent);
                brushes.accent->SetOpacity(1.0f);
            }
            settings_icon::draw(
                rt, settings_icon::Kind::Pin,
                D2D1::RectF(pinRect.left + 6.0f, pinRect.top + 6.0f, pinRect.right - 6.0f,
                            pinRect.bottom - 6.0f),
                pinned ? brushes.accent : brushes.text, 1.25f);
            hits.push_back({pinRect, 0, 0});

            if (kind == DetailKind::Network && !content.rateUp.empty()) {
                const float lineH = kHeaderHeightDip * 0.5f;
                ui_text::draw(dwrite, rt, content.rateUp, fmtHeaderRate,
                              D2D1::RectF(right - 150.0f, y, right, y + lineH),
                              brushes.text);
                ui_text::draw(dwrite, rt, content.rateDown, fmtHeaderRate,
                              D2D1::RectF(right - 150.0f, y + lineH, right,
                                          y + kHeaderHeightDip),
                              brushes.text);
            } else {
                ui_text::draw(dwrite, rt, content.headline, fmtHeaderValue,
                              D2D1::RectF(right - 140.0f, y, right, y + kHeaderHeightDip),
                              brushes.text);
            }
        }
        y += kHeaderHeightDip + kStackGap;

        // 历史图 / 双向吞吐图。
        if (kind == DetailKind::Network) {
            drawNetChart(rt, D2D1::RectF(left, y, right, y + kChartBlockDip));
        } else {
            drawUsageChart(rt, D2D1::RectF(left, y, right, y + kChartBlockDip),
                           content.primaryHistory, content.chartMax);
        }
        y += kChartBlockDip + kStackGap;

        if (!content.placeholder.empty()) {
            ui_text::draw(dwrite, rt, content.placeholder, fmtLabel,
                          D2D1::RectF(left, y, right, y + 28.0f), brushes.secondary);
            y += 72.0f;
        } else if (kind == DetailKind::Cpu) {
            if (!content.corePercents.empty()) {
                drawCoreBars(rt, D2D1::RectF(left, y, right, y + kCoreBlockDip));
                y += kCoreBlockDip + kStackGap;
            }
            const bool copyNoticeVisible =
                copyNoticeUntilMs != 0 && GetTickCount64() < copyNoticeUntilMs;
            InlineContext ctx{dwrite, rt, &brushes, copyNoticeVisible};
            drawInfoRowsImpl(ctx, left, right, y);
            y = y - kInfoRowGapDip; // 去掉最后一行后的间距
        } else if (kind == DetailKind::Memory) {
            drawMemoryComposition(rt, D2D1::RectF(left, y, right, y + kCompositionBarDip));
            y += kCompositionBarDip + kStackGap;
            const bool copyNoticeVisible =
                copyNoticeUntilMs != 0 && GetTickCount64() < copyNoticeUntilMs;
            InlineContext ctx{dwrite, rt, &brushes, copyNoticeVisible};
            drawInfoRowsImpl(ctx, left, right, y);
            y = y - kInfoRowGapDip;
        } else {
            if (shouldShowTabs()) {
                drawTabsAndStrip(rt, left, right, y, dwrite);
                y += kTabsHeightDip + kTabsContentGapDip;
            } else if (!content.tabs.empty()) {
                // 单页签不显示页签条，保留与参考项目一致的顶部留白。
                y += 0.0f;
            }
            const bool copyNoticeVisible =
                copyNoticeUntilMs != 0 && GetTickCount64() < copyNoticeUntilMs;
            InlineContext ctx{dwrite, rt, &brushes, copyNoticeVisible};
            drawInfoRowsImpl(ctx, left, right, y);
            y = y - kInfoRowGapDip;
        }

        if (content.hasProcessList) {
            y += kStackGap;
            drawProcessSection(rt, left, right, y, dwrite);
            y += processBlockHeight();
        }

        (void)h;
        return surface.endDraw();
    }

    bool cardFocused() const { return !pinned || popupHover || dragging; }

    bool applyCardTheme() {
        PopupCardTheme effective = hasCardTheme ? cardTheme : PopupCardTheme{};
        if (hasCardTheme)
            effective.focused = cardFocused();
        if (appliedCardThemeValid && appliedCardTheme == effective)
            return false;
        appliedCardTheme = effective;
        appliedCardThemeValid = true;
        surface.setCardBackground(effective);
        return true;
    }

    void applyPendingDragFrame() {
        if (!hwnd || !dragging || !pinned || !pendingDragMove)
            return;
        pendingDragMove = false;
        if (appliedDragPos.x == pendingDragPos.x && appliedDragPos.y == pendingDragPos.y)
            return;
        appliedDragPos = pendingDragPos;
        SetWindowPos(hwnd, HWND_TOPMOST, pendingDragPos.x, pendingDragPos.y, 0, 0,
                     SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        // 先更新窗口位置，再在同一帧按新屏幕矩形重算 Mica 壁纸映射与亚克力抓屏。
        render();
    }

    void stopMoveFrameTimer() {
        if (!hwnd || !moveFrameRunning)
            return;
        KillTimer(hwnd, kMoveFrameTimerId);
        moveFrameRunning = false;
        pendingDragMove = false;
    }

    void startMoveFrameTimer() {
        if (!hwnd || moveFrameRunning)
            return;
        const UINT interval =
            card_timing::frameIntervalMs(hwnd, hasCardTheme ? cardTheme.renderMode : 0);
        if (SetTimer(hwnd, kMoveFrameTimerId, interval, nullptr)) {
            moveFrameRunning = true;
            appliedDragPos = {INT_MIN, INT_MIN};
        }
    }

    void updateGlowTimer() {
        if (!hwnd)
            return;
        const int interval = visible && !closing ? surface.cardAnimationIntervalMs() : 0;
        if (interval == glowTimerIntervalMs && (interval > 0) == glowTimerRunning)
            return;
        glowTimerRunning = interval > 0;
        glowTimerIntervalMs = interval;
        KillTimer(hwnd, kGlowTimerId);
        if (glowTimerRunning)
            SetTimer(hwnd, kGlowTimerId, static_cast<UINT>(interval), nullptr);
    }

    void updateOutsidePoll() {
        if (!hwnd)
            return;
        const bool run = visible && !pinned;
        if (run == outsidePollRunning)
            return;
        outsidePollRunning = run;
        if (run) {
            // 先消费一次按键低电平位，避免打开弹窗的同一击立即触发“点击外部关闭”。
            GetAsyncKeyState(VK_LBUTTON);
            GetAsyncKeyState(VK_RBUTTON);
            GetAsyncKeyState(VK_MBUTTON);
            outsidePollArmAt = GetTickCount64() + kOutsidePollArmMs;
            SetTimer(hwnd, kOutsidePollTimer, kOutsidePollMs, nullptr);
        } else {
            KillTimer(hwnd, kOutsidePollTimer);
        }
    }

    void scheduleHide() {
        if (!hwnd || !visible || closing || pinned)
            return;
        SetTimer(hwnd, kHideTimer, kHideDelayMs, nullptr);
    }

    void hideImmediate() {
        if (!hwnd)
            return;
        stopMoveFrameTimer();
        KillTimer(hwnd, kHideTimer);
        KillTimer(hwnd, kCopyNoticeTimer);
        KillTimer(hwnd, kOutsidePollTimer);
        KillTimer(hwnd, kAnimTimerId);
        outsidePollRunning = false;
        closing = false;
        contentSwitchPending = false;
        closeStartMs = 0;
        closeOffsetX = 0.0f;
        closeOffsetY = 0.0f;
        copyNoticeUntilMs = 0;
        copiedValue.clear();
        dragging = false;
        if (GetCapture() == hwnd)
            ReleaseCapture();
        popupHover = false;
        anchorHover = false;
        pinned = false;
        hasPrePinRect = false;
        hoverKind = -1;
        hoverIndex = 0;
        visible = false;
        applyCardTheme();
        surface.hideWindow(hwnd);
        updateGlowTimer();
    }

    void hide() {
        if (!hwnd)
            return;
        KillTimer(hwnd, kHideTimer);
        KillTimer(hwnd, kCopyNoticeTimer);
        KillTimer(hwnd, kOutsidePollTimer);
        outsidePollRunning = false;
        copyNoticeUntilMs = 0;
        copiedValue.clear();
        dragging = false;
        if (GetCapture() == hwnd)
            ReleaseCapture();
        popupHover = false;
        anchorHover = false;
        pinned = false;
        hasPrePinRect = false;
        hoverKind = -1;
        hoverIndex = 0;
        applyCardTheme();
        if (!visible) {
            surface.clearCaptureExclusion(hwnd);
            updateGlowTimer();
            return;
        }
        if (closing) {
            // 详情切换途中被要求真正收起：取消待切换，让当前滑出动画结束后隐藏。
            contentSwitchPending = false;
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

    void setPinned(bool value) {
        if (pinned == value || !hwnd || closing)
            return;
        if (value) {
            RECT current{};
            GetWindowRect(hwnd, &current);
            prePinRect = current;
            hasPrePinRect = true;
            pinned = true;
            const float s = surface.scale();
            const int pad = surface.shadowPaddingPx();
            cardWidthPx_ = static_cast<int>(std::lround(kWidthDip * s));
            cardHeightPx_ =
                static_cast<int>(std::lround((contentHeight() + kTitleBarHeightDip) * s));
            const int widthPx = cardWidthPx_ + pad * 2;
            const int heightPx = cardHeightPx_ + pad * 2;
            int x = current.left;
            int y = static_cast<int>(std::lround(current.top - kTitleBarHeightDip * s));
            clampWindowToWorkArea(x, y, widthPx, heightPx);
            SetWindowPos(hwnd, HWND_TOPMOST, x, y, widthPx, heightPx,
                         SWP_NOACTIVATE | SWP_NOOWNERZORDER);
            KillTimer(hwnd, kHideTimer);
        } else {
            pinned = false;
            placeAndSize(false);
            hasPrePinRect = false;
        }
        hoverKind = -1;
        hoverIndex = 0;
        applyCardTheme();
        updateOutsidePoll();
        updateGlowTimer();
        render();
    }

    float verticalRevealOffset(float travel) const {
        if (anchorVertical)
            return 0.0f;
        // 顶部任务栏时卡片位于锚点下方，从上方（任务栏一侧）滑入/收回。
        return popupBelowAnchor ? -travel : travel;
    }

    float cardTravelPx() const {
        const float s = surface.scale();
        const float gap = 8.0f * s;
        const float cardExtent = static_cast<float>(
            anchorVertical ? (cardWidthPx_ > 0 ? cardWidthPx_ : static_cast<int>(std::lround(kWidthDip * s)))
                           : (cardHeightPx_ > 0 ? cardHeightPx_
                                                : static_cast<int>(std::lround(200.0f * s))));
        return cardExtent + gap;
    }

    void openForMetric(DockResourceMetric metric, const RECT& rect, POINT point,
                       bool verticalTaskbar, bool popupOnRight,
                       const std::wstring& preferredDeviceId) {
        if (!hwnd)
            return;
        const DetailKind nextKind = resource_detail_ui::detailKindForMetric(metric);
        const bool kindChanged = nextKind != kind;
        anchorRect = rect;
        anchorPoint = point;
        anchorVertical = verticalTaskbar;
        anchorRight = popupOnRight;
        anchorSet = true;
        anchorHover = true;
        KillTimer(hwnd, kHideTimer);
        if (closing && contentSwitchPending) {
            // 切换滑出途中再次点击其他指标：只更新目标，滑出结束后直接切入最新内容。
            pendingMetric = metric;
            pendingPreferredDeviceId = preferredDeviceId;
            return;
        }
        if (visible && !closing && kindChanged && surface.cardShadowEnabled()) {
            // 不同资源详情之间切换：与资源悬停浮窗一致，整卡滑出后切换内容再滑入。
            const float travel = cardTravelPx();
            closeOffsetX = anchorVertical ? (anchorRight ? -travel : travel) : 0.0f;
            closeOffsetY = verticalRevealOffset(travel);
            if (surface.animateCardTo(closeOffsetX, closeOffsetY,
                                      anchored_popup::Surface::kCloseAnimationMs)) {
                closing = true;
                contentSwitchPending = true;
                pendingMetric = metric;
                pendingPreferredDeviceId = preferredDeviceId;
                closeStartMs = GetTickCount64();
                SetTimer(hwnd, kAnimTimerId, anchored_popup::Surface::kCloseAnimationMs,
                         nullptr);
                updateGlowTimer();
                return;
            }
        }
        kind = nextKind;
        applyCardTheme();
        // 每次打开都按当前任务栏展示的设备（点击格带入的 ID）重新定位页签，
        // 同类型切换到另一台设备时也不会残留旧页签。
        const size_t nextTab =
            resource_detail_ui::initialTabFor(kind, snapshot, selection, preferredDeviceId);
        if (kindChanged || activeTab != nextTab) {
            activeTab = nextTab;
            tabScrollOffset = 0.0f;
            tabScrollMax = 0.0f;
        }
        refreshContent();
        if (closing) {
            // 收起动画途中重新打开：从当前进度反向恢复。
            KillTimer(hwnd, kAnimTimerId);
            const float t = std::min(
                1.0f, static_cast<float>(GetTickCount64() - closeStartMs) /
                          static_cast<float>(anchored_popup::Surface::kCloseAnimationMs));
            const float progress = t * t * (3.0f - 2.0f * t);
            const int duration =
                std::max(1, static_cast<int>(anchored_popup::Surface::kOpenAnimationMs * t));
            closing = false;
            surface.syncBackdrop(hwnd);
            surface.setNextRevealAnimation(closeOffsetX * progress, closeOffsetY * progress,
                                           duration);
            placeAndSize();
            if (!render()) {
                closing = true;
                return;
            }
            updateGlowTimer();
            updateOutsidePoll();
            return;
        }
        const bool opening = !visible;
        if (opening) {
            pinned = false;
            surface.syncBackdrop(hwnd);
        }
        placeAndSize();
        if (opening) {
            const float travel = cardTravelPx();
            const float fromX = anchorVertical ? (anchorRight ? -travel : travel) : 0.0f;
            const float fromY = verticalRevealOffset(travel);
            surface.setNextRevealAnimation(fromX, fromY,
                                           anchored_popup::Surface::kOpenAnimationMs);
        }
        if (!render())
            return;
        if (!visible) {
            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            visible = true;
            updateGlowTimer();
            updateOutsidePoll();
        } else {
            updateOutsidePoll();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    }

    void close() {
        hide();
    }

    void trackMouseLeave() {
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
    }

    bool hitTest(float x, float y, DetailHit& out) const {
        for (auto it = hits.rbegin(); it != hits.rend(); ++it) {
            const auto& r = it->rect;
            if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) {
                out = *it;
                return true;
            }
        }
        return false;
    }

    void handleOutsidePoll() {
        if (!visible || pinned)
            return;
        const uint64_t now = GetTickCount64();
        if (now < outsidePollArmAt) {
            GetAsyncKeyState(VK_LBUTTON);
            GetAsyncKeyState(VK_RBUTTON);
            GetAsyncKeyState(VK_MBUTTON);
            return;
        }
        // 同时检查按下沿(0x0001)与当前按下态(0x8000)，避免快速点击或低字节被清除时漏判。
        const bool leftDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8001) != 0;
        const bool rightDown = (GetAsyncKeyState(VK_RBUTTON) & 0x8001) != 0;
        const bool middleDown = (GetAsyncKeyState(VK_MBUTTON) & 0x8001) != 0;
        if (!leftDown && !rightDown && !middleDown)
            return;
        POINT cursor{};
        RECT bounds{};
        if (!GetCursorPos(&cursor) || !GetWindowRect(hwnd, &bounds))
            return;
        if (PtInRect(&bounds, cursor))
            return;
        // 任务栏资源区左键由任务栏宿主在松开时打开/切换详情；其余任意区域点击均关闭。
        if (leftDown && !rightDown && !middleDown && anchorSet &&
            PtInRect(&anchorRect, cursor))
            return;
        hide();
    }

    LRESULT handle(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        if (LRESULT result = 0; anchored_popup::handleFrameMessage(msg, wp, result))
            return result;
        switch (msg) {
        case WM_CREATE:
            return 0;
        case WM_MOUSEMOVE: {
            const bool wasHover = popupHover;
            popupHover = true;
            const bool focusChanged = !wasHover && applyCardTheme();
            trackMouseLeave();
            KillTimer(hwnd, kHideTimer);
            const float x = surface.cardDip(GET_X_LPARAM(lp));
            const float y = surface.cardDip(GET_Y_LPARAM(lp));
            if (dragging && pinned) {
                POINT cursor{};
                GetCursorPos(&cursor);
                const int dx = cursor.x - dragCursor.x;
                const int dy = cursor.y - dragCursor.y;
                pendingDragPos = {dragWindowRect.left + dx, dragWindowRect.top + dy};
                pendingDragMove = true;
                if (!moveFrameRunning) {
                    // 首帧立即跟手；后续高频鼠标事件合并到下一刷新帧。
                    startMoveFrameTimer();
                    applyPendingDragFrame();
                }
                if (focusChanged && visible && !moveFrameRunning)
                    render();
                return 0;
            }
            DetailHit hit;
            const bool found = hitTest(x, y, hit);
            const int nextKind = found ? hit.kind : -1;
            const size_t nextIndex = found ? hit.index : 0;
            if (nextKind != hoverKind || nextIndex != hoverIndex || focusChanged) {
                hoverKind = nextKind;
                hoverIndex = nextIndex;
                if (visible && !closing)
                    render();
            }
            return 0;
        }
        case WM_MOUSELEAVE: {
            popupHover = false;
            const bool focusChanged = applyCardTheme();
            if (hoverKind != -1 || focusChanged) {
                hoverKind = -1;
                hoverIndex = 0;
                if (visible && !closing)
                    render();
            }
            scheduleHide();
            return 0;
        }
        case WM_MOUSEWHEEL: {
            if (hasTabStripRect && tabScrollMax > 0.0f) {
                POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                ScreenToClient(hwnd, &pt);
                const float cy = surface.cardDip(pt.y);
                if (cy >= tabStripRect.top && cy <= tabStripRect.bottom) {
                    const int delta = GET_WHEEL_DELTA_WPARAM(wp);
                    const float step = static_cast<float>(delta) /
                                       static_cast<float>(WHEEL_DELTA) * 48.0f;
                    const float next =
                        std::clamp(tabScrollOffset - step, 0.0f, tabScrollMax);
                    if (next != tabScrollOffset) {
                        tabScrollOffset = next;
                        render();
                    }
                    return 0;
                }
            }
            break;
        }
        case WM_LBUTTONDOWN: {
            const float x = surface.cardDip(GET_X_LPARAM(lp));
            const float y = surface.cardDip(GET_Y_LPARAM(lp));
            DetailHit hit;
            if (hitTest(x, y, hit)) {
                if (hit.kind == 0) {
                    setPinned(!pinned);
                } else if (hit.kind == 1) {
                    hide();
                } else if (hit.kind == 2 && hit.index < content.tabs.size()) {
                    if (activeTab != hit.index) {
                        activeTab = hit.index;
                        refreshContent();
                        placeAndSize();
                        render();
                    }
                } else if (hit.kind == 3 && !hit.copyText.empty()) {
                    if (copyTextToClipboard(hwnd, hit.copyText)) {
                        copiedValue = hit.copyText;
                        copyNoticeUntilMs = GetTickCount64() + kCopyNoticeMs;
                        SetTimer(hwnd, kCopyNoticeTimer, kCopyNoticeMs, nullptr);
                        render();
                    }
                }
                return 0;
            }
            if (pinned && y <= kTitleBarHeightDip) {
                dragging = true;
                GetCursorPos(&dragCursor);
                GetWindowRect(hwnd, &dragWindowRect);
                SetCapture(hwnd);
            }
            return 0;
        }
        case WM_LBUTTONUP:
            if (dragging) {
                applyPendingDragFrame();
                dragging = false;
                stopMoveFrameTimer();
                if (GetCapture() == hwnd)
                    ReleaseCapture();
            }
            return 0;
        case WM_CAPTURECHANGED:
            if (dragging) {
                applyPendingDragFrame();
                dragging = false;
                stopMoveFrameTimer();
                render();
            }
            return 0;
        case WM_TIMER:
            if (wp == kHideTimer) {
                KillTimer(hwnd, kHideTimer);
                if (!pinned && !anchorHover && visible && !closing) {
                    POINT cursor{};
                    if (!GetCursorPos(&cursor) ||
                        !anchored_popup::holdsPointer(hwnd, cursor))
                        hide();
                }
            } else if (wp == kCopyNoticeTimer) {
                KillTimer(hwnd, kCopyNoticeTimer);
                copyNoticeUntilMs = 0;
                copiedValue.clear();
                if (visible)
                    render();
            } else if (wp == kGlowTimerId) {
                if (visible && !closing && !moveFrameRunning)
                    render();
            } else if (wp == kMoveFrameTimerId) {
                if (dragging && pinned && visible && !closing) {
                    applyPendingDragFrame();
                } else {
                    stopMoveFrameTimer();
                }
            } else if (wp == kAnimTimerId) {
                KillTimer(hwnd, kAnimTimerId);
                if (closing) {
                    if (!contentSwitchPending || !visible) {
                        hideImmediate();
                    } else {
                        // 旧内容已滑出：先撤掉旧画面再按新内容尺寸重排窗口，随后整卡滑入。
                        contentSwitchPending = false;
                        closing = false;
                        closeOffsetX = 0.0f;
                        closeOffsetY = 0.0f;
                        const DetailKind nextKind =
                            resource_detail_ui::detailKindForMetric(pendingMetric);
                        const bool kindChanged = nextKind != kind;
                        kind = nextKind;
                        applyCardTheme();
                        const size_t nextTab = resource_detail_ui::initialTabFor(
                            kind, snapshot, selection, pendingPreferredDeviceId);
                        if (kindChanged || activeTab != nextTab) {
                            activeTab = nextTab;
                            tabScrollOffset = 0.0f;
                            tabScrollMax = 0.0f;
                        }
                        refreshContent();
                        hoverKind = -1;
                        hoverIndex = 0;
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
                        updateOutsidePoll();
                        if (!anchorHover && !pinned)
                            scheduleHide();
                    }
                }
            } else if (wp == kOutsidePollTimer) {
                handleOutsidePoll();
            }
            return 0;
        case kDismissOutsideMsg:
            if (visible && !pinned)
                hide();
            return 0;
        case WM_DPICHANGED: {
            surface.setDpi(GetDpiForWindow(hwnd));
            clearProcessIcons();
            surface.releaseResources();
            if (visible) {
                surface.syncBackdrop(hwnd);
                placeAndSize();
                render();
            }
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
            KillTimer(h, kHideTimer);
            KillTimer(h, kCopyNoticeTimer);
            KillTimer(h, kGlowTimerId);
            KillTimer(h, kOutsidePollTimer);
            KillTimer(h, kAnimTimerId);
            KillTimer(h, kMoveFrameTimerId);
            glowTimerRunning = false;
            glowTimerIntervalMs = 0;
            outsidePollRunning = false;
            releaseFormats();
            clearProcessIcons();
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

ResourceDetailPopup::ResourceDetailPopup() : impl_(std::make_unique<Impl>()) {}

ResourceDetailPopup::~ResourceDetailPopup() {
    destroy();
}

bool ResourceDetailPopup::create(HINSTANCE inst) {
    if (impl_->hwnd)
        return true;
    impl_->hwnd = anchored_popup::createWindow(inst, kWndClassName,
                                               anchored_popup::windowProc<Impl>, impl_.get());
    if (!impl_->hwnd)
        return false;
    const UINT dpi = GetDpiForWindow(impl_->hwnd);
    impl_->surface.setDpi(dpi != 0 ? dpi : GetDpiForSystem());
    impl_->applyCardTheme();
    // 卡片主题由宿主创建后立即下发；未下发前不启用 DWM Acrylic 窗口底板。
    if (impl_->surface.cardBackgroundEnabled())
        impl_->surface.syncBackdrop(impl_->hwnd);
    if (!impl_->surface.initialize()) {
        runtime_log::writef(L"[resource-detail] renderer initialization failed");
        destroy();
        return false;
    }
    return true;
}

void ResourceDetailPopup::destroy() {
    if (!impl_)
        return;
    impl_->hideImmediate();
    if (impl_->hwnd) {
        DestroyWindow(impl_->hwnd);
        impl_->hwnd = nullptr;
    }
    impl_->surface.releaseAll();
}

void ResourceDetailPopup::setData(const system_monitor::ResourceSnapshot& snapshot,
                                  const ResourceHardwareSelection& selection) {
    impl_->snapshot = snapshot;
    impl_->selection = selection;
    if (!impl_->visible || impl_->closing)
        return;
    impl_->refreshContent();
    // 固定窗保持被拖动的当前位置；非固定窗仍以当前光标锚点重排尺寸与位置。
    impl_->placeAndSize(true);
    impl_->render();
}

void ResourceDetailPopup::setCardTheme(const PopupCardTheme& theme) {
    if (impl_->hasCardTheme && impl_->cardTheme == theme)
        return;
    impl_->cardTheme = theme;
    impl_->hasCardTheme = true;
    impl_->appliedCardThemeValid = false;
    impl_->applyCardTheme();
    if (impl_->hwnd) {
        impl_->surface.syncBackdrop(impl_->hwnd);
        if (impl_->visible && !impl_->closing)
            impl_->render();
        impl_->updateGlowTimer();
    }
}

void ResourceDetailPopup::openForMetric(DockResourceMetric metric, const RECT& anchorRect,
                                        POINT anchorPoint, bool verticalTaskbar, bool popupOnRight,
                                        const std::wstring& preferredDeviceId) {
    impl_->openForMetric(metric, anchorRect, anchorPoint, verticalTaskbar, popupOnRight,
                         preferredDeviceId);
}

void ResourceDetailPopup::close() {
    impl_->close();
}

void ResourceDetailPopup::closeNow() {
    if (impl_)
        impl_->hideImmediate();
}

bool ResourceDetailPopup::isVisible() const {
    return impl_ && impl_->visible;
}

bool ResourceDetailPopup::isPinned() const {
    return impl_ && impl_->pinned;
}

bool ResourceDetailPopup::holdsPointer(POINT screenPoint) const {
    return impl_ && impl_->visible && anchored_popup::holdsPointer(impl_->hwnd, screenPoint);
}

void ResourceDetailPopup::notifyAnchorHover(bool hover) {
    if (!impl_)
        return;
    impl_->anchorHover = hover;
    if (hover) {
        if (impl_->hwnd)
            KillTimer(impl_->hwnd, kHideTimer);
    } else if (impl_->visible) {
        impl_->scheduleHide();
    }
}
