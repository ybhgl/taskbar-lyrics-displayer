#pragma once
#include <cstdint>
#include <string>
#include <vector>

// 伴听宠物评论：AI 按歌曲、时段与语气生成的一批候选短句，由宿主按播放时间挑选显示。
// 顺序与设置页「评论语气」除「随机」外的选项一致。
enum class PetRemarkTone : uint8_t {
    Gentle,
    Playful,
    Snarky,
    Poetic,
    Chuuni,
};
inline constexpr int kPetRemarkToneCount = 5;

enum class PetRemarkTiming : uint8_t {
    Opening,   // 开场
    AfterLine, // 某句歌词唱完后
    Interlude, // 间奏
    Ending,    // 结尾
    Replay,    // 单曲循环再次播放时的开场；文本中的 {n} 由本地替换为播放次数
};

// 说话时宠物配合的表情或动作。
enum class PetRemarkFace : uint8_t {
    None,
    Smile,
    Cross,
    Star,
    Teary,
    Chin,
    Sigh,
    Cheer,
    Laugh,
    Heart,
    Surprised,
};

struct PetRemark {
    std::wstring text;
    PetRemarkTiming timing = PetRemarkTiming::Opening;
    uint32_t line = 0; // 仅 AfterLine 有效
    PetRemarkFace face = PetRemarkFace::None;
    PetRemarkTone tone = PetRemarkTone::Gentle;
    bool aboutWork = false; // 结合了歌曲所属影视作品的剧情或角色，挑选时优先
    bool operator==(const PetRemark&) const = default;
};

struct PetRemarks {
    bool valid = false; // 已收到可用的 AI 结果
    bool mixed = false; // 「随机」：一首歌混合多种语气，各条评论自带语气
    std::wstring theme; // AI 对整首歌主题的概括，只用于运行日志排查
    std::wstring work;  // AI 认定的所属作品名，只用于运行日志排查
    std::vector<PetRemark> items;
    bool operator==(const PetRemarks&) const = default;
};

inline constexpr wchar_t kPetRemarkCountPlaceholder[] = L"{n}";
