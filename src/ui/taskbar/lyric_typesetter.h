#pragma once
#include <dwrite.h>
#include <wrl/client.h>
#include "ui/font_style.h"
#include <string>
#include <vector>
struct VerticalLyricPart {
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    float width = 0.0f;
    float height = 0.0f;
    bool rotated = false;
};

struct LyricTextInput {
    std::wstring lyric;
    std::wstring secondary;
    std::wstring next;
    bool secondaryAiMarker = false; // 辅助歌词由 AI 生成，行首显示 AI 标识
    bool doubleLine = false;
    bool vertical = false;
    float verticalWidth = 0.0f;
    float verticalPrimaryEffectPadding = 0.0f;
    float preferredVerticalSecondaryWidth = 0.0f;
    bool verticalPrimaryScrollUp = false;
};
struct VerticalLyricColumns {
    float primaryX = 0.0f;
    float primaryWidth = 0.0f;
    float secondaryX = 0.0f;
    float secondaryWidth = 0.0f;
    float secondaryHeight = 0.0f;
    bool primaryScrollUp = false;
    bool hasSecondary() const { return secondaryWidth > 0.0f; }
};
struct LyricFontSizes {
    float title{}, artist{}, lyric{}, next{}, secondary{};
};
struct SongTextMetrics {
    float titleWidth{}, titleHeight{}, artistWidth{}, artistHeight{};
};
struct LyricTextMetrics {
    float width = 0, height = 0;
    float verticalWidth = 0, verticalHeight = 0;
    bool verticalRotated = false;
    VerticalLyricColumns verticalColumns;
    float secondaryWidth = 0, secondaryHeight = 0;
    float nextWidth = 0, nextHeight = 0;
};

// 当前行和离场行均由排版组件持有，转场/特效只借用 Layout 指针。
class LyricTypesetter {
public:
    struct Resources {
        Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtTitle_;
        Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtArtist_;
        Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtRepeatHint_;
        Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtLyric_;
        Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtNextLyric_;
        Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtSecondary_;
        Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtDragPreview_;
        Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtClockTime_;
        Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtClockDate_;
        Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtResource_;
        Microsoft::WRL::ComPtr<IDWriteInlineObject> aiMarker_; // 按辅助歌词字号创建
        Microsoft::WRL::ComPtr<IDWriteTextLayout> titleLayout_;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> artistLayout_;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> lyricLayout_;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> verticalLyricLayout_;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> nextLyricLayout_;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> secondaryLayout_;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> outgoingLyricLayout_;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> outgoingVerticalLyricLayout_;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> outgoingSecondaryLayout_;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> outgoingNextLyricLayout_;
        std::vector<VerticalLyricPart> verticalLyricParts_;
        std::vector<VerticalLyricPart> verticalTitleParts_;
        std::vector<VerticalLyricPart> verticalArtistParts_;
        std::vector<VerticalLyricPart> outgoingVerticalLyricParts_;
        std::vector<VerticalLyricPart> verticalSecondaryParts_;
        std::vector<VerticalLyricPart> outgoingVerticalSecondaryParts_;
    };
    // 绘制侧只借用资源；创建、替换和释放统一由排版组件执行。
    const Resources& resources() const { return resources_; }
    void recreateLyricFormats(const std::wstring& family, LyricFontStyle style,
                              int configuredWeight, const LyricFontSizes& sizes);
    void recreateClockFormats(const std::wstring& family, LyricFontStyle style,
                              int configuredWeight, float timeSize, float dateSize);
    void createDragPreviewFormat();
    bool ensureResourceFormat(const std::wstring& family, LyricFontStyle style,
                              int configuredWeight, float size);
    void resetResourceFormat() { resources_.fmtResource_.Reset(); }
    // singleLine 时把歌名与副标题合成一行写入标题布局（副标题字号，歌名加粗），供歌词上方
    // 或竖向歌词旁一列使用；副标题布局保持为空。
    SongTextMetrics buildSongInfo(const std::wstring& title, const std::wstring& artist,
                                  bool visible, float verticalColumnWidth,
                                  bool singleLine = false);
    void clearCurrentContent();
    void clearNextContent() { resources_.nextLyricLayout_.Reset(); }
    LyricTextMetrics buildContent(const LyricTextInput& input);
    void retainCurrentForTransition(bool doubleLine);
    void releaseOutgoing();
    void setFactory(IDWriteFactory* factory) { factory_ = factory; }
    void discardDeviceResources() {
        resources_ = {};
        factory_ = nullptr;
    }
    static bool isCjkVerticalCharacter(wchar_t ch);
    static bool isLatinVerticalCharacter(wchar_t ch);
    static bool isLatinRunConnector(wchar_t ch);
    static bool isLatinRunStartCharacter(wchar_t ch);
    static bool isLatinRunCharacter(wchar_t ch);
    static wchar_t verticalPunctuationGlyph(wchar_t ch);
    std::wstring makeVerticalLyricText(const std::wstring& text, bool topToBottom) const;
    bool useRotatedVerticalLyric(const std::wstring& text) const;
    bool hasMixedVerticalLyric(const std::wstring& text) const;

private:
    bool createVerticalLyricLayout(const std::wstring& text, IDWriteTextFormat* format,
                                   float layoutWidth, IDWriteTextLayout** out, float& width,
                                   float& height, bool& rotated, float& inkWidth,
                                   bool bindAiMarker = false);
    bool createMixedVerticalLyricLayout(const std::wstring& text, IDWriteTextFormat* format,
                                        float layoutWidth, std::vector<VerticalLyricPart>& parts,
                                        float& width, float& height, float& inkWidth,
                                        bool rotateLatinRuns = true,
                                        bool bindAiMarker = false);
    void buildVerticalContent(const LyricTextInput& input, LyricTextMetrics& metrics);
    void createFormat(Microsoft::WRL::ComPtr<IDWriteTextFormat>& format, const std::wstring& family,
                      LyricFontStyle style, int configuredWeight, float size,
                      DWRITE_FONT_WEIGHT weight, DWRITE_TEXT_ALIGNMENT alignment,
                      const wchar_t* locale = L"zh-cn");
    IDWriteFactory* factory_ = nullptr; // renderer 持有，仅排版调用期间借用
    Resources resources_;
};
