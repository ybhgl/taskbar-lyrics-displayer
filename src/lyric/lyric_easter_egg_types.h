#pragma once

#include <cstdint>

// 歌词彩蛋的可绘制类别；新增类别需同时提供绘制实现与 AI 类别编码。
enum class LyricEggKind : uint8_t {
    Cloud, Flowers, Rain, Snow, Wind, Stars, Sea, Butterflies,
    Moon, Sunshine, Rainbow, Leaves, Fireflies, Meteor, Birds, Balloons, Hearts,
    Fireworks, Lanterns, DragonBoat,
    ChinaHongKongFlags, ChinaMacauFlags, City, Count
};

enum class LyricEggCity : uint8_t {
    Shanghai, NewYork, Paris, Tokyo, London, Beijing,
    Guangzhou, Wuhan, Sydney, Singapore, SanFrancisco, LosAngeles, Miami, Count
};

// 当天所在的法定节假日；只改变已触发彩蛋的外观，不参与触发判定。
enum class LyricEggFestival : uint8_t {
    None, NewYear, SpringFestival, Qingming, LabourDay, DragonBoat, MidAutumn, NationalDay
};

// 彩蛋锚点：offset/length 为歌词行原文中的片段位置，触发时间取片段首字的逐字时间。
struct LyricEggCue {
    uint32_t offset = 0;
    uint32_t length = 0;
    LyricEggKind kind = LyricEggKind::Count;
    LyricEggCity city = LyricEggCity::Count;
    bool operator==(const LyricEggCue&) const = default;
};
