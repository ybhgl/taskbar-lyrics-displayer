#pragma once

#include <windows.h>
#include <d2d1.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dcomp.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <memory>
#include <cstdint>
#include <string>

struct CompositionSharedDevice;

// 硬件设备由驱动分配私有提交；软件光栅（WARP）把设备放在用户态，常驻内存更低，
// 代价是光栅化落到 CPU。两种后端共用同一套 D2D/DComp 绘制代码。
enum class RenderBackend { Hardware, Software };

namespace render_backend {
// 进程级偏好。切换递增代次，各窗口在下次 bind() 时丢弃旧设备链并按新后端重建。
// 后端与代次打包在同一个原子量中，current() 返回一致的快照。
struct Selection {
    RenderBackend backend = RenderBackend::Hardware;
    uint64_t generation = 0;
};
struct Diagnostics {
    RenderBackend preferredBackend = RenderBackend::Hardware;
    uint64_t backendGeneration = 0;
    unsigned liveSharedDevices = 0;
    uint64_t totalDevicesCreated = 0;
    uint64_t totalDeviceLost = 0;
    uint64_t totalCreateFailures = 0;
    uint64_t throttleCount = 0;
    HRESULT lastDeviceLostHr = S_OK;
    HRESULT lastCreateFailHr = S_OK;
    std::wstring adapterDescription;
    uint32_t adapterVendorId = 0;
    uint32_t adapterDeviceId = 0;
    uint64_t adapterDedicatedVideoMemoryMB = 0;
    std::wstring adapterDriverVersion;
};
void setPreferred(RenderBackend backend);
Selection current();
Diagnostics diagnostics();
} // namespace render_backend

// 窗口的 GPU 渲染与合成基础设施：D2D 画到 DXGI 组合交换链或合成表面，
// 由 DirectComposition 提交到 DWM，并管理合成图层、动画与设备资源。
class CompositionRenderer {
public:
    explicit CompositionRenderer(bool contentAboveChildren = true, bool surfaceStaging = false);
    ~CompositionRenderer();

    bool initialize();
    void setDrawingDeviceSource(CompositionRenderer* source);
    void setDpi(UINT dpi);

    // 设备上下文，作为 ID2D1RenderTarget 使用；调用前必须先 bind() 或 bindSurface()。
    ID2D1DeviceContext* renderTarget();
    ID2D1Factory* d2d() const;
    IDWriteFactory* dwrite() const;

    // 确保交换链/Visual 与窗口尺寸匹配并绑定后备缓冲（BeginDraw 前调用）。
    struct BindTimings {
        uint64_t factoriesMs = 0;
        uint64_t deviceMs = 0;
        uint64_t surfaceMs = 0;
    };
    // 已知目标显示器时直接传入，避免高频绘制时逐帧查询窗口位置。
    bool bind(HWND hwnd, int width, int height, BindTimings* timings = nullptr,
              HMONITOR monitor = nullptr);

    // 合成表面绘制：返回的上下文已开始绘制，初始变换包含表面分配偏移。
    // 与 bind()/present() 二选一；结束绘制后调用方更新视觉属性，再统一 commit()。
    bool bindSurface(HWND hwnd, int width, int height, BindTimings* timings = nullptr);
    // updateRect 非空时只重画表面中该像素区域，其余像素保留上次内容；绘制被裁剪到该区域。
    // 表面在本次绑定中被新建（尺寸变化或设备重建）时没有可保留的内容，返回 nullptr，
    // 调用方改为整面重画。
    // exactPixelOffset 为 true 时把 DPI 缩放放进变换矩阵、表面分配偏移按整像素平移，
    // 避免 DWM 图集分配偏移在帧间变化时 D2D 文字基线吸附产生 1px 抖动。
    ID2D1DeviceContext* beginSurfaceDraw(HWND hwnd, int width, int height,
                                         const RECT* updateRect = nullptr,
                                         bool exactPixelOffset = false);
    bool endSurfaceDraw(ID2D1DeviceContext* dc);

    // 每次成功创建窗口级设备链后递增；调用方据此重建设备相关的画刷、位图与图层。
    uint64_t deviceGeneration() const { return deviceGeneration_; }

    // 提交交换链并经 DComposition 上屏；设备丢失返回 false，调用方走 discard。
    bool present();

    // 用原生分层窗口的实时表面替换根内容，保留子控件绘制，由根视觉统一转场。
    bool setWindowContent(HWND source);

    // 隐藏后释放窗口表面和转场层，保留所属线程的设备及工厂供下次显示复用。
    // 合成树变更由调用方通过 commit() 随当前事务提交。
    void releaseWindowResources();

    // 完整释放设备链；健康合成设备的拥有者先提交撤层，下次 bind() 惰性重建。
    // 保留工厂；设备丢失时标记共享设备失效，不继续提交或复用旧设备。
    void discard();

    // 临时合成层支持两到四层，内容只在转场开始时绘制一次。
    // 位移和透明度由 DirectComposition 按刷新率执行，各层可指定不同尺寸。
    // cornerRadius 为物理像素；默认为 0，保留图层的矩形边界。
    bool ensureTransitionLayers(int width0, int height0, int width1, int height1,
                                     float cornerRadius = 0.0f);
    bool ensureTransitionLayers(int width0, int height0, int width1, int height1,
                                     int width2, int height2, float cornerRadius = 0.0f);
    bool ensureTransitionLayers(int width0, int height0, int width1, int height1,
                                     int width2, int height2, int width3, int height3,
                                     float cornerRadius = 0.0f);
    ID2D1DeviceContext* beginTransitionLayerDraw(int index);
    bool endTransitionLayerDraw(int index, ID2D1DeviceContext* dc);
    bool animateTransitionLayer(int index, float fromY, float toY, float fromOpacity,
                           float toOpacity, float durationSec);
    // 横向滑动转场：内容已画入层，只让合成器
    // 按刷新率做 X 位移和透明度过渡；层定位在 (0, baseY)。
    bool animateTransitionLayerX(int index, float fromX, float toX, float baseY,
                            float fromOpacity, float toOpacity, float durationSec,
                            float fixedClipRight = 0.0f);
    // 页面横向滑动转场的固定背景层。背景与内容层一起提交，避免转场期间
    // 重绘/提交根交换链。创建/复用时透明度为 0，由调用方在动画提交阶段
    // 调 showTransitionBackdrop() 转可见。
    bool ensureTransitionBackdrop(int width, int height, float offsetY,
                                        float cornerRadius = 0.0f);
    ID2D1DeviceContext* beginTransitionBackdropDraw();
    bool endTransitionBackdropDraw(ID2D1DeviceContext* dc);
    // 两段提交的第二阶段：背景层从挂载时的 0 透明度转为可见。
    bool showTransitionBackdrop();
    // 区域覆盖动画：层固定在 (offsetX, fromY→toY)，
    // 同时矩形裁剪底边和层透明度分别从起点动画到终点（像素，层内坐标）。
    bool animateTransitionLayerClipSlide(int index, float offsetX, float fromY, float toY,
                                    float clipFromBottom, float clipToBottom,
                                    float durationSec, float fromOpacity = 1.0f,
                                    float toOpacity = 1.0f);
    // 缩放入场：层定位在原点，以 (centerX, centerY) 物理像素为中心从 fromScale 放大到 1，
    // 同时从 fromOpacity 淡入；clipRight 大于 0 时固定层的右裁剪边。
    bool animateTransitionLayerScale(int index, float fromScale, float centerX, float centerY,
                                     float fromOpacity, float durationSec,
                                     float clipRight = 0.0f);
    void clearTransitionLayers();
    // 弹出式宿主的根视觉动画：只改变合成器位移和透明度，不触发布局。
    enum class RootAnimationCurve { SmoothStep, EaseOutQuadratic, EaseOutCubic };
    bool animateRoot(float fromX, float toX, float fromY, float toY,
                     float fromOpacity, float toOpacity, float durationSec,
                     RootAnimationCurve curve = RootAnimationCurve::SmoothStep);
    // 根视觉缩放入场：以 (centerX, centerY)（根视觉坐标，物理像素）为中心从 fromScale
    // 放大到 1，同时淡入；resetRoot() 撤除缩放。
    bool animateRootScale(float fromScale, float centerX, float centerY, float fromOpacity,
                          float durationSec);
    void resetRoot();
    // 直接设置根视觉透明度（取消其上的透明度动画），不改变位移。
    void setRootOpacity(float opacity);
    void setRootOffsetY(float offset);
    bool animateRootScroll(float from, float to, float velocity, float frequency);
    // 给窗口的根视觉设置物理像素圆角裁剪；未调用时根视觉保持矩形。
    bool setRootRoundedClip(float top, float bottom, float cornerRadius);
    // 根视觉的 3D 投影（物理像素，行向量约定）；nullptr 撤除。记录目标值，根效果组随窗口
    // 资源重建后自动重新应用，变更随下一次 present()/commit() 提交。
    bool setRootTransform3D(const D2D1_MATRIX_4X4_F* matrix);
    // 在圆角内容外增加独立阴影层；参数均为物理像素。
    // contentOffsetX/contentOffsetY 为内容区在窗口客户区内的原点，允许靠近任务栏的
    // 一侧收紧窗口边界而不影响其余方向的阴影余量；阴影和内容共用根动画，内容及其
    // 转场层仍受原圆角裁剪。
    bool setRootShadow(int padding, float top, float bottom, float cornerRadius, float opacity,
                       int contentOffsetX, int contentOffsetY);
    // 清空根内容与阴影层的合成表面并提交：卡片整页退出后、窗口改尺寸前调用，
    // 避免放大后的窗口在新内容挂载前露出上一页残留画面。下次绘制会重新挂载。
    bool clearRootContent();

    // 旧画面覆盖层：在绘制新一帧之前调用 captureOutgoingFrame() 保存当前上屏画面，
    // 新帧绘制完成后 animateOutgoingFrame() 把它作为最上层合成层盖在新内容上，
    // 由合成器按刷新率淡出、擦除或翻转。交换链模式读取最近一次 Present 的缓冲；
    // 合成表面模式直接接管旧表面，下一次绘制改用新表面。覆盖层的挂载与撤除
    // 都随调用方下一次 present()/commit() 提交。
    enum class OutgoingFrameEffect { Fade, WipeHorizontal, WipeVertical, Flip };
    struct OutgoingFrameAnimation {
        OutgoingFrameEffect effect = OutgoingFrameEffect::Fade;
        float durationSec = 0.0f;
        // Flip 专用（物理像素）：旧画面中该区域绕竖轴转出，入场层同位置转入，
        // 其余部分淡出；区域为空时按 Fade 处理。
        RECT flipRect{};
    };
    // keepFlipInCover：上一段封面翻转尚未收尾、最近上屏的根内容省略了封面时传 true，
    // 保留上一段的入场封面层叠在旧画面上，使旧画面完整。
    bool captureOutgoingFrame(bool keepFlipInCover = false);
    // Flip 入场层：与旧画面同尺寸的透明表面，调用方按窗口坐标（DIP）绘制转入的内容。
    ID2D1DeviceContext* beginOutgoingFlipInDraw();
    bool endOutgoingFlipInDraw(ID2D1DeviceContext* dc);
    bool animateOutgoingFrame(const OutgoingFrameAnimation& animation);
    void clearOutgoingFrame();

    bool commit();
    // 等待上一批 DComposition 命令被合成器处理完，用于交换链与覆盖层交接。
    void waitForCommitCompletion();

    // 释放全部资源。
    void releaseAll();

private:
    struct RootShadow {
        IDCompositionVisual* container = nullptr;
        IDCompositionVisual* visual = nullptr;
        IDCompositionSurface* surface = nullptr;
        int width = 0;
        int height = 0;
        int padding = 0;
        int contentOffsetX = 0;
        int contentOffsetY = 0;
        float top = 0.0f;
        float bottom = 0.0f;
        float radius = 0.0f;
        float opacity = 0.0f;
    };

    IDCompositionVisual* animatedRoot() const {
        return rootShadow_.container ? rootShadow_.container : visual_;
    }

    struct TransitionLayer {
        IDCompositionVisual* visual = nullptr;
        IDCompositionSurface* surface = nullptr;
        IDCompositionEffectGroup* opacity = nullptr;
        IDCompositionRectangleClip* clip = nullptr;
        int width = 0;
        int height = 0;
    };

    struct OutgoingFrame {
        Microsoft::WRL::ComPtr<IDCompositionSurface> surface;
        Microsoft::WRL::ComPtr<IDCompositionSurface> flipInSurface;
        // 叠在旧画面之上的上一段入场封面（见 captureOutgoingFrame 的 keepFlipInCover）。
        Microsoft::WRL::ComPtr<IDCompositionSurface> coverPatch;
        Microsoft::WRL::ComPtr<IDCompositionVisual> container;
        Microsoft::WRL::ComPtr<IDCompositionVisual> flipOut;
        Microsoft::WRL::ComPtr<IDCompositionVisual> flipIn;
        int width = 0;
        int height = 0;
    };

    bool createFactories();
    bool createDevice();
    void syncTextRendering(HMONITOR monitor);
    void prepareSurfaceContext(ID2D1DeviceContext* dc) const;
    bool ensureSwapchain(HWND hwnd, int width, int height);
    void releaseBackBuffer();
    void releaseTransitionLayers();
    bool addSmoothStep(IDCompositionAnimation* animation, double begin, double end, float from,
                       float to);
    HRESULT createFlipVisual(IDCompositionSurface* content, const RECT* clipRect,
                             const D2D1_RECT_F& pivot, float fromAngle, float toAngle,
                             bool visibleFirstHalf, double duration,
                             Microsoft::WRL::ComPtr<IDCompositionVisual>& out);
    bool applyRootTransform3D();

    ID2D1Factory1* d2d1_ = nullptr;
    IDWriteFactory* dwrite_ = nullptr;
    ID3D11Device* d3d_ = nullptr;
    IDXGIDevice* dxgiDevice_ = nullptr;
    // sharedDevice_ 持有 D3D11/DXGI 设备；窗口级 D2D 和合成资源仍由本实例独立管理。
    std::shared_ptr<CompositionSharedDevice> sharedDevice_;
    uint64_t deviceGeneration_ = 0;
    ID2D1Device* d2dDevice_ = nullptr;
    ID2D1DeviceContext* dc_ = nullptr;
    HMONITOR textMonitor_ = nullptr;
    IDXGISwapChain1* swapchain_ = nullptr;
    IDCompositionSurface* surface_ = nullptr;
    IDCompositionDevice* dcomp_ = nullptr;
    IDCompositionTarget* target_ = nullptr;
    IDCompositionVisual* visual_ = nullptr;
    IDCompositionRectangleClip* rootClip_ = nullptr;
    IDCompositionEffectGroup* rootOpacity_ = nullptr;
    RootShadow rootShadow_;
    D2D1_MATRIX_4X4_F rootTransform3D_{};
    bool rootTransform3DSet_ = false;
    TransitionLayer transitionBackdrop_;
    TransitionLayer transitionLayers_[4];
    OutgoingFrame outgoing_;
    // 交换链自创建或改尺寸后至少成功 Present 过一次，最近上屏的缓冲才有完整内容。
    bool framePresented_ = false;
    ID2D1Bitmap1* backBmp_ = nullptr;
    // 固定原点离屏暂存位图（仅 surfaceStaging_ 启用且整面绘制时使用），
    // 避免 IDCompositionSurface::BeginDraw 每帧跳变的图集偏移直接进入文字和特效变换。
    ID2D1Bitmap1* surfaceStagingBmp_ = nullptr;
    int surfaceStagingWidth_ = 0;
    int surfaceStagingHeight_ = 0;
    UINT surfaceStagingDpi_ = 0;
    bool surfaceStaging_ = false;
    bool surfaceDrawStaged_ = false;
    HWND hwnd_ = nullptr;
    int width_ = 0;
    int height_ = 0;
    bool surfaceClipPushed_ = false;
    UINT dpi_ = 96;
    bool contentAboveChildren_ = true;
    CompositionRenderer* drawingDeviceSource_ = nullptr;
};
