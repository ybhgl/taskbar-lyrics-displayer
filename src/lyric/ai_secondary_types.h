#pragma once

#include <string>

enum class AiSecondaryKind { Translation, Romanization };

// 翻译版本：AI 翻译固定输出简体中文，标准与诗意为普通话译文，方言版本输出对应方言。
enum class AiTranslationStyle {
    Standard,
    Poetic,
    Cantonese,
    Northeastern,
    Shanghainese,
    Hokkien,
    Teochew,
    Jinan,
    Chengdu,
    Wuhan,
    Changsha,
    Hefei,
};
inline constexpr int kAiTranslationStyleCount = 12;

inline bool isDialectTranslationStyle(AiTranslationStyle style) {
    return style != AiTranslationStyle::Standard && style != AiTranslationStyle::Poetic;
}

inline const wchar_t* aiTranslationStyleLabel(AiTranslationStyle style) {
    switch (style) {
    case AiTranslationStyle::Poetic:
        return L"诗意";
    case AiTranslationStyle::Cantonese:
        return L"粤语";
    case AiTranslationStyle::Northeastern:
        return L"东北话";
    case AiTranslationStyle::Shanghainese:
        return L"上海话";
    case AiTranslationStyle::Hokkien:
        return L"闽南语";
    case AiTranslationStyle::Teochew:
        return L"潮汕话";
    case AiTranslationStyle::Jinan:
        return L"山东（济南）话";
    case AiTranslationStyle::Chengdu:
        return L"四川（成都）话";
    case AiTranslationStyle::Wuhan:
        return L"湖北（武汉）话";
    case AiTranslationStyle::Changsha:
        return L"湖南（长沙）话";
    case AiTranslationStyle::Hefei:
        return L"安徽（合肥）话";
    default:
        return L"标准";
    }
}

inline const char* aiTranslationStyleCode(AiTranslationStyle style) {
    switch (style) {
    case AiTranslationStyle::Poetic:
        return "poetic";
    case AiTranslationStyle::Cantonese:
        return "cantonese";
    case AiTranslationStyle::Northeastern:
        return "northeastern";
    case AiTranslationStyle::Shanghainese:
        return "shanghainese";
    case AiTranslationStyle::Hokkien:
        return "hokkien";
    case AiTranslationStyle::Teochew:
        return "teochew";
    case AiTranslationStyle::Jinan:
        return "jinan";
    case AiTranslationStyle::Chengdu:
        return "chengdu";
    case AiTranslationStyle::Wuhan:
        return "wuhan";
    case AiTranslationStyle::Changsha:
        return "changsha";
    case AiTranslationStyle::Hefei:
        return "hefei";
    default:
        return "standard";
    }
}

// 按功能区分模型时的功能标识；Default 表示全局默认模型，其余为可选独立覆盖项。
enum class AiFeature {
    Default = 0,
    Secondary,
    SyllableTiming,
    EasterEggs,
    PetChoreography,
    PetRemarks,
    TrackMatch,
};

// OpenAI 兼容 Chat Completions 服务；apiKey 只在请求期间按值传递，不写入设置文件。
struct AiServiceConfig {
    std::wstring baseUrl;
    std::wstring model;
    std::wstring apiKey;
};
