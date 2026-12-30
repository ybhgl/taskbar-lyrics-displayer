#include "ui/settings/sections.h"
#include "ui/settings/section_labels.h"
#include "ui/settings/section_metrics.h"
#include "ui/settings/ai_section.h"
#include "ui/settings/lyric_section.h"
#include "ui/settings/spectrum_section.h"
#include <algorithm>

namespace settings_ui {
namespace {
std::vector<std::wstring> toastPositionOptions() {
    return {L"左上", L"中上", L"右上", L"左下", L"中下", L"右下"};
}
} // namespace

Row& SettingsSections::addRow(int page, int id, ControlKind kind, const wchar_t* text,
                              const wchar_t* hint, float controlW, float height) {
    return RowBuilder(rows[page]).addRow(id, kind, text, hint, controlW, height);
}

Row& SettingsSections::addToggle(int page, int id, const wchar_t* text, bool checked) {
    return RowBuilder(rows[page]).addToggle(id, text, checked);
}

Row& SettingsSections::addRadio(int page, int id, const wchar_t* text, const wchar_t* hint,
                                std::vector<std::wstring> options, int selected, bool enabled,
                                float height) {
    return RowBuilder(rows[page])
        .addRadio(id, text, hint, std::move(options), selected, enabled, height);
}

Row& SettingsSections::addModeGrid(int page, int id, const wchar_t* text, const wchar_t* hint,
                                   std::vector<std::wstring> options,
                                   std::vector<std::wstring> optionHints, int selected,
                                   bool enabled, float height) {
    Row& row = addRow(page, id, ControlKind::ModeGrid, text, hint, 0.0f, height);
    row.options = std::move(options);
    row.optionHints = std::move(optionHints);
    row.selected = selected;
    row.enabled = enabled;
    return row;
}

Row& SettingsSections::addSlider(int page, int id, const wchar_t* text, int value, bool enabled,
                                 const wchar_t* hint, float height) {
    return RowBuilder(rows[page]).addSlider(id, text, value, enabled, hint, height);
}

Row& SettingsSections::addButton(int page, int id, const wchar_t* text, const wchar_t* hint,
                                 const wchar_t* controlText, float height) {
    return RowBuilder(rows[page]).addButton(id, text, hint, controlText, height);
}

Row& SettingsSections::addHeader(int page, const wchar_t* text) {
    return RowBuilder(rows[page]).addHeader(text);
}

void SettingsSections::createDisplayRows() {
    addHeader(0, L"主题");
    addRadio(0, kIdTaskbarTheme, L"任务栏内容主题",
             L"“系统”和“应用”分别跟随 Windows 的系统模式与应用模式。",
             {L"系统", L"应用", L"浅色", L"深色"}, themeModeIndex(state.taskbarThemeMode), true,
             kRowTallH);
    addRadio(0, kIdWindowTheme, L"对话框与悬浮窗主题",
             L"独立于任务栏内容主题。",
             {L"系统", L"应用", L"浅色", L"深色"}, themeModeIndex(state.windowThemeMode), true,
             kRowTallH);
    addHeader(0, L"字体");
    Row& font = addButton(0, kIdPickFont, L"通用字体", kFontSettingNotice, L"选择字体…", kRowTallH);
    font.valueText = state.fontDesc;
    addRadio(0, kIdUiFontSource, L"界面字体来源", L"",
             {L"独立选择", L"跟随通用字体", L"默认"}, static_cast<int>(state.uiFontSource),
             true, kRowH);
    Row& uiFont = addButton(0, kIdPickUiFont, L"界面字体", L"",
                            L"设置字体…", kRowTallH);
    uiFont.valueText = state.uiFontDesc;
    uiFont.enabled = state.uiFontSource == UiFontSource::Independent;
    addHeader(0, L"菜单交互");
    Row& taskbarContextMenu = addRow(
        0, kIdTaskbarContextMenu, ControlKind::Toggle, L"右键显示任务栏歌词菜单",
        L"关闭后仍可从托盘图标打开菜单。", 40.0f, kRowTallH);
    taskbarContextMenu.checked = state.taskbarContextMenu;
    addHeader(0, L"伴听宠物");
    Row& petVisible = addRow(
        0, kIdPetVisible, ControlKind::Toggle, L"显示伴听宠物",
        L"在沉浸和 Dock 模式的任务栏中显示；关闭后不再为宠物预留空间。", 40.0f,
        kRowTallH);
    petVisible.checked = state.petVisible;
    Row& petEmbedded = addRow(
        0, kIdPetEmbeddedVisible, ControlKind::Toggle, L"在内嵌模式显示",
        L"宠物位于内嵌歌词最右侧，只做原地动作；任务栏空间不足时自动隐藏，竖向和小任务栏下不显示。",
        40.0f, kRowTallH);
    petEmbedded.checked = state.petEmbeddedVisible;
    updatePetRowsEnabled();
    addHeader(0, L"开机启动");
    addRadio(0, kIdAutoStartMode, L"开机自启动方式",
             L"管理员权限方式会在登录时静默以管理员身份启动（不弹 UAC），用于完整显示按进程网络流量；切换时可能请求管理员授权。",
             {L"关闭", L"普通权限", L"管理员权限"}, std::clamp(state.autoStartMode, 0, 2), true,
             kRowTallH);
}

void SettingsSections::createMonitorScopeRows() {
    const bool monitorActive = !state.multiMonitorConnected || state.monitorEnabled;
    scopeRows.clear();
    RowBuilder builder(scopeRows);
    Row& taskbarMonitor = builder.addButton(
        kIdTaskbarMonitor, L"当前配置显示器",
        L"展示模式页的设置按此显示器分别保存；其他页面的设置为全部显示器共用，按此显示器的模式判断能否调整。",
        monitorScopeText(state, monitorActive).c_str());
    taskbarMonitor.enabled = state.multiMonitorConnected;
    Row& monitorEnabled = builder.addToggle(kIdMonitorEnabled, L"在此显示器显示", monitorActive);
    monitorEnabled.hint = L"关闭后仅隐藏该显示器，并保留它当前的模式与效果设置。";
    monitorEnabled.enabled =
        state.multiMonitorConnected && (!monitorActive || state.monitorDisableAllowed);
    Row& applyAll = builder.addButton(
        kIdApplyMonitorToAll, L"同步到全部显示器",
        L"将当前显示器的模式、内嵌歌词长度、背景、Dock 位置与资源监视配置应用到全部已连接显示器。",
        L"同步到全部");
    applyAll.enabled = state.multiMonitorConnected;
}

void SettingsSections::createTaskbarModeRows() {
    const bool vertical = state.editingMonitorVertical;
    const bool monitorActive = !state.multiMonitorConnected || state.monitorEnabled;
    addHeader(kTaskbarModePage, L"展示模式");
    addRadio(kTaskbarModePage, kIdTaskbarViewMode, L"任务栏歌词展示模式", nullptr,
             {L"内嵌", L"沉浸", L"Dock 模式", L"悬浮"}, std::clamp(state.taskbarViewMode, 0, 3),
             monitorActive, kRowTallH);
    addRadio(kTaskbarModePage, kIdAppBarEdge, L"Dock 位置", nullptr,
             {L"顶部", L"底部"}, std::clamp(state.appBarEdge, 0, 1),
             monitorActive && state.taskbarViewMode == 2, kRowH);
    addHeader(kTaskbarModePage, L"内嵌模式");
    const bool embeddedActive =
        monitorActive && state.editingMonitorHasTaskbar && state.taskbarViewMode == 0;
    // 自动长度决定长度上限来自可用空白区还是「最大宽度」；百分比滑块始终决定基准长度。
    Row& embeddedAutoWidth = addRow(
        kTaskbarModePage, kIdEmbeddedAutoWidth, ControlKind::Toggle, L"自动长度",
        L"自动跟随任务栏当前可用空白区；关闭后改用下方「最大宽度」限定的长度上限。", 40.0f,
        kRowTallH);
    embeddedAutoWidth.checked = state.embeddedAutoWidth;
    embeddedAutoWidth.enabled = embeddedActive;
    Row& embeddedMaxWidth =
        addSlider(kTaskbarModePage, kIdEmbeddedMaxWidth, L"最大宽度", state.embeddedMaxWidth,
                  embeddedActive && !state.embeddedAutoWidth,
                  L"内容长度上限（DIP）；关闭自动长度后可调，空间不足时仍会自动压缩、换位或隐藏。",
                  kRowTallH);
    embeddedMaxWidth.minValue = kEmbeddedMaxWidthMinimum;
    embeddedMaxWidth.maxValue = kEmbeddedMaxWidthMaximum;
    addSlider(kTaskbarModePage, kIdEmbeddedLength, L"", 0, embeddedActive, L"", kRowTallH);
    updateEmbeddedLengthRow();
    addHeader(kTaskbarModePage, L"悬浮模式");
    const bool floatingActive = monitorActive && state.taskbarViewMode == 3;
    addRadio(kTaskbarModePage, kIdFloatingStyle, L"悬浮样式", nullptr,
             {L"透明歌词条", L"胶囊", L"歌词面板"}, std::clamp(state.floatingStyle, 0, 2),
             floatingActive, kRowH);
    Row& floatingScale =
        addSlider(kTaskbarModePage, kIdFloatingBarScale, L"歌词条缩放", state.floatingBarScale,
                  floatingActive && state.floatingStyle == 0, nullptr, kRowH);
    floatingScale.minValue = kFloatingBarScaleMin;
    floatingScale.maxValue = kFloatingBarScaleMax;
    floatingScale.value =
        std::clamp(state.floatingBarScale, kFloatingBarScaleMin, kFloatingBarScaleMax);
    Row& floatingSecondaryScale = addSlider(
        kTaskbarModePage, kIdFloatingBarSecondaryScale, L"第二行字号",
        state.floatingBarSecondaryScale, floatingActive && state.floatingStyle == 0,
        L"放大翻译、罗马音与双行歌词的第二行，歌词条高度随之增加。", kRowTallH);
    floatingSecondaryScale.minValue = kFloatingBarSecondaryScaleMin;
    floatingSecondaryScale.maxValue = kFloatingBarSecondaryScaleMax;
    floatingSecondaryScale.value =
        std::clamp(state.floatingBarSecondaryScale, kFloatingBarSecondaryScaleMin,
                   kFloatingBarSecondaryScaleMax);
    Row& floatingSecondaryEffects = addRow(
        kTaskbarModePage, kIdFloatingBarSecondaryEffects, ControlKind::Toggle, L"第二行字体效果",
        L"第二行沿用歌词字体颜色与效果中的光晕和描边。", 40.0f, kRowTallH);
    floatingSecondaryEffects.checked = state.floatingBarSecondaryEffects;
    floatingSecondaryEffects.enabled = floatingActive && state.floatingStyle == 0;
    const bool panelActive = floatingActive && state.floatingStyle == 2;
    Row& panelScale = addSlider(kTaskbarModePage, kIdFloatingPanelScale, L"面板缩放",
                                state.floatingPanelScale, panelActive, nullptr, kRowH);
    panelScale.minValue = kFloatingPanelScaleMin;
    panelScale.maxValue = kFloatingPanelScaleMax;
    panelScale.value =
        std::clamp(state.floatingPanelScale, kFloatingPanelScaleMin, kFloatingPanelScaleMax);
    Row& panelLines = addSlider(kTaskbarModePage, kIdFloatingPanelLines, L"显示行数",
                                state.floatingPanelLines, panelActive,
                                L"按含辅助歌词的行高确定面板高度；没有辅助歌词时可显示更多行。",
                                kRowTallH);
    panelLines.minValue = kFloatingPanelLinesMin;
    panelLines.maxValue = kFloatingPanelLinesMax;
    panelLines.value =
        std::clamp(state.floatingPanelLines, kFloatingPanelLinesMin, kFloatingPanelLinesMax);
    panelLines.valueSuffix = L" 行";
    Row& panelControls = addRow(
        kTaskbarModePage, kIdFloatingPanelControls, ControlKind::Toggle, L"显示播放控件",
        L"未锁定时，鼠标停在歌曲信息上改为显示内嵌播放控件；歌词面板不展开媒体卡片。", 40.0f,
        kRowTallH);
    panelControls.checked = state.floatingPanelControls;
    panelControls.enabled = panelActive;
    addRadio(kTaskbarModePage, kIdFloatingPanelArrangement, L"歌词排列",
             L"扇形时各行绕同一圆心展开，播放中像指针一样转动；转动方向跟随歌词对齐。",
             {L"平行", L"扇形"}, std::clamp(state.floatingPanelArrangement, 0, 1), panelActive,
             kRowTallH);
    Row& panelFanCurvature = addSlider(
        kTaskbarModePage, kIdFloatingPanelFanCurvature, L"弯曲程度",
        state.floatingPanelFanCurvature, panelActive && state.floatingPanelArrangement == 1,
        nullptr, kRowH);
    panelFanCurvature.minValue = kFloatingPanelFanCurvatureMin;
    panelFanCurvature.maxValue = kFloatingPanelFanCurvatureMax;
    panelFanCurvature.value = std::clamp(state.floatingPanelFanCurvature,
                                         kFloatingPanelFanCurvatureMin,
                                         kFloatingPanelFanCurvatureMax);
    const bool panelBlurAllowed = panelActive && !minimalModeActive();
    Row& panelDepthBlur = addRow(
        kTaskbarModePage, kIdFloatingPanelDepthBlur, ControlKind::Toggle, L"景深模糊",
        L"远离焦点行的上下歌词随距离递增高斯模糊，突出当前句；极简模式下暂停。", 40.0f, kRowTallH);
    panelDepthBlur.checked = state.floatingPanelDepthBlur;
    panelDepthBlur.enabled = panelBlurAllowed;
    Row& panelDepthBlurStrength = addSlider(
        kTaskbarModePage, kIdFloatingPanelDepthBlurStrength, L"模糊强度",
        state.floatingPanelDepthBlurStrength, panelBlurAllowed && state.floatingPanelDepthBlur,
        nullptr, kRowH);
    panelDepthBlurStrength.minValue = kFloatingPanelDepthBlurMin;
    panelDepthBlurStrength.maxValue = kFloatingPanelDepthBlurMax;
    panelDepthBlurStrength.value = std::clamp(state.floatingPanelDepthBlurStrength,
                                              kFloatingPanelDepthBlurMin,
                                              kFloatingPanelDepthBlurMax);
    // 预设只做一次性套用，不保留选中态；实际角度以下方两个滑块为准。
    addRadio(kTaskbarModePage, kIdFloatingPanelTiltPreset, L"倾斜预设",
             L"一键套用常用角度，可再用下方两个滑块微调。",
             {L"正视", L"左侧斜放", L"右侧斜放", L"仰视", L"俯视"}, -1, panelActive, kRowTallH);
    Row& panelYaw = addSlider(kTaskbarModePage, kIdFloatingPanelYaw, L"左右转向",
                              state.floatingPanelYaw, panelActive,
                              L"正值右侧后退，适合放在屏幕左侧；负值左侧后退。", kRowTallH);
    panelYaw.minValue = -kFloatingPanelTiltMax;
    panelYaw.maxValue = kFloatingPanelTiltMax;
    panelYaw.value =
        std::clamp(state.floatingPanelYaw, -kFloatingPanelTiltMax, kFloatingPanelTiltMax);
    panelYaw.valueSuffix = L"°";
    Row& panelPitch = addSlider(kTaskbarModePage, kIdFloatingPanelPitch, L"上下仰俯",
                                state.floatingPanelPitch, panelActive,
                                L"正值上沿后仰，呈仰视效果；负值下沿后仰，呈俯视效果。",
                                kRowTallH);
    panelPitch.minValue = -kFloatingPanelTiltMax;
    panelPitch.maxValue = kFloatingPanelTiltMax;
    panelPitch.value =
        std::clamp(state.floatingPanelPitch, -kFloatingPanelTiltMax, kFloatingPanelTiltMax);
    panelPitch.valueSuffix = L"°";
    addSlider(kTaskbarModePage, kIdFloatingBackgroundOpacity, L"背景不透明度",
              state.floatingBackgroundOpacity, floatingActive, nullptr, kRowH);
    Row& floatingInvert = addRow(kTaskbarModePage, kIdFloatingInvertBackground,
                                 ControlKind::Toggle, L"背景颜色反转", nullptr, 40.0f, kRowH);
    floatingInvert.checked = state.floatingInvertBackground;
    floatingInvert.enabled = floatingActive;
    addRadio(kTaskbarModePage, kIdFloatingCapsuleOrientation, L"胶囊布局",
             L"竖向胶囊使用竖排歌词，适合放在屏幕两侧。",
             {L"横向", L"竖向"}, state.floatingCapsuleVertical ? 1 : 0,
             floatingActive && state.floatingStyle == 1, kRowTallH);
    Row& floatingAutoHide = addRow(
        kTaskbarModePage, kIdFloatingCapsuleAutoHide, ControlKind::Toggle, L"贴边自动折叠",
        L"胶囊贴住屏幕边缘时，鼠标离开后折叠为一句歌词的灵动岛，悬停时展开。",
        40.0f, kRowTallH);
    floatingAutoHide.checked = state.floatingCapsuleAutoHide;
    floatingAutoHide.enabled = floatingActive && state.floatingStyle == 1;
    Row& floatingTopmost = addRow(kTaskbarModePage, kIdFloatingTopmost, ControlKind::Toggle,
                                  L"窗口置顶", nullptr, 40.0f, kRowH);
    floatingTopmost.checked = state.floatingTopmost;
    floatingTopmost.enabled = floatingActive;
    Row& floatingIgnoreFullscreen = addRow(
        kTaskbarModePage, kIdFloatingIgnoreFullscreen, ControlKind::Toggle,
        L"不受全屏自动切换影响",
        L"全屏自动切换性能模式时，此显示器的悬浮窗口保持不变。", 40.0f, kRowTallH);
    floatingIgnoreFullscreen.checked = state.floatingIgnoreFullscreen;
    floatingIgnoreFullscreen.enabled = floatingActive;
    Row& floatingLocked = addRow(kTaskbarModePage, kIdFloatingLocked, ControlKind::Toggle,
                                 L"锁定悬浮歌词", nullptr, 40.0f, kRowH);
    floatingLocked.checked = state.floatingLocked;
    floatingLocked.enabled = floatingActive;
    addHeader(kTaskbarModePage, L"沉浸模式背景");
    addRadio(kTaskbarModePage, kIdImmersiveBackgroundAdjustment, L"调整方式", nullptr,
             {L"模糊程度", L"不透明度"}, std::clamp(state.immersiveBackgroundAdjustment, 0, 1),
             monitorActive && !vertical && state.editingMonitorHasTaskbar &&
                 state.taskbarViewMode == 1 && state.backgroundBlurSupported,
             kRowH);
    addSlider(kTaskbarModePage, kIdImmersiveBackgroundBlur,
              backgroundAdjustmentLabel(true, state.immersiveBackgroundAdjustment),
              state.immersiveBackgroundBlur,
              monitorActive && !vertical && state.editingMonitorHasTaskbar &&
                  state.taskbarViewMode == 1 && state.backgroundBlurSupported,
              backgroundAdjustmentHint(state.backgroundBlurSupported),
              kRowTallH);
    addHeader(kTaskbarModePage, L"Dock 背景");
    addRadio(kTaskbarModePage, kIdDockBackgroundAdjustment, L"调整方式", nullptr,
             {L"模糊程度", L"不透明度"}, std::clamp(state.dockBackgroundAdjustment, 0, 1),
             monitorActive && state.taskbarViewMode == 2 && state.backgroundBlurSupported, kRowH);
    addSlider(
        kTaskbarModePage, kIdDockBackgroundBlur,
        backgroundAdjustmentLabel(false, state.dockBackgroundAdjustment), state.dockBackgroundBlur,
        monitorActive && state.taskbarViewMode == 2 && state.backgroundBlurSupported,
        backgroundAdjustmentHint(state.backgroundBlurSupported),
        kRowTallH);
}

void SettingsSections::createResourceMonitorRows() {
    const bool vertical = state.editingMonitorVertical;
    const bool minimal = minimalModeActive();
    const bool monitorActive = !state.multiMonitorConnected || state.monitorEnabled;
    addHeader(kResourceMonitorPage, L"资源监视");
    Row& embeddedResources = addRow(
        kResourceMonitorPage, kIdEmbeddedResourceMonitor, ControlKind::Toggle,
        L"内嵌模式显示资源监视",
        L"仅内嵌模式生效。显示顺序可在“显示监控项”菜单中调整，多页可用滚轮切换。",
        40.0f, kRowTallH);
    embeddedResources.checked = state.embeddedResourceMonitor;
    embeddedResources.enabled = monitorActive && state.taskbarViewMode == 0;
    addRadio(kResourceMonitorPage, kIdDockResourcePlacement, L"资源监视位置", nullptr,
             vertical ? std::vector<std::wstring>{L"顶部", L"底部"}
                      : std::vector<std::wstring>{L"左侧", L"右侧"},
             std::clamp(state.dockResourcePlacement, 0, 1),
             monitorActive && state.taskbarViewMode == 0 && state.embeddedResourceMonitor, kRowH);
    Row& resourceMetrics = addButton(
        kResourceMonitorPage, kIdDockResourceMetrics, L"显示监控项", L"", L"选择监控项…",
        kRowTallH);
    resourceMetrics.options = {L"CPU 使用率", L"内存使用率", L"上行速度",
                               L"下行速度",   L"GPU 使用率", L"CPU 频率",
                               L"磁盘使用率", L"电池电量"};
    const bool resourceExtrasEnabled =
        state.taskbarViewMode == 2 ||
        (state.taskbarViewMode == 0 && state.embeddedResourceMonitor);
    addButton(kResourceMonitorPage, kIdResourceHardwareGpu, L"监视的 GPU",
              L"自动优先当前占用最高的 GPU；手动选择后固定监视，缺失时自动回退。", L"自动",
              kRowTallH);
    addButton(kResourceMonitorPage, kIdResourceHardwareNetwork, L"监视的网卡",
              L"自动优先默认出口物理网卡，否则取累计流量最大的物理网卡；缺失时自动回退。",
              L"自动", kRowTallH);
    addButton(kResourceMonitorPage, kIdResourceHardwareDisk, L"监视的磁盘",
              L"自动取全部物理磁盘的平均利用率与读写速度；缺失时自动回退。", L"自动",
              kRowTallH);
    addButton(kResourceMonitorPage, kIdResourceHardwareBattery, L"监视的电池",
              L"可同时勾选电脑电池与已连接的电池外设并调整显示顺序。", L"选择电池…",
              kRowTallH);
    addButton(kResourceMonitorPage, kIdResourceBatteryPoll, L"轮询时间",
              L"按设备设置外设电量轮询间隔（0 秒表示不轮询，默认为 1 分钟）；轮询时连续两次无结果或明确离线即隐藏，断联复查最快 15 秒；不轮询时仅在检测到设备输入后查询显示，无数据 60 秒后隐藏。",
              L"点击设置", kRowTallH);
    Row& publicNetworkProbe = addRow(
        kResourceMonitorPage, kIdResourcePublicNetworkProbe, ControlKind::Toggle,
        L"公网 IP 与延迟探测",
        L"开启后访问公共 IP 查询服务并探测公网延迟；默认关闭，关闭时不产生任何对外请求。",
        40.0f, kRowTallH);
    publicNetworkProbe.checked = state.resourcePublicNetworkProbe;
    Row& dockResourceSmallFont =
        addRow(kResourceMonitorPage, kIdDockResourceSmallFont, ControlKind::Toggle, L"紧凑显示",
               L"缩小资源监视字号，收紧双行布局的行距。", 40.0f, kRowTallH);
    dockResourceSmallFont.checked = state.dockResourceSmallFont;
    addRadio(kResourceMonitorPage, kIdDockResourceLabelStyle, L"监控标签",
             L"选择显示文字或图标；隐藏时仅显示数值，翻页或悬停时短暂提示名称。",
             {L"文字", L"图标", L"隐藏"}, std::clamp(state.dockResourceLabelStyle, 0, 2),
             resourceExtrasEnabled, kRowTallH);

    addHeader(kResourceMonitorPage, L"低电量提醒");
    Row& batteryAlert = addRow(
        kResourceMonitorPage, kIdBatteryAlert, ControlKind::Toggle, L"低电量提醒",
        L"在所选显示器短暂显示设备名称和电量，不响应鼠标；充电中的设备不提醒，每个设备每次运行只提醒一次。",
        40.0f, kRowTallH);
    batteryAlert.checked = minimal ? false : state.batteryAlertEnabled;
    batteryAlert.enabled = !minimal;
    Row& batteryAlertDevices = addButton(
        kResourceMonitorPage, kIdBatteryAlertDevices, L"提醒设备与阈值",
        L"为电脑电池与已连接的电池外设分别设置是否提醒及触发阈值；断开的设备会保留设置，重新连接后沿用。",
        L"设置…", kRowTallH);
    batteryAlertDevices.controlText =
        state.batteryAlertSummary.empty() ? L"设置…" : state.batteryAlertSummary;
    batteryAlertDevices.enabled = !minimal && state.batteryAlertEnabled;
    Row& batteryAlertDuration = addSlider(kResourceMonitorPage, kIdBatteryAlertDuration,
                                          L"低电量提醒显示时长", state.batteryAlertDurationSec,
                                          !minimal && state.batteryAlertEnabled);
    batteryAlertDuration.minValue = 1;
    batteryAlertDuration.maxValue = 10;
    batteryAlertDuration.valueSuffix = L" 秒";
    Row& batteryAlertSkipFullscreen =
        addToggle(kResourceMonitorPage, kIdBatteryAlertSkipFullscreen,
                  L"全屏应用时关闭弹窗", state.batteryAlertSkipFullscreen);
    batteryAlertSkipFullscreen.enabled = !minimal && state.batteryAlertEnabled;
    addHeader(kResourceMonitorPage, L"弹出位置");
    addRadio(kResourceMonitorPage, kIdBatteryAlertMonitor, L"显示器选择",
             L"弹窗出现时确定，之后不随鼠标移动。", {L"主显示器", L"当前鼠标所在显示器"},
             state.batteryAlertFollowMouseMonitor ? 1 : 0, !minimal && state.batteryAlertEnabled,
             kRowTallH);
    addRadio(kResourceMonitorPage, kIdBatteryAlertPosition, L"低电量提醒位置", nullptr,
             toastPositionOptions(), std::clamp(state.batteryAlertPosition, 0, 5),
             !minimal && state.batteryAlertEnabled, kSongToastPositionRowH);
    addHeader(kResourceMonitorPage, L"效果预览");
    Row& batteryAlertPreview = addButton(
        kResourceMonitorPage, kIdBatteryAlertPreview, L"预览低电量提醒",
        L"按现有设置预览提醒弹窗，使用当前电池或示例设备。", L"预览弹窗", kRowTallH);
    batteryAlertPreview.enabled = !minimal && state.batteryAlertEnabled;
    resourceMetrics.enabled = resourceExtrasEnabled;
    if (auto* row = findRow(kIdDockResourceSmallFont))
        row->enabled = resourceExtrasEnabled;
}

void SettingsSections::createIdleRows() {
    const bool vertical = state.editingMonitorLayoutVertical;
    addHeader(kIdlePage, L"空闲内容");
    Row& idleText = addRow(kIdlePage, kIdIdleTextEnabled, ControlKind::Toggle, L"显示空闲文字",
                           L"控制每日一言或欢迎语，不影响其他空闲内容。",
                           40.0f, kRowTallH);
    idleText.checked = state.idleTextEnabled;
    addRadio(kIdlePage, kIdIdleQuote, L"空闲文字类型", nullptr,
             {L"每日一言", L"欢迎语"}, idleTextMode(), state.idleTextEnabled, kRowH);
    addButton(
        kIdlePage, kIdIdleCustomWelcome, L"自定义欢迎语",
        L"最多 20 个字符；留空则按时间和日期生成默认欢迎语。",
        L"编辑…", kRowTallH);
    const wchar_t* quoteSourceHint = idleQuoteSourceHint(state.idleQuoteSource);
    addRadio(kIdlePage, kIdIdleQuoteSource, L"每日一言来源", quoteSourceHint,
             {L"一言", L"今日诗词", L"网易云热评"}, state.idleQuoteSource,
             state.idleTextEnabled && idleTextMode() == 0, *quoteSourceHint ? kRowTallH : kRowH);
    addRadio(kIdlePage, kIdIdleQuoteRefreshInterval, L"每日一言更新频率", nullptr,
             {L"每天", L"每 12 小时", L"每小时"}, state.idleQuoteRefreshInterval,
             state.idleTextEnabled && idleTextMode() == 0, kRowTallH);
    addRadio(kIdlePage, kIdIdleQuoteAlignment, L"每日一言字体对齐方式",
             L"不影响歌词对齐；悬浮歌词面板中跟随歌词对齐，透明歌词条中固定居中。",
             {L"左对齐", L"居中", L"右对齐"}, vertical ? 0 : state.idleQuoteAlignment,
             state.idleTextEnabled && idleTextMode() == 0 && !vertical, kRowTallH);
    addHeader(kIdlePage, L"快捷启动");
    Row& quickStart = addRow(kIdlePage, kIdQuickStartEnabled, ControlKind::Toggle, L"启用快捷启动",
                             L"在空闲卡片和 Dock 中显示下方应用的启动入口。",
                             40.0f, kRowTallH);
    quickStart.checked = state.quickStartEnabled;
    Row& idleApps = addRow(
        kIdlePage, kIdIdleApps, ControlKind::AppList, L"可打开的应用",
        L"拖动调整顺序，最多添加 10 个应用。",
        0.0f,
        kIdleAppsBaseH +
            static_cast<float>(std::max<size_t>(1, state.idleApps.size())) * kIdleAppItemH);
    idleApps.checked = state.idleAppNamesVisible;
    idleApps.height = idleApps.minHeight;
    idleApps.enabled = state.quickStartEnabled;
    Row& resourceLaunch = addRow(
        kIdlePage, kIdResourceDoubleClickLaunch, ControlKind::Toggle, L"双击启动应用",
        L"双击资源监视区域可快捷启动指定应用。", 40.0f, kRowTallH);
    resourceLaunch.checked = state.resourceDoubleClickLaunch;
    resourceLaunch.enabled = state.resourceMonitorActive;
    Row& resourceLaunchApp = addButton(
        kIdlePage, kIdResourceLaunchApp, L"启动的应用",
        L"选择双击资源监视区域时要启动的程序（.exe）。",
        state.resourceLaunchAppName.empty() ? L"选择…" : state.resourceLaunchAppName.c_str(),
        kRowTallH);
    resourceLaunchApp.enabled = state.resourceMonitorActive && state.resourceDoubleClickLaunch;
    updateIdleRowsEnabled();
    addHeader(kIdlePage, L"滴答清单");
    Row& tickTickEnabled =
        addRow(kIdlePage, kIdTickTickEnabled, ControlKind::Toggle, L"启用滴答清单",
               L"开启后自动同步今日任务，并提供独立的今日任务入口。", 40.0f, kRowTallH);
    tickTickEnabled.checked = state.tickTickEnabled;
    addButton(kIdlePage, kIdTickTickApiToken, L"API 口令",
              L"在滴答清单网页版「设置 → 账号与安全 → API 口令」中创建。",
              state.tickTickApiTokenConfigured ? L"已配置" : L"编辑…", kRowTallH);
    addButton(kIdlePage, kIdTickTickConnect, L"连接滴答清单",
              L"验证 API 口令并读取今天的未完成任务。",
              state.tickTickConnected ? L"重新连接" : L"连接…", kRowTallH);
    addButton(kIdlePage, kIdTickTickRefresh, L"同步今日任务",
              L"立即读取今天的未完成任务。",
              state.tickTickSyncing ? L"同步中…" : L"立即同步", kRowH);
    addButton(kIdlePage, kIdTickTickDisconnect, L"断开连接", L"删除本机保存的滴答清单 API 口令。",
              L"断开", kRowH);
    updateTickTickRows();
}

// 封面、歌曲信息与任务栏内容背景均为全局配置，可用态按当前配置显示器的模式推导。
void SettingsSections::createCoverBackgroundRows() {
    const bool minimal = minimalModeActive();
    addHeader(kCoverBackgroundPage, L"歌曲信息与封面");
    addToggle(kCoverBackgroundPage, kIdSongInfo, L"显示歌曲信息", state.songInfoVisible);
    addRadio(kCoverBackgroundPage, kIdSongInfoContent, L"歌曲信息内容", nullptr,
             {L"仅歌名", L"歌名与歌手", L"歌名、歌手与专辑"},
             std::clamp(state.songInfoContent, 0, 2), true, kRowTallH);
    addRadio(kCoverBackgroundPage, kIdSongInfoPosition, L"歌曲信息位置",
             L"「歌词区域显示」在横向任务栏中位于歌词上方，竖向任务栏中为歌词旁的一列；此时暂不"
             L"显示双行歌词、翻译、罗马音与星尘跟唱，小任务栏或宽度不足时按独立区域显示。",
             {L"独立区域显示", L"歌词区域显示"}, std::clamp(state.songInfoPosition, 0, 1), true,
             kRowTallH);
    addRadio(kCoverBackgroundPage, kIdSongInfoAlignment, L"歌曲信息对齐", nullptr,
             {L"跟随歌词", L"左对齐", L"居中", L"右对齐"},
             std::clamp(state.songInfoAlignment, 0, 3), true, kRowTallH);
    Row& albumCover = addRow(kCoverBackgroundPage, kIdAlbumCover, ControlKind::Toggle,
                             L"显示专辑封面",
                             L"点击专辑封面可以打开当前音乐播放器；播放器最小化到托盘后无法唤醒时，"
                             L"可在「自定义打开方式」中改为运行指定程序。",
                             40.0f, kRowTallH);
    albumCover.checked = state.albumCoverVisible;
    albumCover.hintLinkId = kIdPlayerOpenRules;
    albumCover.hintLinkText = L"自定义打开方式";
    addToggle(kCoverBackgroundPage, kIdPlatformIcon, L"显示平台图标", state.platformIconVisible);
    addRadio(kCoverBackgroundPage, kIdCoverEffect, L"专辑封面效果", nullptr,
             {L"默认", L"黑胶唱片", L"呼吸光晕", L"叠放卡片", L"进度环"},
             minimal ? 0 : static_cast<int>(state.coverEffect), true, kCoverEffectRowH);
    addHeader(kCoverBackgroundPage, L"暂停时隐藏");
    Row& pauseHideLyrics = addRow(
        kCoverBackgroundPage, kIdPauseHideLyrics, ControlKind::Toggle, L"暂停时隐藏歌词",
        L"歌词与频谱一并隐藏，窗口按剩余内容收窄；封面和歌曲信息也不显示时改为音乐图标，"
        L"内嵌控件为悬浮显示时，鼠标停在窗口上展开播放控件。",
        40.0f, kRowTallH);
    pauseHideLyrics.checked = state.pauseHideLyrics;
    addToggle(kCoverBackgroundPage, kIdPauseHideCover, L"暂停时隐藏专辑封面",
              state.pauseHideCover);
    addToggle(kCoverBackgroundPage, kIdPauseHideSongInfo, L"暂停时隐藏歌曲信息",
              state.pauseHideSongInfo);
    addHeader(kCoverBackgroundPage, L"背景效果");
    Row& progressBackground = addRow(
        kCoverBackgroundPage, kIdProgressBackground, ControlKind::Toggle, L"播放进度背景",
        L"按播放进度填充专辑主题色，与频谱背景波浪互斥。", 40.0f, kRowTallH);
    progressBackground.checked = minimal ? false : state.progressBackground;
    addSlider(kCoverBackgroundPage, kIdProgressBackgroundOpacity, L"进度背景不透明度",
              state.progressBackgroundOpacity, true);
    addRadio(
        kCoverBackgroundPage, kIdTaskbarBackground, L"任务栏内容背景",
        L"封面模糊铺满专辑封面，纯色跟随任务栏深浅色，动态凝光由专辑色渐变流动。",
        {L"无", L"封面模糊", L"纯色", L"动态凝光"}, minimal ? 0 : state.taskbarBackground, true,
        kRowTallH);
    addSlider(kCoverBackgroundPage, kIdCoverBackgroundOpacity, L"封面背景不透明度",
              state.coverBackgroundOpacity, true);
    addRadio(
        kCoverBackgroundPage, kIdIdleQuoteBackground, L"任务栏内容动态背景",
        L"作用范围在下方设置；悬浮卡片不使用，极简模式下暂停。",
        {L"无", L"落叶", L"闪烁星星", L"二进制", L"流光粒子"}, state.idleQuoteBackground, true,
        kIdleQuoteBackgroundRowH);
    addModeGrid(
        kCoverBackgroundPage, kIdIdleQuoteBackgroundScope, L"动态背景作用范围", L"",
        {L"都不启用", L"仅待机内容启用", L"仅歌词启用", L"都启用"},
        {L"不显示动态背景", L"每日一言和资源监视区域", L"封面、歌曲信息、歌词和频谱区域", L"整个任务栏内容区域"},
        state.idleQuoteBackgroundScope, true, kModeGridMinH);
}

void SettingsSections::createMediaControlRows() {
    const bool minimal = minimalModeActive();
    const bool forcedHoverByMinimal = minimal && state.hoverControlStyle == 1;
    addHeader(kMediaPopupPage, L"播放控件");
    addToggle(kMediaPopupPage, kIdHoverControls, L"显示播放控件", state.hoverControls);
    addRadio(
        kMediaPopupPage, kIdHoverControlStyle, L"控件样式",
        L"媒体卡片的展开方式在「悬浮卡片」页设置；播放模式按钮仅在支持的播放器中显示。",
        {L"内嵌控件", L"媒体卡片"}, minimal ? 0 : state.hoverControlStyle,
        state.hoverControls && !minimal, kHoverControlStyleRowH);
    addRadio(
        kMediaPopupPage, kIdInlineControlDisplayMode, L"内嵌显示方式", nullptr,
        {L"悬浮显示", L"常驻显示"},
        (state.verticalTaskbar || forcedHoverByMinimal)
            ? 0
            : std::clamp(state.inlineControlDisplayMode, 0, 1),
        state.hoverControls && !state.verticalTaskbar && state.hoverControlStyle == 0 &&
            !forcedHoverByMinimal,
        kRowTallH);
    Row& lyricPanel = addRow(
        kMediaPopupPage, kIdFloatingCardLyricPanel, ControlKind::Toggle, L"媒体卡片歌词面板",
        L"在播放按钮左侧显示歌词按钮，点击展开歌词列表；播放器支持跳转进度时，点击歌词可跳到该句。",
        40.0f, kRowTallH);
    lyricPanel.checked = state.floatingCardLyricPanel;
    lyricPanel.enabled = state.editingMonitorHoverControlsEditable && !minimal &&
                         state.hoverControls && state.hoverControlStyle == 1;
    addHeader(kMediaPopupPage, L"音量");
    Row& showOtherAppVolumes = addRow(
        kMediaPopupPage, kIdShowOtherAppVolumes, ControlKind::Toggle, L"音量控制显示其他应用",
        L"在内嵌控件的音量浮窗和媒体卡片中，同时调节其他正在播放的应用；不含系统主音量与系统声音。",
        40.0f, kRowTallH);
    showOtherAppVolumes.checked = state.showOtherAppVolumes;
}

void SettingsSections::createPlayerRows() {
    addHeader(kPlayerPage, L"播放来源");
    addRow(kPlayerPage, kIdPlaybackPriority, ControlKind::AppList, L"播放器优先顺序",
           L"使用「自定义顺序」时，优先选择排名靠前且正在播放的播放器。",
           0.0f, kIdleAppsBaseH +
                     static_cast<float>(std::max<size_t>(1, state.playbackPriorities.size())) * kIdleAppItemH);

    addHeader(kPlayerPage, L"通用识别");
    Row& genericSmtc = addRow(
        kPlayerPage, kIdGenericSmtcEnabled, ControlKind::Toggle, L"通用 SMTC 识别",
        L"识别浏览器等支持系统媒体控制（SMTC）的应用；关闭后只识别已适配的播放器。",
        40.0f, kRowTallH);
    genericSmtc.checked = state.genericSmtcEnabled;
    addRadio(kPlayerPage, kIdGenericSmtcFilterMode, L"识别范围", nullptr,
             {L"全部应用", L"仅白名单", L"排除黑名单"},
             std::clamp(state.genericSmtcFilterMode, 0, 2), state.genericSmtcEnabled, kRowH);
    const int mode = std::clamp(state.genericSmtcFilterMode, 0, 2);
    const wchar_t* listTitle = mode == 1   ? L"白名单应用"
                               : mode == 2 ? L"黑名单应用"
                                           : L"规则应用列表";
    const wchar_t* listHint =
        mode == 1
            ? L"仅识别列表中的通用 SMTC 应用。"
        : mode == 2
            ? L"忽略列表中的应用，其余应用正常识别。"
            : L"选择「仅白名单」或「排除黑名单」后可编辑。";
    const size_t visibleCount = mode == 0 ? 0 : state.genericSmtcRules.size();
    Row& genericApps = addRow(
        kPlayerPage, kIdGenericSmtcApps, ControlKind::AppList, listTitle, listHint, 0.0f,
        kIdleAppsBaseH + static_cast<float>(std::max<size_t>(1, visibleCount)) * kIdleAppItemH);
    genericApps.height = genericApps.minHeight;
    genericApps.enabled = state.genericSmtcEnabled && mode != 0;

    addHeader(kPlayerPage, L"打开播放器");
    Row& openRules = addRow(
        kPlayerPage, kIdPlayerOpenRules, ControlKind::AppList, L"自定义打开方式",
        L"点击专辑封面时改为运行指定程序，适用于最小化到托盘后无法直接唤醒的播放器。", 0.0f,
        kIdleAppsBaseH +
            static_cast<float>(std::max<size_t>(1, state.playerOpenRules.size())) * kIdleAppItemH);
    openRules.height = openRules.minHeight;

    addHeader(kPlayerPage, L"插件");
    addRow(kPlayerPage, kIdPlugins, ControlKind::AppList, L"播放器插件",
           L"为缺少播放信息的播放器补充数据；插件随本软件附带，安装后才会运行。", 0.0f,
           kRowTallH);
    updatePluginRows();
}

void SettingsSections::createFloatingCardRows() {
    const bool minimal = minimalModeActive();
    addHeader(kFloatingCardPage, L"行为");
    addRadio(
        kFloatingCardPage, kIdFloatingCardTrigger, L"悬浮卡片展开方式", nullptr,
        {L"悬浮展开", L"点击展开"}, state.floatingCardTrigger, !minimal, kRowTallH);
    addHeader(kFloatingCardPage, L"背景");
    addRadio(kFloatingCardPage, kIdFloatingCardBackground, L"悬浮卡片背景",
             L"媒体卡片、每日一言、快捷启动卡片、资源浮窗、切歌弹窗与低电量提醒弹窗共用；"
             L"Mica 更接近纯色，Mica Alt 更通透；亚克力实时模糊后方，动态凝光由专辑色渐变流动。",
             {L"纯色", L"Mica", L"Mica Alt", L"亚克力", L"动态凝光"},
             state.floatingCardBackground, !minimal, kRowTallH);
    Row& floatingCardBackgroundColor =
        addButton(kFloatingCardPage, kIdFloatingCardBackgroundColor, L"悬浮卡片背景颜色",
                  L"纯色卡片使用的背景颜色。",
                  colorText(state.floatingCardBackgroundColor).c_str(), kRowTallH);
    floatingCardBackgroundColor.enabled =
        !minimal && state.floatingCardBackground == static_cast<int>(MediaPopupBackground::Solid);
    Row& floatingCardFollowAlbum = addRow(
        kFloatingCardPage, kIdFloatingCardFollowAlbum, ControlKind::Toggle,
        L"纯色背景颜色跟随专辑", L"播放时使用专辑主色，无播放时使用上方颜色。", 40.0f,
        kRowTallH);
    floatingCardFollowAlbum.checked = state.floatingCardFollowAlbum;
    addHeader(kFloatingCardPage, L"文字");
    Row& floatingCardAutoTextContrast = addRow(
        kFloatingCardPage, kIdFloatingCardAutoTextContrast, ControlKind::Toggle,
        L"卡片字体颜色动态变化",
        L"根据卡片背景明暗自动切换黑白文字，作用于所有卡片背景。",
        40.0f, kRowTallH);
    floatingCardAutoTextContrast.checked = state.floatingCardAutoTextContrast;
    updateFloatingCardRowsEnabled();
}

void SettingsSections::createSongToastRows() {
    const bool minimal = minimalModeActive();
    // 极简模式不播放切歌动画；悬浮窗口本身没有切歌动画，仅媒体卡片播放。
    const bool transitionAvailable = !minimal && state.editingMonitorSongTransitionAvailable;
    addHeader(kSongToastPage, L"内容动画");
    Row& songTransition = addRow(
        kSongToastPage, kIdSongTransitionEnabled, ControlKind::Toggle, L"切歌动画",
        L"切歌时在任务栏和媒体卡片中播放内容过渡动画。", 40.0f, kRowTallH);
    songTransition.checked = state.songTransitionEnabled;
    songTransition.enabled = transitionAvailable;
    addRadio(kSongToastPage, kIdSongTransitionStyle, L"切歌动画样式",
             L"淡化、擦除和翻转由上一首画面过渡到新内容；翻转只作用于专辑封面，其余内容淡化。",
             {L"滑入", L"缩放", L"淡化", L"擦除", L"翻转"},
             std::clamp(state.songTransitionStyle, 0, 4),
             transitionAvailable && state.songTransitionEnabled, kRowTallH);
    addHeader(kSongToastPage, L"切歌弹窗");
    Row& songToast =
        addRow(kSongToastPage, kIdSongToast, ControlKind::Toggle, L"切歌时弹出歌曲信息",
               L"在所选显示器短暂显示封面、标题和艺术家，附带底边倒计时。",
               40.0f, kRowTallH);
    songToast.checked = minimal ? false : state.songToastEnabled;
    songToast.enabled = !minimal;
    Row& songToastDuration =
        addSlider(kSongToastPage, kIdSongToastDuration, L"切歌弹窗显示时长",
                  state.songToastDurationSec, !minimal && state.songToastEnabled);
    songToastDuration.minValue = 1;
    songToastDuration.maxValue = 10;
    songToastDuration.valueSuffix = L" 秒";
    Row& songToastSkipFullscreen = addToggle(kSongToastPage, kIdSongToastSkipFullscreen,
                                             L"全屏应用时关闭弹窗", state.songToastSkipFullscreen);
    songToastSkipFullscreen.enabled = !minimal && state.songToastEnabled;
    Row& songToastInteractive = addRow(
        kSongToastPage, kIdSongToastInteractive, ControlKind::Toggle,
        L"允许悬停交互与切歌控制",
        L"关闭时保持鼠标穿透；开启后悬停暂停倒计时，并在右侧显示上一首、播放/暂停与下一首按钮。",
        40.0f, kRowTallH);
    songToastInteractive.checked = state.songToastInteractive;
    songToastInteractive.enabled = !minimal && state.songToastEnabled;
    addHeader(kSongToastPage, L"弹出位置");
    addRadio(kSongToastPage, kIdSongToastMonitor, L"显示器选择",
             L"弹窗出现时确定，之后不随鼠标移动。", {L"主显示器", L"当前鼠标所在显示器"},
             state.songToastFollowMouseMonitor ? 1 : 0, !minimal && state.songToastEnabled,
             kRowTallH);
    addRadio(kSongToastPage, kIdSongToastPosition, L"切歌弹窗位置", nullptr,
             toastPositionOptions(), std::clamp(state.songToastPosition, 0, 5),
             !minimal && state.songToastEnabled, kSongToastPositionRowH);
    addHeader(kSongToastPage, L"效果预览");
    Row& songToastPreview =
        addButton(kSongToastPage, kIdSongToastPreview, L"预览切歌弹窗",
                  L"用当前歌曲按现有设置预览，需要开启弹窗且正在播放。",
                  L"预览弹窗", kRowTallH);
    songToastPreview.enabled =
        !minimal && state.songToastEnabled && state.songToastPreviewAvailable;
}

void SettingsSections::createPerformanceRows() {
    addHeader(kPerformancePage, L"渲染与资源占用");
    addRadio(kPerformancePage, kIdFrameRate, L"动画帧率",
             L"高刷新率跟随显示器；低渲染模式固定约 30 FPS。",
             {L"30 Hz", L"60 Hz", L"高刷新率"}, std::clamp(state.frameRate, 0, 2),
             state.renderMode != static_cast<int>(RenderMode::Low) &&
                 state.renderMode != static_cast<int>(RenderMode::Stopped), kRowTallH);
    Row& softwareRender = addRow(
        kPerformancePage, kIdSoftwareRender, ControlKind::Toggle, L"省内存渲染",
        L"改用软件光栅绘制，常驻内存更低。开启频谱特效或高刷新率时会明显增加 CPU 占用，"
        L"建议仅在关闭特效或内存吃紧时开启。",
        40.0f, kRowTallH);
    softwareRender.checked = state.softwareRenderEnabled;
    addModeGrid(kPerformancePage, kIdRenderMode, L"性能模式",
                L"仅本次运行有效，重启后恢复正常模式。",
                {L"正常", L"低渲染", L"完全停止", L"极简"},
                {L"完整视觉效果", L"降低帧率，节省 GPU", L"停止渲染，保留监听",
                 L"横向歌词，关闭逐字与转场"},
                std::clamp(state.renderMode, 0, kRenderModeMinimal), true, kModeGridMinH);
    addHeader(kPerformancePage, L"全屏应用");
    Row& fullscreenMode = addRow(
        kPerformancePage, kIdFullscreenRenderModeEnabled, ControlKind::Toggle,
        L"全屏应用时自动切换模式",
        L"有全屏应用时切换到指定模式，退出全屏后恢复。", 40.0f, kRowTallH);
    fullscreenMode.checked = state.fullscreenRenderModeEnabled;
    Row& fullscreenMonitor = addButton(
        kPerformancePage, kIdFullscreenRenderModeMonitor, L"目标显示器",
        L"选择全部显示器时，任一显示器全屏都会切换。",
        state.fullscreenRenderModeMonitorLabel.c_str(), kRowTallH);
    fullscreenMonitor.enabled = state.fullscreenRenderModeEnabled;
    addRadio(kPerformancePage, kIdFullscreenRenderMode, L"全屏时目标模式", nullptr,
             {L"低渲染", L"完全停止", L"极简"}, std::clamp(state.fullscreenRenderMode, 0, 2),
             state.fullscreenRenderModeEnabled, kRowH);
    addHeader(kPerformancePage, L"存储");
    addRadio(kPerformancePage, kIdMediaCacheLimit, L"媒体缓存上限",
             L"在线歌词与专辑封面按最近使用自动淘汰，总上限按比例分配给封面与歌词。",
             {L"50 MB", L"100 MB", L"200 MB", L"500 MB", L"不限制"},
             mediaCacheLimitOptionIndex(state.mediaCacheLimitMb), true, kRowTallH);
    addRadio(kPerformancePage, kIdAiCacheLimit, L"AI 缓存上限",
             L"翻译、彩蛋、宠物与识别等 AI 缓存按最近使用自动淘汰，并限制单类小文件总数。",
             {L"20 MB", L"50 MB", L"100 MB", L"200 MB", L"不限制"},
             aiCacheLimitOptionIndex(state.aiCacheLimitMb), true, kRowTallH);
    addButton(kPerformancePage, kIdCacheCleanup, L"一键清理缓存", L"", L"一键清理", kRowTallH);
    addRow(kPerformancePage, kIdCacheList, ControlKind::AppList, L"分类缓存管理",
           L"按类别查看占用并单独清理，当前正在显示的歌词、封面与空闲内容不受影响。", 0.0f,
           kRowTallH);
    updateCacheCleanupRow();
}

void SettingsSections::create() {
    createDisplayRows();
    createMonitorScopeRows();
    createTaskbarModeRows();
    createResourceMonitorRows();
    createIdleRows();
    createCoverBackgroundRows();
    createMediaControlRows();
    createPlayerRows();
    createFloatingCardRows();
    createSongToastRows();
    createPerformanceRows();
    rows[kSpectrumPage] = settings_ui::createSpectrumRows(state);
    rows[kLyricsPage] = settings_ui::createLyricRows(state);
    rows[kAiPage] = settings_ui::createAiRows(state);
    // 子设置须紧跟其父项或同组的其他子设置，绘制时据此省略父子之间的分隔线。
    for (const int id : {kIdPickUiFont, kIdPetEmbeddedVisible, kIdSongInfoContent,
                         kIdSongInfoPosition, kIdSongInfoAlignment, kIdPlatformIcon, kIdCoverEffect,
                         kIdProgressBackgroundOpacity, kIdCoverBackgroundOpacity,
                         kIdIdleQuoteBackgroundScope, kIdAppBarEdge, kIdFloatingBarScale,
                         kIdFloatingBarSecondaryScale, kIdFloatingBarSecondaryEffects,
                         kIdFloatingPanelScale, kIdFloatingPanelLines,
                         kIdFloatingPanelControls,
                         kIdFloatingPanelArrangement, kIdFloatingPanelFanCurvature,
                         kIdFloatingPanelDepthBlur, kIdFloatingPanelDepthBlurStrength,
                         kIdFloatingPanelTiltPreset, kIdFloatingPanelYaw, kIdFloatingPanelPitch,
                         kIdDockResourcePlacement, kIdBatteryAlertDevices, kIdBatteryAlertDuration,
                         kIdBatteryAlertSkipFullscreen, kIdIdleQuote, kIdIdleCustomWelcome,
                         kIdIdleQuoteSource, kIdIdleQuoteRefreshInterval, kIdIdleQuoteAlignment,
                         kIdHoverControlStyle, kIdInlineControlDisplayMode,
                         kIdFloatingCardLyricPanel,
                         kIdGenericSmtcFilterMode, kIdFloatingCardBackgroundColor,
                         kIdFloatingCardFollowAlbum, kIdSongToastDuration,
                         kIdSongToastSkipFullscreen, kIdSongToastInteractive,
                         kIdFullscreenRenderModeMonitor,
                         kIdFullscreenRenderMode, kIdSpectrumColor, kIdSpectrumOpacity,
                         kIdInterludeIndicatorStyle,
                         kIdSecondaryType, kIdCustomLocalLyricsPath, kIdCustomLocalLyricsScope,
                         kIdQqLocalLyricsPath}) {
        if (auto* row = findRow(id))
            row->nested = true;
    }
    updateCoverBackgroundRowsEnabled();
    updateCompactLyricRows();
    updateImmersiveRowsEnabled();
}

} // namespace settings_ui
