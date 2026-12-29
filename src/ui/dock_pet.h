#pragma once

#include "ui/taskbar/pet_choreography.h"

#include <array>
#include <cstdint>

struct ID2D1Bitmap;
struct ID2D1DeviceContext;
struct ID2D1SolidColorBrush;
struct IDWriteFactory;
struct IDWriteTextFormat;

// Dock/沉浸/内嵌模式任务栏的原始像素宠物状态。角色像素来自
// asset/dock_pet_sprites.png，这里仅负责动作帧、位置和播放状态，不参与鼠标命中逻辑。
enum class DockPetMode {
    Hidden,
    Roaming,
    Listening,
    Paused,
};

class DockPet {
public:
    ~DockPet();

    void setMode(DockPetMode mode, std::uint64_t nowMs);
    // 走廊宽度不足以走动时（如内嵌模式的固定座位），漫游只做原地动作。
    void setLane(float left, float right, float height);
    // 限制角色绘制高度，供低于默认帧高的窗口使用；0 表示沿用默认帧高。
    void setSpriteHeightLimit(float height);
    // 切歌/恢复播放时的雀跃一跳；Hidden 状态下忽略。
    void hop(std::uint64_t nowMs);
    // 瞌睡气泡（Zzz）颜色跟随任务栏主题。
    void setLightTheme(bool light);
    // 宿主按播放时间轴逐帧给出的姿态；只在听歌状态生效，Default 时保持原有行为。
    void setPose(const taskbar_detail::PetPoseState& pose, std::uint64_t nowMs);
    // 在关键歌词处播放一次点缀动作，结束后回到当前姿态；particle 在动作的固定时刻飘出。
    void playAction(taskbar_detail::PetAction action, taskbar_detail::PetParticle particle,
                    std::uint64_t nowMs);
    // 说话期间临时替换编排姿态（如正面轻摆加眼型、托腮），到 untilMs 后恢复编排姿态。
    void setSpeechPose(const taskbar_detail::PetPoseState& pose, std::uint64_t nowMs,
                       std::uint64_t untilMs);
    // 角色水平中心（宿主逻辑 DIP），供说话气泡定位。
    float anchorX() const noexcept { return x_; }
    void tick(std::uint64_t nowMs);

    bool animating() const noexcept;

    // D2D 设备重建时释放由该设备创建的图集位图与画刷。
    void discardDeviceResources() noexcept;

    void draw(ID2D1DeviceContext* target);

private:
    enum class Behavior {
        Stand,
        Walk,
        Sit,
        LookUp,
        AdjustHeadphones,
    };

    bool ensureAtlas(ID2D1DeviceContext* target);
    void releaseAtlas() noexcept;
    void releaseZzz() noexcept;
    void chooseRoamingBehavior(std::uint64_t nowMs);
    bool sleeping() const noexcept;
    // 哈欠过渡期结束、已进入蜷缩睡姿（Zzz 气泡此时才出现）。
    bool fullyAsleep() const noexcept;
    void drawZzz(ID2D1DeviceContext* target, float headX, float headY);
    // 编排姿态只在新版图集（含编排动作行）上生效。
    bool scriptedPose() const noexcept;
    bool speechPoseActive() const noexcept;
    const taskbar_detail::PetPoseState& activePose() const noexcept;
    void emitParticle(taskbar_detail::PetParticle kind, std::uint64_t nowMs);
    void drawParticles(ID2D1DeviceContext* target, float headX, float headY, float scale);
    std::uint32_t nextRandom();

    DockPetMode mode_ = DockPetMode::Hidden;
    Behavior behavior_ = Behavior::Stand;
    float laneLeft_ = 0.0f;
    float laneRight_ = 0.0f;
    float laneHeight_ = 48.0f;
    float spriteHeightLimit_ = 0.0f;
    float x_ = 0.0f;
    float seatX_ = 0.0f;
    int direction_ = 1;
    int frame_ = 0;
    bool movingToSeat_ = false;
    std::uint64_t lastTickMs_ = 0;
    std::uint64_t modeStartedMs_ = 0;
    std::uint64_t behaviorStartedMs_ = 0;
    std::uint64_t behaviorUntilMs_ = 0;
    std::uint64_t nextBlinkMs_ = 0;
    std::uint64_t blinkUntilMs_ = 0;
    std::uint32_t randomState_ = 0x6D2B79F5u;

    // 摇摆相位累加器（固定中速，见 kListeningSwayFrameMs）。
    float swayAccum_ = 0.0f;
    // 雀跃一跳的起点；0 表示当前没有跳跃。
    std::uint64_t hopStartMs_ = 0;
    bool lightTheme_ = false;

    // 动作帧（唱歌/跳舞/挥手/哈欠/睡姿/爱心眼）位于图集第 4~6 行；
    // 旧版图集没有这些行，ensureAtlas 按尺寸探测后置 actionsAvailable_。
    bool actionsAvailable_ = false;
    // Listening 下的随机插曲：唱歌或跳舞，冷却结束随机二选一。
    enum class Interlude {
        None,
        Singing,
        Dancing,
    };
    Interlude interlude_ = Interlude::None;
    std::uint64_t interludeUntilMs_ = 0;
    std::uint64_t nextInterludeMs_ = 0;
    // Hidden→Roaming 出现时的挥手问候起点；0 表示未在挥手。
    std::uint64_t waveStartMs_ = 0;
    // 听歌状态下的爱心眼闪现截止时刻（雀跃时触发）。
    std::uint64_t happyUntilMs_ = 0;

    // 编排动作行（图集右侧与第 8~10 行）随图集扩展才存在，ensureAtlas 按尺寸探测。
    bool choreographyAvailable_ = false;
    taskbar_detail::PetPoseState pose_;
    std::uint64_t poseStartedMs_ = 0;
    taskbar_detail::PetPoseState speechPose_;
    std::uint64_t speechStartedMs_ = 0;
    std::uint64_t speechUntilMs_ = 0;
    std::uint64_t nextAmbientMs_ = 0;
    bool actionActive_ = false;
    taskbar_detail::PetAction action_ = taskbar_detail::PetAction::Heart;
    taskbar_detail::PetParticle actionParticle_ = taskbar_detail::PetParticle::None;
    bool actionParticlePending_ = false;
    bool actionHopPending_ = false;
    std::uint64_t actionStartedMs_ = 0;
    struct Particle {
        taskbar_detail::PetParticle kind = taskbar_detail::PetParticle::None;
        std::uint64_t startMs = 0;
    };
    std::array<Particle, 3> particles_{};

    ID2D1Bitmap* atlas_ = nullptr;
    // 右向行走帧的水平镜像，用作左向行走帧（左向原帧的亮爪不前后交替，
    // 迈步感弱；镜像右向帧后两个方向步态一致）。ensureAtlas 时生成。
    ID2D1Bitmap* walkMirror_ = nullptr;
    bool atlasLoadAttempted_ = false;

    // Zzz 文本：DWrite 工厂与文字格式与设备无关，一直保留到析构；
    // 画刷是设备资源，随 discardDeviceResources 一起释放。
    IDWriteFactory* dwrite_ = nullptr;
    IDWriteTextFormat* zzzFormats_[3] = {nullptr, nullptr, nullptr};
    ID2D1SolidColorBrush* zzzBrush_ = nullptr;
    // 眼型叠加前遮住原有眼睛的脸部屏幕底色，随设备资源释放。
    ID2D1SolidColorBrush* faceBrush_ = nullptr;
};
