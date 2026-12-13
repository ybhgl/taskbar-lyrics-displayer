#include "ui/settings/spectrum_section.h"
#include "ui/settings/ids.h"
#include <algorithm>

namespace settings_ui {
namespace {
constexpr float kSpectrumStyleRowH = 252.0f;

// 频谱配置是全局的，可用性按设置窗口当前配置的显示器判断；多显示器时提示该显示器的状态。
// 低渲染模式不显示频谱，同样只置灰并保留配置。
std::wstring spectrumHostHint(const SettingsState& s) {
    if (s.renderMode == static_cast<int>(RenderMode::Low))
        return L"低渲染模式下不显示频谱，配置已保留。";
    if (!s.multiMonitorConnected)
        return s.spectrumHostAvailable
                   ? std::wstring{}
                   : L"悬浮模式不显示频谱，配置已保留。";
    if (s.spectrumHostAvailable)
        return L"正在配置 " + s.taskbarMonitorLabel + L"，悬浮模式的显示器不显示频谱。";
    return s.taskbarMonitorLabel + L" 为悬浮模式，不显示频谱；可在标题右侧切换显示器。";
}
} // namespace
std::vector<Row> createSpectrumRows(const SettingsState& state) {
    std::vector<Row> rows;
    RowBuilder builder(rows);
    const bool editingVerticalNonAppBar =
        state.editingMonitorVertical &&
        state.taskbarViewMode != static_cast<int>(TaskbarViewMode::AppBar);
    const bool vertical = editingVerticalNonAppBar && state.spectrumHostAvailable;
    const bool minimal = state.renderMode == kRenderModeMinimal;
    const bool spectrumEnabled = !minimal && !vertical;
    builder.addHeader(L"配色");
    Row& spectrum =
        builder.addToggle(kIdSpectrum, L"频谱", spectrumEnabled ? state.spectrumOn : false);
    spectrum.enabled = spectrumEnabled;
    builder.addRadio(
        kIdSpectrumColorMode, L"频谱颜色",
        L"",
        {L"跟随已播放色", L"跟随专辑主题色", L"自定义颜色"},
        state.spectrumCustomColor   ? 2
        : state.spectrumFollowAlbum ? 1
                                    : 0,
        state.spectrumOn && spectrumEnabled, kRowH);
    Row& spectrumColor =
        builder.addButton(kIdSpectrumColor, L"自定义频谱颜色", L"",
                          colorText(state.spectrumColor).c_str(), kRowH);
    spectrumColor.enabled = state.spectrumOn && state.spectrumCustomColor && spectrumEnabled;
    builder.addHeader(L"频谱样式");
    builder.addRadio(kIdSpectrumStyle, L"选择样式", nullptr,
                     {L"默认", L"柱状图", L"梦幻波浪", L"分段电平", L"底缘频谱带"},
                     vertical ? 0 : state.spectrumStyle, state.spectrumOn && spectrumEnabled,
                     kSpectrumStyleRowH);
    builder.addHeader(L"频谱特效");
    const wchar_t* effectNames[kSpectrumEffectCount] = {L"柔光辉晕", L"衰减残影", L"峰值散粒",
                                                        L"流动光泽"};
    for (int i = 0; i < kSpectrumEffectCount; ++i) {
        Row& effect = builder.addToggle(
            kIdSpectrumEffectFirst + i, effectNames[i],
            (state.spectrumEffects & spectrumEffectBit(kSpectrumEffects[i])) != 0);
        effect.enabled = state.spectrumOn && spectrumEnabled;
    }
    Row& spectrumGradient = builder.addToggle(kIdSpectrumGradient, L"频谱渐变色",
                                              spectrumEnabled ? state.spectrumGradient : false);
    spectrumGradient.enabled = state.spectrumOn && spectrumEnabled;
    Row& spectrumBackground =
        builder.addRow(kIdSpectrumBackground, ControlKind::Toggle, L"背景波浪",
                       L"仅「梦幻波浪」样式可用。", 40.0f, kRowTallH);
    spectrumBackground.checked = spectrumEnabled ? state.spectrumBackground : false;
    spectrumBackground.enabled = state.spectrumOn && state.spectrumStyle == 2 && spectrumEnabled;
    builder.addSlider(kIdSpectrumOpacity, L"背景波浪不透明度", state.spectrumOpacity,
                      state.spectrumOn && state.spectrumStyle == 2 && state.spectrumBackground &&
                          spectrumEnabled);

    updateSpectrumRows(rows, state);
    return rows;
}
void updateSpectrumRows(std::vector<Row>& rows, const SettingsState& s) {
    auto findRow = [&](int id) { return settings_ui::findRow(rows, id); };
    // 竖向胶囊同样属于悬浮模式：只按悬浮规则置灰并保留配置，不按竖向任务栏清空显示值；
    // 非悬浮显示器按当前配置显示器的方向（且排除 AppBar）判断是否支持频谱。
    const bool editingVerticalNonAppBar =
        s.editingMonitorVertical && s.taskbarViewMode != static_cast<int>(TaskbarViewMode::AppBar);
    const bool vertical = editingVerticalNonAppBar && s.spectrumHostAvailable;
    const bool minimal = s.renderMode == kRenderModeMinimal;
    // 悬浮模式、低渲染模式与未启用的显示器只置灰、不改显示值，让用户看到并保留已有配置。
    const bool available = !minimal && s.renderMode != static_cast<int>(RenderMode::Low) &&
                           s.editingMonitorSpectrumAvailable;
    if (auto* row = findRow(kIdSpectrum)) {
        row->checked = minimal || vertical ? false : s.spectrumOn;
        row->enabled = available;
        row->hint = minimal || vertical ? std::wstring{} : spectrumHostHint(s);
        row->showHint = !row->hint.empty();
        row->minHeight = row->showHint ? kRowTallH : kRowH;
        row->height = row->minHeight;
    }
    if (auto* row = findRow(kIdSpectrumColorMode)) {
        row->selected = vertical ? 0 : (s.spectrumCustomColor ? 2 : s.spectrumFollowAlbum ? 1 : 0);
        row->enabled = s.spectrumOn && available;
    }
    if (auto* row = findRow(kIdSpectrumColor)) {
        row->controlText = colorText(s.spectrumColor);
        row->enabled = s.spectrumOn && s.spectrumCustomColor && available;
    }
    if (auto* row = findRow(kIdSpectrumStyle)) {
        row->selected = vertical ? 0 : std::clamp(s.spectrumStyle, 0, 4);
        row->enabled = s.spectrumOn && available;
    }
    if (auto* row = findRow(kIdSpectrumGradient)) {
        row->checked = minimal || vertical ? false : s.spectrumGradient;
        row->enabled = s.spectrumOn && available;
    }
    for (int i = 0; i < kSpectrumEffectCount; ++i) {
        if (auto* row = findRow(kIdSpectrumEffectFirst + i)) {
            row->checked = (s.spectrumEffects & spectrumEffectBit(kSpectrumEffects[i])) != 0;
            row->enabled = s.spectrumOn && available;
        }
    }
    if (auto* row = findRow(kIdSpectrumBackground)) {
        row->checked = minimal || vertical ? false : s.spectrumBackground;
        row->enabled = s.spectrumOn && s.spectrumStyle == 2 && available;
    }
    if (auto* row = findRow(kIdSpectrumOpacity)) {
        row->value = std::clamp(s.spectrumOpacity, 0, 100);
        row->enabled = s.spectrumOn && s.spectrumStyle == 2 && s.spectrumBackground && available;
    }
}
} // namespace settings_ui
