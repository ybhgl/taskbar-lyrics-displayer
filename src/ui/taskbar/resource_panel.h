#pragma once
#include "model/display_types.h"
#include "monitor/resource_monitor.h"
#include "ui/taskbar/resource_icons.h"
#include <d2d1_1.h>
#include <dwrite.h>
#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// 独占采样、展示文案、列宽和分页；绘图目标、字体和画刷只在 draw 调用期间借用。
class ResourcePanel {
public:
    const DockResourceVisibility& visibility() const { return dockResourceVisibility_; }
    void setVisibility(const DockResourceVisibility& value) {
        dockResourceVisibility_ = value;
        if (!isValidDockResourceOrder(dockResourceVisibility_.order))
            dockResourceVisibility_.order = defaultDockResourceOrder();
        if (!value.hideLabels())
            clearTransientLabels();
        metricHits_.clear();
        resetPage();
    }
    void setHardwareSelection(const ResourceHardwareSelection& selection) {
        resourceMonitor_.setHardwareSelection(selection);
    }
    void setPublicNetworkProbe(bool enabled) { resourceMonitor_.setPublicNetworkProbe(enabled); }
    void requestNetworkWifiDetails() { resourceMonitor_.requestNetworkWifiDetails(); }
    void setLayout(bool compact, bool vertical) {
        const bool twoPerPage = compact || vertical;
        if (twoPerPage != (compact_ || vertical_)) {
            dockResourcePage_ = twoPerPage ? dockResourcePage_ * 2 : dockResourcePage_ / 2;
            metricHits_.clear();
        }
        compact_ = compact;
        vertical_ = vertical;
    }
    void resetPage() {
        dockResourcePage_ = 0;
        metricHits_.clear();
    }
    void triggerTransientLabels(ULONGLONG now);
    void clearTransientLabels();
    bool transientLabelsFading(ULONGLONG now, bool animate) const;
    bool tickTransientLabels(ULONGLONG now, bool animate);
    void start();
    void stop();
    bool refresh();
    float width() const;
    size_t pageCount() const;
    bool advancePage(int steps);
    bool updateColumnWidths(IDWriteFactory* dwrite, IDWriteTextFormat* format);
    float measureVerticalStackedWidth(IDWriteFactory* dwrite, IDWriteTextFormat* format) const;
    static float verticalAvailableWidth(float width);
    float verticalHeight(float width) const;
    void drawVertical(ID2D1DeviceContext* target, IDWriteTextFormat* format, ID2D1Brush* brush,
                      const D2D1_RECT_F& area) const;
    void draw(ID2D1DeviceContext* target, IDWriteTextFormat* format, ID2D1Brush* brush, float x,
              float height, float width) const;
    // 任务栏资源格命中：metric 为指标类型，detailId 为该格当前展示的硬件/电池选项 ID
    // （无对应设备时为空），用于点开详情页时自动选中同一设备。
    struct ResourceMetricHit {
        DockResourceMetric metric = DockResourceMetric::Cpu;
        std::wstring detailId;
    };
    // 返回最近一次绘制中位于客户端逻辑坐标 (clientX, clientY) 的指标；无命中返回空。
    std::optional<ResourceMetricHit> metricAt(float clientX, float clientY) const;
    const system_monitor::ResourceSnapshot& snapshot() const { return lastSnapshot_; }
    // 任务栏格子结构（电池勾选/条目数与标签）变化时递增，宿主据此重测列宽并重排布局。
    uint64_t cellLayoutRevision() const { return cellLayoutRevision_; }

private:
    struct Reading {
        resource_icon::Kind icon;
        DockResourceMetric metric;
        const wchar_t* label;
        const std::wstring& value;
        std::wstring detailId;
    };
    struct MetricHit {
        DockResourceMetric metric;
        std::wstring detailId;
        D2D1_RECT_F rect;
    };
    struct BatteryReadingText {
        std::wstring id;
        std::wstring label;
        std::wstring value;
    };
    struct DockResourceCell {
        std::wstring value;
        std::wstring label;
        std::wstring prefix;
        std::optional<resource_icon::Kind> icon;
    };
    struct DockResourceRow {
        DockResourceCell left, right;
    };
    struct ColumnMetrics {
        std::vector<std::array<float, 2>> pageColumnWidths;
        std::array<float, 2> singleLineWidths{};
        float iconSize = 11.0f;
        float verticalInlineWidth = 0.0f;
        float verticalStackedWidth = 0.0f;
        float verticalMinWidth = 0.0f;
        float verticalLineHeight = 0.0f;
        float trailingInkOverhang = 0.0f;
    };
    std::vector<Reading> readings() const;
    std::vector<DockResourceRow> rows() const;
    ColumnMetrics measureColumnMetrics(IDWriteFactory* dwrite, IDWriteTextFormat* format) const;
    static std::wstring_view shortVerticalValue(std::wstring_view value);
    float columnGap() const;
    float iconGap() const;
    static float iconSizeForFont(float fontSize);
    static std::wstring formatResourcePercent(double percent);
    static std::wstring formatNetworkRate(uint64_t bytesPerSecond);
    static std::wstring formatFrequency(bool available, double gigahertz);
    static float measureResourceTextWidth(IDWriteFactory* dwrite, IDWriteTextFormat* format,
                                          const std::wstring& text, float* lineHeight = nullptr,
                                          float* trailingOverhang = nullptr);
    system_monitor::ResourceMonitor resourceMonitor_;
    system_monitor::ResourceSnapshot lastSnapshot_;
    uint64_t resourceSnapshotRevision_ = 0;
    mutable std::vector<MetricHit> metricHits_;
    ULONGLONG nextResourceSnapshotPollMs_ = 0;
    std::wstring resourceCpuText_ = L"—";
    std::wstring resourceMemoryText_ = L"—";
    std::wstring resourceDownloadText_ = L"—";
    std::wstring resourceUploadText_ = L"—";
    std::wstring resourceGpuText_ = L"—";
    std::wstring resourceCpuFrequencyText_ = L"—";
    std::wstring resourceDiskText_ = L"—";
    std::wstring resourceBatteryText_ = L"—";
    std::vector<BatteryReadingText> batteryReadingsText_;
    bool batterySelected_ = false; // 未勾选任何电池选项时不在任务栏显示电池项
    std::wstring cellLayoutKey_;
    uint64_t cellLayoutRevision_ = 0;
    DockResourceVisibility dockResourceVisibility_{};
    size_t dockResourcePage_ = 0;
    std::vector<std::array<float, 2>> resourcePageColumnWidths_{{76.0f, 100.0f}};
    std::array<float, 2> resourceSingleLineWidths_{};
    float iconSize_ = 11.0f;
    float verticalInlineWidth_ = 0.0f;
    float verticalStackedWidth_ = 0.0f;
    float verticalMinWidth_ = 0.0f;
    float verticalLineHeight_ = 0.0f;
    float trailingInkOverhang_ = 0.0f;
    bool compact_ = false;
    bool vertical_ = false;
    bool transientLabelActive_ = false;
    ULONGLONG transientLabelStartMs_ = 0;
    float transientLabelAlpha_ = 0.0f;
};
