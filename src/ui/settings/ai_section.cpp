#include "ui/settings/ai_section.h"
#include "lyric/ai_secondary_types.h"
#include "ui/settings/ids.h"
#include "ui/settings/section_metrics.h"
#include <algorithm>

namespace settings_ui {
namespace {

bool aiServiceConfigured(const SettingsState& state) {
    return !state.aiBaseUrl.empty() && !state.aiModel.empty() && state.aiApiKeyConfigured;
}

float playerListHeight(size_t count) {
    return kIdleAppsBaseH + static_cast<float>(std::max<size_t>(1, count)) * kIdleAppItemH;
}

constexpr const wchar_t* kAiEasterEggsHint =
    L"唱到相应景象时显示背景彩蛋，需要逐字或模拟逐字歌词；竖向、小任务栏和极简模式下不显示。会发送歌名、歌手和歌词原文。";

constexpr const wchar_t* kAiPetChoreographyHint =
    L"按歌曲情绪切换宠物的动作，在关键歌词处做出表演；没有歌词时按曲风挑选动作。会发送歌名、歌手、专辑和歌词原文。";

constexpr const wchar_t* kAiPetRemarksHint =
    L"宠物偶尔在头顶气泡里点评正在播放的歌，点击气泡可关闭。会发送歌名、歌手、专辑、歌词原文和当前时段（如深夜、周一、节日），不发送具体时间和位置。";

std::wstring featureModelHint(const SettingsState& state, const std::wstring& overrideModel,
                              bool sharedAnalysisHint = false) {
    std::wstring text;
    if (!overrideModel.empty()) {
        text = overrideModel;
    } else if (!state.aiModel.empty()) {
        text = L"跟随默认模型（" + state.aiModel + L"）";
    } else {
        text = L"跟随默认模型";
    }
    if (sharedAnalysisHint)
        text += L"；彩蛋、随歌表演与评论使用同一模型时自动合并请求。";
    return text;
}

// 当前配置的显示器为悬浮胶囊或歌词面板时显示专门提示：胶囊高度放不下，歌词面板自行排布
// 多行歌词。可用性由应用层按当前配置显示器统一计算，开关置灰并保留偏好。
bool editingFloatingWithoutEasterEggs(const SettingsState& state) {
    return state.taskbarViewMode == 3 && (state.floatingStyle == 1 || state.floatingStyle == 2);
}

std::wstring aiEasterEggsFloatingHint(const SettingsState& state) {
    const wchar_t* styleName = state.floatingStyle == 2 ? L"悬浮歌词面板" : L"悬浮胶囊";
    if (!state.multiMonitorConnected)
        return std::wstring(styleName) + L"中暂停，切换到其他展示模式后恢复。";
    return L"当前配置的显示器（" + state.taskbarMonitorLabel +
           L"）为" + styleName + L"，暂停使用；可在标题右侧切换显示器。";
}

} // namespace

std::vector<Row> createAiRows(const SettingsState& state) {
    std::vector<Row> rows;
    RowBuilder builder(rows);
    builder.addHeader(L"接口配置");
    builder.addRow(kIdAiServiceEnabled, ControlKind::Toggle, L"启用 AI 辅助服务",
                   L"关闭后停用全部 AI 功能，配置会保留。",
                   40.0f, kRowTallH);
    builder.addButton(kIdAiBaseUrl, L"接口地址", L"未配置", L"编辑…", kRowTallH);
    builder.addButton(kIdAiApiKey, L"API Key", L"保存在 Windows 凭据管理器，不写入设置文件。",
                      L"编辑…", kRowTallH);
    builder.addButton(kIdAiModel, L"默认模型", L"未配置", L"选择…", kRowTallH);
    builder.addButton(kIdAiTestConnection, L"测试连接", L"", L"测试", kRowTallH);
    builder.addHeader(L"翻译与罗马音");
    builder.addRow(
        kIdAiSecondaryEnabled, ControlKind::Toggle, L"AI 生成翻译/罗马音",
        L"外文歌词可选用 AI 生成的版本，行首显示 AI 标识。会发送歌名、歌手和歌词原文。",
        40.0f, kRowTallH);
    builder.addRow(kIdAiAlwaysTranslate, ControlKind::Toggle, L"始终使用 AI 翻译",
                   L"自动获取的歌词也优先使用 AI 翻译；手动搜索的歌词和罗马音不受影响。",
                   40.0f, kRowTallH);
    builder.addButton(kIdAiTranslationStyle, L"翻译版本",
                      L"译为简体中文或所选方言；以中文为主的歌词不提供。",
                      L"标准", kRowTallH);
    builder.addButton(kIdAiSecondaryModel, L"模型", L"跟随默认模型", L"选择…", kRowTallH).nested =
        true;
    builder.addHeader(L"逐字模拟");
    Row& syllableTiming = builder.addRow(
        kIdAiSyllableTimingEnabled, ControlKind::Toggle, L"AI 估算逐字节奏",
        L"模拟逐字时，由 AI 估算外文歌词的音节来分配时长。会发送歌词原文。",
        40.0f, kRowTallH);
    syllableTiming.requiresId = kIdSimulateWordByWord;
    builder.addButton(kIdAiSyllableTimingModel, L"模型", L"跟随默认模型", L"选择…", kRowTallH)
        .nested = true;
    builder.addHeader(L"歌词彩蛋");
    builder.addRow(kIdAiEasterEggsEnabled, ControlKind::Toggle, L"AI 歌词彩蛋",
                   kAiEasterEggsHint, 40.0f, kRowTallH);
    builder.addButton(kIdAiEasterEggsModel, L"模型", L"跟随默认模型", L"选择…", kRowTallH).nested =
        true;
    builder.addHeader(L"伴听宠物");
    builder.addRow(kIdAiPetChoreographyEnabled, ControlKind::Toggle, L"AI 宠物随歌表演",
                   kAiPetChoreographyHint, 40.0f, kRowTallH);
    builder.addButton(kIdAiPetChoreographyModel, L"随歌表演模型", L"跟随默认模型", L"选择…",
                      kRowTallH)
        .nested = true;
    builder.addRow(kIdAiPetRemarksEnabled, ControlKind::Toggle, L"AI 宠物评论",
                   kAiPetRemarksHint, 40.0f, kRowTallH);
    builder.addButton(kIdAiPetRemarksModel, L"评论模型", L"跟随默认模型", L"选择…", kRowTallH)
        .nested = true;
    builder.addRadio(kIdPetRemarkTone, L"评论语气", L"选择「随机」时一首歌混合多种语气，出现顺序随机。",
                     {L"随机", L"温柔", L"俏皮", L"毒舌", L"文艺", L"中二"},
                     std::clamp(state.petRemarkTone, 0, 5), false, kRowTallH)
        .nested = true;
    builder.addRadio(kIdPetRemarkFrequency, L"评论频率", nullptr, {L"少", L"适中", L"多"},
                     std::clamp(state.petRemarkFrequency, 0, 2), false, kRowH)
        .nested = true;
    builder.addHeader(L"歌词匹配");
    builder.addRow(
        kIdAiTrackMatchEnabled, ControlKind::Toggle, L"AI 辅助识别歌曲",
        L"找不到歌词时由 AI 识别歌名后重试一次。会发送歌名、歌手、专辑和来源应用标识。",
        40.0f, kRowTallH);
    builder.addButton(kIdAiTrackMatchModel, L"模型", L"跟随默认模型", L"选择…", kRowTallH).nested =
        true;
    builder.addRow(
        kIdAiTrackMatchFirstPlayers, ControlKind::AppList, L"优先使用 AI 识别的播放器",
        L"这些播放器先由 AI 识别歌名再检索，失败时回退到常规匹配。",
        0.0f, playerListHeight(state.aiTrackMatchFirstPlayers.size()));
    updateAiRows(rows, state);
    return rows;
}

void updateAiRows(std::vector<Row>& rows, const SettingsState& s) {
    auto findRow = [&](int id) { return settings_ui::findRow(rows, id); };
    auto setHint = [](Row& row, const std::wstring& hint) {
        row.hint = hint;
        row.showHint = !row.hint.empty();
        row.minHeight = row.showHint ? kRowTallH : kRowH;
        row.height = row.minHeight;
    };
    // 总开关关闭时其余行全部置灰，勾选状态和配置内容保持不变。
    const bool on = s.aiServiceEnabled;
    const bool canFetch = !s.aiBaseUrl.empty() && s.aiApiKeyConfigured;
    const bool easterEggsAvailable =
        s.editingMonitorEasterEggsAvailable && s.renderMode != kRenderModeMinimal;
    auto updateFeatureModelRow = [&](int id, const std::wstring& overrideModel, bool featureOn,
                                     bool sharedAnalysisHint = false) {
        if (auto* row = findRow(id)) {
            setHint(*row, featureModelHint(s, overrideModel, sharedAnalysisHint));
            row->controlText = s.aiModelsLoading ? L"获取中…" : L"选择…";
            row->enabled = on && canFetch && featureOn && !s.aiModelsLoading;
        }
    };
    if (auto* row = findRow(kIdAiServiceEnabled)) {
        row->checked = on;
        setHint(*row, !on ? std::wstring(L"已停用全部 AI 功能，配置已保留。")
                      : aiServiceConfigured(s)
                          ? std::wstring(L"关闭后停用全部 AI 功能，配置会保留。")
                          : std::wstring(L"请先在下方配置接口地址、API Key 和模型。"));
    }
    if (auto* row = findRow(kIdAiSecondaryEnabled)) {
        row->checked = s.aiSecondaryEnabled;
        row->enabled = on;
    }
    if (auto* row = findRow(kIdAiAlwaysTranslate)) {
        row->checked = s.aiAlwaysTranslate;
        row->enabled = on && s.aiSecondaryEnabled;
    }
    if (auto* row = findRow(kIdAiTranslationStyle)) {
        row->controlText = aiTranslationStyleLabel(static_cast<AiTranslationStyle>(
            std::clamp(s.aiTranslationStyle, 0, kAiTranslationStyleCount - 1)));
        row->enabled = on && s.aiSecondaryEnabled;
    }
    if (auto* row = findRow(kIdAiBaseUrl)) {
        setHint(*row, s.aiBaseUrl.empty() ? std::wstring(L"未配置") : s.aiBaseUrl);
        row->enabled = on;
    }
    if (auto* row = findRow(kIdAiModel)) {
        setHint(*row, !s.aiModelStatus.empty() ? s.aiModelStatus
                      : !s.aiModel.empty()     ? s.aiModel
                      : canFetch ? std::wstring(L"未选择，点击从接口获取可用模型")
                                 : std::wstring(L"请先配置接口地址和 API Key"));
        row->controlText = s.aiModelsLoading ? L"获取中…" : L"选择…";
        row->enabled = on && canFetch && !s.aiModelsLoading;
    }
    updateFeatureModelRow(kIdAiSecondaryModel, s.aiSecondaryModel, s.aiSecondaryEnabled);
    updateFeatureModelRow(kIdAiSyllableTimingModel, s.aiSyllableTimingModel,
                          s.aiSyllableTimingEnabled);
    updateFeatureModelRow(kIdAiEasterEggsModel, s.aiEasterEggsModel,
                          easterEggsAvailable && s.aiEasterEggsEnabled, true);
    updateFeatureModelRow(kIdAiPetChoreographyModel, s.aiPetChoreographyModel,
                          s.petVisible && s.aiPetChoreographyEnabled, true);
    updateFeatureModelRow(kIdAiPetRemarksModel, s.aiPetRemarksModel,
                          s.petVisible && s.aiPetRemarksEnabled, true);
    updateFeatureModelRow(kIdAiTrackMatchModel, s.aiTrackMatchModel, s.aiTrackMatchEnabled);
    if (auto* row = findRow(kIdAiApiKey)) {
        row->controlText = s.aiApiKeyConfigured ? L"已配置" : L"编辑…";
        row->enabled = on;
    }
    if (auto* row = findRow(kIdAiTrackMatchEnabled)) {
        row->checked = s.aiTrackMatchEnabled;
        row->enabled = on && (s.aiTrackMatchEnabled || aiServiceConfigured(s));
    }
    if (auto* row = findRow(kIdAiSyllableTimingEnabled)) {
        row->checked = s.aiSyllableTimingEnabled;
        row->enabled = on && (s.aiSyllableTimingEnabled || aiServiceConfigured(s));
    }
    if (auto* row = findRow(kIdAiEasterEggsEnabled)) {
        const bool suspended = editingFloatingWithoutEasterEggs(s);
        const bool available =
            s.editingMonitorEasterEggsAvailable && s.renderMode != kRenderModeMinimal;
        row->checked = s.aiEasterEggsEnabled;
        row->enabled = on && available && (s.aiEasterEggsEnabled || aiServiceConfigured(s));
        setHint(*row, suspended ? aiEasterEggsFloatingHint(s) : std::wstring(kAiEasterEggsHint));
    }
    if (auto* row = findRow(kIdAiPetChoreographyEnabled)) {
        row->checked = s.aiPetChoreographyEnabled;
        row->enabled =
            on && s.petVisible && (s.aiPetChoreographyEnabled || aiServiceConfigured(s));
    }
    if (auto* row = findRow(kIdAiPetRemarksEnabled)) {
        row->checked = s.aiPetRemarksEnabled;
        row->enabled = on && s.petVisible && (s.aiPetRemarksEnabled || aiServiceConfigured(s));
    }
    if (auto* row = findRow(kIdPetRemarkTone)) {
        row->selected = std::clamp(s.petRemarkTone, 0, 5);
        row->enabled = on && s.petVisible && s.aiPetRemarksEnabled;
    }
    if (auto* row = findRow(kIdPetRemarkFrequency)) {
        row->selected = std::clamp(s.petRemarkFrequency, 0, 2);
        row->enabled = on && s.petVisible && s.aiPetRemarksEnabled;
    }
    if (auto* row = findRow(kIdAiTrackMatchFirstPlayers)) {
        row->minHeight = playerListHeight(s.aiTrackMatchFirstPlayers.size());
        row->height = row->minHeight;
        row->enabled = on && s.aiTrackMatchEnabled;
    }
    if (auto* row = findRow(kIdAiTestConnection)) {
        const bool configured = aiServiceConfigured(s);
        setHint(*row, !s.aiConnectionStatus.empty() ? s.aiConnectionStatus
                      : configured ? std::wstring(L"发送一条简短请求确认配置可用。")
                                   : std::wstring(L"请先配置接口地址、模型和 API Key。"));
        row->controlText = s.aiConnectionTesting ? L"测试中…" : L"测试";
        row->enabled = on && configured && !s.aiConnectionTesting;
    }
}

bool handleAiCommand(int id, Row& value, std::vector<Row>& rows, SettingsState& state,
                     const SettingsActions& actions, int option) {
    Row* row = &value;
    switch (id) {
    case kIdAiServiceEnabled:
        row->checked = !row->checked;
        state.aiServiceEnabled = row->checked;
        updateAiRows(rows, state);
        if (actions.onAiServiceEnabled)
            actions.onAiServiceEnabled(row->checked);
        break;
    case kIdAiSecondaryEnabled:
        row->checked = !row->checked;
        state.aiSecondaryEnabled = row->checked;
        updateAiRows(rows, state);
        if (actions.onAiSecondaryEnabled)
            actions.onAiSecondaryEnabled(row->checked);
        break;
    case kIdAiTranslationStyle:
        if (actions.onPickAiTranslationStyle)
            actions.onPickAiTranslationStyle();
        break;
    case kIdAiAlwaysTranslate:
        row->checked = !row->checked;
        state.aiAlwaysTranslate = row->checked;
        if (actions.onAiAlwaysTranslate)
            actions.onAiAlwaysTranslate(row->checked);
        break;
    case kIdAiTrackMatchEnabled:
        row->checked = !row->checked;
        state.aiTrackMatchEnabled = row->checked;
        updateAiRows(rows, state);
        if (actions.onAiTrackMatchEnabled)
            actions.onAiTrackMatchEnabled(row->checked);
        break;
    case kIdAiSyllableTimingEnabled:
        row->checked = !row->checked;
        state.aiSyllableTimingEnabled = row->checked;
        updateAiRows(rows, state);
        if (actions.onAiSyllableTimingEnabled)
            actions.onAiSyllableTimingEnabled(row->checked);
        break;
    case kIdAiEasterEggsEnabled:
        row->checked = !row->checked;
        state.aiEasterEggsEnabled = row->checked;
        updateAiRows(rows, state);
        if (actions.onAiEasterEggsEnabled)
            actions.onAiEasterEggsEnabled(row->checked);
        break;
    case kIdAiPetChoreographyEnabled:
        row->checked = !row->checked;
        state.aiPetChoreographyEnabled = row->checked;
        updateAiRows(rows, state);
        if (actions.onAiPetChoreographyEnabled)
            actions.onAiPetChoreographyEnabled(row->checked);
        break;
    case kIdAiPetRemarksEnabled:
        row->checked = !row->checked;
        state.aiPetRemarksEnabled = row->checked;
        updateAiRows(rows, state);
        if (actions.onAiPetRemarksEnabled)
            actions.onAiPetRemarksEnabled(row->checked);
        break;
    case kIdPetRemarkTone:
        state.petRemarkTone = std::clamp(row->selected, 0, 5);
        if (actions.onPetRemarkTone)
            actions.onPetRemarkTone(state.petRemarkTone);
        break;
    case kIdPetRemarkFrequency:
        state.petRemarkFrequency = std::clamp(row->selected, 0, 2);
        if (actions.onPetRemarkFrequency)
            actions.onPetRemarkFrequency(state.petRemarkFrequency);
        break;
    case kIdAiTrackMatchFirstPlayers:
        if (option >= 0) {
            if (static_cast<size_t>(option) < state.aiTrackMatchFirstPlayers.size() &&
                actions.onRemoveAiTrackMatchFirstPlayer)
                actions.onRemoveAiTrackMatchFirstPlayer(option);
        } else if (state.aiTrackMatchFirstPlayers.size() < kMaxGenericSmtcRules &&
                   actions.onAddAiTrackMatchFirstPlayer) {
            actions.onAddAiTrackMatchFirstPlayer();
        }
        break;
    case kIdAiBaseUrl:
        if (actions.onEditAiBaseUrl)
            actions.onEditAiBaseUrl();
        break;
    case kIdAiModel:
        if (actions.onPickAiModel)
            actions.onPickAiModel();
        break;
    case kIdAiSecondaryModel:
        if (actions.onPickAiFeatureModel)
            actions.onPickAiFeatureModel(static_cast<int>(AiFeature::Secondary));
        break;
    case kIdAiSyllableTimingModel:
        if (actions.onPickAiFeatureModel)
            actions.onPickAiFeatureModel(static_cast<int>(AiFeature::SyllableTiming));
        break;
    case kIdAiEasterEggsModel:
        if (actions.onPickAiFeatureModel)
            actions.onPickAiFeatureModel(static_cast<int>(AiFeature::EasterEggs));
        break;
    case kIdAiPetChoreographyModel:
        if (actions.onPickAiFeatureModel)
            actions.onPickAiFeatureModel(static_cast<int>(AiFeature::PetChoreography));
        break;
    case kIdAiPetRemarksModel:
        if (actions.onPickAiFeatureModel)
            actions.onPickAiFeatureModel(static_cast<int>(AiFeature::PetRemarks));
        break;
    case kIdAiTrackMatchModel:
        if (actions.onPickAiFeatureModel)
            actions.onPickAiFeatureModel(static_cast<int>(AiFeature::TrackMatch));
        break;
    case kIdAiApiKey:
        if (actions.onEditAiApiKey)
            actions.onEditAiApiKey();
        break;
    case kIdAiTestConnection:
        if (actions.onTestAiConnection)
            actions.onTestAiConnection();
        break;
    default:
        return false;
    }
    return true;
}

} // namespace settings_ui
