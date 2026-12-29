#include "ui/taskbar/lyric_typesetter.h"
#include "ui/taskbar/ai_marker_inline.h"
#include "ui/font_sizes.h"
#include <algorithm>
#include "ui/fluent_theme.h"
#include <cwctype>
#include <utility>
bool LyricTypesetter::isCjkVerticalCharacter(wchar_t ch) {
    return (ch >= 0x2E80 && ch <= 0x2FFF) || (ch >= 0x3000 && ch <= 0x30FF) ||
           (ch >= 0x3400 && ch <= 0x9FFF) || (ch >= 0xAC00 && ch <= 0xD7AF);
}

bool LyricTypesetter::isLatinVerticalCharacter(wchar_t ch) {
    return (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z') ||
           (ch >= 0x00C0 && ch <= 0x024F) || (ch >= 0x1E00 && ch <= 0x1EFF) ||
           (ch >= 0xFF21 && ch <= 0xFF3A) || (ch >= 0xFF41 && ch <= 0xFF5A);
}

bool LyricTypesetter::isLatinRunStartCharacter(wchar_t ch) {
    return isLatinRunCharacter(ch) && !isLatinRunConnector(ch);
}

bool LyricTypesetter::isLatinRunCharacter(wchar_t ch) {
    return isLatinVerticalCharacter(ch) || (ch >= L'0' && ch <= L'9') ||
           (ch >= 0xFF10 && ch <= 0xFF19) || isLatinRunConnector(ch);
}

wchar_t LyricTypesetter::verticalPunctuationGlyph(wchar_t ch) {
    // 普通括号在逐字竖排时会保持“竖着的原字形”，改用 Unicode 竖排字形，
    // 让括号曲线横向展开。中英文及常见全角/中文成对括号统一处理。
    switch (ch) {
    case L'(':
    case L'（':
        return L'︵';
    case L')':
    case L'）':
        return L'︶';
    case L'[':
    case L'［':
        return L'﹇';
    case L']':
    case L'］':
        return L'﹈';
    case L'{':
    case L'｛':
        return L'︷';
    case L'}':
    case L'｝':
        return L'︸';
    case L'<':
    case L'〈':
    case L'＜':
        return L'︿';
    case L'>':
    case L'〉':
    case L'＞':
        return L'﹀';
    case L'〔':
        return L'︹';
    case L'〕':
        return L'︺';
    case L'【':
        return L'︻';
    case L'】':
        return L'︼';
    case L'《':
        return L'︽';
    case L'》':
        return L'︾';
    case L'「':
        return L'﹁';
    case L'」':
        return L'﹂';
    case L'『':
        return L'﹃';
    case L'』':
        return L'﹄';
    default:
        return ch;
    }
}

std::wstring LyricTypesetter::makeVerticalLyricText(const std::wstring& text,
                                                    bool topToBottom) const {
    std::vector<std::wstring> glyphs;
    for (size_t i = 0; i < text.size();) {
        if (text[i] == L'\r' || text[i] == L'\n') {
            ++i;
            continue;
        }
        size_t units = 1;
        const wchar_t first = text[i];
        if (first >= 0xD800 && first <= 0xDBFF && i + 1 < text.size() && text[i + 1] >= 0xDC00 &&
            text[i + 1] <= 0xDFFF) {
            units = 2;
        }
        std::wstring glyph = text.substr(i, units);
        if (units == 1)
            glyph[0] = verticalPunctuationGlyph(glyph[0]);
        glyphs.emplace_back(std::move(glyph));
        i += units;
    }
    if (!topToBottom)
        std::reverse(glyphs.begin(), glyphs.end());

    std::wstring result;
    for (const auto& glyph : glyphs) {
        if (!result.empty())
            result.push_back(L'\n');
        result += glyph;
    }
    return result;
}

bool LyricTypesetter::useRotatedVerticalLyric(const std::wstring& text) const {
    bool hasLatin = false;
    for (size_t i = 0; i < text.size();) {
        const wchar_t c = text[i];
        if (c == L'\r' || c == L'\n') {
            ++i;
            continue;
        }
        if (c >= 0xD800 && c <= 0xDFFF) {
            // 代理项和 CJK 之外的复杂文字仍走逐字布局，避免旋转后破坏字形组合。
            if (c <= 0xDBFF && i + 1 < text.size() && text[i + 1] >= 0xDC00 &&
                text[i + 1] <= 0xDFFF)
                i += 2;
            else
                ++i;
            continue;
        }

        if (isCjkVerticalCharacter(c))
            return false;
        hasLatin = hasLatin || isLatinVerticalCharacter(c);
        ++i;
    }
    return hasLatin;
}

bool LyricTypesetter::createVerticalLyricLayout(const std::wstring& text, IDWriteTextFormat* format,
                                                float layoutWidth, IDWriteTextLayout** out,
                                                float& width, float& height, bool& rotated,
                                                float& inkWidth, bool bindAiMarker) {
    width = 0.0f;
    height = 0.0f;
    rotated = false;
    inkWidth = 0.0f;
    if (!out)
        return false;
    *out = nullptr;
    if (!factory_ || !format || text.empty() || layoutWidth <= 0.0f)
        return false;

    const bool rotateText = useRotatedVerticalLyric(text);
    // 竖向英文统一使用截图中的顺时针 90° 角度；原文本顺序无需反转，
    // 这样视觉上仍按原句从上向下阅读。
    const std::wstring layoutText = rotateText ? text : makeVerticalLyricText(text, true);
    if (layoutText.empty() ||
        FAILED(factory_->CreateTextLayout(
            layoutText.c_str(), static_cast<UINT32>(layoutText.size()), format,
            rotateText ? 100000.0f : layoutWidth, 100000.0f, out)) ||
        !*out) {
        return false;
    }

    if (bindAiMarker)
        ai_marker::bind(*out, layoutText, resources_.aiMarker_.Get());
    (*out)->SetTextAlignment(rotateText ? DWRITE_TEXT_ALIGNMENT_LEADING
                                        : DWRITE_TEXT_ALIGNMENT_CENTER);
    (*out)->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    (*out)->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    DWRITE_TEXT_METRICS metrics{};
    if (FAILED((*out)->GetMetrics(&metrics))) {
        (*out)->Release();
        *out = nullptr;
        return false;
    }
    inkWidth = rotateText ? metrics.height : metrics.width;
    if (rotateText) {
        // 横向整句旋转 90° 后，原文本高度成为竖栏宽度，原文本宽度成为滚动长度。
        width = metrics.height;
        height = metrics.width;
        rotated = true;
    } else {
        // metrics.width 是字符墨宽，而不是布局槽宽；绘制/命中需要保留完整的
        // 任务栏横向槽宽，才能让每个字在窄栏中保持居中。
        width = layoutWidth;
        height = metrics.height;
    }
    return height > 0.0f;
}

bool LyricTypesetter::hasMixedVerticalLyric(const std::wstring& text) const {
    bool hasLatin = false;
    bool hasCjk = false;
    for (size_t i = 0; i < text.size();) {
        const wchar_t c = text[i];
        if (c == L'\r' || c == L'\n') {
            ++i;
            continue;
        }
        if (c >= 0xD800 && c <= 0xDFFF) {
            if (c <= 0xDBFF && i + 1 < text.size() && text[i + 1] >= 0xDC00 &&
                text[i + 1] <= 0xDFFF)
                i += 2;
            else
                ++i;
            continue;
        }
        hasLatin = hasLatin || isLatinVerticalCharacter(c);
        hasCjk = hasCjk || isCjkVerticalCharacter(c);
        if (hasLatin && hasCjk)
            return true;
        ++i;
    }
    return false;
}

bool LyricTypesetter::createMixedVerticalLyricLayout(const std::wstring& text,
                                                     IDWriteTextFormat* format, float layoutWidth,
                                                     std::vector<VerticalLyricPart>& parts,
                                                     float& width, float& height, float& inkWidth,
                                                     bool rotateLatinRuns, bool bindAiMarker) {
    parts.clear();
    width = layoutWidth;
    height = 0.0f;
    inkWidth = 0.0f;
    if (!factory_ || !format || text.empty() || layoutWidth <= 0.0f)
        return false;

    IDWriteFactory* dwrite = factory_;
    auto appendPart = [&](const std::wstring& partText, bool rotated) {
        if (partText.empty())
            return true;

        Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
        const HRESULT hr = dwrite->CreateTextLayout(
            partText.c_str(), static_cast<UINT32>(partText.size()), format,
            rotated ? 100000.0f : layoutWidth, 100000.0f, layout.GetAddressOf());
        if (FAILED(hr) || !layout) {
            if (layout)
                layout.Reset();
            return false;
        }
        if (bindAiMarker && parts.empty())
            ai_marker::bind(layout.Get(), partText, resources_.aiMarker_.Get());
        layout->SetTextAlignment(rotated ? DWRITE_TEXT_ALIGNMENT_LEADING
                                         : DWRITE_TEXT_ALIGNMENT_CENTER);
        layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

        DWRITE_TEXT_METRICS metrics{};
        if (FAILED(layout->GetMetrics(&metrics))) {
            layout.Reset();
            return false;
        }
        const float partWidth = rotated ? metrics.height : layoutWidth;
        // 独立空格沿竖轴占用横排时的推进宽度；旋转字串末尾的空格也计入长度。
        const bool blank = partText.size() == 1 &&
                           (partText[0] == L' ' || partText[0] == L'\t');
        const float partHeight = rotated || blank ? metrics.widthIncludingTrailingWhitespace
                                                  : metrics.height;
        if (partHeight <= 0.0f) {
            layout.Reset();
            return true;
        }
        parts.push_back({layout, partWidth, partHeight, rotated});
        inkWidth = std::max(inkWidth, rotated ? metrics.height : metrics.width);
        height += partHeight;
        return true;
    };

    bool created = true;
    for (size_t i = 0; i < text.size();) {
        if (text[i] == L'\r' || text[i] == L'\n') {
            ++i;
            continue;
        }

        if (rotateLatinRuns && isLatinRunStartCharacter(text[i])) {
            const size_t start = i;
            size_t end = i;
            while (end < text.size()) {
                if (text[end] == L'\r' || text[end] == L'\n')
                    break;
                if (text[end] >= 0xD800 && text[end] <= 0xDFFF)
                    break;
                if (!isLatinRunCharacter(text[end]))
                    break;
                ++end;
            }
            if (!appendPart(text.substr(start, end - start), true)) {
                created = false;
                break;
            }
            i = end;
            continue;
        }

        size_t units = 1;
        const wchar_t first = text[i];
        if (first >= 0xD800 && first <= 0xDBFF && i + 1 < text.size() && text[i + 1] >= 0xDC00 &&
            text[i + 1] <= 0xDFFF) {
            units = 2;
        }
        std::wstring glyph = text.substr(i, units);
        if (units == 1)
            glyph[0] = verticalPunctuationGlyph(glyph[0]);
        if (!appendPart(glyph, false)) {
            created = false;
            break;
        }
        i += units;
    }

    if (!created || parts.empty() || height <= 0.0f) {
        parts.clear();
        width = 0.0f;
        height = 0.0f;
        return false;
    }
    return true;
}

bool LyricTypesetter::isLatinRunConnector(wchar_t ch) {
    switch (ch) {
    case L' ':
    case L'\t':
    case L'\'':
    case L'’':
    case L'-':
    case L'‐':
    case L'‑':
    case L'_':
    case L'&':
    case L'+':
    case L'/':
    case L'.':
    case L',':
    case L'!':
    case L'?':
    case L':':
    case L';':
    case L'%':
    case L'#':
    case L'@':
    case L'=':
    case L'(':
    case L')':
    case L'[':
    case L']':
    case L'{':
    case L'}':
        return true;
    default:
        return false;
    }
}

void LyricTypesetter::releaseOutgoing() {
    resources_.outgoingLyricLayout_.Reset();
    resources_.outgoingVerticalLyricLayout_.Reset();
    resources_.outgoingVerticalLyricParts_.clear();
    resources_.outgoingVerticalSecondaryParts_.clear();
    resources_.outgoingSecondaryLayout_.Reset();
    resources_.outgoingNextLyricLayout_.Reset();
}
void LyricTypesetter::retainCurrentForTransition(bool doubleLine) {
    releaseOutgoing();
    resources_.outgoingLyricLayout_ = std::move(resources_.lyricLayout_);
    resources_.outgoingVerticalLyricLayout_ = std::move(resources_.verticalLyricLayout_);
    resources_.outgoingVerticalLyricParts_.swap(resources_.verticalLyricParts_);
    resources_.outgoingVerticalSecondaryParts_.swap(resources_.verticalSecondaryParts_);
    if (doubleLine) {
        resources_.outgoingNextLyricLayout_ = std::move(resources_.nextLyricLayout_);
        resources_.secondaryLayout_.Reset();
    } else {
        resources_.nextLyricLayout_.Reset();
        resources_.outgoingSecondaryLayout_ = std::move(resources_.secondaryLayout_);
    }
}

void LyricTypesetter::buildVerticalContent(const LyricTextInput& input, LyricTextMetrics& metrics) {
    auto* primaryFormat = resources_.fmtLyric_.Get();
    auto* secondaryFormat = resources_.fmtSecondary_.Get();
    const bool primaryMixed = hasMixedVerticalLyric(input.lyric);
    const auto needsParts = [&](const std::wstring& text, bool mixed) {
        return mixed || (text.find_first_of(L" \t") != std::wstring::npos &&
                         !useRotatedVerticalLyric(text));
    };
    const bool primaryParts = needsParts(input.lyric, primaryMixed);
    float primaryInkWidth = 0.0f;
    const auto buildPrimary = [&](float width) {
        if (primaryParts)
            return createMixedVerticalLyricLayout(
                input.lyric, primaryFormat, width, resources_.verticalLyricParts_,
                metrics.verticalWidth, metrics.verticalHeight, primaryInkWidth, primaryMixed);
        return createVerticalLyricLayout(
            input.lyric, primaryFormat, width, resources_.verticalLyricLayout_.ReleaseAndGetAddressOf(),
            metrics.verticalWidth, metrics.verticalHeight, metrics.verticalRotated, primaryInkWidth);
    };

    if (!input.secondary.empty() && primaryFormat && secondaryFormat) {
        constexpr float inset = 1.0f;
        constexpr float columnGap = 3.0f;
        const float available = input.verticalWidth - 2.0f * inset - columnGap;
        const float minimumPrimary = primaryFormat->GetFontSize() + input.verticalPrimaryEffectPadding;
        const float minimumSecondary = secondaryFormat->GetFontSize() + 1.0f;
        if (available >= minimumPrimary + minimumSecondary) {
            const float preferredSecondary = input.preferredVerticalSecondaryWidth > 0.0f
                                                 ? input.preferredVerticalSecondaryWidth
                                                 : available * 0.46f;
            const float initialSecondary =
                std::clamp(preferredSecondary, minimumSecondary, available - minimumPrimary);
            auto& parts = resources_.verticalSecondaryParts_;
            float secondaryInkWidth = 0.0f;
            float secondaryHeight = 0.0f;
            const bool secondaryMixed = hasMixedVerticalLyric(input.secondary);
            const bool secondaryParts = needsParts(input.secondary, secondaryMixed);
            const auto buildSecondary = [&](float width) {
                parts.clear();
                if (secondaryParts) {
                    float slotWidth = 0.0f;
                    return createMixedVerticalLyricLayout(
                        input.secondary, secondaryFormat, width, parts, slotWidth, secondaryHeight,
                        secondaryInkWidth, secondaryMixed, input.secondaryAiMarker);
                }
                VerticalLyricPart part;
                if (!createVerticalLyricLayout(
                        input.secondary, secondaryFormat, width, part.layout.GetAddressOf(),
                        part.width, part.height, part.rotated, secondaryInkWidth,
                        input.secondaryAiMarker))
                    return false;
                secondaryHeight = part.height;
                parts.push_back(std::move(part));
                return true;
            };
            if (buildPrimary(available - initialSecondary) && buildSecondary(initialSecondary)) {
                const float primaryRequired =
                    std::max(minimumPrimary, primaryInkWidth + input.verticalPrimaryEffectPadding);
                const float secondaryRequired = std::max(minimumSecondary, secondaryInkWidth);
                if (available >= primaryRequired + secondaryRequired) {
                    const float secondaryWidth =
                        std::clamp(preferredSecondary, secondaryRequired, available - primaryRequired);
                    const float primaryWidth = available - secondaryWidth;
                    if (secondaryWidth == initialSecondary ||
                        (buildPrimary(primaryWidth) && buildSecondary(secondaryWidth))) {
                        metrics.verticalColumns =
                            {inset + secondaryWidth + columnGap, primaryWidth,
                             inset, secondaryWidth, secondaryHeight};
                        return;
                    }
                }
            }
            parts.clear();
        }
    }

    metrics.verticalColumns.primaryWidth = input.verticalWidth;
    buildPrimary(input.verticalWidth);
}

LyricTextMetrics LyricTypesetter::buildContent(const LyricTextInput& source) {
    LyricTextMetrics metrics;
    resources_.lyricLayout_.Reset();
    resources_.verticalLyricLayout_.Reset();
    resources_.verticalLyricParts_.clear();
    resources_.verticalSecondaryParts_.clear();
    resources_.secondaryLayout_.Reset();
    resources_.nextLyricLayout_.Reset();
    if (!factory_)
        return metrics;
    LyricTextInput input = source;
    if (input.secondaryAiMarker && !input.secondary.empty() && resources_.aiMarker_)
        input.secondary.insert(input.secondary.begin(), ai_marker::kPlaceholder);
    const auto create = [&](const std::wstring& text, IDWriteTextFormat* format,
                            Microsoft::WRL::ComPtr<IDWriteTextLayout>& layout, float& width,
                            float& height, bool bindAiMarker = false) {
        if (text.empty() || !format)
            return;
        factory_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format,
                                   100000.0f, 100.0f, layout.ReleaseAndGetAddressOf());
        if (layout) {
            if (bindAiMarker)
                ai_marker::bind(layout.Get(), text, resources_.aiMarker_.Get());
            layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            DWRITE_TEXT_METRICS value{};
            layout->GetMetrics(&value);
            width = value.width;
            height = value.height;
        }
    };
    create(input.lyric, resources_.fmtLyric_.Get(), resources_.lyricLayout_, metrics.width,
           metrics.height);
    if (input.vertical && !input.lyric.empty()) {
        buildVerticalContent(input, metrics);
        metrics.verticalColumns.primaryScrollUp = input.verticalPrimaryScrollUp;
        // 非逐字的整行文本（逐行歌词、前奏与状态文案、每日一言）共用分段绘制器的
        // 向上滚动、渐显和循环副本。
        if (input.verticalPrimaryScrollUp && resources_.verticalLyricLayout_) {
            resources_.verticalLyricParts_.push_back(
                {std::move(resources_.verticalLyricLayout_), metrics.verticalWidth,
                 metrics.verticalHeight, metrics.verticalRotated});
        }
    }
    if (!input.vertical && !input.doubleLine)
        create(input.secondary, resources_.fmtSecondary_.Get(), resources_.secondaryLayout_,
               metrics.secondaryWidth, metrics.secondaryHeight, input.secondaryAiMarker);
    else if (input.doubleLine)
        create(input.next, resources_.fmtNextLyric_.Get(), resources_.nextLyricLayout_,
               metrics.nextWidth, metrics.nextHeight);
    return metrics;
}

void LyricTypesetter::createFormat(Microsoft::WRL::ComPtr<IDWriteTextFormat>& format,
                                   const std::wstring& family, LyricFontStyle style,
                                   int configuredWeight, float size, DWRITE_FONT_WEIGHT weight,
                                   DWRITE_TEXT_ALIGNMENT alignment, const wchar_t* locale) {
    if (!factory_)
        return;
    format.Reset();
    // 用户字重以常规为基准整体平移，标题等 BaseWeight 600 的格式仍保持相对强调。
    factory_->CreateTextFormat(family.c_str(), nullptr,
                               dwriteWeightOf(shiftFontWeight(static_cast<int>(weight),
                                                              configuredWeight)),
                               dwriteStyleOf(style), DWRITE_FONT_STRETCH_NORMAL, size, locale,
                               format.ReleaseAndGetAddressOf());
    if (format) {
        format->SetTextAlignment(alignment);
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        fluent::applyUiFontFallback(format.Get());
    }
}

void LyricTypesetter::recreateLyricFormats(const std::wstring& family, LyricFontStyle style,
                                           int configuredWeight, const LyricFontSizes& sizes) {
    createFormat(resources_.fmtTitle_, family, style, configuredWeight, sizes.title,
                 DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    createFormat(resources_.fmtArtist_, family, style, configuredWeight, sizes.artist,
                 DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING);
    createFormat(resources_.fmtRepeatHint_, family, style, configuredWeight, sizes.artist,
                 DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    if (resources_.fmtRepeatHint_)
        resources_.fmtRepeatHint_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    createFormat(resources_.fmtLyric_, family, style, configuredWeight, sizes.lyric,
                 DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING);
    createFormat(resources_.fmtNextLyric_, family, style, configuredWeight, sizes.next,
                 DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING);
    createFormat(resources_.fmtSecondary_, family, style, configuredWeight, sizes.secondary,
                 DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING);
    resources_.aiMarker_ = ai_marker::create(factory_, sizes.secondary);
}

void LyricTypesetter::recreateClockFormats(const std::wstring& family, LyricFontStyle style,
                                           int configuredWeight, float timeSize, float dateSize) {
    createFormat(resources_.fmtClockTime_, family, style, configuredWeight, timeSize,
                 DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, L"");
    createFormat(resources_.fmtClockDate_, family, style, configuredWeight, dateSize,
                 DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, L"");
    if (resources_.fmtClockTime_)
        resources_.fmtClockTime_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (resources_.fmtClockDate_)
        resources_.fmtClockDate_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

void LyricTypesetter::createDragPreviewFormat() {
    createFormat(resources_.fmtDragPreview_, fluent::uiFontFamily(), LyricFontStyle::Normal,
                 kDefaultFontWeight, fluent::font_sizes::taskbar::dragPreview,
                 DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
    if (resources_.fmtDragPreview_)
        resources_.fmtDragPreview_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

bool LyricTypesetter::ensureResourceFormat(const std::wstring& family, LyricFontStyle style,
                                           int configuredWeight, float size) {
    if (!resources_.fmtResource_) {
        createFormat(resources_.fmtResource_, family, style, configuredWeight, size,
                     DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING);
        if (resources_.fmtResource_)
            resources_.fmtResource_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    return resources_.fmtResource_ != nullptr;
}

SongTextMetrics LyricTypesetter::buildSongInfo(const std::wstring& title,
                                               const std::wstring& artist, bool visible,
                                               float verticalColumnWidth, bool singleLine) {
    resources_.titleLayout_.Reset();
    resources_.artistLayout_.Reset();
    resources_.verticalTitleParts_.clear();
    resources_.verticalArtistParts_.clear();
    SongTextMetrics result;
    if (!factory_ || !visible)
        return result;
    if (singleLine) {
        IDWriteTextFormat* format = resources_.fmtArtist_.Get();
        const std::wstring text = title.empty()    ? artist
                                  : artist.empty() ? title
                                                   : title + L" - " + artist;
        if (text.empty() || !format)
            return result;
        if (verticalColumnWidth > 0.0f) {
            float layoutWidth = 0.0f;
            createMixedVerticalLyricLayout(text, format, verticalColumnWidth,
                                           resources_.verticalTitleParts_, layoutWidth,
                                           result.titleHeight, result.titleWidth);
            result.titleWidth = std::min(result.titleWidth, verticalColumnWidth);
            return result;
        }
        factory_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format,
                                   100000.0f, 40.0f,
                                   resources_.titleLayout_.ReleaseAndGetAddressOf());
        if (auto* layout = resources_.titleLayout_.Get()) {
            // 歌名无论是否带副标题都加粗，切换歌曲信息内容时歌名字重保持一致。
            if (!title.empty()) {
                const DWRITE_FONT_WEIGHT weight =
                    std::max(DWRITE_FONT_WEIGHT_SEMI_BOLD, format->GetFontWeight());
                layout->SetFontWeight(weight, {0, static_cast<UINT32>(title.size())});
            }
            DWRITE_TEXT_METRICS metrics{};
            layout->GetMetrics(&metrics);
            result.titleWidth = metrics.width;
            result.titleHeight = metrics.height;
        }
        return result;
    }
    if (verticalColumnWidth > 0.0f) {
        float layoutWidth = 0.0f;
        createMixedVerticalLyricLayout(title, resources_.fmtTitle_.Get(), verticalColumnWidth,
                                       resources_.verticalTitleParts_, layoutWidth,
                                       result.titleHeight, result.titleWidth);
        createMixedVerticalLyricLayout(artist, resources_.fmtArtist_.Get(), verticalColumnWidth,
                                       resources_.verticalArtistParts_, layoutWidth,
                                       result.artistHeight, result.artistWidth);
        result.titleWidth = std::min(result.titleWidth, verticalColumnWidth);
        result.artistWidth = std::min(result.artistWidth, verticalColumnWidth);
        return result;
    }
    auto build = [&](const std::wstring& text, IDWriteTextFormat* format,
                     Microsoft::WRL::ComPtr<IDWriteTextLayout>& layout, float& width,
                     float& height) {
        if (text.empty() || !format)
            return;
        factory_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format,
                                   100000.0f, 40.0f, layout.ReleaseAndGetAddressOf());
        if (layout) {
            DWRITE_TEXT_METRICS metrics{};
            layout->GetMetrics(&metrics);
            width = metrics.width;
            height = metrics.height;
        }
    };
    build(title, resources_.fmtTitle_.Get(), resources_.titleLayout_, result.titleWidth,
          result.titleHeight);
    build(artist, resources_.fmtArtist_.Get(), resources_.artistLayout_, result.artistWidth,
          result.artistHeight);
    return result;
}

void LyricTypesetter::clearCurrentContent() {
    resources_.lyricLayout_.Reset();
    resources_.verticalLyricLayout_.Reset();
    resources_.verticalLyricParts_.clear();
    resources_.verticalSecondaryParts_.clear();
    resources_.secondaryLayout_.Reset();
    clearNextContent();
}
