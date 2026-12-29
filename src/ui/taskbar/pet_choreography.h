#pragma once

#include "lyric/lyric_types.h"
#include "lyric/pet_choreography_types.h"

#include <cstdint>
#include <string>
#include <vector>

namespace taskbar_detail {

// 伴听宠物的循环姿态。Default 为原有的坐姿摇摆与随机唱歌、跳舞。
enum class PetPose : uint8_t {
    Default,
    FrontSway, // 正面坐姿左右轻摆，配合眼型叠加层表达情绪
    Dreamy,
    Nod,
    Chin,
    Curl,
    HandsUp,
    Headbang,
    Guitar,
    Hum,
    Conduct,
    Sing,
    Dance,
};

// 顺序与图集眼型条一致。
enum class PetEyes : uint8_t {
    None,
    Star,
    Teary,
    Cross,
    Crescent,
    Determined,
};

// 顺序与图集粒子格一致（None 之后依次对应第 0~9 格）。
enum class PetParticle : uint8_t {
    None,
    Note,
    Heart,
    Tear,
    Sweat,
    Exclaim,
    Question,
    Anger,
    Star,
    Rain,
    Steam,
};

// 在关键歌词处播放一次的点缀动作，结束后回到当前姿态。
enum class PetAction : uint8_t {
    Heart,
    Shy,
    WipeTear,
    Sigh,
    FistCheer,
    Surprised,
    ChargeJump,
    Spin,
    Stomp,
    Laugh,
    Bow,
};

struct PetPoseState {
    PetPose pose = PetPose::Default;
    PetEyes eyes = PetEyes::None;
    PetParticle ambient = PetParticle::None; // 循环期间间歇飘出的粒子
    uint32_t frameMs = 600;
    bool operator==(const PetPoseState&) const = default;
};

struct PetSegment {
    int64_t startMs = 0;
    int64_t endMs = 0;
    PetPoseState state;
};

struct PetCue {
    int64_t atMs = 0;
    PetAction action = PetAction::Heart;
    PetParticle particle = PetParticle::None;
};

// 只由 buildPetTimeline 生成；查询不保存播放进度，拖动后按新位置直接定位。
struct PetTimeline {
    // 按优先级排列：前奏、间奏与尾奏在前，歌词段落与无歌词时段在后。
    std::vector<PetSegment> segments;
    // 按时间升序。
    std::vector<PetCue> cues;

    bool empty() const { return segments.empty() && cues.empty(); }
    // ms 所在段的姿态；不在任何段内时返回 Default。
    PetPoseState poseAt(int64_t ms) const;
    // (fromMs, toMs] 内最早的点缀动作；没有时返回 nullptr。
    const PetCue* cueBetween(int64_t fromMs, int64_t toMs) const;
};

inline constexpr int64_t kPetCueMaxStepMs = 1500;    // 两次查询间隔超过该值视为跳转，不补播
inline constexpr int64_t kPetMomentSpacingMs = 15000;
inline constexpr size_t kPetMaxMoments = 10;
inline constexpr int64_t kPetMomentEarliestMs = 5000;
inline constexpr int64_t kPetBowBeforeEndMs = 3000;

enum class PetGapKind : uint8_t {
    Prelude,
    Interlude,
    Outro,
};

// 没有演唱的空档：startMs 为上一句唱完（前奏为 0），endMs 为下一句开始或歌曲结束。
struct PetGap {
    int64_t startMs = 0;
    int64_t endMs = 0;
    PetGapKind kind = PetGapKind::Interlude;
};

// 前奏、间奏与尾奏只由本地按歌词空隙识别，编排与评论共用同一套规则。
std::vector<PetGap> findPetGaps(const std::vector<LyricLine>& lines, int64_t durationMs);
// 第 index 行唱完的时刻：有逐字时间轴取最后一个字的结束，否则取下一个空行标记或下一句开始。
int64_t petLineEndMs(const std::vector<LyricLine>& lines, size_t index);

// 把 AI 语义换算成按播放时间排列的姿态段与点缀动作。lines 使用未经模拟逐字处理的原始歌词，
// 有逐字时间轴的行按最后一个字的结束时间判断间奏。durationMs 未知时为 0。
// seed 只影响无歌词模式的时段划分与动作抽取，同一首歌每次结果相同。
PetTimeline buildPetTimeline(const PetChoreography& choreography,
                             const std::vector<LyricLine>& lines, int64_t durationMs,
                             uint64_t seed);
uint64_t petTimelineSeed(const std::wstring& trackKey);

} // namespace taskbar_detail
