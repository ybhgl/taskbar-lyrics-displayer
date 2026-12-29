#pragma once
#include <cstddef>
namespace media_popup_detail {
inline constexpr float kPopupWidthDip = 416.0f;
inline constexpr float kPopupHeightDip = 224.0f;
// 空闲页的最大高度，与媒体页相同：播放中翻到空闲页时固定用这一高度，避免翻页跳动；
// 没有播放会话时按内容收缩，见 IdlePageLayout::contentHeight。
inline constexpr float kIdlePopupHeightDip = kPopupHeightDip;
inline constexpr float kIdleContentBottomPaddingDip = 16.0f;
inline constexpr float kPopupGapDip = 8.0f;
inline constexpr float kPopupCornerDip = 10.0f;
inline constexpr float kPopupShadowPaddingDip = 12.0f;
inline constexpr float kCoverSizeDip = 80.0f;
inline constexpr float kPopupTextLeftDip = 116.0f;
inline constexpr float kPopupTextRightPaddingDip = 20.0f;
inline constexpr float kPopupTextEdgeFadeDip = 12.0f;
inline constexpr float kPopupTextPaddingDip = 8.0f;
inline constexpr float kPopupInfoScrollSpeed = 20.0f;
inline constexpr float kIdleTaskTitleScrollSpeed = 24.0f;
inline constexpr std::size_t kIdleQuickColumnCount = 5;
inline constexpr float kIdleQuickCellSizeDip = 66.0f;
inline constexpr float kIdleQuickCellGapDip = 6.0f;
inline constexpr float kIdleQuickRowPitchDip = kIdleQuickCellSizeDip + kIdleQuickCellGapDip;
inline constexpr float kIdleQuickGridWidthDip =
    kIdleQuickCellSizeDip * static_cast<float>(kIdleQuickColumnCount) +
    kIdleQuickCellGapDip * static_cast<float>(kIdleQuickColumnCount - 1);
inline constexpr float kIdleQuickIconSizeDip = 24.0f;
inline constexpr float kIdleQuickNamedIconTopDip = 7.0f;
inline constexpr float kIdleQuickNamedTextTopInsetDip = 23.0f;
inline constexpr float kIdleQuickNamedTextBottomInsetDip = 4.0f;
inline constexpr float kIdleListHeightDip = kIdleQuickCellSizeDip;
inline constexpr float kIdleListGapDip = 8.0f;
inline constexpr float kIdleListBottomPaddingDip = 8.0f;
// 展开态把卡片底部的可用空间尽量交给列表；实际高度仍由列表顶部和卡片
// 底部内边距共同限制，内容超过可视区时才启用滚动。
inline constexpr float kIdleListExpandedHeightDip = kIdlePopupHeightDip - kIdleListBottomPaddingDip;
inline constexpr float kIdleQuickVisualClipPaddingDip = 1.0f;
inline constexpr float kIdleQuickExpandedTopDip = 15.0f;
inline constexpr float kIdleQuickTitleLeftDip = 20.0f;
inline constexpr float kIdleQuickTriggerHorizontalPaddingDip = 8.0f;
inline constexpr float kIdleQuickTriggerVerticalPaddingDip = 4.0f;
inline constexpr float kIdleQuickExpandButtonRightPaddingDip = 16.0f;
inline constexpr float kIdleQuickPageArrowReserveDip = 44.0f;
inline constexpr float kIdleQuickTabWidthDip = 104.0f;
inline constexpr float kIdleQuickTabGapDip = 2.0f;
inline constexpr float kIdleQuickTabHeightDip = 30.0f;
inline constexpr float kIdleQuickTabContentGapDip = 8.0f;
inline constexpr float kIdleTaskRowHeightDip = 32.0f;
inline constexpr float kIdleTaskRowGapDip = 6.0f;
inline constexpr float kIdleScrollBarWidthDip = 3.0f;
inline constexpr float kIdleScrollBarHitWidthDip = 12.0f;
// 没有播放会话时，空闲卡片宽度也不低于这一值，避免标题和空列表提示挤在一起。
inline constexpr float kIdleMinWidthDip = 200.0f;
// 今日任务一行同时放标题和截止时间，窄于这一宽度时标题会被裁得过短。
inline constexpr float kIdleTaskMinWidthDip = 320.0f;
// 日期按测量宽度排版时再留一点余量，避免裁剪把最后一个字切掉。
inline constexpr float kIdleTaskDueSlackDip = 4.0f;
inline constexpr float kIdleListSideInsetDip = 20.0f;
inline constexpr float kIdleListRightReserveDip = 16.0f + kIdleScrollBarHitWidthDip;
// 两个页面的内容布局基准：活页绘制、转场快照与合成层转场共用同一套纵向
// 坐标，避免每条路径各算一份导致几何漂移。
inline constexpr float kIdleHeaderTopDip = 14.0f;
inline constexpr float kIdleHeaderBottomDip = 36.0f;
inline constexpr float kIdleQuoteTopDip = 40.0f;
inline constexpr float kIdleQuoteSourceGapDip = 8.0f;
inline constexpr float kIdleQuoteSourceHeightDip = 18.0f;
inline constexpr float kIdleQuickHeaderGapDip = 30.0f;
inline constexpr float kIdleQuickHeaderHeightDip = 20.0f;
inline constexpr float kMediaSourceRowTopDip = 12.0f;
inline constexpr float kMediaSourceRowBottomDip = 34.0f;
inline constexpr float kMediaSourceTextLeftDip = 44.0f;
inline constexpr float kMediaSourceTextRightDip = 220.0f;
inline constexpr float kMediaTitleTopDip = 52.0f;
inline constexpr float kMediaTitleBottomDip = 80.0f;
inline constexpr float kMediaArtistTopDip = 84.0f;
inline constexpr float kMediaArtistBottomDip = 106.0f;

enum class IdleQuickTab { QuickStart, TodayTasks };
} // namespace media_popup_detail
