#include "ui/settings/page_visuals.h"

#include "ui/fluent_theme.h"
#include "ui/lyric_effects.h"
#include "ui/settings/ids.h"

#include <algorithm>
#include <initializer_list>

namespace settings_ui::page_visuals {
namespace {

D2D1_COLOR_F withAlpha(D2D1_COLOR_F color, float alpha) {
    color.a *= alpha;
    return color;
}

std::wstring optionText(const SettingsSections& sections, int id) {
    const Row* row = sections.findRow(id);
    if (!row || row->selected < 0 || row->selected >= static_cast<int>(row->options.size()))
        return {};
    return row->options[static_cast<size_t>(row->selected)];
}

bool checked(const SettingsSections& sections, int id) {
    const Row* row = sections.findRow(id);
    return row && row->checked;
}

bool enabled(const SettingsSections& sections, int id) {
    const Row* row = sections.findRow(id);
    return row && row->enabled;
}

std::wstring themeText(const SettingsSections& sections, int id) {
    const std::wstring option = optionText(sections, id);
    if (option == L"系统" || option == L"应用")
        return L"跟随" + option;
    return option;
}

std::wstring join(std::initializer_list<std::wstring> parts) {
    std::wstring text;
    for (const auto& part : parts) {
        if (part.empty())
            continue;
        if (!text.empty())
            text += L" · ";
        text += part;
    }
    return text;
}

// 任务栏内容示意：封面、歌曲信息与一行歌词，随显示开关、内容与位置增减。
void drawDisplayArtwork(fluent::FluentDialogSurface::Painter& painter, SettingsArtwork& artwork,
                        const SettingsSections& sections, const D2D1_RECT_F& panel,
                        D2D1_COLOR_F accent) {
    const auto& p = painter.colors();
    const float centerY = (panel.top + panel.bottom) * 0.5f;
    const D2D1_RECT_F strip =
        D2D1::RectF(panel.left + 12.0f, centerY - 22.0f, panel.right - 12.0f, centerY + 22.0f);
    painter.fillRoundRect(p.controlFill, strip, 6.0f);
    painter.strokeRoundRect(p.cardStroke, strip, 1.0f, 6.0f);
    float x = strip.left + 6.0f;
    if (checked(sections, kIdAlbumCover)) {
        const Row* cover = sections.findRow(kIdCoverEffect);
        artwork.drawCoverEffectArtwork(
            painter, D2D1::RectF(x, centerY - 16.0f, x + 32.0f, centerY + 16.0f),
            cover ? static_cast<AlbumCoverEffect>(cover->selected) : AlbumCoverEffect::Default,
            true);
        x += 38.0f;
    }
    const Row* content = sections.findRow(kIdSongInfoContent);
    const Row* position = sections.findRow(kIdSongInfoPosition);
    const bool songInfo = checked(sections, kIdSongInfo);
    const bool subtitle = !content || content->selected != 0;
    const bool above = songInfo && position && position->selected == 1;
    if (songInfo && !above) {
        if (subtitle) {
            painter.fillRoundRect(withAlpha(p.text, 0.55f),
                                  D2D1::RectF(x, centerY - 9.0f, x + 34.0f, centerY - 4.0f), 2.5f);
            painter.fillRoundRect(withAlpha(p.textSecondary, 0.45f),
                                  D2D1::RectF(x, centerY + 3.0f, x + 24.0f, centerY + 8.0f), 2.5f);
        } else {
            painter.fillRoundRect(withAlpha(p.text, 0.55f),
                                  D2D1::RectF(x, centerY - 2.5f, x + 34.0f, centerY + 2.5f), 2.5f);
        }
        x += 42.0f;
    }
    const float lyricRight = std::max(x + 12.0f, strip.right - 10.0f);
    const float lyricY = above ? centerY + 5.0f : centerY;
    if (above) {
        const float infoW = (lyricRight - x) * (subtitle ? 0.5f : 0.3f);
        painter.fillRoundRect(withAlpha(p.textSecondary, 0.45f),
                              D2D1::RectF(x, centerY - 11.0f, x + infoW, centerY - 6.0f), 2.5f);
    }
    painter.fillRoundRect(accent, D2D1::RectF(x, lyricY - 3.5f, x + (lyricRight - x) * 0.55f,
                                              lyricY + 3.5f),
                          3.5f);
    painter.fillRoundRect(withAlpha(p.textSecondary, 0.35f),
                          D2D1::RectF(x + (lyricRight - x) * 0.55f + 3.0f, lyricY - 3.5f,
                                      lyricRight, lyricY + 3.5f),
                          3.5f);
}

// 屏幕与任务栏示意：按展示模式标出歌词所在位置。
void drawTaskbarModeArtwork(fluent::FluentDialogSurface::Painter& painter,
                            const SettingsSections& sections, const D2D1_RECT_F& panel,
                            D2D1_COLOR_F accent, bool active) {
    const auto& p = painter.colors();
    const D2D1_RECT_F screen =
        D2D1::RectF(panel.left + 22.0f, panel.top + 12.0f, panel.right - 22.0f,
                    panel.bottom - 12.0f);
    painter.fillRoundRect(p.controlFill, screen, 5.0f);
    painter.strokeRoundRect(p.controlStroke, screen, 1.0f, 5.0f);
    const float barH = 10.0f;
    const D2D1_RECT_F taskbar =
        D2D1::RectF(screen.left + 1.0f, screen.bottom - barH, screen.right - 1.0f,
                    screen.bottom - 1.0f);
    painter.fillRoundRect(withAlpha(p.textSecondary, 0.22f), taskbar, 3.0f);
    const D2D1_COLOR_F lyric = active ? accent : p.disabled;
    const float centerX = (screen.left + screen.right) * 0.5f;
    const Row* mode = sections.findRow(kIdTaskbarViewMode);
    switch (mode ? mode->selected : 0) {
    case 1:
        painter.fillRoundRect(withAlpha(lyric, 0.85f), taskbar, 3.0f);
        break;
    case 2: {
        const Row* edge = sections.findRow(kIdAppBarEdge);
        const bool top = !edge || edge->selected == 0;
        const D2D1_RECT_F dock =
            top ? D2D1::RectF(screen.left + 1.0f, screen.top + 1.0f, screen.right - 1.0f,
                              screen.top + barH)
                : D2D1::RectF(screen.left + 1.0f, taskbar.top - barH - 2.0f,
                              screen.right - 1.0f, taskbar.top - 2.0f);
        painter.fillRoundRect(withAlpha(lyric, 0.85f), dock, 3.0f);
        break;
    }
    case 3: {
        const float centerY = (screen.top + taskbar.top) * 0.5f;
        painter.fillRoundRect(lyric, D2D1::RectF(centerX - 26.0f, centerY - 5.0f,
                                                 centerX + 26.0f, centerY + 5.0f),
                              5.0f);
        break;
    }
    default:
        painter.fillRoundRect(lyric, D2D1::RectF(centerX - 30.0f, taskbar.top + 3.0f,
                                                 centerX + 10.0f, taskbar.bottom - 3.0f),
                              2.0f);
        break;
    }
}

} // namespace

bool pageHasHero(int page) {
    return page == 0 || page == kTaskbarModePage || page == kSpectrumPage ||
           page == kLyricsPage || page == kAiPage;
}

int heroMasterId(int page) {
    if (page == kSpectrumPage)
        return kIdSpectrum;
    if (page == kAiPage)
        return kIdAiServiceEnabled;
    return 0;
}

HeroSummary heroSummary(int page, const SettingsSections& sections) {
    const SettingsState& state = sections.state;
    if (page == 0) {
        return {L"任务栏" + themeText(sections, kIdTaskbarTheme) + L" · 窗口" +
                    themeText(sections, kIdWindowTheme),
                state.fontDesc.empty() ? std::wstring{} : L"字体 " + state.fontDesc};
    }
    if (page == kTaskbarModePage) {
        const bool monitorActive = !state.multiMonitorConnected || state.monitorEnabled;
        if (!monitorActive)
            return {L"此显示器不显示歌词", state.taskbarMonitorLabel};
        const Row* mode = sections.findRow(kIdTaskbarViewMode);
        const int selected = mode ? mode->selected : 0;
        std::wstring name = optionText(sections, kIdTaskbarViewMode);
        if (selected != 2)
            name += L"模式";
        std::wstring detail;
        if (selected == 0 && checked(sections, kIdEmbeddedResourceMonitor))
            detail = L"显示资源监视";
        else if (selected == 2)
            detail = L"位于屏幕" + optionText(sections, kIdAppBarEdge);
        else if (selected == 3)
            detail = optionText(sections, kIdFloatingStyle);
        return {L"当前为" + name,
                join({state.multiMonitorConnected ? state.taskbarMonitorLabel : std::wstring{},
                      detail})};
    }
    if (page == kSpectrumPage) {
        const Row* master = sections.findRow(kIdSpectrum);
        const std::wstring style = join({optionText(sections, kIdSpectrumStyle),
                                         optionText(sections, kIdSpectrumColorMode)});
        if (!master || !master->enabled)
            return {L"频谱当前不可用", style};
        if (!master->checked)
            return {L"频谱已关闭", master->hint};
        return {L"频谱已开启", master->hint.empty() ? style : master->hint};
    }
    if (page == kLyricsPage) {
        int effects = 0;
        for (const auto& row : sections.rows[kLyricsPage]) {
            if (row.id >= kIdLyricEffectFirst && row.id < kIdLyricEffectFirst + kLyricEffectCount &&
                row.checked)
                ++effects;
        }
        const bool secondary = checked(sections, kIdSecondaryOn);
        return {join({checked(sections, kIdDoubleLine) ? L"双行歌词" : L"单行歌词",
                      optionText(sections, kIdAlignment)}),
                join({secondary ? L"辅助歌词 " + optionText(sections, kIdSecondaryType)
                                : std::wstring(L"未开启翻译/罗马音"),
                      effects > 0 ? L"已开启 " + std::to_wstring(effects) + L" 项歌词特效"
                                  : std::wstring(L"未开启歌词特效")})};
    }
    if (page == kAiPage) {
        const Row* master = sections.findRow(kIdAiServiceEnabled);
        const bool configured =
            !state.aiBaseUrl.empty() && !state.aiModel.empty() && state.aiApiKeyConfigured;
        if (!state.aiServiceEnabled)
            return {L"AI 辅助服务已关闭", master ? master->hint : std::wstring{}};
        if (!configured)
            return {L"AI 辅助服务待配置", master ? master->hint : std::wstring{}};
        return {L"AI 辅助服务已开启", L"模型 " + state.aiModel};
    }
    return {};
}

void drawHeroArtwork(fluent::FluentDialogSurface::Painter& painter, SettingsArtwork& artwork,
                     int page, const SettingsSections& sections, const D2D1_RECT_F& panel) {
    const auto& p = painter.colors();
    const D2D1_COLOR_F accent = p.accent;
    const D2D1_RECT_F inner =
        D2D1::RectF(panel.left + 12.0f, panel.top + 10.0f, panel.right - 12.0f,
                    panel.bottom - 10.0f);
    if (page == 0) {
        drawDisplayArtwork(painter, artwork, sections, panel, accent);
    } else if (page == kTaskbarModePage) {
        drawTaskbarModeArtwork(painter, sections, panel, accent,
                               enabled(sections, kIdTaskbarViewMode));
    } else if (page == kSpectrumPage) {
        const Row* style = sections.findRow(kIdSpectrumStyle);
        artwork.drawSpectrumStyleArtwork(painter, inner, style ? std::max(0, style->selected) : 0,
                                         checked(sections, kIdSpectrum) &&
                                             enabled(sections, kIdSpectrum));
    } else if (page == kLyricsPage) {
        // 展示第一个已开启的歌词特效；都未开启时以停用样式展示第一个可用特效。
        int effect = -1;
        int fallback = -1;
        for (const auto& row : sections.rows[kLyricsPage]) {
            if (row.id < kIdLyricEffectFirst || row.id >= kIdLyricEffectFirst + kLyricEffectCount)
                continue;
            if (fallback < 0)
                fallback = row.id - kIdLyricEffectFirst;
            if (row.checked) {
                effect = row.id - kIdLyricEffectFirst;
                break;
            }
        }
        const int shown = effect >= 0 ? effect : fallback;
        if (shown >= 0) {
            const float centerY = (panel.top + panel.bottom) * 0.5f;
            artwork.drawLyricEffectArtwork(
                painter, D2D1::RectF(inner.left, centerY - 22.0f, inner.right, centerY + 22.0f),
                static_cast<LyricEffect>(shown), effect >= 0);
        }
    } else if (page == kAiPage) {
        const float centerX = (panel.left + panel.right) * 0.5f;
        const float centerY = (panel.top + panel.bottom) * 0.5f;
        if (auto* brush = painter.brush(sections.state.aiServiceEnabled ? accent : p.disabled))
            settings_icon::draw(painter.target(), settings_icon::Kind::Ai,
                                D2D1::RectF(centerX - 22.0f, centerY - 22.0f, centerX + 22.0f,
                                            centerY + 22.0f),
                                brush, 1.6f);
    }
}

} // namespace settings_ui::page_visuals
