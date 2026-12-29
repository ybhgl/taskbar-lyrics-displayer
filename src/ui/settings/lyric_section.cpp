#include "ui/settings/lyric_section.h"
#include "lyric/custom_local_lyric_index.h"
#include "ui/settings/ids.h"
#include "ui/settings/section_metrics.h"
#include <algorithm>

namespace settings_ui {
namespace {

constexpr const wchar_t* kStardustHint = L"仅单行逐字歌词，与逐字浮波及翻译/罗马音互斥。";
constexpr const wchar_t* kCustomPlayersHint = L"以下播放器播放时优先读取自定义本地歌词。";
constexpr const wchar_t* kCustomPlayersIdleHint = L"选择「仅指定播放器」后可编辑。";

bool hasGenericCustomLocalRule(const std::vector<GenericSmtcAppRule>& rules) {
    for (const auto& rule : rules) {
        if (lyric_detail::parseBuiltinPlayerRuleSourceId(rule.sourceId) != SmtcPlayerType::Unknown)
            continue;
        bool matchesBuiltinProc = false;
        if (!rule.processName.empty()) {
            const std::vector<GenericSmtcAppRule> single{rule};
            for (SmtcPlayerType builtin : {SmtcPlayerType::QQMusic, SmtcPlayerType::NetEase,
                                           SmtcPlayerType::Soda, SmtcPlayerType::Spotify,
                                           SmtcPlayerType::SaltPlayer, SmtcPlayerType::KuGou}) {
                if (lyric_detail::matchesCustomLocalPlayerRules(builtin, {}, {}, single)) {
                    matchesBuiltinProc = true;
                    break;
                }
            }
        }
        if (!matchesBuiltinProc)
            return true;
    }
    return false;
}

// 当前配置的显示器为悬浮胶囊：星尘跟唱在胶囊中停用。
bool editingFloatingCapsule(const SettingsState& state) {
    return state.taskbarViewMode == 3 && state.floatingStyle == 1;
}

bool lyricEffectCapsuleRestricted(const SettingsState& state, int effect) {
    return editingFloatingCapsule(state) && static_cast<LyricEffect>(effect) == LyricEffect::Stardust;
}
} // namespace

bool panelDoubleLineRestricted(const SettingsState& state) {
    return state.taskbarViewMode == 3 && state.floatingStyle == 2;
}

namespace {
// 当前配置的显示器强制单行：竖排布局、歌词面板或小任务栏，开关显示为关闭并保留偏好。
bool doubleLineForcedOff(const SettingsState& state) {
    return state.editingMonitorLayoutVertical || panelDoubleLineRestricted(state) ||
           state.compactTaskbar || state.editingMonitorSongInfoAbove;
}

// 歌词特效为全局配置：除极简模式与互斥规则外，只有星尘跟唱按当前配置显示器限制
// （胶囊与小任务栏没有歌词下方的空间）。临时限制只让开关置灰，勾选状态仍显示保存的偏好。
bool lyricEffectRowEnabled(const SettingsState& state, int effect) {
    if (state.renderMode == kRenderModeMinimal || lyricEffectCapsuleRestricted(state, effect))
        return false;
    if (static_cast<LyricEffect>(effect) != LyricEffect::Stardust)
        return true;
    return !state.compactTaskbar && !state.editingMonitorSongInfoAbove &&
           (doubleLineForcedOff(state) || !state.doubleLineLyrics);
}

std::wstring lyricEffectCapsuleHint(const SettingsState& state) {
    if (!state.multiMonitorConnected)
        return L"胶囊模式下暂停，切换到其他展示模式后恢复。";
    return L"当前配置的显示器（" + state.taskbarMonitorLabel +
           L"）为胶囊模式，暂停使用；可在标题右侧切换显示器。";
}

std::wstring secondaryTypeHint(const SettingsState& state) {
    if (!state.secondaryAiStatus.empty())
        return state.secondaryAiStatus;
    return state.secondaryAvailability == SecondaryLyricAvailability::Loading
               ? L"正在检查翻译和罗马音…"
           : state.secondaryAvailability == SecondaryLyricAvailability::Unavailable
               ? L"当前歌曲无翻译或罗马音"
               : L"";
}

std::vector<InfoLine> buildLyricSourceOrderLines(const SettingsState& s) {
    const bool customEnabled = s.customLocalLyricsEnabled;
    const bool customHasDir = !s.customLocalLyricsPath.empty();
    const bool customOnlySelected = std::clamp(s.customLocalLyricsScope, 0, 1) == 1;
    const bool qqLocalEnabled = s.qqLocalLyricsEnabled;
    const bool qqLocalHasDir = !s.qqLocalLyricsPath.empty();

    auto appendCustomStep = [&](std::vector<InfoStep>& steps, bool applies,
                                const wchar_t* activeLabel) {
        if (!customEnabled || !applies)
            return;
        if (customHasDir)
            steps.push_back({activeLabel, InfoBadgeTone::AccentSoft});
        else
            steps.push_back({L"自定义本地（未选目录）", InfoBadgeTone::Muted});
    };

    auto builtinCustomApplies = [&](SmtcPlayerType player) {
        if (!customOnlySelected)
            return true;
        return lyric_detail::matchesCustomLocalPlayerRules(player, {}, {},
                                                           s.customLocalLyricsPlayers);
    };

    std::vector<InfoLine> lines;
    lines.reserve(7);

    // 1. QQ 音乐
    {
        InfoLine line{L"QQ 音乐", false, {{L"手动搜索", InfoBadgeTone::Neutral}}};
        appendCustomStep(line.steps, builtinCustomApplies(SmtcPlayerType::QQMusic),
                         L"自定义本地");
        if (qqLocalEnabled) {
            line.steps.push_back(qqLocalHasDir
                                     ? InfoStep{L"QQ 本地歌词", InfoBadgeTone::AccentSoft}
                                     : InfoStep{L"QQ 本地（未选目录）", InfoBadgeTone::Muted});
        }
        line.steps.push_back({L"在线歌词", InfoBadgeTone::Neutral});
        lines.push_back(std::move(line));
    }

    // 2. 网易云音乐
    {
        InfoLine line{L"网易云音乐", false, {{L"手动搜索", InfoBadgeTone::Neutral}}};
        appendCustomStep(line.steps, builtinCustomApplies(SmtcPlayerType::NetEase),
                         L"自定义本地");
        line.steps.push_back({L"在线（网易云优先）", InfoBadgeTone::Neutral});
        lines.push_back(std::move(line));
    }

    // 3. 汽水音乐
    {
        InfoLine line{L"汽水音乐", false, {{L"手动搜索", InfoBadgeTone::Neutral}}};
        appendCustomStep(line.steps, builtinCustomApplies(SmtcPlayerType::Soda), L"自定义本地");
        line.steps.push_back({L"在线（汽水优先）", InfoBadgeTone::Neutral});
        lines.push_back(std::move(line));
    }

    // 4. Spotify
    {
        InfoLine line{L"Spotify", false, {{L"手动搜索", InfoBadgeTone::Neutral}}};
        appendCustomStep(line.steps, builtinCustomApplies(SmtcPlayerType::Spotify),
                         L"自定义本地");
        line.steps.push_back({L"在线歌词", InfoBadgeTone::Neutral});
        lines.push_back(std::move(line));
    }

    // 5. 椒盐音乐
    {
        InfoLine line{L"椒盐音乐", false, {{L"手动搜索", InfoBadgeTone::Neutral}}};
        appendCustomStep(line.steps, builtinCustomApplies(SmtcPlayerType::SaltPlayer),
                         L"自定义本地");
        line.steps.push_back({L"在线歌词", InfoBadgeTone::Neutral});
        lines.push_back(std::move(line));
    }

    // 6. 酷狗音乐
    {
        InfoLine line{L"酷狗音乐", false, {{L"手动搜索", InfoBadgeTone::Neutral}}};
        appendCustomStep(line.steps, builtinCustomApplies(SmtcPlayerType::KuGou),
                         L"自定义本地");
        line.steps.push_back({L"在线歌词", InfoBadgeTone::Neutral});
        lines.push_back(std::move(line));
    }

    // 7. 其他通用识别播放器
    {
        const bool genericOn = s.genericSmtcEnabled;
        InfoLine line{genericOn ? L"其他通用播放器" : L"其他通用播放器（未开启）",
                      !genericOn,
                      {{L"手动搜索", InfoBadgeTone::Neutral}}};
        if (customEnabled) {
            if (!customOnlySelected) {
                appendCustomStep(line.steps, true, L"自定义本地");
            } else if (hasGenericCustomLocalRule(s.customLocalLyricsPlayers)) {
                appendCustomStep(line.steps, true, L"自定义本地（已指定）");
            }
        }
        line.steps.push_back({L"在线歌词", InfoBadgeTone::Neutral});
        lines.push_back(std::move(line));
    }

    return lines;
}

} // namespace

bool fanPanelAlignmentRestricted(const SettingsState& state) {
    return state.taskbarViewMode == 3 && state.floatingStyle == 2 &&
           state.floatingPanelArrangement == 1;
}

namespace {
// 设置页显示的对齐选项：竖排布局固定左对齐，扇形面板把居中显示为左对齐，均不改写保存值。
int displayedLyricAlignment(const SettingsState& state) {
    if (state.editingMonitorLayoutVertical)
        return 0;
    if (fanPanelAlignmentRestricted(state) && state.lyricAlignment == 1)
        return 0;
    return state.lyricAlignment;
}

void syncAlignmentOptions(Row& row, const SettingsState& state) {
    row.optionEnabled.assign(row.options.size(), true);
    if (fanPanelAlignmentRestricted(state) && row.optionEnabled.size() > 1)
        row.optionEnabled[1] = false;
}
} // namespace

std::vector<Row> createLyricRows(const SettingsState& state) {
    std::vector<Row> rows;
    RowBuilder builder(rows);
    const bool minimal = state.renderMode == kRenderModeMinimal;
    builder.addHeader(L"排版");
    builder.addToggle(kIdDoubleLine, L"双行歌词",
                      doubleLineForcedOff(state) ? false : state.doubleLineLyrics)
        .enabled = state.editingMonitorDoubleLineEditable;
    syncAlignmentOptions(
        builder.addRadio(kIdAlignment, L"歌词对齐", nullptr, {L"左对齐", L"居中", L"右对齐"},
                         displayedLyricAlignment(state), state.editingMonitorAlignmentEditable,
                         kRowH),
        state);
    Row& simplify = builder.addRow(
        kIdConvertTraditionalChinese, ControlKind::Toggle, L"繁体转简体显示",
        L"歌曲信息、歌词与翻译中的繁体字转为简体；日文歌曲保留原文。", 40.0f, kRowTallH);
    simplify.checked = state.convertTraditionalChinese;
    builder.addHeader(L"颜色与效果");
    builder.addButton(kIdFontColor, L"歌词字体颜色与效果", nullptr, L"打开…");
    builder.addToggle(kIdFollowAlbum, L"歌词已播放颜色跟随专辑", state.followAlbum);
    Row& gradient = builder.addRow(
        kIdLyricPlayedGradient, ControlKind::Toggle, L"歌词已播放色渐变",
        L"以已播放色为基色，自下而上由深到浅。", 40.0f, kRowTallH);
    gradient.checked = state.lyricPlayedGradient;
    Row& simulateKaraoke = builder.addRow(
        kIdSimulateWordByWord, ControlKind::Toggle, L"逐行歌词模拟逐字效果",
        L"为没有逐字时间轴的歌词估算逐字推进；极简模式下停用。",
        40.0f, kRowTallH);
    simulateKaraoke.checked = state.simulateWordByWordLyrics;
    simulateKaraoke.enabled = !minimal;
    Row& interlude = builder.addRow(
        kIdInterludeIndicator, ControlKind::Toggle, L"长间奏指示器",
        L"长前奏（保留前 3 秒歌名后）与长间奏期间显示进唱指示；极简模式下停用。",
        40.0f, kRowTallH);
    interlude.checked = state.interludeIndicator;
    interlude.enabled = !minimal;
    builder.addRadio(
        kIdInterludeIndicatorStyle, L"指示器样式",
        L"倒计时细条随剩余时间收束以提示开口；音量律动随音乐能量跳动，低渲染或无信号时退回柔和脉动。",
        {L"呼吸点", L"倒计时细条", L"浮起音符", L"音量律动"},
        std::clamp(state.interludeIndicatorStyle, 0, 3), !minimal && state.interludeIndicator,
        kInterludeStyleRowH);
    builder.addHeader(L"歌词特效");
    const wchar_t* lyricEffectNames[kLyricEffectCount] = {L"星尘跟唱", L"跟唱流光", L"笔触下划线",
                                                          L"字间涟漪", L"逐字浮波", L"",
                                                          L"长音辉光", L"唱词聚光", L"逐字弹入",
                                                          L"逐字液态填充"};
    const wchar_t* lyricEffectHints[kLyricEffectCount] = {
        kStardustHint,
        L"需要逐字歌词，作用于当前演唱行。",
        L"需要逐字歌词，作用于当前演唱行。",
        L"需要逐字歌词，作用于当前演唱行。",
        L"支持单行和双行，与星尘跟唱及逐字弹入互斥；竖向任务栏和小任务栏中暂停。",
        L"",
        L"需要逐字歌词，长音演唱时亮起柔光。",
        L"需要逐字歌词，柔光随演唱进度移动。",
        L"仅横向逐字歌词，与逐字浮波互斥；竖向任务栏中暂停。",
        L"需要逐字歌词，已唱与未唱前沿以柔和倾斜液面羽化推进。"};
    for (int i = 0; i < kLyricEffectCount; ++i) {
        if (lyricEffectRetired(i))
            continue;
        Row& effect = builder.addRow(
            kIdLyricEffectFirst + i, ControlKind::Toggle, lyricEffectNames[i], lyricEffectHints[i],
            40.0f, kRowTallH);
        effect.checked = (state.lyricEffects & (1u << i)) != 0;
        effect.enabled = lyricEffectRowEnabled(state, i);
    }
    builder.addHeader(L"翻译与罗马音");
    builder.addToggle(kIdSecondaryOn, L"开启翻译/罗马音", state.secondaryEnabled).enabled =
        !state.editingMonitorSongInfoAbove;
    const std::wstring secondaryHint = secondaryTypeHint(state);
    builder.addRadio(kIdSecondaryType, L"辅助歌词类型", secondaryHint.c_str(), {L"翻译", L"罗马音"},
                     state.preferRomanization ? 1 : 0,
                     state.secondaryEnabled && !state.editingMonitorSongInfoAbove &&
                         state.secondaryAvailability == SecondaryLyricAvailability::Available,
                     secondaryHint.empty() ? kRowH : kRowTallH);
    builder.addHeader(L"本地歌词");
    Row& sourceOrder = builder.addRow(
        kIdLyricSourceOrderPreview, ControlKind::Info, L"当前歌词读取顺序",
        L"在线通用顺序：酷狗 → QQ 音乐 → LRCLIB → 网易云 → 汽水。",
        0.0f, kRowTallH + kInfoPanelTopGap + infoPanelHeight(6) + kInfoPanelBottomPad);
    sourceOrder.options = {L"歌词读取顺序", L"QQ 音乐", L"网易云音乐", L"汽水音乐",
                           L"Spotify",     L"椒盐音乐", L"通用播放器"};
    Row& customLocalEnabled = builder.addRow(
        kIdCustomLocalLyricsEnabled, ControlKind::Toggle, L"使用自定义本地歌词",
        L"优先从指定目录匹配 .lrc 与音频内嵌歌词，不含子目录。",
        40.0f, kRowTallH);
    customLocalEnabled.checked = state.customLocalLyricsEnabled;
    const std::wstring customLocalPathHint = state.customLocalLyricsPath.empty()
                                                 ? std::wstring(L"未配置")
                                                 : state.customLocalLyricsPath;
    Row& customLocalPath = builder.addButton(kIdCustomLocalLyricsPath, L"本地歌词目录",
                                             customLocalPathHint.c_str(), L"选择文件夹…", kRowTallH);
    customLocalPath.enabled = state.customLocalLyricsEnabled;
    const int customScope = std::clamp(state.customLocalLyricsScope, 0, 1);
    builder.addRadio(kIdCustomLocalLyricsScope, L"生效范围", nullptr,
                     {L"全部应用", L"仅指定播放器"}, customScope,
                     state.customLocalLyricsEnabled, kRowH);
    const wchar_t* playersHint =
        customScope == 1
            ? kCustomPlayersHint
            : kCustomPlayersIdleHint;
    const size_t visiblePlayers =
        customScope == 1 ? state.customLocalLyricsPlayers.size() : 0;
    Row& customPlayers = builder.addRow(
        kIdCustomLocalLyricsPlayers, ControlKind::AppList, L"指定播放器", playersHint, 0.0f,
        kIdleAppsBaseH + static_cast<float>(std::max<size_t>(1, visiblePlayers)) * kIdleAppItemH);
    customPlayers.height = customPlayers.minHeight;
    customPlayers.enabled = state.customLocalLyricsEnabled && customScope == 1;
    builder.addToggle(kIdQqLocalLyricsEnabled, L"使用 QQ 音乐本地歌词", state.qqLocalLyricsEnabled);
    const std::wstring localPathHint =
        state.qqLocalLyricsPath.empty() ? std::wstring(L"未配置") : state.qqLocalLyricsPath;
    Row& localPath = builder.addButton(kIdQqLocalLyricsPath, L"QQ 音乐本地歌词目录",
                                       localPathHint.c_str(), L"选择文件夹…", kRowTallH);
    localPath.enabled = state.qqLocalLyricsEnabled;
    Row& persistOrder = builder.addRow(
        kIdQqLocalLyricsPersistOrder, ControlKind::Toggle, L"记住本地歌词版本选择",
        L"记住每首歌选择的本地或在线版本；关闭后仍读取已有记录。", 40.0f, kRowTallH);
    persistOrder.checked = state.qqLocalLyricsPersistOrder;
    persistOrder.enabled = state.customLocalLyricsEnabled || state.qqLocalLyricsEnabled;

    updateLyricRows(rows, state);
    return rows;
}

void updateLyricRows(std::vector<Row>& rows, const SettingsState& s) {
    auto findRow = [&](int id) { return settings_ui::findRow(rows, id); };
    const bool minimal = s.renderMode == kRenderModeMinimal;
    if (auto* row = findRow(kIdFollowAlbum))
        row->checked = s.followAlbum;
    if (auto* row = findRow(kIdLyricPlayedGradient))
        row->checked = s.lyricPlayedGradient;
    if (auto* row = findRow(kIdSimulateWordByWord)) {
        row->checked = s.simulateWordByWordLyrics;
        row->enabled = !minimal;
    }
    if (auto* row = findRow(kIdInterludeIndicator)) {
        row->checked = s.interludeIndicator;
        row->enabled = !minimal;
    }
    if (auto* row = findRow(kIdInterludeIndicatorStyle)) {
        row->selected = std::clamp(s.interludeIndicatorStyle, 0, 3);
        row->enabled = !minimal && s.interludeIndicator;
    }
    if (auto* row = findRow(kIdConvertTraditionalChinese))
        row->checked = s.convertTraditionalChinese;
    if (auto* row = findRow(kIdDoubleLine)) {
        row->checked = doubleLineForcedOff(s) ? false : s.doubleLineLyrics;
        row->enabled = s.editingMonitorDoubleLineEditable;
    }
    for (int i = 0; i < kLyricEffectCount; ++i) {
        if (auto* row = findRow(kIdLyricEffectFirst + i)) {
            row->checked = (s.lyricEffects & (1u << i)) != 0;
            row->enabled = lyricEffectRowEnabled(s, i);
        }
    }
    if (auto* row = findRow(kIdAlignment)) {
        row->selected = displayedLyricAlignment(s);
        syncAlignmentOptions(*row, s);
        // 按当前配置显示器的模式判断，竖排、沉浸与 Dock 等固定对齐的模式禁用，由应用层统一计算。
        row->enabled = s.editingMonitorAlignmentEditable;
    }
    if (auto* row = findRow(kIdSecondaryOn)) {
        row->checked = s.secondaryEnabled;
        row->enabled = !s.editingMonitorSongInfoAbove;
    }
    if (auto* row = findRow(kIdSecondaryType)) {
        row->hint = secondaryTypeHint(s);
        row->showHint = !row->hint.empty();
        row->minHeight = row->showHint ? kRowTallH : kRowH;
        row->height = row->minHeight;
        row->selected = s.preferRomanization ? 1 : 0;
        row->enabled = s.secondaryEnabled && !s.editingMonitorSongInfoAbove &&
                       s.secondaryAvailability == SecondaryLyricAvailability::Available;
    }
    if (auto* row = findRow(kIdCustomLocalLyricsEnabled))
        row->checked = s.customLocalLyricsEnabled;
    if (auto* row = findRow(kIdCustomLocalLyricsPath)) {
        row->hint =
            s.customLocalLyricsPath.empty() ? std::wstring(L"未配置") : s.customLocalLyricsPath;
        row->showHint = true;
        row->minHeight = kRowTallH;
        row->height = row->minHeight;
        row->enabled = s.customLocalLyricsEnabled;
    }
    const int customScope = std::clamp(s.customLocalLyricsScope, 0, 1);
    if (auto* row = findRow(kIdCustomLocalLyricsScope)) {
        row->selected = customScope;
        row->enabled = s.customLocalLyricsEnabled;
    }
    if (auto* row = findRow(kIdCustomLocalLyricsPlayers)) {
        row->hint = customScope == 1 ? kCustomPlayersHint : kCustomPlayersIdleHint;
        row->showHint = true;
        const size_t visibleCount = customScope == 1 ? s.customLocalLyricsPlayers.size() : 0;
        row->minHeight =
            kIdleAppsBaseH + static_cast<float>(std::max<size_t>(1, visibleCount)) * kIdleAppItemH;
        row->height = row->minHeight;
        row->enabled = s.customLocalLyricsEnabled && customScope == 1;
    }
    if (auto* row = findRow(kIdQqLocalLyricsEnabled))
        row->checked = s.qqLocalLyricsEnabled;
    if (auto* row = findRow(kIdQqLocalLyricsPersistOrder)) {
        row->checked = s.qqLocalLyricsPersistOrder;
        row->enabled = s.customLocalLyricsEnabled || s.qqLocalLyricsEnabled;
    }
    if (auto* row = findRow(kIdQqLocalLyricsPath)) {
        row->hint = s.qqLocalLyricsPath.empty() ? std::wstring(L"未配置") : s.qqLocalLyricsPath;
        row->showHint = true;
        row->minHeight = kRowTallH;
        row->height = row->minHeight;
        row->enabled = s.qqLocalLyricsEnabled;
    }
    if (auto* row = findRow(kIdLyricSourceOrderPreview)) {
        row->infoLines = buildLyricSourceOrderLines(s);
        row->minHeight =
            kRowTallH + kInfoPanelTopGap + infoPanelHeight(row->infoLines.size()) +
            kInfoPanelBottomPad;
        row->height = row->minHeight;
    }

    updateCompactLyricRows(rows, s);
}

void updateCompactLyricRows(std::vector<Row>& rows, const SettingsState& state) {
    auto findRow = [&](int id) { return settings_ui::findRow(rows, id); };
    // 小任务栏按当前配置的显示器判断：双行歌词与星尘跟唱停用，翻译与罗马音为全局配置，只提示暂停。
    const wchar_t* compactHint = L"小任务栏下暂停，恢复正常大小后自动恢复。";
    for (int id : {kIdDoubleLine, kIdSecondaryOn}) {
        if (auto* row = findRow(id)) {
            row->hint = state.compactTaskbar ? compactHint : L"";
            row->showHint = state.compactTaskbar;
            row->minHeight = row->showHint ? kRowTallH : kRowH;
            row->height = row->minHeight;
        }
    }
    if (auto* row = findRow(kIdLyricEffectFirst)) {
        const bool capsule = lyricEffectCapsuleRestricted(
            state, static_cast<int>(LyricEffect::Stardust));
        row->hint = capsule ? lyricEffectCapsuleHint(state)
                    : state.compactTaskbar ? compactHint
                                           : kStardustHint;
    }
}

bool handleLyricCommand(int id, Row& value, std::vector<Row>& rows, SettingsState& state,
                        const SettingsActions& actions, int option) {
    Row* row = &value;
    auto findRow = [&](int rowId) { return settings_ui::findRow(rows, rowId); };
    switch (id) {
    case kIdFontColor:
        if (actions.onFontColorEffect)
            actions.onFontColorEffect();
        break;
    case kIdLyricPlayedGradient:
        row->checked = !row->checked;
        state.lyricPlayedGradient = row->checked;
        if (actions.onLyricPlayedGradient)
            actions.onLyricPlayedGradient(row->checked);
        break;
    case kIdSimulateWordByWord:
        row->checked = !row->checked;
        state.simulateWordByWordLyrics = row->checked;
        if (actions.onSimulateWordByWordLyrics)
            actions.onSimulateWordByWordLyrics(row->checked);
        break;
    case kIdInterludeIndicator:
        row->checked = !row->checked;
        state.interludeIndicator = row->checked;
        if (auto* style = findRow(kIdInterludeIndicatorStyle))
            style->enabled = state.renderMode != kRenderModeMinimal && row->checked;
        if (actions.onInterludeIndicator)
            actions.onInterludeIndicator(row->checked);
        break;
    case kIdInterludeIndicatorStyle:
        state.interludeIndicatorStyle = std::clamp(row->selected, 0, 3);
        if (actions.onInterludeIndicatorStyle)
            actions.onInterludeIndicatorStyle(state.interludeIndicatorStyle);
        break;
    case kIdConvertTraditionalChinese:
        row->checked = !row->checked;
        state.convertTraditionalChinese = row->checked;
        if (actions.onConvertTraditionalChinese)
            actions.onConvertTraditionalChinese(row->checked);
        break;
    case kIdFollowAlbum:
        row->checked = !row->checked;
        if (actions.onFollowAlbum)
            actions.onFollowAlbum(row->checked);
        break;
    case kIdLyricEffectFirst:
    case kIdLyricEffectFirst + 1:
    case kIdLyricEffectFirst + 2:
    case kIdLyricEffectFirst + 3:
    case kIdLyricEffectFirst + 4:
    case kIdLyricEffectFirst + 6:
    case kIdLyricEffectFirst + 7:
    case kIdLyricEffectFirst + 8:
    case kIdLyricEffectFirst + 9:
        row->checked = !row->checked;
        state.lyricEffects = withLyricEffect(state.lyricEffects,
            static_cast<LyricEffect>(row->id - kIdLyricEffectFirst), row->checked);
        updateLyricRows(rows, state);
        if (actions.onLyricEffect)
            actions.onLyricEffect(row->id - kIdLyricEffectFirst, row->checked);
        break;
    case kIdDoubleLine:
        row->checked = !row->checked;
        state.doubleLineLyrics = row->checked;
        updateLyricRows(rows, state);
        if (actions.onDoubleLineLyrics)
            actions.onDoubleLineLyrics(row->checked);
        break;
    case kIdAlignment:
        if (actions.onLyricAlignment)
            actions.onLyricAlignment(row->selected);
        break;
    case kIdSecondaryOn:
        row->checked = !row->checked;
        if (actions.onSecondaryEnabled)
            actions.onSecondaryEnabled(row->checked);
        if (auto* type = findRow(kIdSecondaryType))
            type->enabled = row->checked && !state.editingMonitorSongInfoAbove &&
                            state.secondaryAvailability == SecondaryLyricAvailability::Available;
        break;
    case kIdSecondaryType:
        if (actions.onPreferRomanization)
            actions.onPreferRomanization(row->selected == 1);
        break;
    case kIdCustomLocalLyricsEnabled:
        row->checked = !row->checked;
        state.customLocalLyricsEnabled = row->checked;
        updateLyricRows(rows, state);
        if (actions.onCustomLocalLyricsEnabled)
            actions.onCustomLocalLyricsEnabled(row->checked);
        break;
    case kIdCustomLocalLyricsPath:
        if (actions.onPickCustomLocalLyricsPath)
            actions.onPickCustomLocalLyricsPath();
        break;
    case kIdCustomLocalLyricsScope:
        state.customLocalLyricsScope = std::clamp(row->selected, 0, 1);
        updateLyricRows(rows, state);
        if (actions.onCustomLocalLyricsScope)
            actions.onCustomLocalLyricsScope(state.customLocalLyricsScope);
        break;
    case kIdCustomLocalLyricsPlayers:
        if (option >= 0) {
            if (static_cast<size_t>(option) < state.customLocalLyricsPlayers.size() &&
                actions.onRemoveCustomLocalLyricsPlayer)
                actions.onRemoveCustomLocalLyricsPlayer(option);
        } else if (state.customLocalLyricsPlayers.size() < kMaxGenericSmtcRules &&
                   actions.onAddCustomLocalLyricsPlayer) {
            actions.onAddCustomLocalLyricsPlayer();
        }
        break;
    case kIdQqLocalLyricsEnabled:
        row->checked = !row->checked;
        state.qqLocalLyricsEnabled = row->checked;
        updateLyricRows(rows, state);
        if (actions.onQqLocalLyricsEnabled)
            actions.onQqLocalLyricsEnabled(row->checked);
        break;
    case kIdQqLocalLyricsPersistOrder:
        row->checked = !row->checked;
        if (actions.onQqLocalLyricsPersistOrder)
            actions.onQqLocalLyricsPersistOrder(row->checked);
        break;
    case kIdQqLocalLyricsPath:
        if (actions.onPickQqLocalLyricsPath)
            actions.onPickQqLocalLyricsPath();
        break;
    default:
        return false;
    }
    return true;
}
} // namespace settings_ui
