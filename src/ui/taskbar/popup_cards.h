#pragma once

// 统一居中卡片浮层的纯选择逻辑：由悬停区域与可用性决定当前应显示的卡片。
// 不持有窗口或配置，宿主与单元测试共用同一套规则。
namespace taskbar_popup {

// 三张可轮询浮窗卡片：媒体卡片、快捷启动卡片、资源监视卡片。
enum class PopupCard {
    None,
    Media,
    QuickStart,
    Resource,
};

struct CardAvailability {
    bool media = false;
    bool quickStart = false;
    bool resource = false;
    // 任务栏是否仍有歌词显示区域；仅资源监视占满宿主时为 false。
    bool lyricZone = true;
};

inline bool cardAvailable(const CardAvailability& availability, PopupCard card) {
    switch (card) {
    case PopupCard::Media:
        return availability.media;
    case PopupCard::QuickStart:
        return availability.quickStart;
    case PopupCard::Resource:
        return availability.resource;
    default:
        return false;
    }
}

inline bool isResourceGroupCard(PopupCard card) {
    return card == PopupCard::QuickStart || card == PopupCard::Resource;
}

// 资源区（快捷启动/资源监视）默认卡片：优先沿用会话内记住的上次显示结果，
// 记住项不可用时依次回退快捷启动、资源监视。
inline PopupCard resourceGroupCard(const CardAvailability& availability, PopupCard remembered) {
    if (remembered == PopupCard::QuickStart && availability.quickStart)
        return PopupCard::QuickStart;
    if (remembered == PopupCard::Resource && availability.resource)
        return PopupCard::Resource;
    if (availability.quickStart)
        return PopupCard::QuickStart;
    if (availability.resource)
        return PopupCard::Resource;
    return PopupCard::None;
}

// 悬停区域对应的卡片：歌词区域优先媒体卡片（歌词区域不存在或媒体卡片不可用时回退资源组），
// 资源监视区域显示快捷启动/资源监视卡片，资源组都不可用时回退媒体卡片。
inline PopupCard cardForZone(const CardAvailability& availability, bool resourceZone,
                             PopupCard remembered) {
    if (!resourceZone && availability.lyricZone && availability.media)
        return PopupCard::Media;
    if (const PopupCard resourceCard = resourceGroupCard(availability, remembered);
        resourceCard != PopupCard::None)
        return resourceCard;
    return availability.media ? PopupCard::Media : PopupCard::None;
}

// 资源组卡片互切：快捷启动 ↔ 资源监视；跳过当前不可用项，不切换到媒体卡片。
inline PopupCard nextCard(const CardAvailability& availability, PopupCard current) {
    if (current == PopupCard::QuickStart)
        return availability.resource ? PopupCard::Resource : PopupCard::QuickStart;
    if (current == PopupCard::Resource)
        return availability.quickStart ? PopupCard::QuickStart : PopupCard::Resource;
    return current;
}

} // namespace taskbar_popup
