#pragma once
#include <cstdint>
#include <vector>

// AI 为伴听宠物给出的歌曲语义：只描述情绪与时刻，不含具体动作或毫秒时间。
// 播放时由 taskbar_detail::buildPetTimeline 结合歌词时间轴换算为动作时间线。
enum class PetSongStyle : uint8_t {
    Other,
    Pop,
    Rock,
    Ballad,
    Electronic,
    Folk,
    Rap,
    Classical,
};

enum class PetSongTempo : uint8_t {
    Slow,
    Mid,
    Fast,
};

enum class PetMood : uint8_t {
    Neutral,
    Tender,
    Groove,
    Nostalgic,
    Lonely,
    Sad,
    Sweet,
    Hopeful,
    Excited,
    Anthem,
    Rock,
    Playful,
};

enum class PetMoment : uint8_t {
    Confession,
    Shy,
    Tears,
    Sigh,
    Cheer,
    Twist,
    Climax,
    Joy,
    Anger,
    Funny,
};

// 无歌词时可循环的动作，由 AI 按曲风和创作背景挑选。
enum class PetLoop : uint8_t {
    Dreamy,
    Nod,
    Chin,
    Curl,
    Cheer,
    Headbang,
    Guitar,
    Hum,
    Conduct,
    Sway,
    Sing,
    Dance,
};

// fromLine 与 toLine 为闭区间歌词行号。
struct PetSection {
    uint32_t fromLine = 0;
    uint32_t toLine = 0;
    PetMood mood = PetMood::Neutral;
    uint8_t energy = 1; // 0~3
    bool operator==(const PetSection&) const = default;
};

struct PetMomentCue {
    uint32_t line = 0;
    PetMoment kind = PetMoment::Joy;
    uint8_t strength = 1; // 1~3
    bool operator==(const PetMomentCue&) const = default;
};

struct PetLoopWeight {
    PetLoop loop = PetLoop::Sway;
    uint8_t weight = 1; // 1~5
    bool operator==(const PetLoopWeight&) const = default;
};

struct PetChoreography {
    bool valid = false;        // 已收到可用的 AI 结果；false 时宠物保持原有随机行为
    bool instrumental = false; // 按无歌词模式请求：只有 loops 与 accents
    PetSongStyle style = PetSongStyle::Other;
    PetSongTempo tempo = PetSongTempo::Mid;
    std::vector<PetSection> sections;
    std::vector<PetMomentCue> moments;
    std::vector<PetLoopWeight> loops;
    std::vector<PetMoment> accents;
    bool operator==(const PetChoreography&) const = default;
};
