#pragma once

#include <d2d1.h>

namespace resource_icon {

enum class Kind {
    Cpu,
    Memory,
    Upload,
    Download,
    Gpu,
    CpuFrequency,
    Disk,
    Battery,
};

// 以 brush 的当前颜色在 bounds 内绘制轻量矢量图标；适配任务栏资源监视的小尺寸显示。
void draw(ID2D1RenderTarget* target, Kind kind, const D2D1_RECT_F& bounds, ID2D1Brush* brush);

} // namespace resource_icon
