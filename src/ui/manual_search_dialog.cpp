#include "ui/manual_search_dialog.h"
#include "media/player_source.h"
#include "ui/font_sizes.h"

#include "ui/app_icon.h"
#include "ui/dialog_notify.h"
#include "ui/fluent_chrome.h"
#include "ui/fluent_dialog_surface.h"
#include "ui/fluent_menu.h"
#include "ui/fluent_theme.h"
#include "ui/manual_search_preview.h"
#include "ui/text_edit_buffer.h"
#include "logging/runtime_logger.h"

#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <string>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

constexpr int kIdTitleEdit = 101;
constexpr int kIdArtistEdit = 102;
constexpr int kIdSearchButton = 103;
constexpr int kIdCandidateList = 104;
constexpr int kIdApplyButton = 105;
constexpr int kIdCancelButton = 106;
constexpr int kIdPreview = 107;
constexpr int kIdPreviewRomanization = 108;
constexpr int kIdPreviewTranslation = 109;
constexpr int kIdAdvanceButton = 110;
constexpr int kIdDelayButton = 111;
constexpr int kIdAiFillButton = 112;

constexpr int kAiMenuRomanization = 1;
constexpr int kAiMenuRestoreTranslation = 2;
constexpr int kAiMenuRestoreRomanization = 3;
constexpr int kAiMenuHideTranslation = 4;
constexpr int kAiMenuHideRomanization = 5;
constexpr int kAiMenuTranslationStyleBase = 100; // + AiTranslationStyle 下标

constexpr DWORD kDialogStyle = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_THICKFRAME;
constexpr DWORD kDialogExStyle = WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE;

constexpr float kMinClientWidthDip = 520.0f;
constexpr float kMinClientHeightDip = 504.0f;
constexpr UINT_PTR kMotionTimer = 0x4C02;

constexpr float kCandidateHeaderHeight = 28.0f;
constexpr float kCandidateRowHeight = 48.0f;
constexpr float kScrollBarWidth = 3.0f;
constexpr float kScrollBarHitWidth = 12.0f;
constexpr float kScrollBarInset = 8.0f;

constexpr fluent::TextEditOptions kSearchFieldEditOptions{
    .digitsOnly = false,
    .printableOnly = true,
    .maxLength = 0,
    .allowUndo = false,
};

constexpr UINT kMsgCandidatesReady = WM_APP + 10;
constexpr UINT kMsgPreviewLyricReady = WM_APP + 11;
constexpr UINT kMsgAiSecondaryReady = WM_APP + 12;
constexpr UINT kMsgAiTrackMatchReady = WM_APP + 13;
constexpr UINT kMsgAiMenuCommand = WM_APP + 14;

struct CandidatesBatchPayload {
    std::vector<SearchCandidate> candidates;
    bool done = true;
};

struct AiSecondaryPayload {
    UINT_PTR previewGeneration = 0;
    uint64_t aiGeneration = 0;
    uint64_t contentHash = 0;
    AiSecondaryKind kind = AiSecondaryKind::Translation;
    AiTranslationStyle style = AiTranslationStyle::Standard;
    AiSecondaryResult result;
};

struct AiTrackMatchPayload {
    uint64_t aiGeneration = 0;
    AiTrackMatchResult result;
};

std::wstring candidateDedupKey(const SearchCandidate& candidate) {
    std::wstring id;
    switch (candidate.source) {
    case LyricSource::Krc:
        id = candidate.kugouHash;
        break;
    case LyricSource::Qrc:
        id = candidate.songid;
        break;
    case LyricSource::Lrc:
        id = candidate.songmid;
        break;
    case LyricSource::Yrc:
        id = candidate.neteaseSongId;
        break;
    case LyricSource::Soda:
        id = candidate.sodaSongId;
        break;
    case LyricSource::Lrclib:
        id = std::to_wstring(candidate.lrclibId);
        break;
    case LyricSource::LocalLrc:
    case LyricSource::LocalAudio:
        id = candidate.localPath;
        break;
    }
    return std::to_wstring(static_cast<int>(candidate.source)) + L"|" + id;
}

void releaseResultPayload(const MSG& msg) {
    if (msg.message == kMsgCandidatesReady) {
        delete reinterpret_cast<CandidatesBatchPayload*>(msg.lParam);
    } else if (msg.message == kMsgPreviewLyricReady) {
        delete reinterpret_cast<std::tuple<int, bool, std::vector<LyricLine>, SongInfo>*>(
            msg.lParam);
    } else if (msg.message == kMsgAiSecondaryReady) {
        delete reinterpret_cast<AiSecondaryPayload*>(msg.lParam);
    } else if (msg.message == kMsgAiTrackMatchReady) {
        delete reinterpret_cast<AiTrackMatchPayload*>(msg.lParam);
    }
}

void discardPendingResults(HWND hwnd) {
    if (!hwnd)
        return;
    MSG msg{};
    while (PeekMessageW(&msg, hwnd, kMsgCandidatesReady, kMsgAiMenuCommand, PM_REMOVE))
        releaseResultPayload(msg);
}

bool hasVisibleText(const std::wstring& text) {
    return text.find_first_not_of(L" \t\r\n\x3000") != std::wstring::npos;
}

struct ScrollBarGeometry {
    float trackTop = 0.0f;
    float thumbHeight = 0.0f;
    float usable = 0.0f;
};

ScrollBarGeometry scrollBarGeometry(float viewHeight, float contentHeight) {
    const float trackHeight = std::max(0.0f, viewHeight - kScrollBarInset * 2.0f);
    const float thumbHeight = std::min(
        trackHeight, std::max(20.0f, trackHeight * viewHeight / std::max(1.0f, contentHeight)));
    return {kScrollBarInset, thumbHeight, std::max(0.0f, trackHeight - thumbHeight)};
}

float scrollBarThumbY(const ScrollBarGeometry& bar, float scrollY, float maxScroll) {
    if (maxScroll <= 0.0f || bar.usable <= 0.0f)
        return bar.trackTop;
    return bar.trackTop + scrollY / maxScroll * bar.usable;
}

} // namespace

struct ManualSearchDialog::Impl : std::enable_shared_from_this<ManualSearchDialog::Impl> {
    struct TextField {
        fluent::TextEditBuffer buffer;
        std::wstring cue;
        float scrollX = 0.0f;
    };

    struct CandidateItem {
        std::wstring text;
        int candidateIndex = -1; // -1 表示分组标题
        bool header = false;
    };

    HWND hwnd = nullptr;
    HWND notifyHwnd = nullptr; // 关闭时向托盘窗口投递 kMsgDialogClosed
    bool backdrop = false;
    // 关闭收尾期间忽略缩放/DPI 触发的重排，只让窗口先缩到 1×1 再销毁。
    bool closing = false;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);

    fluent::FluentDialogSurface surface;
    fluent::CompositedScrollView candidateScrollView;
    bool candidateContentDirty = true;

    TextField titleEdit;
    TextField artistEdit;
    bool searching = false;
    UINT_PTR searchGeneration = 0;
    UINT_PTR previewGeneration = 0;

    LyricProvider* provider = nullptr;
    std::wstring targetTitle;
    std::wstring targetArtist;
    int64_t targetDurationMs = 0;
    std::wstring targetNeteaseSongId;
    SmtcPlayerType targetPlayer = SmtcPlayerType::Unknown;
    std::wstring targetAlbum;
    std::wstring targetSourceAppId;

    bool targetIsSoda() const { return targetPlayer == SmtcPlayerType::Soda; }
    bool targetIsNetease() const { return targetPlayer == SmtcPlayerType::NetEase; }

    std::vector<SearchCandidate> candidates;
    std::unordered_set<std::wstring> candidateKeys;
    std::vector<CandidateItem> candidateItems;
    int selectedItemRow = -1;
    int selectedIdx = -1;
    int hoverItemRow = -1;

    ManualSearchPreview preview;
    int64_t playbackPositionMs = 0;

    ManualSearchAiServices ai;
    ManualSearchAiSettings aiSettings; // layout 时读取的快照，绘制与命中测试共用
    // 该类辅助歌词可由 AI 生成（服务可用且至少一个版本适用）；layout 时计算。
    bool aiTranslationOnToggle = false;
    bool aiRomanizationOnToggle = false;
    uint64_t aiGeneration = 0;
    uint64_t aiTranslationRequest = 0; // 在途请求代次，0 表示空闲
    uint64_t aiRomanizationRequest = 0;
    uint64_t aiTranslationToken = 0;
    uint64_t aiRomanizationToken = 0;
    AiTranslationStyle aiTranslationRequestStyle = AiTranslationStyle::Standard;
    AiTranslationStyle aiTranslationStyle = AiTranslationStyle::Standard; // 预览中 AI 翻译的版本
    uint64_t aiFillRequest = 0;
    uint64_t aiFillToken = 0;
    uint64_t secondaryMenuSerial = 0; // 「译」「音」菜单序号，用于异步结果返回后刷新
    AiSecondaryKind secondaryMenuKind = AiSecondaryKind::Translation;
    std::wstring aiMessage; // 最近一次 AI 操作的结果或失败原因

    float candidateScroll = 0.0f;
    int candidateWheelAccum = 0;
    bool candidateScrollDragging = false;
    float candidateScrollGrabDy = 0.0f;

    fluent::CaptionBar caption;
    fluent::ControlMotion motion{kMotionTimer};
    D2D1_RECT_F titleEditRect{};
    D2D1_RECT_F artistEditRect{};
    D2D1_RECT_F aiFillRect{};
    D2D1_RECT_F searchRect{};
    D2D1_RECT_F workspaceRect{};
    D2D1_RECT_F candidateListRect{};
    D2D1_RECT_F previewRect{};
    D2D1_RECT_F previewRomanizationRect{};
    D2D1_RECT_F previewTranslationRect{};
    D2D1_RECT_F advanceRect{};
    D2D1_RECT_F delayRect{};
    D2D1_RECT_F aiStatusRect{};
    D2D1_RECT_F applyRect{};
    D2D1_RECT_F cancelRect{};

    int hoverId = 0;
    int pressedId = 0;
    int focusedId = kIdTitleEdit;
    bool focusVisible = false;

    ManualSearchDialog::ApplyCallback onApply;

    ~Impl() = default;

    static LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        Impl* self = nullptr;
        if (msg == WM_NCCREATE) {
            self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            self->hwnd = h;
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<Impl*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        }
        if (self) {
            const auto guard = self->shared_from_this();
            return self->handle(h, msg, wp, lp);
        }
        return DefWindowProcW(h, msg, wp, lp);
    }

    static bool contains(const D2D1_RECT_F& rect, float x, float y) {
        return x >= rect.left && x < rect.right && y >= rect.top && y < rect.bottom;
    }

    static bool isCtrlDown() {
        return (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    }

    static bool isShiftDown() {
        return (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    }

    TextField* editFor(int id) {
        if (id == kIdTitleEdit)
            return &titleEdit;
        if (id == kIdArtistEdit)
            return &artistEdit;
        return nullptr;
    }

    const TextField* editFor(int id) const {
        if (id == kIdTitleEdit)
            return &titleEdit;
        if (id == kIdArtistEdit)
            return &artistEdit;
        return nullptr;
    }

    void editChanged() {
        if (hwnd)
            surface.invalidate();
    }

    bool handleEditKey(WPARAM key) {
        TextField* field = editFor(focusedId);
        if (!field)
            return false;

        if (!field->buffer.handleKey(hwnd, key, isCtrlDown(), isShiftDown(),
                                     kSearchFieldEditOptions))
            return false;
        editChanged();
        return true;
    }

    bool handleCharacter(wchar_t character) {
        TextField* field = editFor(focusedId);
        if (!field || character < L' ' || character == 0x7f)
            return false;
        field->buffer.replaceSelection(std::wstring(1, character), kSearchFieldEditOptions);
        editChanged();
        return true;
    }

    void invalidatePreview() {
        const float scale = surface.dipScale();
        const RECT dirty{static_cast<LONG>(std::floor(previewRect.left * scale)),
                         static_cast<LONG>(std::floor(previewRect.top * scale)),
                         static_cast<LONG>(std::ceil(previewRect.right * scale)),
                         static_cast<LONG>(std::ceil(previewRect.bottom * scale))};
        surface.invalidate(&dirty);
    }

    void setPreviewLines(const std::vector<LyricLine>& lines) {
        preview.setLines(lines, playbackPositionMs);
        layout();
        surface.invalidate();
    }

    // 预览当前显示的是该版本的 AI 翻译。
    bool previewHasAiTranslation(AiTranslationStyle style) const {
        return preview.hasAiSecondary(AiSecondaryKind::Translation) &&
               aiTranslationStyle == style;
    }

    bool aiSecondaryAvailable() const {
        return ai.requestSecondary && aiSettings.secondaryEnabled && !preview.lines().empty();
    }

    // 服务可用且预览歌词适用时，菜单提供「AI 生成」分组。
    bool aiAvailableOnToggle(AiSecondaryKind kind) const {
        return aiSecondaryAvailable() && ai_secondary::eligible(preview.lines(), kind);
    }

    bool translationToggleVisible() const {
        return preview.hasTranslation() || aiTranslationOnToggle;
    }

    bool romanizationToggleVisible() const {
        return preview.hasRomanization() || aiRomanizationOnToggle;
    }

    // 「不显示」：隐藏该类辅助歌词并取消在途的 AI 生成。
    void hideSecondary(AiSecondaryKind kind) {
        cancelAiSecondaryKind(kind);
        if (kind == AiSecondaryKind::Translation) {
            if (preview.showTranslation())
                preview.toggleTranslation();
        } else if (preview.showRomanization()) {
            preview.toggleRomanization();
        }
        runtime_log::writef(L"[action][manual-search] preview-%ls=off",
                            kind == AiSecondaryKind::Translation ? L"translation"
                                                                 : L"romanization");
        surface.invalidate();
    }

    bool aiFillVisible() const {
        return ai.requestTrackMatch && aiSettings.trackMatchEnabled;
    }

    // 「AI 填充」随「AI 辅助识别歌曲」开关显示；服务未就绪时点击只提示到设置中处理。
    bool reportAiUnavailable() {
        if (aiSettings.serviceConfigured)
            return false;
        aiMessage = L"请先在设置中配置 AI 服务（接口地址、API Key 和模型）";
        surface.invalidate();
        return true;
    }

    uint64_t& aiSecondaryRequest(AiSecondaryKind kind) {
        return kind == AiSecondaryKind::Translation ? aiTranslationRequest
                                                    : aiRomanizationRequest;
    }

    uint64_t& aiSecondaryToken(AiSecondaryKind kind) {
        return kind == AiSecondaryKind::Translation ? aiTranslationToken : aiRomanizationToken;
    }

    void cancelAiSecondaryKind(AiSecondaryKind kind) {
        aiSecondaryRequest(kind) = 0;
        if (const uint64_t token = std::exchange(aiSecondaryToken(kind), 0);
            token != 0 && ai.cancelSecondary)
            ai.cancelSecondary(token);
    }

    // 候选或搜索目标变化后，在途的 AI 补全结果不再对应当前预览。
    void cancelAiSecondary() {
        cancelAiSecondaryKind(AiSecondaryKind::Translation);
        cancelAiSecondaryKind(AiSecondaryKind::Romanization);
    }

    void cancelAiFill() {
        aiFillRequest = 0;
        if (const uint64_t token = std::exchange(aiFillToken, 0);
            token != 0 && ai.cancelTrackMatch)
            ai.cancelTrackMatch(token);
    }

    void dismissSecondaryMenu() {
        if (fluent::FluentMenu::isOpen(secondaryMenuSerial))
            fluent::FluentMenu::dismiss();
    }

    std::wstring aiStatusText() const {
        if (aiFillRequest != 0)
            return L"正在识别歌名和歌手…";
        if (aiTranslationRequest != 0)
            return std::wstring(L"正在生成 AI 翻译（") +
                   aiTranslationStyleLabel(aiTranslationRequestStyle) + L"）…";
        if (aiRomanizationRequest != 0)
            return L"正在生成 AI 罗马音…";
        if (!aiMessage.empty())
            return aiMessage;
        if (searching && !candidates.empty())
            return L"正在继续加载更多来源…";
        return {};
    }

    std::optional<ManualSearchAiService> loadAiService() {
        std::optional<ManualSearchAiService> service =
            ai.loadService ? ai.loadService() : std::nullopt;
        if (!service) {
            aiMessage = L"AI 服务未配置完成，请在设置中检查";
            layout();
            surface.invalidate();
        }
        return service;
    }

    // 「译」「音」菜单：与辅助歌词菜单一致，分「接口提供」和「AI 生成」两组，勾选表示预览当前使用的内容。
    // 勾选项保持可用以统一选中样式，再次选择当前项不会重复请求。
    std::vector<fluent::FluentMenuItem> secondaryMenuItems(AiSecondaryKind kind) const {
        const bool translation = kind == AiSecondaryKind::Translation;
        std::vector<fluent::FluentMenuItem> items;
        auto groupHeader = [](const wchar_t* text) {
            fluent::FluentMenuItem item;
            item.text = text;
            item.enabled = false;
            return item;
        };
        auto separator = [] {
            fluent::FluentMenuItem item;
            item.separator = true;
            return item;
        };
        const bool shown = translation ? preview.showTranslation() : preview.showRomanization();
        const bool pending =
            (translation ? aiTranslationRequest : aiRomanizationRequest) != 0;
        const bool generated = preview.hasAiSecondary(kind);

        fluent::FluentMenuItem hide;
        hide.id = translation ? kAiMenuHideTranslation : kAiMenuHideRomanization;
        hide.text = translation ? L"不显示翻译" : L"不显示罗马音";
        hide.checked = !shown && !pending;
        items.push_back(std::move(hide));
        items.push_back(separator());

        const bool sourceAvailable = preview.hasSourceSecondary(kind);
        items.push_back(groupHeader(L"接口提供"));
        fluent::FluentMenuItem source;
        source.id = translation ? kAiMenuRestoreTranslation : kAiMenuRestoreRomanization;
        source.text = translation ? L"原翻译" : L"原罗马音";
        source.enabled = sourceAvailable;
        source.checked = sourceAvailable && shown && !generated && !pending;
        if (!sourceAvailable)
            source.rightText = L"未提供";
        items.push_back(std::move(source));

        if (translation ? aiTranslationOnToggle : aiRomanizationOnToggle) {
            items.push_back(separator());
            items.push_back(groupHeader(L"AI 生成"));
            if (translation) {
                for (int i = 0; i < kAiTranslationStyleCount; ++i) {
                    const auto style = static_cast<AiTranslationStyle>(i);
                    const bool pendingStyle = pending && aiTranslationRequestStyle == style;
                    fluent::FluentMenuItem option;
                    option.id = kAiMenuTranslationStyleBase + i;
                    option.text = aiTranslationStyleLabel(style);
                    option.checked = pending ? pendingStyle
                                             : shown && previewHasAiTranslation(style);
                    if (pendingStyle)
                        option.rightText = L"生成中…";
                    items.push_back(std::move(option));
                }
            } else {
                fluent::FluentMenuItem option;
                option.id = kAiMenuRomanization;
                option.text = L"AI 罗马音";
                option.checked = pending || (shown && generated);
                if (pending)
                    option.rightText = L"生成中…";
                items.push_back(std::move(option));
            }
        }
        return items;
    }

    void showSecondaryMenu(AiSecondaryKind kind) {
        layout();
        surface.invalidate();
        const bool translation = kind == AiSecondaryKind::Translation;
        if (translation ? !translationToggleVisible() : !romanizationToggleVisible())
            return;
        // AI 辅助歌词不可用时不提供菜单，按钮直接切换接口提供的辅助歌词。
        if (!aiSecondaryAvailable()) {
            toggleSourceSecondary(kind);
            return;
        }
        const D2D1_RECT_F& anchor = translation ? previewTranslationRect : previewRomanizationRect;
        const float scale = surface.dipScale();
        POINT point{static_cast<LONG>(std::lround(anchor.left * scale)),
                    static_cast<LONG>(std::lround(anchor.bottom * scale))};
        ClientToScreen(hwnd, &point);
        HWND owner = hwnd;
        auto aliveFlag = alive;
        const UINT_PTR menuPreviewGen = previewGeneration;
        secondaryMenuKind = kind;
        secondaryMenuSerial = fluent::FluentMenu::show(
            owner, point, secondaryMenuItems(kind),
            [owner, aliveFlag, menuPreviewGen](int command) {
                if (aliveFlag->load())
                    PostMessageW(owner, kMsgAiMenuCommand, static_cast<WPARAM>(command),
                                 static_cast<LPARAM>(menuPreviewGen));
            });
    }

    void toggleSourceSecondary(AiSecondaryKind kind) {
        // 关闭 AI 前已生成的结果先恢复为接口内容，避免切换的是 AI 版本。
        if (preview.hasAiSecondary(kind)) {
            restoreAiSecondary(kind);
            return;
        }
        aiSecondaryRequest(kind) = 0;
        const bool translation = kind == AiSecondaryKind::Translation;
        if (translation)
            preview.toggleTranslation();
        else
            preview.toggleRomanization();
        runtime_log::writef(L"[action][manual-search] preview-%ls=%ls",
                            translation ? L"translation" : L"romanization",
                            (translation ? preview.showTranslation() : preview.showRomanization())
                                ? L"on"
                                : L"off");
        surface.invalidate();
    }

    // AI 结果异步返回后，原地刷新仍打开的「译」「音」菜单。
    void refreshSecondaryMenu() {
        if (fluent::FluentMenu::isOpen(secondaryMenuSerial))
            fluent::FluentMenu::refresh(secondaryMenuSerial, secondaryMenuItems(secondaryMenuKind));
    }

    void requestAiSecondary(AiSecondaryKind kind,
                            AiTranslationStyle style = AiTranslationStyle::Standard) {
        layout();
        surface.invalidate();
        const auto& lines = preview.lines();
        const bool translation = kind == AiSecondaryKind::Translation;
        const bool generated = translation ? previewHasAiTranslation(style)
                                           : preview.hasAiSecondary(kind);
        const bool samePending = aiSecondaryRequest(kind) != 0 &&
                                 (!translation || aiTranslationRequestStyle == style);
        if (!aiSecondaryAvailable() || generated || samePending ||
            selectedIdx < 0 || selectedIdx >= static_cast<int>(candidates.size()) ||
            !ai_secondary::eligible(lines, kind))
            return;
        const std::optional<ManualSearchAiService> service = loadAiService();
        if (!service)
            return;

        const auto& candidate = candidates[selectedIdx];
        AiSecondaryRequest request;
        request.service = service->service;
        request.kind = kind;
        request.style = style;
        request.title = candidate.name;
        request.artist = candidate.singer;
        request.cacheDir = service->secondaryCacheDir;
        request.lines.reserve(lines.size());
        for (const auto& line : lines)
            request.lines.push_back(line.text);

        const uint64_t generation = ++aiGeneration;
        cancelAiSecondaryKind(kind);
        aiSecondaryRequest(kind) = generation;
        if (translation)
            aiTranslationRequestStyle = style;
        aiMessage.clear();
        runtime_log::writef(L"[action][manual-search] ai-secondary request kind=%ls style=%S "
                            L"lines=%zu name=\"%ls\"",
                            translation ? L"translation" : L"romanization",
                            aiTranslationStyleCode(style), request.lines.size(),
                            candidate.name.c_str());
        aiSecondaryToken(kind) = ai.requestSecondary(
            std::move(request),
            [hwndCopy = hwnd, aliveFlag = alive, previewGen = previewGeneration, generation,
             hash = ai_secondary::contentHash(lines), kind, style](AiSecondaryResult result) {
                if (!aliveFlag->load())
                    return;
                auto* payload = new AiSecondaryPayload{previewGen, generation, hash,
                                                       kind,       style,      std::move(result)};
                if (!PostMessageW(hwndCopy, kMsgAiSecondaryReady, 0,
                                  reinterpret_cast<LPARAM>(payload)))
                    delete payload;
            });
        surface.invalidate();
    }

    void restoreAiSecondary(AiSecondaryKind kind) {
        cancelAiSecondaryKind(kind); // 在途的其他版本结果不再覆盖用户的恢复选择
        if (preview.hasAiSecondary(kind))
            preview.restoreSourceSecondary(kind);
        showSecondary(kind);
        aiMessage.clear();
        runtime_log::writef(L"[action][manual-search] ai-secondary restore kind=%ls",
                            kind == AiSecondaryKind::Translation ? L"translation"
                                                                 : L"romanization");
        layout();
        surface.invalidate();
    }

    // 菜单中选择某个来源时同时显示该类辅助歌词。
    void showSecondary(AiSecondaryKind kind) {
        if (kind == AiSecondaryKind::Translation) {
            if (preview.hasTranslation() && !preview.showTranslation())
                preview.toggleTranslation();
        } else if (preview.hasRomanization() && !preview.showRomanization()) {
            preview.toggleRomanization();
        }
        surface.invalidate();
    }

    void selectAiSecondary(AiSecondaryKind kind, AiTranslationStyle style) {
        const bool generated = kind == AiSecondaryKind::Translation
                                   ? previewHasAiTranslation(style)
                                   : preview.hasAiSecondary(kind);
        if (generated) {
            cancelAiSecondaryKind(kind); // 改回已生成的版本时，作废在途的其他版本请求
            showSecondary(kind);
        } else {
            requestAiSecondary(kind, style);
        }
    }

    void handleAiSecondaryReady(AiSecondaryPayload& payload) {
        layout(); // 重新读取 AI 设置；已停用时下方条件会丢弃结果
        uint64_t& request = aiSecondaryRequest(payload.kind);
        if (payload.previewGeneration != previewGeneration || request == 0 ||
            request != payload.aiGeneration) {
            surface.invalidate();
            refreshSecondaryMenu();
            return;
        }
        request = 0;
        aiSecondaryToken(payload.kind) = 0;
        if (payload.contentHash != ai_secondary::contentHash(preview.lines())) {
            surface.invalidate();
            refreshSecondaryMenu();
            return;
        }
        size_t filled = 0;
        if (payload.result.ok) {
            for (const auto& text : payload.result.lines)
                filled += text.empty() ? 0 : 1;
        }
        const bool translation = payload.kind == AiSecondaryKind::Translation;
        if (filled == 0) {
            const std::wstring reason = payload.result.ok || payload.result.error.empty()
                                            ? std::wstring(L"AI 没有返回可用内容")
                                            : payload.result.error;
            aiMessage = L"AI 补全失败：" + reason;
            runtime_log::writef(L"[action][manual-search] ai-secondary failed kind=%ls "
                                L"error=\"%ls\"",
                                translation ? L"translation" : L"romanization", reason.c_str());
            surface.invalidate();
            refreshSecondaryMenu();
            return;
        }
        preview.applyAiSecondary(payload.kind, std::move(payload.result.lines));
        if (translation)
            aiTranslationStyle = payload.style;
        aiMessage.clear();
        runtime_log::writef(L"[action][manual-search] ai-secondary applied kind=%ls lines=%zu "
                            L"source=%ls",
                            translation ? L"translation" : L"romanization", filled,
                            payload.result.fromCache ? L"cache" : L"service");
        layout();
        surface.invalidate();
        refreshSecondaryMenu();
    }

    void requestAiFill() {
        layout();
        surface.invalidate();
        if (!isEnabled(kIdAiFillButton) || reportAiUnavailable())
            return;
        const std::optional<ManualSearchAiService> service = loadAiService();
        if (!service)
            return;

        AiTrackMatchRequest request;
        request.service = service->trackMatchService.model.empty() ? service->service
                                                                   : service->trackMatchService;
        request.title = titleEdit.buffer.text;
        request.artist = artistEdit.buffer.text;
        request.album = targetAlbum;
        request.sourceApp = targetSourceAppId;
        request.durationMs = targetDurationMs;
        request.cacheDir = service->trackMatchCacheDir;

        const uint64_t generation = ++aiGeneration;
        cancelAiFill();
        aiFillRequest = generation;
        aiMessage.clear();
        runtime_log::writef(L"[action][manual-search] ai-fill request title=\"%ls\" "
                            L"artist=\"%ls\"",
                            request.title.c_str(), request.artist.c_str());
        aiFillToken = ai.requestTrackMatch(
            std::move(request),
            [hwndCopy = hwnd, aliveFlag = alive, generation](AiTrackMatchResult result) {
                if (!aliveFlag->load())
                    return;
                auto* payload = new AiTrackMatchPayload{generation, std::move(result)};
                if (!PostMessageW(hwndCopy, kMsgAiTrackMatchReady, 0,
                                  reinterpret_cast<LPARAM>(payload)))
                    delete payload;
            });
        surface.invalidate();
    }

    void handleAiTrackMatchReady(const AiTrackMatchPayload& payload) {
        layout();
        if (aiFillRequest == 0 || payload.aiGeneration != aiFillRequest) {
            surface.invalidate();
            return;
        }
        aiFillRequest = 0;
        aiFillToken = 0;
        const auto& result = payload.result;
        if (!result.ok) {
            aiMessage = L"AI 识别失败：" +
                        (result.error.empty() ? std::wstring(L"未知错误") : result.error);
        } else if (!result.found) {
            aiMessage = L"AI 未识别出其他歌名";
        } else {
            titleEdit.buffer.reset(result.title, false);
            titleEdit.scrollX = 0.0f;
            artistEdit.buffer.reset(result.artist, false);
            artistEdit.scrollX = 0.0f;
            aiMessage = L"已填入 AI 识别的歌名和歌手";
        }
        runtime_log::writef(L"[action][manual-search] ai-fill result ok=%d found=%d "
                            L"title=\"%ls\" artist=\"%ls\"",
                            result.ok ? 1 : 0, result.found ? 1 : 0, result.title.c_str(),
                            result.artist.c_str());
        surface.invalidate();
    }

    void createControls() {
        titleEdit.cue = L"歌名";
        titleEdit.buffer.reset(targetTitle, false);
        artistEdit.cue = L"歌手";
        artistEdit.buffer.reset(targetArtist, false);

        preview.setState(ManualSearchPreviewState::Empty, hwnd);
        searching = false;
        focusedId = kIdTitleEdit;
        focusVisible = false;
        candidateScroll = 0.0f;
        candidateScrollView.setOffset(0.0f);
        candidateWheelAccum = 0;
        candidateScrollDragging = false;
        preview.resetView(playbackPositionMs);
    }

    void layout() {
        aiSettings = ai.settings ? ai.settings() : ManualSearchAiSettings{};
        // AI 已停用时撤下预览中的 AI 结果并作废在途请求，预览回到接口内容。
        if (!aiSettings.secondaryEnabled) {
            cancelAiSecondary();
            for (const auto kind : {AiSecondaryKind::Translation, AiSecondaryKind::Romanization}) {
                if (preview.hasAiSecondary(kind))
                    preview.restoreSourceSecondary(kind);
            }
        }
        if (!aiFillVisible())
            cancelAiFill();
        aiTranslationOnToggle = aiAvailableOnToggle(AiSecondaryKind::Translation);
        aiRomanizationOnToggle = aiAvailableOnToggle(AiSecondaryKind::Romanization);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const float scale = surface.dipScale();
        const float clientWidth = std::max(0.0f, static_cast<float>(rc.right - rc.left) / scale);
        const auto content = fluent::centeredDialogLayout(clientWidth);
        const float w = content.width;
        const float h = std::max(0.0f, static_cast<float>(rc.bottom - rc.top) / scale);
        const float pad = fluent::metrics::pagePadding;
        const float gap = fluent::metrics::controlGap;
        const float controlH = fluent::metrics::controlHeight;

        // 输入框上方留出字段标签的高度。
        const float inputY = caption.contentTop(pad) + 22.0f;
        const float searchW = 104.0f;
        const float aiFillW = aiFillVisible() ? 96.0f : 0.0f;
        const float aiFillSpace = aiFillW > 0.0f ? aiFillW + gap : 0.0f;
        const float fieldsW =
            std::max(80.0f, w - 2.0f * pad - 2.0f * gap - searchW - aiFillSpace);
        const float titleW = fieldsW * 0.68f;
        titleEditRect = D2D1::RectF(pad, inputY, pad + titleW, inputY + controlH);
        artistEditRect = D2D1::RectF(pad + titleW + gap, inputY,
                                     pad + fieldsW + gap, inputY + controlH);
        searchRect = D2D1::RectF(w - pad - searchW, inputY, w - pad, inputY + controlH);
        aiFillRect = aiFillW > 0.0f
                         ? D2D1::RectF(searchRect.left - gap - aiFillW, inputY,
                                       searchRect.left - gap, inputY + controlH)
                         : D2D1_RECT_F{};

        const float contentTop = inputY + controlH + fluent::metrics::sectionGap;
        const float buttonH = controlH;
        const float buttonY = std::max(contentTop, h - pad - buttonH);
        const float contentBottom = std::max(contentTop, buttonY - fluent::metrics::sectionGap);
        const float workspaceW = std::max(0.0f, w - 2.0f * pad);
        workspaceRect = D2D1::RectF(pad, contentTop, pad + workspaceW, contentBottom);
        candidateListRect = workspaceRect;
        previewRect = {};
        advanceRect = {};
        delayRect = {};
        aiStatusRect = {};
        if (!candidates.empty()) {
            const float listW = std::min(workspaceW, std::clamp(workspaceW * 0.36f, 168.0f, 360.0f));
            candidateListRect.right = pad + listW;
            const float previewLeft = candidateListRect.right + 1.0f;
            const float toolsY = std::max(contentTop, contentBottom - gap - controlH);
            previewRect = D2D1::RectF(previewLeft, contentTop, workspaceRect.right,
                                      std::max(contentTop, toolsY - gap));
            const float timingW = 100.0f;
            const float toolsLeft = previewLeft + 18.0f;
            advanceRect = D2D1::RectF(toolsLeft, toolsY, toolsLeft + timingW, toolsY + controlH);
            delayRect = D2D1::RectF(advanceRect.right + gap, toolsY,
                                    advanceRect.right + gap + timingW, toolsY + controlH);
            aiStatusRect = D2D1::RectF(delayRect.right + 2.0f * gap, toolsY,
                                       std::max(delayRect.right + 2.0f * gap,
                                                previewRect.right - 18.0f),
                                       toolsY + controlH);
        } else {
            candidateScrollView.layout({}, 0.0f, surface.dpi());
            preview.hideScroll(surface.dpi());
        }
        preview.layoutToggleButtons(previewRect, romanizationToggleVisible(),
                                    translationToggleVisible(), previewRomanizationRect,
                                    previewTranslationRect);

        const float cancelW = 88.0f;
        const float applyW = 120.0f;
        cancelRect = D2D1::RectF(w - pad - cancelW, buttonY, w - pad, buttonY + buttonH);
        applyRect = D2D1::RectF(w - pad - cancelW - gap - applyW, buttonY,
                                w - pad - cancelW - gap, buttonY + buttonH);
        fluent::offsetDialogRects(content.offsetX, {
            &titleEditRect, &artistEditRect, &aiFillRect, &searchRect, &workspaceRect,
            &candidateListRect, &previewRect, &previewRomanizationRect, &previewTranslationRect,
            &advanceRect, &delayRect, &aiStatusRect, &applyRect, &cancelRect});
        candidateScroll = std::clamp(candidateScroll, 0.0f, candidateMaxScroll());
    }

    float candidateItemHeight(int row) const {
        if (row < 0 || row >= static_cast<int>(candidateItems.size()))
            return 0.0f;
        return candidateItems[row].header ? kCandidateHeaderHeight : kCandidateRowHeight;
    }

    float candidateContentHeight() const {
        float height = 0.0f;
        for (int i = 0; i < static_cast<int>(candidateItems.size()); ++i)
            height += candidateItemHeight(i);
        return height;
    }

    float candidateMaxScroll() const {
        return std::max(0.0f, candidateContentHeight() -
                                  (candidateListRect.bottom - candidateListRect.top));
    }

    int candidateRowAt(float y) const {
        if (y < candidateListRect.top || y > candidateListRect.bottom)
            return -1;
        float localY = y - candidateListRect.top + candidateScroll;
        if (localY < 0.0f)
            return -1;
        for (int row = 0; row < static_cast<int>(candidateItems.size()); ++row) {
            const float rowH = candidateItemHeight(row);
            if (localY < rowH)
                return row;
            localY -= rowH;
        }
        return -1;
    }

    bool candidateHasScroll() const {
        return candidateContentHeight() > candidateListRect.bottom - candidateListRect.top;
    }

    bool isCandidateScrollBarHit(float x) const {
        return candidateHasScroll() && x >= candidateListRect.right - kScrollBarHitWidth;
    }

    void scrollCandidatesBy(int delta) {
        candidateScrollView.scrollBy(-static_cast<float>(delta) / WHEEL_DELTA *
                                     3.0f * kCandidateRowHeight);
    }

    void ensureCandidateVisible(int row) {
        if (row < 0 || row >= static_cast<int>(candidateItems.size()))
            return;
        float top = 0.0f;
        for (int i = 0; i < row; ++i)
            top += candidateItemHeight(i);
        const float bottom = top + candidateItemHeight(row);
        const float viewHeight = candidateListRect.bottom - candidateListRect.top;
        if (top < candidateScroll)
            candidateScroll = top;
        else if (bottom > candidateScroll + viewHeight)
            candidateScroll = bottom - viewHeight;
        candidateScroll = std::clamp(candidateScroll, 0.0f, candidateMaxScroll());
    }

    int nextCandidateRow(int from, int direction) const {
        int row = from;
        while (true) {
            row += direction;
            if (row < 0 || row >= static_cast<int>(candidateItems.size()))
                return -1;
            if (!candidateItems[row].header && candidateItems[row].candidateIndex >= 0)
                return row;
        }
    }

    bool beginCandidateScrollDrag(float x, float y) {
        if (!isCandidateScrollBarHit(x))
            return false;
        const float viewHeight = candidateListRect.bottom - candidateListRect.top;
        const auto bar = scrollBarGeometry(viewHeight, candidateContentHeight());
        const float thumbY = candidateListRect.top +
                             scrollBarThumbY(bar, candidateScroll, candidateMaxScroll());
        if (y >= thumbY && y <= thumbY + bar.thumbHeight) {
            candidateScrollDragging = true;
            candidateScrollGrabDy = y - thumbY;
            SetCapture(hwnd);
        } else {
            candidateScroll = std::clamp(
                candidateScroll + (y < thumbY ? -viewHeight : viewHeight), 0.0f,
                candidateMaxScroll());
            surface.invalidate();
            SetCapture(hwnd);
        }
        return true;
    }

    void updateCandidateScrollDrag(float y) {
        if (!candidateScrollDragging)
            return;
        const float viewHeight = candidateListRect.bottom - candidateListRect.top;
        const auto bar = scrollBarGeometry(viewHeight, candidateContentHeight());
        if (bar.usable > 0.0f) {
            const float localY = y - candidateListRect.top;
            candidateScroll = std::clamp(
                (localY - bar.trackTop - candidateScrollGrabDy) / bar.usable *
                    candidateMaxScroll(),
                0.0f, candidateMaxScroll());
        }
        surface.invalidate();
    }

    void drawTextField(fluent::FluentDialogSurface::Painter& painter,
                       const D2D1_RECT_F& rect, TextField& field, int id) {
        const auto& p = fluent::palette();
        const bool focused = focusedId == id && GetFocus() == hwnd;
        painter.drawText(field.cue, painter.textFormat(fluent::font_sizes::caption, 600, false, true),
                         D2D1::RectF(rect.left, rect.top - 23.0f, rect.right, rect.top - 4.0f),
                         p.accent);
        painter.fillRoundRect(p.cardFill, rect);
        painter.strokeRoundRect(focused ? p.accent : p.controlStroke, rect);

        auto* format = painter.textFormat(fluent::font_sizes::body, 400, false, true);
        if (!format)
            return;
        const D2D1_RECT_F textRect =
            D2D1::RectF(rect.left + 12.0f, rect.top, rect.right - 12.0f, rect.bottom);
        if (!focused) {
            field.scrollX = 0.0f;
            painter.drawTrimmedText(field.buffer.text, format, textRect, p.text);
            return;
        }

        const float width = std::max(1.0f, textRect.right - textRect.left - 1.0f);
        auto* layout = painter.textLayout(field.buffer.text, format, width,
                                          textRect.bottom - textRect.top);
        if (!layout)
            return;
        DWRITE_TEXT_METRICS metrics{};
        layout->GetMetrics(&metrics);
        float caretX = 0.0f;
        if (!field.buffer.text.empty()) {
            const bool atEnd = field.buffer.caret >= field.buffer.text.size();
            const auto index =
                static_cast<UINT32>(atEnd ? field.buffer.text.size() - 1 : field.buffer.caret);
            float caretY = 0.0f;
            DWRITE_HIT_TEST_METRICS caretMetrics{};
            layout->HitTestTextPosition(index, atEnd, &caretX, &caretY, &caretMetrics);
        }
        const float maxScroll = std::max(0.0f, metrics.widthIncludingTrailingWhitespace - width);
        field.scrollX = std::clamp(field.scrollX, 0.0f, maxScroll);
        if (caretX < field.scrollX)
            field.scrollX = caretX;
        else if (caretX > field.scrollX + width)
            field.scrollX = caretX - width;

        const float originX = textRect.left - field.scrollX;
        auto* target = painter.target();
        target->PushAxisAlignedClip(textRect, D2D1_ANTIALIAS_MODE_ALIASED);
        const auto start = static_cast<UINT32>(field.buffer.selectionStart());
        const auto length =
            static_cast<UINT32>(field.buffer.selectionEnd() - field.buffer.selectionStart());
        if (length > 0) {
            UINT32 count = 0;
            layout->HitTestTextRange(start, length, originX, textRect.top, nullptr, 0, &count);
            if (count > 0) {
                std::vector<DWRITE_HIT_TEST_METRICS> spans(count);
                if (auto* brush = painter.brush(p.listSelected);
                    brush && SUCCEEDED(layout->HitTestTextRange(start, length, originX, textRect.top,
                                                              spans.data(), count, &count))) {
                    for (UINT32 i = 0; i < count; ++i) {
                        const auto& span = spans[i];
                        target->FillRectangle(D2D1::RectF(span.left, span.top, span.left + span.width,
                                                        span.top + span.height), brush);
                    }
                }
            }
        }
        painter.drawTextLayout(layout, D2D1::Point2F(originX, textRect.top), p.text);
        if (auto* brush = painter.brush(p.accent)) {
            const float x = originX + caretX;
            target->FillRectangle(D2D1::RectF(x, textRect.top + 7.0f, x + 1.0f,
                                             textRect.bottom - 7.0f), brush);
        }
        target->PopAxisAlignedClip();
    }

    bool isEnabled(int id) const {
        if (id == kIdSearchButton)
            return hasVisibleText(titleEdit.buffer.text) || hasVisibleText(artistEdit.buffer.text);
        if (id == kIdAiFillButton)
            return aiFillVisible() && aiFillRequest == 0 &&
                   hasVisibleText(titleEdit.buffer.text);
        if (id == kIdCandidateList || id == kIdPreview)
            return !candidates.empty();
        if (id == kIdPreviewRomanization)
            return romanizationToggleVisible();
        if (id == kIdPreviewTranslation)
            return translationToggleVisible();
        if (id == kIdApplyButton || id == kIdAdvanceButton || id == kIdDelayButton)
            return !preview.lines().empty();
        return id != 0;
    }

    void drawButton(fluent::FluentDialogSurface::Painter& painter, const D2D1_RECT_F& rect,
                    const wchar_t* text, bool accent, int id) {
        const bool enabled = isEnabled(id);
        const bool pressed = enabled && pressedId == id;
        const D2D1_COLOR_F textColor =
            fluent::drawButtonFace(painter, rect, accent, enabled, motion.hover(id), pressed,
                                   focusedId == id && focusVisible);
        painter.drawText(text, painter.textFormat(fluent::font_sizes::button, 400, true, true),
                         D2D1::RectF(rect.left + 4.0f, rect.top, rect.right - 4.0f, rect.bottom),
                         textColor);
    }

    void drawCandidateList(fluent::FluentDialogSurface::Painter& painter) {
        const auto& p = fluent::palette();
        const float height = candidateListRect.bottom - candidateListRect.top;
        candidateScroll = std::clamp(candidateScroll, 0.0f, candidateMaxScroll());

        if (focusedId == kIdCandidateList && focusVisible)
            painter.strokeRoundRect(p.accent, candidateListRect, 1.0f, fluent::metrics::cardRadius);

        // 合成滚动层是矩形，留出圆角和边框空间，避免覆盖卡片边缘。
        candidateScrollView.layout(
            D2D1::RectF(candidateListRect.left + fluent::metrics::cardRadius,
                        candidateListRect.top + 4.0f,
                        candidateListRect.right - kScrollBarHitWidth, candidateListRect.bottom - 4.0f),
            std::max(0.0f, candidateContentHeight() - 8.0f), surface.dpi());
        if (!candidateScrollView.animating() &&
            std::fabs(candidateScrollView.offset() - candidateScroll) > 0.01f)
            candidateScrollView.setOffset(candidateScroll);
        candidateScroll = candidateScrollView.offset();
        candidateScrollView.paint([&](fluent::FluentDialogSurface::Painter& painter,
                                      const D2D1_RECT_F& paintBounds, float position) {
        painter.fillRoundRect(p.cardFill, paintBounds, 0.0f);
        float y = candidateListRect.top - position;
        for (int row = 0; row < static_cast<int>(candidateItems.size()); ++row) {
            const float rowH = candidateItemHeight(row);
            const D2D1_RECT_F rowRect = D2D1::RectF(candidateListRect.left, y,
                                                   candidateListRect.right, y + rowH);
            if (rowRect.bottom >= paintBounds.top && rowRect.top <= paintBounds.bottom) {
                const auto& item = candidateItems[row];
                if (!item.header) {
                    const bool selected = row == selectedItemRow;
                    const bool hovered = row == hoverItemRow;
                    if (selected)
                        painter.fillRoundRect(
                            p.listSelected,
                            D2D1::RectF(paintBounds.left + 2.0f, y + 2.0f,
                                        paintBounds.right - 2.0f, y + rowH - 2.0f));
                    else if (hovered)
                        painter.fillRoundRect(
                            p.listHover,
                            D2D1::RectF(paintBounds.left + 2.0f, y + 2.0f,
                                        paintBounds.right - 2.0f, y + rowH - 2.0f));
                    if (selected)
                        painter.fillRoundRect(
                            p.accent,
                            D2D1::RectF(paintBounds.left + 4.0f,
                                        y + rowH * 0.5f - 8.0f,
                                        paintBounds.left + 7.0f,
                                        y + rowH * 0.5f + 8.0f),
                            1.5f);
                    const auto& candidate = candidates[item.candidateIndex];
                    const float left = paintBounds.left + 16.0f;
                    const float right = paintBounds.right - 12.0f;
                    float titleRight = right;
                    auto* detailFormat = painter.textFormat(fluent::font_sizes::caption, 400,
                                                            false, true);
                    if (candidate.durationMs > 0) {
                        const auto seconds = candidate.durationMs / 1000;
                        const std::wstring duration = std::to_wstring(seconds / 60) + L":" +
                            (seconds % 60 < 10 ? L"0" : L"") + std::to_wstring(seconds % 60);
                        const float durationWidth = painter.measureTextWidth(duration, detailFormat);
                        titleRight = std::max(left, right - durationWidth - 10.0f);
                        painter.drawText(duration, detailFormat,
                                         D2D1::RectF(right - durationWidth, y + 5.0f,
                                                     right, y + 25.0f),
                                         p.textSecondary);
                    }
                    painter.drawTrimmedText(
                        candidate.name, painter.textFormat(fluent::font_sizes::label, 550, false, true),
                        D2D1::RectF(left, y + 4.0f, titleRight, y + 26.0f), p.text);
                    std::wstring detail = candidate.singer;
                    if (!candidate.album.empty()) {
                        if (!detail.empty())
                            detail += L"  /  ";
                        detail += candidate.album;
                    }
                    painter.drawTrimmedText(detail, detailFormat,
                                             D2D1::RectF(left, y + 26.0f, right, y + rowH - 4.0f),
                                             p.textSecondary);
                } else {
                    painter.drawTrimmedText(
                        item.text, painter.textFormat(fluent::font_sizes::caption, 600, false, true),
                        D2D1::RectF(paintBounds.left + 16.0f, y,
                                    paintBounds.right - 8.0f, y + rowH),
                        p.accent);
                }
            }
            y += rowH;
        }

        }, false, candidateContentDirty);
        candidateContentDirty = false;
        if (candidateHasScroll() && height > 0.0f) {
            const auto bar = scrollBarGeometry(height, candidateContentHeight());
            const float thumbY = candidateListRect.top +
                                 scrollBarThumbY(bar, candidateScroll, candidateMaxScroll());
            painter.fillRoundRect(
                p.textSecondary,
                D2D1::RectF(candidateListRect.right - kScrollBarInset - kScrollBarWidth, thumbY,
                            candidateListRect.right - kScrollBarInset, thumbY + bar.thumbHeight),
                kScrollBarWidth * 0.5f);
        }
    }

    void paint(fluent::FluentDialogSurface::Painter& painter, float, float) {
        const auto& p = fluent::palette();
        drawTextField(painter, titleEditRect, titleEdit, kIdTitleEdit);
        drawTextField(painter, artistEditRect, artistEdit, kIdArtistEdit);
        if (aiFillVisible())
            drawButton(painter, aiFillRect, aiFillRequest != 0 ? L"识别中…" : L"AI 填充", false,
                       kIdAiFillButton);
        drawButton(painter, searchRect, L"搜索", true, kIdSearchButton);

        const std::wstring aiStatus = aiStatusText();
        if (!candidates.empty()) {
            painter.fillRoundRect(p.cardFill, workspaceRect, fluent::metrics::cardRadius);
            painter.strokeRoundRect(p.cardStroke, workspaceRect, 1.0f, fluent::metrics::cardRadius);
            if (auto* brush = painter.brush(p.cardStroke)) {
                const float x = candidateListRect.right;
                painter.target()->FillRectangle(
                    D2D1::RectF(x, workspaceRect.top + 1.0f, x + 1.0f, workspaceRect.bottom - 1.0f),
                    brush);
            }
            drawCandidateList(painter);
            const SearchCandidate* selectedCandidate =
                (selectedIdx >= 0 && selectedIdx < static_cast<int>(candidates.size()))
                    ? &candidates[selectedIdx]
                    : nullptr;
            preview.draw(painter, {
                .rect = previewRect,
                .romanizationRect = previewRomanizationRect,
                .translationRect = previewTranslationRect,
                .selectedCandidate = selectedCandidate,
                .dipScale = surface.dipScale(),
                .dpi = surface.dpi(),
                .focusedId = focusedId,
                .hoverId = hoverId,
                .pressedId = pressedId,
                .focusVisible = focusVisible,
                .previewId = kIdPreview,
                .romanizationId = kIdPreviewRomanization,
                .translationId = kIdPreviewTranslation,
                .romanizationPending =
                    aiRomanizationRequest != 0 && !preview.hasRomanization(),
                .translationPending = aiTranslationRequest != 0 && !preview.hasTranslation(),
            });
            drawButton(painter, advanceRect, L"提前 0.5 秒", false, kIdAdvanceButton);
            drawButton(painter, delayRect, L"延后 0.5 秒", false, kIdDelayButton);
            if (!aiStatus.empty())
                painter.drawTrimmedText(
                    aiStatus, painter.textFormat(fluent::font_sizes::caption, 400, false, true),
                    aiStatusRect, p.textSecondary);
            drawButton(painter, applyRect, L"使用此歌词", true, kIdApplyButton);
        } else {
            const wchar_t* hint = searching ? L"正在搜索歌词候选…"
                : preview.state() == ManualSearchPreviewState::NoCandidates
                    ? L"未找到歌词，试试缩短歌名或更换歌手关键词。"
                    : L"输入歌名和歌手后搜索。";
            painter.drawText(hint,
                             painter.textFormat(fluent::font_sizes::label, 400, false, true),
                             D2D1::RectF(workspaceRect.left, workspaceRect.top,
                                         workspaceRect.right, workspaceRect.top + 26.0f),
                             p.textSecondary);
            if (!aiStatus.empty())
                painter.drawTrimmedText(
                    aiStatus, painter.textFormat(fluent::font_sizes::caption, 400, false, true),
                    D2D1::RectF(workspaceRect.left, workspaceRect.top + 26.0f,
                                workspaceRect.right, workspaceRect.top + 48.0f),
                    p.textSecondary);
        }
        drawButton(painter, cancelRect, L"取消", false, kIdCancelButton);
        caption.paint(painter);
    }

    int hitTest(float x, float y) const {
        if (contains(titleEditRect, x, y))
            return kIdTitleEdit;
        if (contains(artistEditRect, x, y))
            return kIdArtistEdit;
        if (aiFillVisible() && contains(aiFillRect, x, y))
            return kIdAiFillButton;
        if (contains(searchRect, x, y))
            return kIdSearchButton;
        if (isEnabled(kIdCandidateList) && contains(candidateListRect, x, y))
            return kIdCandidateList;
        if (romanizationToggleVisible() && contains(previewRomanizationRect, x, y))
            return kIdPreviewRomanization;
        if (translationToggleVisible() && contains(previewTranslationRect, x, y))
            return kIdPreviewTranslation;
        if (contains(previewRect, x, y))
            return kIdPreview;
        if (contains(advanceRect, x, y))
            return kIdAdvanceButton;
        if (contains(delayRect, x, y))
            return kIdDelayButton;
        if (!candidates.empty() && contains(applyRect, x, y))
            return kIdApplyButton;
        if (contains(cancelRect, x, y))
            return kIdCancelButton;
        return 0;
    }

    std::vector<int> focusOrder() const {
        std::vector<int> order{kIdTitleEdit, kIdArtistEdit, kIdAiFillButton, kIdSearchButton,
                               kIdCandidateList, kIdPreviewRomanization,
                               kIdPreviewTranslation, kIdAdvanceButton, kIdDelayButton,
                               kIdApplyButton, kIdCancelButton};
        order.erase(std::remove_if(order.begin(), order.end(),
                                   [this](int id) { return !isEnabled(id); }),
                    order.end());
        return order;
    }

    void focusStep(int direction) {
        const auto order = focusOrder();
        if (order.empty())
            return;
        auto it = std::find(order.begin(), order.end(), focusedId);
        int index = it == order.end() ? (direction > 0 ? -1 : 0)
                                      : static_cast<int>(it - order.begin());
        index = (index + direction + static_cast<int>(order.size())) %
                static_cast<int>(order.size());
        focusedId = order[index];
        focusVisible = true;
        surface.invalidate();
    }

    void selectCandidateRow(int row) {
        if (row < 0 || row >= static_cast<int>(candidateItems.size()) ||
            candidateItems[row].header || candidateItems[row].candidateIndex < 0 ||
            candidateItems[row].candidateIndex >= static_cast<int>(candidates.size()))
            return;
        selectedItemRow = row;
        selectedIdx = candidateItems[row].candidateIndex;
        candidateContentDirty = true;
        const auto& candidate = candidates[selectedIdx];
        runtime_log::writef(L"[action][manual-search] candidate-selected index=%d name=\"%ls\" "
                            L"artist=\"%ls\" source=%d",
                            selectedIdx, candidate.name.c_str(), candidate.singer.c_str(),
                            static_cast<int>(candidate.source));
        ensureCandidateVisible(row);
        onSelectionChanged();
    }

    void onCommand(int id) {
        switch (id) {
        case kIdSearchButton:
            doSearch();
            break;
        case kIdAiFillButton:
            runtime_log::writef(L"[action][manual-search] ai-fill-click");
            requestAiFill();
            break;
        case kIdAdvanceButton:
            runtime_log::writef(L"[action][manual-search] preview-offset delta=-500ms");
            shiftPreviewTimes(-500);
            break;
        case kIdDelayButton:
            runtime_log::writef(L"[action][manual-search] preview-offset delta=+500ms");
            shiftPreviewTimes(500);
            break;
        case kIdPreviewRomanization:
            showSecondaryMenu(AiSecondaryKind::Romanization);
            break;
        case kIdPreviewTranslation:
            showSecondaryMenu(AiSecondaryKind::Translation);
            break;
        case kIdApplyButton:
            runtime_log::writef(L"[action][manual-search] apply-click");
            applySelection();
            break;
        case kIdCancelButton:
            runtime_log::writef(L"[action][manual-search] cancel-click");
            destroy();
            break;
        default:
            break;
        }
    }

    void doSearch() {
        if (!provider)
            return;
        provider->cancelSearchCandidates();
        const UINT_PTR generation = ++searchGeneration;
        ++previewGeneration;
        searching = true;
        cancelAiFill();
        cancelAiSecondary();
        dismissSecondaryMenu();
        aiMessage.clear();
        preview.setState(ManualSearchPreviewState::Empty, hwnd);
        candidateItems.clear();
        candidates.clear();
        candidateKeys.clear();
        selectedItemRow = -1;
        selectedIdx = -1;
        hoverItemRow = -1;
        candidateScroll = 0.0f;
        candidateScrollView.setOffset(0.0f);
        candidateWheelAccum = 0;
        setPreviewLines({});
        surface.invalidate();

        const std::wstring title = titleEdit.buffer.text;
        const std::wstring artist = artistEdit.buffer.text;
        HWND hwndCopy = hwnd;
        auto aliveFlag = alive;
        provider->searchCandidatesStreamAsync(
            title, artist,
            [hwndCopy, aliveFlag, generation](const std::vector<SearchCandidate>& batch,
                                              bool done) {
                if (!aliveFlag->load())
                    return;
                auto* payload = new CandidatesBatchPayload{batch, done};
                if (!PostMessageW(hwndCopy, kMsgCandidatesReady, generation,
                                  reinterpret_cast<LPARAM>(payload)))
                    delete payload;
            },
            targetPlayer, targetSourceAppId);
    }

    void handleCandidatesBatch(const std::vector<SearchCandidate>& batch, bool done) {
        const int prevSelectedIdx = selectedIdx;
        bool added = false;
        for (const auto& candidate : batch) {
            if (candidateKeys.insert(candidateDedupKey(candidate)).second) {
                candidates.push_back(candidate);
                added = true;
            }
        }
        if (added) {
            candidateContentDirty = true;
            candidateItems.clear();

            auto addCandidate = [this](int index) {
                candidateItems.push_back({{}, index, false});
            };
            auto addGroup = [&](const wchar_t* header, LyricSource source, bool wordSync = false) {
                bool hasHeader = false;
                for (int i = 0; i < static_cast<int>(candidates.size()); ++i) {
                    const auto& candidate = candidates[i];
                    if (candidate.source != source ||
                        (source == LyricSource::Lrclib && candidate.lrclibWordSync != wordSync))
                        continue;
                    if (!hasHeader) {
                        candidateItems.push_back({header, -1, true});
                        hasHeader = true;
                    }
                    addCandidate(i);
                }
            };
            addGroup(L"本地目录歌词（LRC）", LyricSource::LocalLrc);
            addGroup(L"本地音频内嵌歌词", LyricSource::LocalAudio);
            if (targetIsSoda())
                addGroup(L"汽水音乐歌词（逐字／LRC）", LyricSource::Soda);
            if (targetIsNetease())
                addGroup(L"网易云歌词（YRC/LRC）", LyricSource::Yrc);
            addGroup(L"酷狗逐字歌词（KRC）", LyricSource::Krc);
            addGroup(L"QQ 音乐逐字歌词（QRC）", LyricSource::Qrc);
            addGroup(L"QQ 音乐逐行歌词（LRC）", LyricSource::Lrc);
            addGroup(L"LRCLIB 逐字歌词", LyricSource::Lrclib, true);
            addGroup(L"LRCLIB 逐行歌词（LRC）", LyricSource::Lrclib);
            if (!targetIsNetease())
                addGroup(L"网易云歌词（YRC/LRC）", LyricSource::Yrc);
            if (!targetIsSoda())
                addGroup(L"汽水音乐歌词（逐字／LRC）", LyricSource::Soda);

            if (prevSelectedIdx >= 0) {
                selectedItemRow = -1;
                for (int row = 0; row < static_cast<int>(candidateItems.size()); ++row) {
                    if (!candidateItems[row].header &&
                        candidateItems[row].candidateIndex == prevSelectedIdx) {
                        selectedItemRow = row;
                        break;
                    }
                }
            } else {
                for (int row = 0; row < static_cast<int>(candidateItems.size()); ++row) {
                    if (!candidateItems[row].header) {
                        selectCandidateRow(row);
                        break;
                    }
                }
            }
        }
        if (done) {
            searching = false;
            if (candidates.empty())
                preview.setState(ManualSearchPreviewState::NoCandidates, hwnd);
        }
        surface.invalidate();
    }

    void onSelectionChanged() {
        if (selectedIdx < 0 || selectedIdx >= static_cast<int>(candidates.size()) || !provider)
            return;
        cancelAiSecondary();
        dismissSecondaryMenu();
        aiMessage.clear();
        preview.setState(ManualSearchPreviewState::Loading, hwnd);
        setPreviewLines({});
        surface.invalidate();

        HWND hwndCopy = hwnd;
        auto aliveFlag = alive;
        const int index = selectedIdx;
        const UINT_PTR generation = ++previewGeneration;
        provider->fetchLyricAsync(candidates[index],
            [hwndCopy, aliveFlag, index, generation](bool ok, const std::vector<LyricLine>& lines,
                                                     const SongInfo& info) {
                if (!aliveFlag->load())
                    return;
                auto* payload = new std::tuple<int, bool, std::vector<LyricLine>, SongInfo>(
                    index, ok, lines, info);
                if (!PostMessageW(hwndCopy, kMsgPreviewLyricReady, generation,
                                  reinterpret_cast<LPARAM>(payload)))
                    delete payload;
            }, targetDurationMs);
    }

    void handlePreviewLyricReady(int index, bool ok, const std::vector<LyricLine>& lines,
                                 const SongInfo& info) {
        if (index != selectedIdx)
            return;
        if (!ok || lines.empty()) {
            preview.setState(ManualSearchPreviewState::Unavailable, hwnd);
            surface.invalidate();
            return;
        }
        preview.setState(ManualSearchPreviewState::Empty, hwnd);
        SongInfo updatedInfo = info;
        updatedInfo.timingOffsetKnown = true;
        preview.setSongInfo(updatedInfo);
        setPreviewLines(lines);
        surface.invalidate();
    }

    void applySelection() {
        if (selectedIdx < 0 || selectedIdx >= static_cast<int>(candidates.size()) ||
            preview.lines().empty())
            return;
        SongInfo info = preview.songInfo();
        if (!targetNeteaseSongId.empty())
            info.neteaseSongId = targetNeteaseSongId;
        // 预览中的 AI 翻译和罗马音只供查看，应用时只保存接口歌词；
        // 实际显示的辅助歌词版本由右键菜单和设置决定。
        if (onApply)
            onApply(LyricResult{true, preview.sourceLines(), std::move(info), false, true});
        destroy();
    }

    void shiftPreviewTimes(int64_t deltaMs) {
        if (preview.lines().empty())
            return;
        preview.shiftTimes(deltaMs, playbackPositionMs);
        surface.invalidate();
    }

    void destroy() {
        if (hwnd) {
            HWND target = hwnd;
            // 先缩到 1×1 并移出屏幕，避免系统按窗口像素面积为关闭过渡临时分配合成快照。
            closing = true;
            SetWindowPos(target, nullptr, -32000, -32000, 1, 1,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
            DestroyWindow(target);
            discardPendingResults(target);
            hwnd = nullptr;
        }
    }

    LRESULT handle(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        if (LRESULT result = 0; caption.handle(msg, wp, lp, result))
            return result;
        switch (msg) {
        case WM_CREATE:
            backdrop = fluent::styleDialogWindow(hwnd);
            surface.initialize(hwnd, backdrop);
            if (!candidateScrollView.create(hwnd, 0x6401, [this](float position, bool redraw) {
                    candidateScroll = position;
                    const float scale = surface.dipScale();
                    const RECT dirty{
                        static_cast<LONG>(std::floor((redraw ? candidateListRect.left :
                                                      candidateListRect.right - kScrollBarHitWidth) * scale)),
                        static_cast<LONG>(std::floor(candidateListRect.top * scale)),
                        static_cast<LONG>(std::ceil(candidateListRect.right * scale)),
                        static_cast<LONG>(std::ceil(candidateListRect.bottom * scale))};
                    surface.invalidate(&dirty);
                }) ||
                !preview.create(hwnd, [this]() { surface.invalidate(); }))
                return -1;
            motion.attach(hwnd, [this] { surface.invalidate(); });
            caption.attach(hwnd, surface, kDialogStyle, kDialogExStyle,
                           [this](float x, float y) { return hitTest(x, y) != 0; });
            caption.setTitle(settings_icon::Kind::Search, L"手动搜索歌词");
            createControls();
            preview.refreshAnimations(hwnd);
            layout();
            SetTimer(hwnd, ManualSearchPreview::kTimerId, 100, nullptr);
            caption.update(backdrop);
            return 0;
        case WM_SIZE:
            if (closing)
                return 0;
            preview.updateLoadingTimer(hwnd);
            candidateScroll = candidateScrollView.offset();
            candidateScrollView.stop();
            preview.onContainerResizeOrDpiChange();
            layout();
            surface.invalidate();
            return 0;
        case WM_DPICHANGED: {
            if (closing)
                return 0;
            fluent::applyDialogDpiChange(hwnd, wp, reinterpret_cast<RECT*>(lp), kDialogStyle,
                                         kDialogExStyle, kMinClientWidthDip,
                                         kMinClientHeightDip);
            preview.onContainerResizeOrDpiChange();
            layout();
            surface.invalidate();
            return 0;
        }
        case WM_GETMINMAXINFO:
            if (closing) {
                auto* info = reinterpret_cast<MINMAXINFO*>(lp);
                info->ptMinTrackSize.x = 1;
                info->ptMinTrackSize.y = 1;
                return 0;
            }
            fluent::setDialogMinimumTrackSize(hwnd, reinterpret_cast<MINMAXINFO*>(lp),
                                               kDialogStyle, kDialogExStyle,
                                               kMinClientWidthDip, kMinClientHeightDip);
            return 0;
        case WM_SIZING:
            if (closing)
                return TRUE;
            fluent::enforceDialogMinimumAspectRatio(hwnd, wp, reinterpret_cast<RECT*>(lp),
                                                     caption.minClientAspectRatio(
                                                         kMinClientWidthDip, kMinClientHeightDip));
            return TRUE;
        case WM_SETTINGCHANGE:
        case WM_THEMECHANGED:
            candidateContentDirty = true;
            preview.refreshAnimations(hwnd);
            preview.onThemeChange();
            candidateScroll = candidateScrollView.offset();
            candidateScrollView.stop();
            backdrop = fluent::restyleDialogWindow(hwnd, backdrop);
            surface.setBackdrop(backdrop);
            caption.update(backdrop);
            layout();
            surface.invalidate();
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            if (closing) {
                EndPaint(hwnd, &ps);
                return 0;
            }
            surface.paint(hdc, backdrop,
                          [this](fluent::FluentDialogSurface::Painter& painter, float w, float h) {
                              paint(painter, w, h);
                          });
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            if (closing)
                return 1;
            surface.eraseBackground(reinterpret_cast<HDC>(wp), backdrop);
            return 1;
        case WM_TIMER:
            if (motion.onTimer(wp))
                return 0;
            if (wp == ManualSearchPreview::kLoadingTimerId) {
                if (preview.state() == ManualSearchPreviewState::Loading &&
                    preview.animationsEnabled())
                    invalidatePreview();
                return 0;
            }
            if (candidateScrollView.tick(wp) || preview.tickScroll(wp))
                return 0;
            if (wp == ManualSearchPreview::kTimerId && preview.onResumeTimer())
                surface.invalidate();
            return 0;
        case kMsgCandidatesReady: {
            auto* payload = reinterpret_cast<CandidatesBatchPayload*>(lp);
            if (payload) {
                if (wp == searchGeneration)
                    handleCandidatesBatch(payload->candidates, payload->done);
                delete payload;
            }
            return 0;
        }
        case kMsgPreviewLyricReady: {
            auto* payload =
                reinterpret_cast<std::tuple<int, bool, std::vector<LyricLine>, SongInfo>*>(lp);
            if (payload) {
                if (wp == previewGeneration)
                    handlePreviewLyricReady(std::get<0>(*payload), std::get<1>(*payload),
                                            std::get<2>(*payload), std::get<3>(*payload));
                delete payload;
            }
            return 0;
        }
        case kMsgAiSecondaryReady: {
            auto* payload = reinterpret_cast<AiSecondaryPayload*>(lp);
            if (payload) {
                handleAiSecondaryReady(*payload);
                delete payload;
            }
            return 0;
        }
        case kMsgAiTrackMatchReady: {
            auto* payload = reinterpret_cast<AiTrackMatchPayload*>(lp);
            if (payload) {
                handleAiTrackMatchReady(*payload);
                delete payload;
            }
            return 0;
        }
        case kMsgAiMenuCommand:
            if (static_cast<UINT_PTR>(lp) != previewGeneration)
                return 0;
            if (static_cast<int>(wp) >= kAiMenuTranslationStyleBase &&
                static_cast<int>(wp) < kAiMenuTranslationStyleBase + kAiTranslationStyleCount)
                selectAiSecondary(AiSecondaryKind::Translation,
                                  static_cast<AiTranslationStyle>(
                                      static_cast<int>(wp) - kAiMenuTranslationStyleBase));
            else if (static_cast<int>(wp) == kAiMenuRomanization)
                selectAiSecondary(AiSecondaryKind::Romanization, aiSettings.style);
            else if (static_cast<int>(wp) == kAiMenuRestoreTranslation)
                restoreAiSecondary(AiSecondaryKind::Translation);
            else if (static_cast<int>(wp) == kAiMenuRestoreRomanization)
                restoreAiSecondary(AiSecondaryKind::Romanization);
            else if (static_cast<int>(wp) == kAiMenuHideTranslation)
                hideSecondary(AiSecondaryKind::Translation);
            else if (static_cast<int>(wp) == kAiMenuHideRomanization)
                hideSecondary(AiSecondaryKind::Romanization);
            return 0;
        case WM_MOUSEMOVE: {
            if (candidateScrollDragging) {
                const float scale = surface.dipScale();
                updateCandidateScrollDrag(GET_Y_LPARAM(lp) / scale);
                return 0;
            }
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            const float scale = surface.dipScale();
            const float x = GET_X_LPARAM(lp) / scale;
            const float y = GET_Y_LPARAM(lp) / scale;
            const int id = hitTest(x, y);
            const int row = id == kIdCandidateList ? candidateRowAt(y) : -1;
            // 只有按钮使用悬停淡入淡出，候选列表与预览保持原有的即时悬停。
            const bool button = id == kIdAiFillButton || id == kIdSearchButton ||
                                id == kIdAdvanceButton || id == kIdDelayButton ||
                                id == kIdApplyButton || id == kIdCancelButton;
            motion.setHover(button ? id : 0);
            if (id != hoverId || row != hoverItemRow) {
                if (row != hoverItemRow)
                    candidateContentDirty = true;
                hoverId = id;
                hoverItemRow = row;
                surface.invalidate();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            if (!candidateScrollDragging) {
                motion.setHover(0);
                if (hoverItemRow != -1)
                    candidateContentDirty = true;
                hoverId = 0;
                hoverItemRow = -1;
                surface.invalidate();
            }
            return 0;
        case WM_LBUTTONDOWN: {
            candidateScroll = candidateScrollView.offset();
            candidateScrollView.stop();
            SetFocus(hwnd);
            focusVisible = false;
            const float scale = surface.dipScale();
            const float x = GET_X_LPARAM(lp) / scale;
            const float y = GET_Y_LPARAM(lp) / scale;
            const int id = hitTest(x, y);
            if (id == kIdPreview)
                preview.onPointerDown();
            focusedId = id;
            pressedId = 0;

            if (id == kIdTitleEdit || id == kIdArtistEdit) {
                if (auto* field = editFor(id))
                    field->buffer.moveCaret(field->buffer.text.size(), false);
            } else if (id == kIdCandidateList) {
                if (beginCandidateScrollDrag(x, y)) {
                    focusedId = kIdCandidateList;
                } else {
                    const int row = candidateRowAt(y);
                    if (row >= 0 && row < static_cast<int>(candidateItems.size()) &&
                        !candidateItems[row].header)
                        selectCandidateRow(row);
                }
            } else if (isEnabled(id) && id != kIdPreview) {
                pressedId = id;
                SetCapture(hwnd);
            }
            surface.invalidate();
            return 0;
        }
        case WM_LBUTTONUP: {
            if (candidateScrollDragging) {
                candidateScrollDragging = false;
                if (GetCapture() == hwnd)
                    ReleaseCapture();
                surface.invalidate();
                return 0;
            }
            const float scale = surface.dipScale();
            const int hit = hitTest(GET_X_LPARAM(lp) / scale, GET_Y_LPARAM(lp) / scale);
            const int pressed = pressedId;
            pressedId = 0;
            if (GetCapture() == hwnd)
                ReleaseCapture();
            if (pressed != 0 && pressed == hit && isEnabled(pressed))
                onCommand(pressed);
            if (hwnd)
                surface.invalidate();
            return 0;
        }
        case WM_CAPTURECHANGED:
            candidateScrollDragging = false;
            pressedId = 0;
            surface.invalidate();
            return 0;
        case WM_MOUSEWHEEL: {
            POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &point);
            const float scale = surface.dipScale();
            const float x = point.x / scale;
            const float y = point.y / scale;
            if (contains(candidateListRect, x, y))
                scrollCandidatesBy(GET_WHEEL_DELTA_WPARAM(wp));
            else if (contains(previewRect, x, y))
                preview.scrollByWheel(GET_WHEEL_DELTA_WPARAM(wp));
            return 0;
        }
        case WM_GETDLGCODE:
            return DLGC_WANTALLKEYS | DLGC_WANTTAB | DLGC_WANTCHARS;
        case WM_KEYDOWN:
            candidateScroll = candidateScrollView.offset();
            candidateScrollView.stop();
            if (wp == VK_TAB) {
                focusStep(isShiftDown() ? -1 : 1);
                return 0;
            }
            if (wp == VK_ESCAPE) {
                destroy();
                return 0;
            }
            if (handleEditKey(wp))
                return 0;
            if (focusedId == kIdCandidateList &&
                (wp == VK_UP || wp == VK_DOWN || wp == VK_PRIOR || wp == VK_NEXT ||
                 wp == VK_HOME || wp == VK_END)) {
                int target = -1;
                if (wp == VK_UP || wp == VK_DOWN) {
                    const int direction = wp == VK_DOWN ? 1 : -1;
                    target = nextCandidateRow(
                        selectedItemRow < 0
                            ? (direction > 0 ? -1 : static_cast<int>(candidateItems.size()))
                            : selectedItemRow,
                        direction);
                } else if (wp == VK_HOME || wp == VK_END) {
                    target = wp == VK_HOME
                                 ? nextCandidateRow(-1, 1)
                                 : nextCandidateRow(static_cast<int>(candidateItems.size()), -1);
                } else {
                    const int direction = wp == VK_NEXT ? 1 : -1;
                    int cursor = selectedItemRow < 0
                                     ? (direction > 0 ? -1
                                                      : static_cast<int>(candidateItems.size()))
                                     : selectedItemRow;
                    const int page = std::max(
                        1, static_cast<int>((candidateListRect.bottom - candidateListRect.top) /
                                            kCandidateRowHeight) -
                               1);
                    for (int i = 0; i < page; ++i) {
                        const int next = nextCandidateRow(cursor, direction);
                        if (next < 0)
                            break;
                        cursor = next;
                    }
                    target = cursor == selectedItemRow ? -1 : cursor;
                }
                if (target >= 0)
                    selectCandidateRow(target);
                return 0;
            }
            if (wp == VK_RETURN || wp == VK_SPACE) {
                if (focusedId == kIdTitleEdit || focusedId == kIdArtistEdit) {
                    if (wp == VK_RETURN && isEnabled(kIdSearchButton))
                        doSearch();
                } else if (isEnabled(focusedId) && focusedId != kIdCandidateList &&
                           focusedId != kIdPreview) {
                    onCommand(focusedId);
                }
                return 0;
            }
            break;
        case WM_CHAR:
            if (handleCharacter(static_cast<wchar_t>(wp)))
                return 0;
            break;
        case WM_IME_CHAR:
            if (handleCharacter(static_cast<wchar_t>(wp)))
                return 0;
            break;
        case WM_SETFOCUS:
            // 从设置窗口返回时重新读取 AI 服务状态与翻译设置。
            layout();
            surface.invalidate();
            return 0;
        case WM_KILLFOCUS:
            focusVisible = false;
            surface.invalidate();
            return 0;
        case WM_CLOSE:
            destroy();
            return 0;
        case WM_DESTROY:
            motion.stop();
            alive->store(false);
            if (provider)
                provider->cancelSearchCandidates();
            dismissSecondaryMenu();
            cancelAiSecondary();
            cancelAiFill();
            candidateScrollView.reset();
            preview.resetScroll();
            discardPendingResults(h);
            KillTimer(h, ManualSearchPreview::kTimerId);
            KillTimer(h, ManualSearchPreview::kLoadingTimerId);
            surface.discard();
            hwnd = nullptr;
            if (notifyHwnd)
                PostMessageW(notifyHwnd, kMsgDialogClosed,
                             static_cast<WPARAM>(DialogKind::ManualSearch), 0);
            return 0;
        case WM_NCDESTROY:
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            hwnd = nullptr;
            break;
        }
        return DefWindowProcW(h, msg, wp, lp);
    }
};

ManualSearchDialog::ManualSearchDialog() : impl_(std::make_shared<Impl>()) {}

ManualSearchDialog::~ManualSearchDialog() {
    destroy();
}

bool ManualSearchDialog::create(HINSTANCE inst, HWND parent, LyricProvider* provider,
                                const std::wstring& targetTitle,
                                const std::wstring& targetArtist,
                                int64_t targetDurationMs, SmtcPlayerType targetPlayer,
                                const std::wstring& targetNeteaseSongId,
                                const std::wstring& targetAlbum,
                                const std::wstring& targetSourceAppId) {
    impl_->notifyHwnd = parent; // 仅用于关闭通知
    impl_->provider = provider;
    impl_->targetTitle = targetTitle;
    impl_->targetArtist = targetArtist;
    impl_->targetDurationMs = targetDurationMs;
    impl_->targetNeteaseSongId = targetNeteaseSongId;
    impl_->targetPlayer = targetPlayer;
    impl_->targetAlbum = targetAlbum;
    impl_->targetSourceAppId = targetSourceAppId;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = Impl::wndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"QQMusicLyricManualSearch";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = app_icon::windowIcon();
    RegisterClassExW(&wc);

    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const UINT dpi = GetDpiForSystem();
    const float scale = fluent::dipScale(dpi);
    RECT rc{0, 0, static_cast<LONG>(std::lround(1024.0f * scale)),
            static_cast<LONG>(std::lround(720.0f * scale))};
    AdjustWindowRectExForDpi(&rc, kDialogStyle, FALSE, kDialogExStyle, dpi);
    const int width = rc.right - rc.left;
    const int height = rc.bottom - rc.top;
    const int x = work.left + ((work.right - work.left) - width) / 2;
    const int y = work.top + ((work.bottom - work.top) - height) / 2;

    impl_->hwnd = CreateWindowExW(kDialogExStyle, L"QQMusicLyricManualSearch", L"手动搜索歌词",
                                  kDialogStyle, x, y, width, height, nullptr, nullptr, inst,
                                  impl_.get());
    if (impl_->hwnd) {
        fluent::ensureDialogMinimumSize(impl_->hwnd, kDialogStyle, kDialogExStyle,
                                         kMinClientWidthDip, kMinClientHeightDip);
        app_icon::applyWindowIcon(impl_->hwnd);
    }
    return impl_->hwnd != nullptr;
}

void ManualSearchDialog::show() {
    if (impl_->hwnd) {
        ShowWindow(impl_->hwnd, IsIconic(impl_->hwnd) ? SW_RESTORE : SW_SHOW);
        SetForegroundWindow(impl_->hwnd);
        SetFocus(impl_->hwnd);
    }
}

void ManualSearchDialog::destroy() {
    impl_->destroy();
}

bool ManualSearchDialog::isOpen() const {
    return impl_->hwnd != nullptr && IsWindow(impl_->hwnd);
}

HWND ManualSearchDialog::hwnd() const {
    return impl_->hwnd;
}

void ManualSearchDialog::setApplyCallback(ApplyCallback cb) {
    impl_->onApply = std::move(cb);
}

void ManualSearchDialog::setAiServices(ManualSearchAiServices services) {
    impl_->ai = std::move(services);
}

void ManualSearchDialog::syncAiSettings() {
    if (!impl_->hwnd)
        return;
    impl_->layout();
    impl_->surface.invalidate();
}

void ManualSearchDialog::cancelAiRequests(bool secondary, bool trackMatch) {
    if (secondary)
        impl_->cancelAiSecondary();
    if (trackMatch)
        impl_->cancelAiFill();
    if (impl_->hwnd)
        impl_->surface.invalidate();
}

void ManualSearchDialog::setPlaybackPosition(int64_t positionMs) {
    impl_->playbackPositionMs = positionMs;
    if (impl_->preview.setPosition(positionMs) && impl_->hwnd)
        impl_->surface.invalidate();
}

void ManualSearchDialog::setTargetSong(const std::wstring& title, const std::wstring& artist,
                                      int64_t durationMs, SmtcPlayerType player,
                                      const std::wstring& neteaseSongId,
                                      const std::wstring& album,
                                      const std::wstring& sourceAppId) {
    const bool changed = title != impl_->targetTitle || artist != impl_->targetArtist ||
                         neteaseSongId != impl_->targetNeteaseSongId ||
                         player != impl_->targetPlayer ||
                         sourceAppId != impl_->targetSourceAppId ||
                         (player_source::usesMetadataLyricPath(player) &&
                          album != impl_->targetAlbum);
    impl_->targetDurationMs = durationMs;
    if (!changed)
        return;
    impl_->targetTitle = title;
    impl_->targetArtist = artist;
    impl_->targetNeteaseSongId = neteaseSongId;
    impl_->targetPlayer = player;
    impl_->targetAlbum = album;
    impl_->targetSourceAppId = sourceAppId;
    if (impl_->provider)
        impl_->provider->cancelSearchCandidates();
    ++impl_->searchGeneration;
    ++impl_->previewGeneration;
    impl_->searching = false;
    impl_->cancelAiFill();
    impl_->cancelAiSecondary();
    impl_->dismissSecondaryMenu();
    impl_->aiMessage.clear();
    impl_->candidateItems.clear();
    impl_->candidates.clear();
    impl_->candidateKeys.clear();
    impl_->selectedItemRow = -1;
    impl_->selectedIdx = -1;
    impl_->hoverItemRow = -1;
    impl_->preview.clearSongInfo();
    impl_->setPreviewLines({});
    impl_->createControls();
    impl_->surface.invalidate();
}
