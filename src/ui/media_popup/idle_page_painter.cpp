#include "ui/media_popup/page_painter.h"
#include "ui/fluent_theme.h"
#include "util/com_release.h"
#include <algorithm>
#include <cmath>

namespace media_popup_paint {
void drawIdleQuickHeader(const PagePaintContext& context, ID2D1DeviceContext* rt, float w,
                         float headerTop, const IdlePresentation& content, bool updateHitTest) {
    if (!content.hasQuickPanel())
        return;
    drawIdleQuickExpandButton(context, rt, w, headerTop, content, updateHitTest);
    const auto layout = layoutFor(context, content);
    if (!layout.showsQuickHeader(content))
        return;
    auto& brushText = context.resources.brushText;
    auto& brushSecondary = context.resources.brushSecondary;
    auto& fmtIdleHeader = context.resources.fmtIdleHeader;

    const bool reservePageArrowSlot =
        idleReturnArrowVisible(content, context.state.playbackScene, context.state.available,
                               context.state.idlePanelManual) ||
        context.state.categoryTransition.active();
    const D2D1_RECT_F expandButton =
        layout.idleQuickExpandLocalRect(w, headerTop, content);
    const float headerRight = content.showText
                                  ? expandButton.left - 8.0f
                                  : (reservePageArrowSlot ? w - 52.0f : w - 16.0f);
    const wchar_t* title = !content.quickStartEnabled ? L"今日任务"
        : content.todayTasksEnabled ? L"快捷启动与今日任务" : L"快捷启动";
    drawText(rt, title,
             fmtIdleHeader,
             D2D1::RectF(kIdleQuickTitleLeftDip, headerTop, headerRight,
                         headerTop + kIdleQuickHeaderHeightDip),
             content.showText ? brushSecondary : brushText);
}

void drawIdleQuoteText(const PagePaintContext& context, ID2D1DeviceContext* rt, float w,
                       const IdlePresentation& content, float quoteHeight,
                       IDWriteTextLayout* layout, float textWidth, float textHeight,
                       float scrollOffset, bool scrollDualCopy, IDWriteTextLayout* sourceLayout,
                       float sourceWidth, float sourceHeight, float sourceScrollOffset,
                       bool sourceScrollDualCopy) {
    auto& brushText = context.resources.brushText;
    auto& brushSecondary = context.resources.brushSecondary;
    auto& brushDisabled = context.resources.brushDisabled;
    auto& fmtIdleQuote = context.resources.fmtIdleQuote;
    auto& fmtIdleSource = context.resources.fmtIdleSource;

    if (!rt)
        return;
    const float quoteTop = kIdleQuoteTopDip;
    const D2D1_RECT_F quoteRect = D2D1::RectF(20.0f, quoteTop, w - 20.0f, quoteTop + quoteHeight);
    if (layout && !content.sentence.empty()) {
        drawScrollingText(context, rt, layout, textWidth, textHeight, quoteRect, scrollOffset,
                          scrollDualCopy, brushText);
    } else if (!content.sentence.empty()) {
        drawText(rt, content.sentence, fmtIdleQuote, quoteRect,
                 content.loading ? brushSecondary : brushText);
    } else if (content.loading) {
        drawText(rt, L"正在获取每日一言…", fmtIdleQuote, quoteRect, brushSecondary);
    } else if (content.showQuote) {
        drawText(rt, L"暂时无法获取每日一言", fmtIdleQuote, quoteRect, brushDisabled);
    }

    const float sourceTop = quoteTop + quoteHeight + kIdleQuoteSourceGapDip;
    const D2D1_RECT_F sourceRect =
        D2D1::RectF(20.0f, sourceTop, w - 20.0f, sourceTop + kIdleQuoteSourceHeightDip);
    if (sourceLayout && !content.source.empty()) {
        drawScrollingText(context, rt, sourceLayout, sourceWidth, sourceHeight, sourceRect,
                          sourceScrollOffset, sourceScrollDualCopy, brushSecondary);
    } else if (!content.source.empty()) {
        drawText(rt, content.source, fmtIdleSource, sourceRect, brushSecondary);
    }
}

void drawIdleQuoteUnit(const PagePaintContext& context, ID2D1DeviceContext* rt, float w,
                       const IdlePresentation& content, bool current) {
    auto& idle = context.idle.idle;
    auto& idleQuoteLayout = context.resources.idleQuoteLayout;
    auto& idleQuoteSourceLayout = context.resources.idleQuoteSourceLayout;
    auto& idleQuoteWidth = context.idle.idleQuoteWidth;
    auto& idleQuoteHeight = context.idle.idleQuoteHeight;
    auto& idleQuoteSourceWidth = context.idle.idleQuoteSourceWidth;
    auto& idleQuoteSourceHeight = context.idle.idleQuoteSourceHeight;
    auto& idleQuoteScrollOffset = context.idle.idleQuoteScrollOffset;
    auto& idleQuoteSourceScrollOffset = context.idle.idleQuoteSourceScrollOffset;

    const float quoteHeight =
        idleUnitHeight(content, current, context.idle.idle, context.resources.idleQuoteLayout,
                       context.idle.idleQuoteHeight);
    const bool useCurrentQuoteLayout =
        current && idleQuoteLayout && content.sentence == idle.sentence;
    const bool useCurrentSourceLayout =
        current && idleQuoteSourceLayout && content.source == idle.source;
    drawIdleQuoteText(context, rt, w, content, quoteHeight,
                      useCurrentQuoteLayout ? idleQuoteLayout : nullptr,
                      useCurrentQuoteLayout ? idleQuoteWidth : 0.0f,
                      useCurrentQuoteLayout ? idleQuoteHeight : 0.0f,
                      useCurrentQuoteLayout ? idleQuoteScrollOffset : 0.0f,
                      useCurrentQuoteLayout && context.idle.idleQuoteScrollDualCopy,
                      useCurrentSourceLayout ? idleQuoteSourceLayout : nullptr,
                      useCurrentSourceLayout ? idleQuoteSourceWidth : 0.0f,
                      useCurrentSourceLayout ? idleQuoteSourceHeight : 0.0f,
                      useCurrentSourceLayout ? idleQuoteSourceScrollOffset : 0.0f,
                      useCurrentSourceLayout && context.idle.idleQuoteSourceScrollDualCopy);
}

void drawIdleCopyButton(const PagePaintContext& context, ID2D1DeviceContext* rt, float w,
                        const IdlePresentation& content, bool updateHitTest) {
    auto& categoryTransition = context.state.categoryTransition;
    auto& cardOriginDip = context.geometry.cardOriginDip;
    auto& hoverCopy = context.interaction.hoverCopy;
    auto& pressedCopy = context.interaction.pressedCopy;
    auto& copySucceeded = context.interaction.copySucceeded;
    auto& copyRect = context.geometry.copyRect;
    auto& brushStroke = context.resources.brushStroke;
    auto& brushText = context.resources.brushText;
    auto& fmtIdleSource = context.resources.fmtIdleSource;

    if (!rt || !idleCopyAvailable(content)) {
        if (updateHitTest)
            copyRect = {};
        return;
    }

    // 复制和返回操作放在同一排，二者之间固定留出 8 DIP，避免悬浮底互相覆盖。
    // 页面互切时箭头可能暂时不绘制，但它的槽位仍要保留，避免复制按钮横向跳动。
    const bool reservePageArrowSlot =
        idleReturnArrowVisible(content, context.state.playbackScene, context.state.available,
                               context.state.idlePanelManual) ||
        categoryTransition.active();
    const float copyRight = reservePageArrowSlot ? w - 52.0f : w - 16.0f;
    const D2D1_RECT_F localCopy = D2D1::RectF(copyRight - 32.0f, 7.0f, copyRight, 39.0f);
    drawCopyButton(context, rt, localCopy, updateHitTest && hoverCopy, updateHitTest && pressedCopy,
                   copySucceeded);
    if (updateHitTest && hoverCopy && !copySucceeded) {
        // 提示与按钮同高并放在左侧，避免遮住一言正文，也不会改变按钮占位。
        constexpr float kTooltipWidthDip = 104.0f;
        const float tooltipRight = localCopy.left - 8.0f;
        const D2D1_RECT_F tooltip =
            D2D1::RectF(std::max(8.0f, tooltipRight - kTooltipWidthDip), 7.0f, tooltipRight, 39.0f);

        // 提示文字和气泡底沿用同一套动态对比逻辑，避免深色背景下出现白字
        // 落在浅色控件底上的低对比组合。
        drawAdaptiveControlSurface(context, rt, tooltip, 8.0f, false, PopupPage::Idle, false);
        if (brushStroke) {
            brushStroke->SetOpacity(0.7f);
            rt->DrawRoundedRectangle(D2D1::RoundedRect(tooltip, 8.0f, 8.0f), brushStroke, 0.8f);
            brushStroke->SetOpacity(1.0f);
        }
        drawText(rt, L"复制每日一言", fmtIdleSource,
                 D2D1::RectF(tooltip.left + 8.0f, tooltip.top + 7.0f, tooltip.right - 8.0f,
                             tooltip.bottom - 5.0f),
                 brushText);
    }
    if (updateHitTest)
        copyRect = D2D1::RectF(localCopy.left, cardOriginDip + localCopy.top, localCopy.right,
                               cardOriginDip + localCopy.bottom);
}

void drawIdleQuickExpandButton(const PagePaintContext& context, ID2D1DeviceContext* rt, float w,
                               float headerTop, const IdlePresentation& content,
                               bool updateHitTest) {
    auto& quickExpansion = context.idle.quickExpansion;
    auto& cardOriginDip = context.geometry.cardOriginDip;
    auto& hoverIdleQuickExpand = context.interaction.hoverIdleQuickExpand;
    auto& pressedIdleQuickExpand = context.interaction.pressedIdleQuickExpand;
    auto& idleQuickExpandRect = context.geometry.idleQuickExpandRect;
    auto& brushSecondary = context.resources.brushSecondary;

    if (!rt || !content.hasQuickPanel() || !content.showText) {
        if (updateHitTest)
            idleQuickExpandRect = {};
        return;
    }

    const D2D1_RECT_F local =
        layoutFor(context, content).idleQuickExpandLocalRect(w, headerTop, content);
    const D2D1_RECT_F trigger =
        layoutFor(context, content).idleQuickTriggerLocalRect(w, headerTop, content);
    if (updateHitTest) {
        idleQuickExpandRect = D2D1::RectF(trigger.left, cardOriginDip + trigger.top, trigger.right,
                                          cardOriginDip + trigger.bottom);
    }
    // 高亮与命中测试解耦：理由同 drawPageArrow——快速展开按钮本身就是
    // 转场触发器，层路径不画高亮会在挂载/撤层瞬间闪变。
    if (hoverIdleQuickExpand || pressedIdleQuickExpand) {
        // 可见悬浮底与返回媒体按钮同为 32 DIP；命中区仍额外保留 4 DIP。
        const D2D1_RECT_F hoverRect =
            D2D1::RectF(trigger.left, local.top, trigger.right, local.bottom);
        drawAdaptiveControlSurface(context, rt, hoverRect, 6.0f, pressedIdleQuickExpand,
                                   PopupPage::Idle);
    }

    // 收起状态提示向上展开，展开状态提示向下收起。
    drawVerticalChevron(
        rt,
        D2D1::Point2F((local.left + local.right) * 0.5f, (local.top + local.bottom) * 0.5f), 6.0f,
        brushSecondary, !quickExpansion.expanded);
}

void drawIdleQuickTabs(const PagePaintContext& context, ID2D1DeviceContext* rt, float w, float top,
                       float progress, const IdlePresentation& content, bool updateHitTest) {
    auto& idleQuickTab = context.idle.idleQuickTab;
    auto& hoverIdleQuickTab = context.interaction.hoverIdleQuickTab;
    auto& pressedIdleQuickTab = context.interaction.pressedIdleQuickTab;
    auto& idleQuickTabRects = context.geometry.idleQuickTabRects;
    auto& brushText = context.resources.brushText;
    auto& brushSecondary = context.resources.brushSecondary;
    auto& fmtIdleApp = context.resources.fmtIdleApp;

    if (!rt)
        return;
    if (!content.quickStartEnabled || !content.todayTasksEnabled || progress <= 0.01f) {
        if (updateHitTest) {
            idleQuickTabRects[0] = {};
            idleQuickTabRects[1] = {};
        }
        return;
    }

    const float tabWidth =
        std::min(kIdleQuickTabWidthDip, std::max(1.0f, (w - 32.0f - kIdleQuickTabGapDip) * 0.5f));
    const float left = 22.0f;
    const D2D1_RECT_F tabs[2] = {
        D2D1::RectF(left, top, left + tabWidth, top + kIdleQuickTabHeightDip),
        D2D1::RectF(left + tabWidth + kIdleQuickTabGapDip, top,
                    left + tabWidth * 2.0f + kIdleQuickTabGapDip, top + kIdleQuickTabHeightDip),
    };
    if (updateHitTest) {
        idleQuickTabRects[0] = tabs[0];
        idleQuickTabRects[1] = tabs[1];
    }

    const float opacity = std::clamp(progress, 0.0f, 1.0f);
    if (brushText) {
        const float previousOpacity = brushText->GetOpacity();
        brushText->SetOpacity(previousOpacity * 0.04f * opacity);
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(
            left - 2.0f, top - 2.0f, tabs[1].right + 2.0f, tabs[1].bottom + 2.0f),
            8.0f, 8.0f), brushText);
        brushText->SetOpacity(previousOpacity);
    }
    const wchar_t* labels[2] = {L"快速启动", L"今日任务"};
    for (int i = 0; i < 2; ++i) {
        const bool selected = (i == 0 && idleQuickTab == IdleQuickTab::QuickStart) ||
                              (i == 1 && idleQuickTab == IdleQuickTab::TodayTasks);
        const bool hovered = i == hoverIdleQuickTab;
        const bool pressed = i == pressedIdleQuickTab;
        if ((selected || hovered || pressed) && brushText) {
            const float previousOpacity = brushText->GetOpacity();
            const float fillOpacity = pressed ? 0.16f : selected ? 0.11f : 0.06f;
            brushText->SetOpacity(previousOpacity * fillOpacity * opacity);
            rt->FillRoundedRectangle(D2D1::RoundedRect(tabs[i], 6.0f, 6.0f), brushText);
            brushText->SetOpacity(previousOpacity);
        }
        ID2D1SolidColorBrush* textBrush = selected ? brushText : brushSecondary;
        if (textBrush) {
            const float previousOpacity = textBrush->GetOpacity();
            textBrush->SetOpacity(previousOpacity * opacity);
            drawText(rt, labels[i], fmtIdleApp, tabs[i], textBrush);
            textBrush->SetOpacity(previousOpacity);
        }
    }
}

void drawIdleTodayTasks(const PagePaintContext& context, ID2D1DeviceContext* rt,
                        const IdlePresentation& content, const D2D1_RECT_F* paintBounds) {
    auto& idleScrollOffset = context.idle.idleScrollOffset;
    auto& hoverIdleTask = context.interaction.hoverIdleTask;
    auto& hoverIdleTaskCheckbox = context.interaction.hoverIdleTaskCheckbox;
    auto& pressedIdleTask = context.interaction.pressedIdleTask;
    auto& pressedIdleTaskCheckbox = context.interaction.pressedIdleTaskCheckbox;
    auto& idleListRect = context.geometry.idleListRect;
    auto& brushStroke = context.resources.brushStroke;
    auto& brushText = context.resources.brushText;
    auto& brushSecondary = context.resources.brushSecondary;
    auto& brushDisabled = context.resources.brushDisabled;
    auto& brushIdleCell = context.resources.brushIdleCell;
    auto& brushIdleCellHover = context.resources.brushIdleCellHover;
    auto& brushAccent = context.resources.brushAccent;
    auto& brushTextOnAccent = context.resources.brushTextOnAccent;
    auto& brushTaskPriorityHigh = context.resources.brushTaskPriorityHigh;
    auto& brushTaskPriorityMedium = context.resources.brushTaskPriorityMedium;
    auto& brushTaskPriorityLow = context.resources.brushTaskPriorityLow;
    auto& brushTaskPriorityNone = context.resources.brushTaskPriorityNone;
    auto& fmtSource = context.resources.fmtSource;
    auto& fmtTimeRight = context.resources.fmtTimeRight;
    auto& fmtIdleApp = context.resources.fmtIdleApp;

    if (!rt)
        return;
    if (content.todayTasks.empty()) {
        const std::wstring message = content.todayTasksLoading           ? L"正在同步今日任务…"
                                     : !content.todayTasksStatus.empty() ? content.todayTasksStatus
                                     : !content.todayTasksConnected      ? L"请在设置中连接滴答清单"
                                                                         : L"今天没有待办任务";
        drawText(rt, message, fmtIdleApp, idleListRect,
                 content.todayTasksLoading ? brushSecondary : brushDisabled);
        return;
    }

    for (size_t i = 0; i < content.todayTasks.size(); ++i) {
        const auto& task = content.todayTasks[i];
        const float rowTop = idleListRect.top +
                             static_cast<float>(i) * (kIdleTaskRowHeightDip + kIdleTaskRowGapDip) -
                             idleScrollOffset;
        const D2D1_RECT_F row = D2D1::RectF(idleListRect.left, rowTop, idleListRect.right,
                                            rowTop + kIdleTaskRowHeightDip);
        const auto& bounds = paintBounds ? *paintBounds : idleListRect;
        if (row.bottom < bounds.top || row.top > bounds.bottom)
            continue;

        const bool hovered = static_cast<int>(i) == hoverIdleTask;
        const bool checkboxHovered = static_cast<int>(i) == hoverIdleTaskCheckbox;
        const bool pressed = static_cast<int>(i) == pressedIdleTask;
        const bool checkboxPressed = static_cast<int>(i) == pressedIdleTaskCheckbox;
        auto* rowBrush = hovered ? brushIdleCellHover : brushIdleCell;
        const float rowOpacity = rowBrush->GetOpacity();
        rowBrush->SetOpacity(rowOpacity * (hovered ? 0.85f : 0.35f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(row, 8.0f, 8.0f), rowBrush);
        rowBrush->SetOpacity(rowOpacity);
        if (pressed)
            drawAdaptiveControlSurface(context, rt, row, 8.0f, true, PopupPage::Idle);
        if (brushStroke) {
            brushStroke->SetOpacity(hovered || pressed ? 0.65f : 0.15f);
            rt->DrawRoundedRectangle(D2D1::RoundedRect(row, 8.0f, 8.0f), brushStroke,
                                     hovered || pressed ? 1.0f : 0.75f);
            brushStroke->SetOpacity(1.0f);
        }
        ID2D1SolidColorBrush* priorityBrush = nullptr;
        switch (task.priority) {
        case IdleTaskPriority::High:
            priorityBrush = brushTaskPriorityHigh;
            break;
        case IdleTaskPriority::Medium:
            priorityBrush = brushTaskPriorityMedium;
            break;
        case IdleTaskPriority::Low:
            priorityBrush = brushTaskPriorityLow;
            break;
        case IdleTaskPriority::None:
        default:
            priorityBrush = brushTaskPriorityNone;
            break;
        }
        if (priorityBrush) {
            const float previousOpacity = priorityBrush->GetOpacity();
            priorityBrush->SetOpacity(previousOpacity * 0.95f);
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(
                    D2D1::RectF(row.left, row.top + 6.0f, row.left + 4.0f, row.bottom - 7.0f), 1.5f,
                    1.5f),
                priorityBrush);
            priorityBrush->SetOpacity(previousOpacity);
        }

        const float checkboxSize = 14.0f;
        const float checkboxTop = row.top + (kIdleTaskRowHeightDip - checkboxSize) * 0.5f;
        const D2D1_RECT_F checkbox =
            D2D1::RectF(row.left + 12.0f, checkboxTop, row.left + 12.0f + checkboxSize,
                        checkboxTop + checkboxSize);
        if ((checkboxHovered || checkboxPressed) && !task.completed)
            drawAdaptiveControlSurface(context, rt, checkbox, 4.0f, checkboxPressed,
                                       PopupPage::Idle);
        if (task.completed && brushAccent) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(checkbox, 4.0f, 4.0f), brushAccent);
            ID2D1Brush* checkBrush = brushTextOnAccent ? brushTextOnAccent : brushText;
            if (checkBrush) {
                rt->DrawLine(D2D1::Point2F(checkbox.left + 3.0f, checkbox.top + 7.0f),
                             D2D1::Point2F(checkbox.left + 6.0f, checkbox.top + 10.0f), checkBrush,
                             1.4f);
                rt->DrawLine(D2D1::Point2F(checkbox.left + 6.0f, checkbox.top + 10.0f),
                             D2D1::Point2F(checkbox.right - 3.0f, checkbox.top + 4.0f), checkBrush,
                             1.4f);
            }
        } else if (brushSecondary) {
            brushSecondary->SetOpacity(0.82f);
            rt->DrawRoundedRectangle(D2D1::RoundedRect(checkbox, 4.0f, 4.0f), brushSecondary, 1.1f);
            brushSecondary->SetOpacity(1.0f);
        }

        ID2D1Brush* titleBrush = task.completed ? brushDisabled : brushText;
        ID2D1Brush* dueBrush = task.completed ? brushDisabled
                               : task.overdue ? brushAccent
                                              : brushSecondary;
        float dueWidth = 0.0f;
        float dueHeight = 0.0f;
        IDWriteTextLayout* dueLayout = nullptr;
        if (!task.dueText.empty()) {
            media_popup_paint::createMeasuredTextLayout(
                context.factory, task.dueText, fmtTimeRight, row.bottom - row.top, &dueLayout,
                dueWidth, dueHeight);
            dueWidth += kIdleTaskDueSlackDip;
        }
        // 日期按实际文字宽度靠右，标题用到日期左侧，不再固定空出一大段。
        const float dueReserve = task.dueText.empty() ? 8.0f : dueWidth + 16.0f;
        const D2D1_RECT_F titleRect =
            D2D1::RectF(row.left + 38.0f, row.top, row.right - dueReserve, row.bottom);
        // 静止和滚动都用同一套文字布局，避免悬停开始滚动时从 DrawText 换成
        // DrawTextLayout，看起来闪一下。
        IDWriteTextLayout* titleLayout = nullptr;
        float titleWidth = 0.0f;
        float titleHeight = 0.0f;
        if (media_popup_paint::createMeasuredTextLayout(
                context.factory, task.title, fmtSource, titleRect.bottom - titleRect.top,
                &titleLayout, titleWidth, titleHeight)) {
            const bool overflow = titleWidth > titleRect.right - titleRect.left;
            const float offset =
                overflow && hovered ? context.idle.idleTaskTitleScrollOffset : 0.0f;
            const bool dualCopy =
                overflow && hovered && context.idle.idleTaskTitleScrollDualCopy;
            drawScrollingText(context, rt, titleLayout, titleWidth, titleHeight, titleRect, offset,
                              dualCopy, titleBrush, true);
            titleLayout->Release();
        } else {
            drawText(rt, task.title, fmtSource, titleRect, titleBrush);
        }
        if (dueLayout) {
            const float textWidth = std::max(0.0f, dueWidth - kIdleTaskDueSlackDip);
            const float dueY =
                row.top + std::max(0.0f, (kIdleTaskRowHeightDip - dueHeight) * 0.5f);
            rt->DrawTextLayout(D2D1::Point2F(row.right - 8.0f - textWidth, dueY), dueLayout,
                               dueBrush, D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
            dueLayout->Release();
            dueLayout = nullptr;
        }
    }
}

void drawIdleQuickListContent(const PagePaintContext& context, ID2D1DeviceContext* rt, float w,
                              const IdlePresentation& content, const D2D1_RECT_F* paintBounds) {
    if (!content.hasQuickPanel())
        return;
    auto& idleScrollOffset = context.idle.idleScrollOffset;
    auto& idleScrollMax = context.idle.idleScrollMax;
    auto& idleQuickTab = context.idle.idleQuickTab;
    auto& hoverIdleApp = context.interaction.hoverIdleApp;
    auto& pressedIdleApp = context.interaction.pressedIdleApp;
    auto& idleListRect = context.geometry.idleListRect;
    auto& idleScrollTrackRect = context.geometry.idleScrollTrackRect;
    auto& idleScrollThumbRect = context.geometry.idleScrollThumbRect;
    auto& idleIconBitmaps = context.resources.idleIconBitmaps;
    auto& brushStroke = context.resources.brushStroke;
    auto& brushText = context.resources.brushText;
    auto& brushSecondary = context.resources.brushSecondary;
    auto& brushDisabled = context.resources.brushDisabled;
    auto& brushProgressTrack = context.resources.brushProgressTrack;
    auto& brushIdleCell = context.resources.brushIdleCell;
    auto& brushIdleCellHover = context.resources.brushIdleCellHover;
    auto& fmtIdleApp = context.resources.fmtIdleApp;

    if (!rt)
        return;
    // 方块边框以几何边界为中心绘制；给可视裁剪区留出 1 DIP，避免首行
    // 的上边框被裁掉，同时不改变列表的布局和命中区域。
    const D2D1_RECT_F visualClip =
        paintBounds
            ? *paintBounds
            : D2D1::RectF(idleListRect.left, idleListRect.top - kIdleQuickVisualClipPaddingDip,
                          idleListRect.right, idleListRect.bottom + kIdleQuickVisualClipPaddingDip);
    rt->PushAxisAlignedClip(visualClip, D2D1_ANTIALIAS_MODE_ALIASED);
    if (content.todayTasksEnabled && idleQuickTab == IdleQuickTab::TodayTasks) {
        drawIdleTodayTasks(context, rt, content, paintBounds);
    } else if (content.apps.empty()) {
        drawText(rt, L"请在设置中添加应用", fmtIdleApp, idleListRect, brushDisabled);
    } else {
        const float columnGap = kIdleQuickCellGapDip;
        const float gridLeft =
            layoutFor(context, content).idleQuickGridLeft(context.geometry.idleListRect);
        for (size_t i = 0; i < content.apps.size(); ++i) {
            const size_t column = i % kIdleQuickColumnCount;
            const size_t rowIndex = i / kIdleQuickColumnCount;
            const float cellTop = idleListRect.top +
                                  static_cast<float>(rowIndex) * kIdleQuickRowPitchDip -
                                  idleScrollOffset;
            const float cellLeft =
                gridLeft + static_cast<float>(column) * (kIdleQuickCellSizeDip + columnGap);
            const D2D1_RECT_F cell =
                D2D1::RectF(cellLeft, cellTop, cellLeft + kIdleQuickCellSizeDip,
                            cellTop + kIdleQuickCellSizeDip);
            if (cell.bottom < visualClip.top || cell.top > visualClip.bottom)
                continue;
            const bool hovered = static_cast<int>(i) == hoverIdleApp;
            const bool pressed = static_cast<int>(i) == pressedIdleApp;
            const bool valid = content.apps[i].pathValid;
            auto* cellBrush = hovered || pressed ? brushIdleCellHover : brushIdleCell;
            const float cellOpacity = cellBrush->GetOpacity();
            cellBrush->SetOpacity(cellOpacity * (pressed ? 0.65f : hovered ? 0.85f : 0.35f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(cell, 8.0f, 8.0f), cellBrush);
            cellBrush->SetOpacity(cellOpacity);
            if (brushStroke) {
                brushStroke->SetOpacity(hovered ? 0.65f : 0.15f);
                rt->DrawRoundedRectangle(D2D1::RoundedRect(cell, 8.0f, 8.0f), brushStroke,
                                         hovered ? 1.0f : 0.75f);
                brushStroke->SetOpacity(1.0f);
            }

            const bool showName = content.showAppNames;
            const float iconTop =
                showName ? cell.top + kIdleQuickNamedIconTopDip
                         : cell.top + (kIdleQuickCellSizeDip - kIdleQuickIconSizeDip) * 0.5f;
            const D2D1_RECT_F iconRect = D2D1::RectF(
                cell.left + (kIdleQuickCellSizeDip - kIdleQuickIconSizeDip) * 0.5f, iconTop,
                cell.left + (kIdleQuickCellSizeDip + kIdleQuickIconSizeDip) * 0.5f,
                iconTop + kIdleQuickIconSizeDip);
            if (i < idleIconBitmaps.size() && idleIconBitmaps[i])
                rt->DrawBitmap(idleIconBitmaps[i].Get(), iconRect, valid ? 1.0f : 0.45f,
                               D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            if (showName) {
                const D2D1_RECT_F textRect =
                    D2D1::RectF(cell.left + 4.0f, cell.bottom - kIdleQuickNamedTextTopInsetDip,
                                cell.right - 4.0f, cell.bottom - kIdleQuickNamedTextBottomInsetDip);
                drawText(rt,
                         content.apps[i].name.empty() ? L"未命名应用" : content.apps[i].name,
                         fmtIdleApp, textRect, valid ? brushText : brushDisabled);
            }
        }
    }
    rt->PopAxisAlignedClip();
    if (!paintBounds && idleScrollMax > 0.0f) {
        const float previousOpacity = brushSecondary->GetOpacity();
        rt->FillRoundedRectangle(D2D1::RoundedRect(idleScrollTrackRect, 1.5f, 1.5f),
                                 brushProgressTrack);
        brushSecondary->SetOpacity(previousOpacity * 0.55f);
        rt->FillRoundedRectangle(D2D1::RoundedRect(idleScrollThumbRect, 1.5f, 1.5f),
                                 brushSecondary);
        brushSecondary->SetOpacity(previousOpacity);
    }
}

} // namespace media_popup_paint
