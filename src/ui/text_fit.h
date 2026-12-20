#pragma once

#include <d2d1.h>
#include <dwrite.h>

#include <algorithm>
#include <string>

// 新增浮窗与菜单共用的单行/限高文本绘制辅助：按容器宽度裁剪并追加省略号，
// 避免长设备名把相邻列或后续内容挤出边界。
namespace ui_text {

inline float measureWidth(IDWriteFactory* dwrite, IDWriteTextFormat* format,
                          const std::wstring& text) {
    if (!dwrite || !format || text.empty())
        return 0.0f;
    IDWriteTextLayout* layout = nullptr;
    if (FAILED(dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format,
                                        100000.0f, 1000.0f, &layout)) ||
        !layout)
        return 0.0f;
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    DWRITE_TEXT_METRICS metrics{};
    const float width = SUCCEEDED(layout->GetMetrics(&metrics)) ? metrics.width : 0.0f;
    layout->Release();
    return width;
}

// format 的文本对齐与段落对齐决定最终位置；wrapping 可传 WRAP 让长名称折成多行（配合高度限制裁剪）。
inline void draw(IDWriteFactory* dwrite, ID2D1RenderTarget* rt, const std::wstring& text,
                 IDWriteTextFormat* format, const D2D1_RECT_F& rect, ID2D1Brush* brush,
                 DWRITE_WORD_WRAPPING wrapping = DWRITE_WORD_WRAPPING_NO_WRAP,
                 D2D1_DRAW_TEXT_OPTIONS options = D2D1_DRAW_TEXT_OPTIONS_CLIP) {
    if (!dwrite || !rt || !format || !brush || text.empty())
        return;
    const float width = std::max(1.0f, rect.right - rect.left);
    const float height = std::max(1.0f, rect.bottom - rect.top);
    IDWriteTextLayout* layout = nullptr;
    if (FAILED(dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format,
                                        width, height, &layout)) ||
        !layout)
        return;
    layout->SetWordWrapping(wrapping);
    DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    IDWriteInlineObject* sign = nullptr;
    if (SUCCEEDED(dwrite->CreateEllipsisTrimmingSign(format, &sign)) && sign) {
        layout->SetTrimming(&trimming, sign);
        rt->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout, brush, options);
        sign->Release();
    } else {
        layout->SetTrimming(&trimming, nullptr);
        rt->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout, brush, options);
    }
    layout->Release();
}

// 单行行高（DIP）；用于多行内容的行数与高度估算。
inline float lineHeight(IDWriteFactory* dwrite, IDWriteTextFormat* format) {
    if (!dwrite || !format)
        return 16.0f;
    IDWriteTextLayout* layout = nullptr;
    if (FAILED(dwrite->CreateTextLayout(L"Ag国", 3, format, 100000.0f, 1000.0f, &layout)) ||
        !layout)
        return 16.0f;
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    DWRITE_TEXT_METRICS metrics{};
    const float height = SUCCEEDED(layout->GetMetrics(&metrics)) ? metrics.height : 16.0f;
    layout->Release();
    return std::max(1.0f, height);
}

// 测量在 width 内自动换行后的行数（封顶 maxLines），不添加省略号。
inline int wrappedLineCount(IDWriteFactory* dwrite, IDWriteTextFormat* format,
                            const std::wstring& text, float width, int maxLines) {
    if (!dwrite || !format || text.empty())
        return 0;
    IDWriteTextLayout* layout = nullptr;
    if (FAILED(dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format,
                                        std::max(1.0f, width), 100000.0f, &layout)) ||
        !layout)
        return 1;
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    DWRITE_TEXT_METRICS metrics{};
    int lines = 1;
    if (SUCCEEDED(layout->GetMetrics(&metrics)) && metrics.lineCount > 0)
        lines = static_cast<int>(metrics.lineCount);
    layout->Release();
    return std::clamp(lines, 1, std::max(1, maxLines));
}

// 自动换行绘制（最多 maxLines 行，超出裁剪，不使用省略号）；格式应为段落顶部对齐。
inline void drawWrapped(IDWriteFactory* dwrite, ID2D1RenderTarget* rt, const std::wstring& text,
                        IDWriteTextFormat* format, const D2D1_RECT_F& rect, ID2D1Brush* brush,
                        int maxLines = 3) {
    if (!dwrite || !rt || !format || !brush || text.empty())
        return;
    const float width = std::max(1.0f, rect.right - rect.left);
    const float height = std::max(1.0f, rect.bottom - rect.top);
    IDWriteTextLayout* layout = nullptr;
    if (FAILED(dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format,
                                        width, height, &layout)) ||
        !layout)
        return;
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_NONE, 0, 0};
    layout->SetTrimming(&trimming, nullptr);
    rt->PushAxisAlignedClip(rect, D2D1_ANTIALIAS_MODE_ALIASED);
    rt->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout, brush,
                       D2D1_DRAW_TEXT_OPTIONS_CLIP);
    rt->PopAxisAlignedClip();
    layout->Release();
    (void)maxLines;
}

} // namespace ui_text
