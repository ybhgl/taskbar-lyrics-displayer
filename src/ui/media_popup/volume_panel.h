#pragma once
#include "ui/app_volume_list.h"
#include "ui/media_popup/page_painter.h"
#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <cstddef>
#include <span>
#include <string>

// 媒体卡片音量面板（设置「音量控制显示其他应用」开启时由音量图标打开）。
// 面板覆盖来源行以下的内容区，首行为当前播放器，分隔线下方为可滚动的其他应用列表。
// 坐标均为卡片局部 DIP（不含 cardOriginDip）。
namespace media_popup_detail {
inline constexpr int kVolumeRowNone = -2;
inline constexpr int kVolumeRowCurrent = -1;

struct VolumePanelLayout {
    D2D1_RECT_F currentRow{};
    D2D1_RECT_F list{}; // 其他应用可视区
    float separatorY = 0.0f;
    float maxScroll = 0.0f;
};

struct VolumeRowGeometry {
    D2D1_RECT_F icon{}, name{}, track{}, value{};
    float centerY = 0.0f;
};

VolumePanelLayout volumePanelLayout(float width, std::size_t otherCount);
D2D1_RECT_F volumeOtherRowRect(const VolumePanelLayout& layout, std::size_t index, float scroll);
VolumeRowGeometry volumeRowGeometry(const D2D1_RECT_F& row);
// 命中的行：kVolumeRowCurrent、其他应用下标或 kVolumeRowNone。
int volumeRowAt(const VolumePanelLayout& layout, std::size_t otherCount, float localY,
                float scroll);
bool hitVolumeRowTrack(const VolumeRowGeometry& row, float x, float localY);
bool hitVolumeRowIcon(const VolumeRowGeometry& row, float x, float localY);
int volumePercentAt(const VolumeRowGeometry& row, float x);
} // namespace media_popup_detail

namespace media_popup_paint {
// 本次绘制借用的音量面板数据；icons 与 rows 下标一一对应，缺失时绘制默认音量图标。
struct VolumePanelPaint {
    const media_popup_detail::VolumePanelLayout& layout;
    const AppVolumeState& current;
    const std::wstring& currentName;
    std::span<const AppVolumeList::Row> rows;
    std::span<const Microsoft::WRL::ComPtr<ID2D1Bitmap>> icons;
    IDWriteTextFormat* fmtName;
    float scroll;
    int dragRow;
};
void drawVolumePanel(const PagePaintContext& context, ID2D1DeviceContext* rt,
                     const VolumePanelPaint& panel);
} // namespace media_popup_paint
