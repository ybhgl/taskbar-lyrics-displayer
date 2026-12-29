#include "graphics/composition_renderer.h"
#include "graphics/text_rendering.h"

#include "diagnostics/self_healing.h"
#include "logging/runtime_logger.h"
#include "logging/ui_timing.h"

#include <dxgi1_3.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <memory>
#include <mutex>
#include <utility>

namespace {
std::atomic<uint64_t> nextSharedDeviceId{0};
std::atomic<unsigned> liveSharedDeviceWrappers{0};
// 进程级后端偏好与代次：最低位为后端，其余位为代次，保证读取时二者一致。
constexpr uint64_t kBackendBit = 1;
std::atomic<uint64_t> backendState{static_cast<uint64_t>(RenderBackend::Hardware)};

struct RenderDiagState {
    std::mutex mutex;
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

RenderDiagState& renderDiagState() {
    static RenderDiagState state;
    return state;
}

void recordAdapterInfo(IDXGIDevice* dxgiDevice) {
    if (!dxgiDevice)
        return;
    IDXGIAdapter* adapter = nullptr;
    if (FAILED(dxgiDevice->GetAdapter(&adapter)) || !adapter)
        return;
    IDXGIAdapter1* adapter1 = nullptr;
    DXGI_ADAPTER_DESC1 desc{};
    bool hasDesc = false;
    if (SUCCEEDED(adapter->QueryInterface(__uuidof(IDXGIAdapter1),
                                          reinterpret_cast<void**>(&adapter1))) &&
        adapter1) {
        hasDesc = SUCCEEDED(adapter1->GetDesc1(&desc));
        adapter1->Release();
    }
    LARGE_INTEGER umdVersion{};
    std::wstring driverText;
    if (SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umdVersion))) {
        const uint64_t v = static_cast<uint64_t>(umdVersion.QuadPart);
        wchar_t buf[64]{};
        swprintf_s(buf, L"%u.%u.%u.%u", static_cast<unsigned>((v >> 48) & 0xFFFFu),
                   static_cast<unsigned>((v >> 32) & 0xFFFFu),
                   static_cast<unsigned>((v >> 16) & 0xFFFFu),
                   static_cast<unsigned>(v & 0xFFFFu));
        driverText = buf;
    }
    adapter->Release();
    if (!hasDesc)
        return;
    auto& state = renderDiagState();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.adapterDescription = desc.Description;
    state.adapterVendorId = desc.VendorId;
    state.adapterDeviceId = desc.DeviceId;
    state.adapterDedicatedVideoMemoryMB =
        static_cast<uint64_t>(desc.DedicatedVideoMemory) / (1024ull * 1024ull);
    state.adapterDriverVersion = std::move(driverText);
}

std::string formatHrHex(HRESULT hr) {
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned>(hr));
    return buf;
}
} // namespace

namespace render_backend {
void setPreferred(RenderBackend backend) {
    const uint64_t wanted = static_cast<uint64_t>(backend);
    uint64_t state = backendState.load(std::memory_order_relaxed);
    while ((state & kBackendBit) != wanted &&
           !backendState.compare_exchange_weak(state, (((state >> 1) + 1) << 1) | wanted,
                                               std::memory_order_relaxed)) {
    }
}

Selection current() {
    const uint64_t state = backendState.load(std::memory_order_relaxed);
    return {static_cast<RenderBackend>(state & kBackendBit), state >> 1};
}

Diagnostics diagnostics() {
    const Selection sel = current();
    Diagnostics out;
    out.preferredBackend = sel.backend;
    out.backendGeneration = sel.generation;
    out.liveSharedDevices = liveSharedDeviceWrappers.load(std::memory_order_relaxed);
    auto& state = renderDiagState();
    std::lock_guard<std::mutex> lock(state.mutex);
    out.totalDevicesCreated = state.totalDevicesCreated;
    out.totalDeviceLost = state.totalDeviceLost;
    out.totalCreateFailures = state.totalCreateFailures;
    out.throttleCount = state.throttleCount;
    out.lastDeviceLostHr = state.lastDeviceLostHr;
    out.lastCreateFailHr = state.lastCreateFailHr;
    out.adapterDescription = state.adapterDescription;
    out.adapterVendorId = state.adapterVendorId;
    out.adapterDeviceId = state.adapterDeviceId;
    out.adapterDedicatedVideoMemoryMB = state.adapterDedicatedVideoMemoryMB;
    out.adapterDriverVersion = state.adapterDriverVersion;
    return out;
}
} // namespace render_backend

struct CompositionSharedDevice {
    uint64_t id = 0;
    // 建出该设备的后端与代次，窗口据此判断是否换代。
    RenderBackend backend = RenderBackend::Hardware;
    uint64_t backendGeneration = 0;
    ID3D11Device* d3d = nullptr;
    IDXGIDevice* dxgi = nullptr;
    std::atomic<bool> invalid{false};
    std::shared_ptr<std::atomic_bool> releasedNormally;

    ~CompositionSharedDevice() {
        const HRESULT removed = d3d ? d3d->GetDeviceRemovedReason() : S_OK;
        const bool healthy = d3d && !invalid && SUCCEEDED(removed);
        // 只有最后一个共享持有者退出后才清空即时上下文；不能在某个窗口
        // 单独隐藏或重建时清理，否则会影响同线程其他 D2D 绘制器。
        if (healthy) {
            ID3D11DeviceContext* immediate = nullptr;
            d3d->GetImmediateContext(&immediate);
            if (immediate) {
                immediate->ClearState();
                immediate->Flush();
                immediate->Release();
            }
        }
        if (dxgi)
            dxgi->Release();
        ULONG d3dReferences = 0;
        if (d3d)
            d3dReferences = d3d->Release();
        if (releasedNormally && healthy)
            releasedNormally->store(true, std::memory_order_relaxed);
        if (id != 0) {
            const unsigned remaining =
                liveSharedDeviceWrappers.fetch_sub(1, std::memory_order_relaxed) - 1;
            if (!healthy) {
                auto& state = renderDiagState();
                {
                    std::lock_guard<std::mutex> lock(state.mutex);
                    ++state.totalDeviceLost;
                    if (FAILED(removed))
                        state.lastDeviceLostHr = removed;
                }
                diagnostics::self_healing::record(
                    diagnostics::HealingCategory::D3dDeviceLost,
                    diagnostics::HealingOutcome::Recovered, "device_retired_unhealthy",
                    "backend=" +
                        std::string(backend == RenderBackend::Software ? "software" : "hardware") +
                        " removed=" + formatHrHex(removed));
            }
            // wrappers 只统计本程序共享持有者；Release 的返回值仅用于诊断，
            // 不把它当作驱动资源或工作线程已经同步销毁的保证。
            runtime_log::writef(
                L"[dcomp] shared device retired id=%llu thread=%lu wrappers=%u "
                L"healthy=%d removed=0x%08X d3d-release-refs=%lu",
                static_cast<unsigned long long>(id), GetCurrentThreadId(), remaining,
                healthy ? 1 : 0, static_cast<unsigned>(removed), d3dReferences);
        }
    }
};

namespace {

// 设备重建（设备丢失或创建失败后再次尝试）的最小间隔。远程接入/虚拟屏切换、
// 驱动重置等场景可能反复移除设备，不限频会让每帧都重建整套 D3D 设备并刷日志；
// 期间渲染帧直接跳过，恢复后最晚延迟一个间隔重建。首次创建不受限。
constexpr auto kDeviceRecreateInterval = std::chrono::seconds(2);

std::shared_ptr<CompositionSharedDevice> acquireSharedDevice() {
    // 单线程 D2D 工厂只能在各自 UI 线程内共享底层 D3D 设备。
    // 即时上下文的逐调用保护不能隔离不同工厂之间的完整绘制事务。
    static thread_local std::weak_ptr<CompositionSharedDevice> weak;
    static thread_local std::chrono::steady_clock::time_point lastAttempt;
    static thread_local uint64_t lastAttemptGeneration = 0;
    static thread_local bool attempted = false;
    static thread_local bool throttleLogged = false;
    // 设备正常回收后再次打开窗口不属于故障重试，不能被两秒限频挡住。
    static thread_local auto releasedNormally = std::make_shared<std::atomic_bool>(false);

    const render_backend::Selection wanted = render_backend::current();
    if (auto shared = weak.lock(); shared && !shared->invalid) {
        if (shared->backend == wanted.backend && shared->backendGeneration == wanted.generation)
            return shared;
        // 同线程其他渲染器可能仍持有旧设备，不等 weak 过期，直接按新后端建设备替换。
    }

    const auto now = std::chrono::steady_clock::now();
    if (releasedNormally->exchange(false, std::memory_order_relaxed))
        attempted = false;
    // 后端切换后的首次创建不属于故障重试，不受两秒节流限制；同一代次内的重试仍节流。
    if (attempted && lastAttemptGeneration == wanted.generation &&
        now - lastAttempt < kDeviceRecreateInterval) {
        if (!throttleLogged) {
            throttleLogged = true;
            {
                auto& state = renderDiagState();
                std::lock_guard<std::mutex> lock(state.mutex);
                ++state.throttleCount;
            }
            diagnostics::self_healing::record(
                diagnostics::HealingCategory::D3dDeviceLost,
                diagnostics::HealingOutcome::Degraded, "recreate_throttled",
                "retry_after=" + std::to_string(kDeviceRecreateInterval.count()) + "s");
            runtime_log::writef(L"[dcomp] device recreate throttled, retry after %ds",
                                static_cast<int>(kDeviceRecreateInterval.count()));
        }
        return nullptr;
    }
    attempted = true;
    lastAttempt = now;
    lastAttemptGeneration = wanted.generation;
    throttleLogged = false;

    auto shared = std::make_shared<CompositionSharedDevice>();
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
                                        D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    shared->backend = wanted.backend;
    shared->backendGeneration = wanted.generation;
    const D3D_DRIVER_TYPE driverType = shared->backend == RenderBackend::Software
                                           ? D3D_DRIVER_TYPE_WARP
                                           : D3D_DRIVER_TYPE_HARDWARE;
    HRESULT hr = D3D11CreateDevice(nullptr, driverType, nullptr,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                                   static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
                                   &shared->d3d, nullptr, nullptr);
    if (SUCCEEDED(hr))
        hr = shared->d3d->QueryInterface(&shared->dxgi);
    if (FAILED(hr)) {
        {
            auto& state = renderDiagState();
            std::lock_guard<std::mutex> lock(state.mutex);
            ++state.totalCreateFailures;
            state.lastCreateFailHr = hr;
        }
        diagnostics::self_healing::record(
            diagnostics::HealingCategory::D3dDeviceLost,
            diagnostics::HealingOutcome::Failed, "device_create_failed",
            "backend=" +
                std::string(driverType == D3D_DRIVER_TYPE_WARP ? "software" : "hardware") +
                " hr=" + formatHrHex(hr));
        runtime_log::writef(L"[dcomp] shared device create failed backend=%s hr=0x%08X",
                            driverType == D3D_DRIVER_TYPE_WARP ? L"software" : L"hardware",
                            static_cast<unsigned>(hr));
        return nullptr;
    }

    weak = shared;
    shared->releasedNormally = releasedNormally;
    shared->id = nextSharedDeviceId.fetch_add(1, std::memory_order_relaxed) + 1;
    const unsigned live = liveSharedDeviceWrappers.fetch_add(1, std::memory_order_relaxed) + 1;
    {
        auto& state = renderDiagState();
        std::lock_guard<std::mutex> lock(state.mutex);
        ++state.totalDevicesCreated;
    }
    recordAdapterInfo(shared->dxgi);
    runtime_log::writef(L"[dcomp] thread device created thread=%lu id=%llu backend=%s wrappers=%u",
                        GetCurrentThreadId(), static_cast<unsigned long long>(shared->id),
                        shared->backend == RenderBackend::Software ? L"software" : L"hardware", live);
    return shared;
}

bool isDeviceLost(HRESULT hr) {
    return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET ||
           hr == DXGI_ERROR_DRIVER_INTERNAL_ERROR;
}

HRESULT configureRectangleClip(IDCompositionRectangleClip* clip, float left, float top,
                               float right, float bottom, float cornerRadius) {
    if (!clip || right <= left || bottom <= top)
        return E_INVALIDARG;

    float radius = std::max(0.0f, cornerRadius);
    radius = std::min(radius, std::min(right - left, bottom - top) * 0.5f);
    HRESULT hr = clip->SetLeft(left);
    if (SUCCEEDED(hr))
        hr = clip->SetTop(top);
    if (SUCCEEDED(hr))
        hr = clip->SetRight(right);
    if (SUCCEEDED(hr))
        hr = clip->SetBottom(bottom);
    if (SUCCEEDED(hr))
        hr = clip->SetTopLeftRadiusX(radius);
    if (SUCCEEDED(hr))
        hr = clip->SetTopLeftRadiusY(radius);
    if (SUCCEEDED(hr))
        hr = clip->SetTopRightRadiusX(radius);
    if (SUCCEEDED(hr))
        hr = clip->SetTopRightRadiusY(radius);
    if (SUCCEEDED(hr))
        hr = clip->SetBottomLeftRadiusX(radius);
    if (SUCCEEDED(hr))
        hr = clip->SetBottomLeftRadiusY(radius);
    if (SUCCEEDED(hr))
        hr = clip->SetBottomRightRadiusX(radius);
    if (SUCCEEDED(hr))
        hr = clip->SetBottomRightRadiusY(radius);
    return hr;
}

// 从 0 时刻开始的单段 ease-out cubic，与 animateRoot 的 EaseOutCubic 曲线一致。
HRESULT addEaseOutCubic(IDCompositionAnimation* animation, double duration, float from,
                        float to) {
    const double delta = static_cast<double>(to) - from;
    HRESULT hr = animation->AddCubic(0.0, from, static_cast<float>(3.0 * delta / duration),
                                     static_cast<float>(-3.0 * delta / (duration * duration)),
                                     static_cast<float>(delta / (duration * duration * duration)));
    if (SUCCEEDED(hr))
        hr = animation->End(duration, to);
    return hr;
}

} // namespace

CompositionRenderer::CompositionRenderer(bool contentAboveChildren, bool surfaceStaging)
    : contentAboveChildren_(contentAboveChildren), surfaceStaging_(surfaceStaging) {}

CompositionRenderer::~CompositionRenderer() {
    releaseAll();
}

bool CompositionRenderer::initialize() {
    return createFactories();
}

void CompositionRenderer::setDrawingDeviceSource(CompositionRenderer* source) {
    releaseAll();
    drawingDeviceSource_ = source;
}

void CompositionRenderer::setDpi(UINT dpi) {
    dpi_ = dpi;
    if (dc_)
        dc_->SetDpi(static_cast<float>(dpi), static_cast<float>(dpi));
}

ID2D1DeviceContext* CompositionRenderer::renderTarget() {
    return dc_;
}

ID2D1Factory* CompositionRenderer::d2d() const {
    return d2d1_;
}

IDWriteFactory* CompositionRenderer::dwrite() const {
    return dwrite_;
}

bool CompositionRenderer::createFactories() {
    if (drawingDeviceSource_) {
        if (!drawingDeviceSource_->createFactories())
            return false;
        if (d2d1_ != drawingDeviceSource_->d2d1_) {
            if (d2d1_)
                d2d1_->Release();
            d2d1_ = drawingDeviceSource_->d2d1_;
            d2d1_->AddRef();
        }
    }
    if (!d2d1_) {
        D2D1_FACTORY_OPTIONS opts{};
        HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                                       __uuidof(ID2D1Factory1), &opts,
                                       reinterpret_cast<void**>(&d2d1_));
        if (FAILED(hr))
            return false;
    }
    if (!dwrite_) {
        HRESULT hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                         reinterpret_cast<IUnknown**>(&dwrite_));
        if (FAILED(hr))
            return false;
    }
    return true;
}

bool CompositionRenderer::createDevice() {
    // 后端切换后设备链整体换代。旧设备在这里释放，下一帧按新后端重建。
    const render_backend::Selection selection = render_backend::current();
    const bool backendMatches = sharedDevice_ && sharedDevice_->backend == selection.backend &&
                                sharedDevice_->backendGeneration == selection.generation;
    if (dc_ && sharedDevice_ && !sharedDevice_->invalid && backendMatches &&
        (!drawingDeviceSource_ || (d2dDevice_ == drawingDeviceSource_->d2dDevice_ &&
                                   dcomp_ == drawingDeviceSource_->dcomp_)))
        return true;
    if (dc_)
        discard();
    if (!d2d1_)
        return false;

    if (drawingDeviceSource_) {
        if (!drawingDeviceSource_->createDevice())
            return false;
        sharedDevice_ = drawingDeviceSource_->sharedDevice_;
    } else {
        sharedDevice_ = acquireSharedDevice();
    }
    if (!sharedDevice_)
        return false;

    // 共享设备只由 sharedDevice_ 持有；以下两个指针仅供现有绘制代码访问。
    d3d_ = sharedDevice_->d3d;
    dxgiDevice_ = sharedDevice_->dxgi;

    // 嵌入的滚动层复用父设备的绘图资源；每个窗口仍使用独立上下文。
    HRESULT hr = S_OK;
    if (drawingDeviceSource_) {
        d2dDevice_ = drawingDeviceSource_->d2dDevice_;
        d2dDevice_->AddRef();
    } else {
        hr = d2d1_->CreateDevice(dxgiDevice_, &d2dDevice_);
    }
    if (SUCCEEDED(hr))
        hr = d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc_);
    if (SUCCEEDED(hr))
        dc_->SetDpi(static_cast<float>(dpi_), static_cast<float>(dpi_));
    if (SUCCEEDED(hr)) {
        if (drawingDeviceSource_) {
            // 同一弹窗的滚动层与转场层共用提交事务，保证可见性同步交接。
            dcomp_ = drawingDeviceSource_->dcomp_;
            dcomp_->AddRef();
        } else {
            hr = DCompositionCreateDevice2(d2dDevice_, __uuidof(IDCompositionDevice),
                                           reinterpret_cast<void**>(&dcomp_));
        }
    }
    if (FAILED(hr)) {
        discard();
        return false;
    }
    ++deviceGeneration_;
    return true;
}

bool CompositionRenderer::ensureSwapchain(HWND hwnd, int width, int height) {
    if (surface_)
        releaseWindowResources();
    const auto fail = [this, hwnd, width, height](const wchar_t* stage, HRESULT hr) {
        const HRESULT removed = d3d_ ? d3d_->GetDeviceRemovedReason() : S_OK;
        runtime_log::writef(
            L"[dcomp] swapchain bind failed stage=%s hr=0x%08X removed=0x%08X "
            L"(hwnd=%p %dx%d thread=%lu)",
            stage, static_cast<unsigned>(hr), static_cast<unsigned>(removed),
            hwnd, width, height, GetCurrentThreadId());
        // 初始化也是事务：任何一步失败都不能留下半套交换链供下一帧复用。
        discard();
        return false;
    };
    if (swapchain_ && (width != width_ || height != height_)) {
        releaseBackBuffer();
        HRESULT hr = swapchain_->ResizeBuffers(0, static_cast<UINT>(width),
                                               static_cast<UINT>(height), DXGI_FORMAT_UNKNOWN, 0);
        if (FAILED(hr))
            return fail(L"ResizeBuffers", hr);
        width_ = width;
        height_ = height;
        framePresented_ = false;
    }
    if (swapchain_ && hwnd != hwnd_) {
        // 窗口重建（Explorer 重启后 createWindow）：DComp 目标绑在原 HWND 上，必须重建
        releaseWindowResources();
    }
    if (!swapchain_) {
        IDXGIFactory2* factory = nullptr;
        HRESULT hr = CreateDXGIFactory1(__uuidof(IDXGIFactory2),
                                        reinterpret_cast<void**>(&factory));
        if (FAILED(hr))
            return fail(L"CreateDXGIFactory1", hr);

        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = static_cast<UINT>(width);
        desc.Height = static_cast<UINT>(height);
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc = {1, 0};
        // 切歌覆盖层需要把最近上屏的缓冲作为位图读取，因此缓冲同时允许着色器输入。
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT | DXGI_USAGE_SHADER_INPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        desc.Scaling = DXGI_SCALING_STRETCH;
        hr = factory->CreateSwapChainForComposition(dxgiDevice_, &desc, nullptr, &swapchain_);
        factory->Release();
        if (FAILED(hr))
            return fail(L"CreateSwapChainForComposition", hr);

        const wchar_t* stage = L"CreateTargetForHwnd";
        hr = dcomp_->CreateTargetForHwnd(hwnd, contentAboveChildren_ ? TRUE : FALSE, &target_);
        if (SUCCEEDED(hr)) {
            stage = L"CreateVisual";
            hr = dcomp_->CreateVisual(&visual_);
        }
        if (SUCCEEDED(hr)) {
            stage = L"SetContent";
            hr = visual_->SetContent(swapchain_);
        }
        if (SUCCEEDED(hr)) {
            stage = L"CreateEffectGroup";
            hr = dcomp_->CreateEffectGroup(&rootOpacity_);
        }
        if (SUCCEEDED(hr)) {
            stage = L"SetOpacity";
            hr = rootOpacity_->SetOpacity(1.0f);
        }
        if (SUCCEEDED(hr)) {
            stage = L"SetEffect";
            hr = visual_->SetEffect(rootOpacity_);
        }
        if (SUCCEEDED(hr)) {
            stage = L"SetRoot";
            hr = target_->SetRoot(visual_);
        }
        if (SUCCEEDED(hr)) {
            stage = L"Commit";
            hr = dcomp_->Commit();
        }
        if (FAILED(hr))
            return fail(stage, hr);
        hwnd_ = hwnd;
        width_ = width;
        height_ = height;
        framePresented_ = false;
        applyRootTransform3D();
    }
    if (!backBmp_) {
        IDXGISurface* surface = nullptr;
        HRESULT hr = swapchain_->GetBuffer(0, __uuidof(IDXGISurface),
                                           reinterpret_cast<void**>(&surface));
        if (FAILED(hr))
            return fail(L"GetBuffer", hr);
        auto props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            static_cast<float>(dpi_), static_cast<float>(dpi_));
        hr = dc_->CreateBitmapFromDxgiSurface(surface, &props, &backBmp_);
        surface->Release();
        if (FAILED(hr))
            return fail(L"CreateBitmapFromDxgiSurface", hr);
        dc_->SetTarget(backBmp_);
    }
    return true;
}

void CompositionRenderer::releaseBackBuffer() {
    if (dc_)
        dc_->SetTarget(nullptr);
    if (backBmp_) {
        backBmp_->Release();
        backBmp_ = nullptr;
    }
}

void CompositionRenderer::syncTextRendering(HMONITOR monitor) {
    if (monitor == textMonitor_)
        return;
    graphics::configureTextRendering(dc_, dwrite_, monitor);
    textMonitor_ = monitor;
}

void CompositionRenderer::prepareSurfaceContext(ID2D1DeviceContext* dc) const {
    dc->SetUnitMode(D2D1_UNIT_MODE_DIPS);
    dc->SetDpi(static_cast<float>(dpi_), static_cast<float>(dpi_));
    graphics::inheritTextRendering(dc_, dc);
}

bool CompositionRenderer::bind(HWND hwnd, int width, int height, BindTimings* timings,
                               HMONITOR monitor) {
    const auto started = timings ? runtime_log::uiTimeMs() : 0;
    if (timings)
        *timings = {};
    if (!createFactories()) {
        runtime_log::writef(L"[dcomp] factory create failed");
        return false;
    }
    const auto factoriesReady = timings ? runtime_log::uiTimeMs() : 0;
    // 设备创建失败/重建节流由 acquireSharedDevice 按节流节奏记录日志，
    // 这里不能逐帧写，否则设备恢复前的等待期每帧都会刷一条。
    if (!createDevice())
        return false;
    const auto deviceReady = timings ? runtime_log::uiTimeMs() : 0;
    if (!ensureSwapchain(hwnd, width, height)) {
        return false;
    }
    syncTextRendering(monitor ? monitor : MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST));
    if (timings) {
        timings->factoriesMs = factoriesReady - started;
        timings->deviceMs = deviceReady - factoriesReady;
        timings->surfaceMs = runtime_log::uiTimeMs() - deviceReady;
    }
    return true;
}

bool CompositionRenderer::bindSurface(HWND hwnd, int width, int height, BindTimings* timings) {
    const auto started = timings ? runtime_log::uiTimeMs() : 0;
    if (timings)
        *timings = {};
    if (!hwnd || width <= 0 || height <= 0 || !createFactories())
        return false;
    const auto factoriesReady = timings ? runtime_log::uiTimeMs() : 0;
    if (!createDevice())
        return false;
    const auto deviceReady = timings ? runtime_log::uiTimeMs() : 0;
    if (swapchain_ || (hwnd_ && hwnd_ != hwnd))
        releaseWindowResources();

    const auto fail = [this](HRESULT hr) {
        runtime_log::writef(L"[dcomp] surface draw failed: 0x%08X", static_cast<unsigned>(hr));
        discard();
        return false;
    };
    if (!target_) {
        HRESULT hr = dcomp_->CreateTargetForHwnd(hwnd, contentAboveChildren_ ? TRUE : FALSE,
                                                &target_);
        if (SUCCEEDED(hr))
            hr = dcomp_->CreateVisual(&visual_);
        if (SUCCEEDED(hr))
            hr = dcomp_->CreateEffectGroup(&rootOpacity_);
        if (SUCCEEDED(hr))
            hr = rootOpacity_->SetOpacity(1.0f);
        if (SUCCEEDED(hr))
            hr = visual_->SetEffect(rootOpacity_);
        if (SUCCEEDED(hr))
            hr = target_->SetRoot(visual_);
        if (FAILED(hr))
            return fail(hr);
        hwnd_ = hwnd;
        applyRootTransform3D();
    }
    if (!surface_ || width_ != width || height_ != height) {
        IDCompositionSurface* replacement = nullptr;
        const HRESULT hr = dcomp_->CreateSurface(static_cast<UINT>(width),
            static_cast<UINT>(height), DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_ALPHA_MODE_PREMULTIPLIED, &replacement);
        if (FAILED(hr))
            return fail(hr);
        // 根视觉继续持有旧表面；新表面画好后才挂载，并与偏移一起提交。
        if (surface_)
            surface_->Release();
        surface_ = replacement;
        width_ = width;
        height_ = height;
    }
    syncTextRendering(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST));
    if (timings) {
        timings->factoriesMs = factoriesReady - started;
        timings->deviceMs = deviceReady - factoriesReady;
        timings->surfaceMs = runtime_log::uiTimeMs() - deviceReady;
    }
    return true;
}

ID2D1DeviceContext* CompositionRenderer::beginSurfaceDraw(HWND hwnd, int width, int height,
                                                          const RECT* updateRect,
                                                          bool exactPixelOffset) {
    const IDCompositionSurface* previous = surface_;
    if (!bindSurface(hwnd, width, height))
        return nullptr;
    RECT update{0, 0, width, height};
    if (updateRect) {
        if (surface_ != previous)
            return nullptr;
        update = {std::clamp<LONG>(updateRect->left, 0, width),
                  std::clamp<LONG>(updateRect->top, 0, height),
                  std::clamp<LONG>(updateRect->right, 0, width),
                  std::clamp<LONG>(updateRect->bottom, 0, height)};
        if (update.right <= update.left || update.bottom <= update.top)
            return nullptr;
    }
    if (surfaceStaging_ && !updateRect) {
        if (!dc_)
            return nullptr;
        if (!surfaceStagingBmp_ || surfaceStagingWidth_ != width ||
            surfaceStagingHeight_ != height || surfaceStagingDpi_ != dpi_) {
            dc_->SetTarget(nullptr);
            if (surfaceStagingBmp_) {
                surfaceStagingBmp_->Release();
                surfaceStagingBmp_ = nullptr;
            }
            surfaceStagingWidth_ = 0;
            surfaceStagingHeight_ = 0;
            surfaceStagingDpi_ = 0;
            const auto props = D2D1::BitmapProperties1(
                D2D1_BITMAP_OPTIONS_TARGET,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                static_cast<float>(dpi_), static_cast<float>(dpi_));
            const HRESULT bmpHr = dc_->CreateBitmap(
                D2D1::SizeU(static_cast<UINT>(width), static_cast<UINT>(height)), nullptr, 0,
                &props, &surfaceStagingBmp_);
            if (FAILED(bmpHr) || !surfaceStagingBmp_) {
                runtime_log::writef(L"[dcomp] surface staging bitmap create failed: 0x%08X",
                                    static_cast<unsigned>(bmpHr));
                discard();
                return nullptr;
            }
            surfaceStagingWidth_ = width;
            surfaceStagingHeight_ = height;
            surfaceStagingDpi_ = dpi_;
        }
        dc_->SetTarget(surfaceStagingBmp_);
        dc_->SetUnitMode(D2D1_UNIT_MODE_DIPS);
        dc_->SetDpi(static_cast<float>(dpi_), static_cast<float>(dpi_));
        dc_->BeginDraw();
        dc_->SetTransform(D2D1::Matrix3x2F::Identity());
        dc_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
        surfaceClipPushed_ = false;
        surfaceDrawStaged_ = true;
        return dc_;
    }
    POINT offset{};
    ID2D1DeviceContext* dc = nullptr;
    const HRESULT hr = surface_->BeginDraw(updateRect ? &update : nullptr,
                                          __uuidof(ID2D1DeviceContext),
                                          reinterpret_cast<void**>(&dc), &offset);
    if (FAILED(hr)) {
        if (dc)
            dc->Release();
        runtime_log::writef(L"[dcomp] surface BeginDraw failed: 0x%08X", static_cast<unsigned>(hr));
        discard();
        return nullptr;
    }
    const float scale = static_cast<float>(dpi_) / 96.0f;
    prepareSurfaceContext(dc);
    // 偏移对应更新区域左上角；平移后调用方仍按整面表面坐标绘制。
    if (exactPixelOffset) {
        // DWM 图集分配偏移会在相邻帧间变化（实测 1px 与 521px 交替）；按 DIP 平移再让
        // D2D 乘 DPI 时，两套绝对坐标下文字基线吸附可能差 1px 导致文字上下弹动。
        // 把 DPI 缩放放进矩阵，让整像素偏移直接进入平移项。
        dc->SetDpi(96.0f, 96.0f);
        dc->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale) *
                         D2D1::Matrix3x2F::Translation(
                             static_cast<float>(offset.x - update.left),
                             static_cast<float>(offset.y - update.top)));
    } else {
        dc->SetTransform(D2D1::Matrix3x2F::Translation((offset.x - update.left) / scale,
                                                       (offset.y - update.top) / scale));
    }
    surfaceClipPushed_ = false;
    surfaceDrawStaged_ = false;
    if (updateRect) {
        dc->PushAxisAlignedClip(D2D1::RectF(update.left / scale, update.top / scale,
                                            update.right / scale, update.bottom / scale),
                                D2D1_ANTIALIAS_MODE_ALIASED);
        surfaceClipPushed_ = true;
    }
    dc->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    return dc;
}

bool CompositionRenderer::endSurfaceDraw(ID2D1DeviceContext* dc) {
    if (!dc)
        return false;
    if (std::exchange(surfaceDrawStaged_, false)) {
        const HRESULT drawHr = dc->EndDraw();
        dc->SetTarget(nullptr);
        if (FAILED(drawHr) || !surface_ || !surfaceStagingBmp_) {
            discard();
            return false;
        }
        POINT offset{};
        ID2D1DeviceContext* surfaceDc = nullptr;
        const HRESULT beginHr = surface_->BeginDraw(
            nullptr, __uuidof(ID2D1DeviceContext), reinterpret_cast<void**>(&surfaceDc), &offset);
        if (FAILED(beginHr) || !surfaceDc) {
            if (surfaceDc)
                surfaceDc->Release();
            runtime_log::writef(L"[dcomp] surface staging BeginDraw failed: 0x%08X",
                                static_cast<unsigned>(beginHr));
            discard();
            return false;
        }
        surfaceDc->SetUnitMode(D2D1_UNIT_MODE_PIXELS);
        surfaceDc->SetTransform(D2D1::Matrix3x2F::Identity());
        surfaceDc->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
        const D2D1_RECT_F dest = D2D1::RectF(
            static_cast<float>(offset.x), static_cast<float>(offset.y),
            static_cast<float>(offset.x + width_), static_cast<float>(offset.y + height_));
        surfaceDc->DrawBitmap(surfaceStagingBmp_, &dest, 1.0f,
                              D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        // 还原单位模式，避免 DirectComposition 内部复用上下文时影响其他表面绘制。
        surfaceDc->SetUnitMode(D2D1_UNIT_MODE_DIPS);
        const HRESULT endHr = surface_->EndDraw();
        surfaceDc->Release();
        if (FAILED(endHr)) {
            discard();
            return false;
        }
        return visual_ && SUCCEEDED(visual_->SetContent(surface_));
    }
    if (std::exchange(surfaceClipPushed_, false))
        dc->PopAxisAlignedClip();
    const HRESULT hr = surface_ ? surface_->EndDraw() : E_UNEXPECTED;
    dc->Release();
    if (FAILED(hr)) {
        discard();
        return false;
    }
    return visual_ && SUCCEEDED(visual_->SetContent(surface_));
}

bool CompositionRenderer::setWindowContent(HWND source) {
    if (!dcomp_ || !visual_ || !source)
        return false;
    IUnknown* content = nullptr;
    HRESULT hr = dcomp_->CreateSurfaceFromHwnd(source, &content);
    if (SUCCEEDED(hr))
        hr = visual_->SetContent(content);
    if (content)
        content->Release();
    return SUCCEEDED(hr);
}

bool CompositionRenderer::present() {
    if (!swapchain_)
        return false;
    releaseBackBuffer(); // Present 前解绑后备缓冲
    HRESULT hr = swapchain_->Present(0, 0);
    if (FAILED(hr)) {
        if (sharedDevice_ && isDeviceLost(hr)) {
            sharedDevice_->invalid = true;
            runtime_log::writef(
                L"[dcomp] device lost on Present: 0x%08X, marked invalid, rebuild on next frame",
                static_cast<unsigned>(hr));
        } else {
            runtime_log::writef(L"[dcomp] Present failed: 0x%08X", static_cast<unsigned>(hr));
        }
        return false;
    }
    framePresented_ = true;
    if (dcomp_)
        dcomp_->Commit();
    return true;
}

void CompositionRenderer::releaseTransitionLayers() {
    auto releaseLayer = [&](TransitionLayer& layer) {
        if (visual_ && layer.visual)
            visual_->RemoveVisual(layer.visual);
        if (layer.visual) {
            layer.visual->SetContent(nullptr);
            layer.visual->SetEffect(nullptr);
            layer.visual->SetClip(nullptr);
            layer.visual->Release();
            layer.visual = nullptr;
        }
        if (layer.opacity) {
            layer.opacity->Release();
            layer.opacity = nullptr;
        }
        if (layer.clip) {
            layer.clip->Release();
            layer.clip = nullptr;
        }
        if (layer.surface) {
            layer.surface->Release();
            layer.surface = nullptr;
        }
        layer.width = 0;
        layer.height = 0;
    };

    releaseLayer(transitionBackdrop_);
    for (auto& layer : transitionLayers_) {
        releaseLayer(layer);
    }
}

bool CompositionRenderer::ensureTransitionLayers(int width0, int height0, int width1,
                                                 int height1, float cornerRadius) {
    return ensureTransitionLayers(width0, height0, width1, height1, 0, 0, 0, 0,
                                       cornerRadius);
}

bool CompositionRenderer::ensureTransitionLayers(int width0, int height0, int width1,
                                                 int height1, int width2, int height2,
                                                 float cornerRadius) {
    return ensureTransitionLayers(width0, height0, width1, height1, width2, height2,
                                       0, 0, cornerRadius);
}

bool CompositionRenderer::ensureTransitionLayers(int width0, int height0, int width1,
                                                 int height1, int width2, int height2,
                                                 int width3, int height3, float cornerRadius) {
    if (!dcomp_ || !visual_ || width0 <= 0 || height0 <= 0 || width1 <= 0 || height1 <= 0)
        return false;

    const auto validOptionalLayer = [](int width, int height) {
        return (width == 0 && height == 0) || (width > 0 && height > 0);
    };
    if (!validOptionalLayer(width2, height2) || !validOptionalLayer(width3, height3))
        return false;
    const bool hasThirdLayer = width2 > 0 && height2 > 0;
    const bool hasFourthLayer = width3 > 0 && height3 > 0;
    if (hasFourthLayer && !hasThirdLayer)
        return false;

    const int widths[4] = {width0, width1, width2, width3};
    const int heights[4] = {height0, height1, height2, height3};
    const int layerCount = hasFourthLayer ? 4 : hasThirdLayer ? 3 : 2;
    bool reusable = true;
    for (int i = 0; i < 4; ++i) {
        if (i < layerCount) {
            reusable = reusable && transitionLayers_[i].surface &&
                       transitionLayers_[i].width == widths[i] &&
                       transitionLayers_[i].height == heights[i];
        } else {
            reusable = reusable && !transitionLayers_[i].surface;
        }
    }
    if (reusable) {
        // 复用已有层：裁剪、位移和透明度可能被上一次动画改过，统一恢复到
        // 挂载初始状态，避免新一轮转场首帧继承旧动画的终点。
        for (int i = 0; i < layerCount; ++i) {
            auto& layer = transitionLayers_[i];
            if (FAILED(configureRectangleClip(layer.clip, 0.0f, 0.0f,
                                              static_cast<float>(widths[i]),
                                              static_cast<float>(heights[i]), cornerRadius)))
                return false;
            if (FAILED(layer.visual->SetOffsetX(0.0f)) ||
                FAILED(layer.visual->SetOffsetY(0.0f)) ||
                FAILED(layer.visual->SetTransform(D2D1::Matrix3x2F::Identity())) ||
                FAILED(layer.opacity->SetOpacity(0.0f)))
                return false;
        }
        return true;
    }

    releaseTransitionLayers();
    for (int i = 0; i < layerCount; ++i) {
        auto& layer = transitionLayers_[i];
        HRESULT hr = dcomp_->CreateVisual(&layer.visual);
        if (SUCCEEDED(hr))
            hr = dcomp_->CreateSurface(static_cast<UINT>(widths[i]),
                                       static_cast<UINT>(heights[i]),
                                       DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED,
                                       &layer.surface);
        if (SUCCEEDED(hr))
            hr = dcomp_->CreateEffectGroup(&layer.opacity);
        if (SUCCEEDED(hr))
            hr = layer.opacity->SetOpacity(0.0f);
        if (SUCCEEDED(hr))
            hr = dcomp_->CreateRectangleClip(&layer.clip);
        if (SUCCEEDED(hr))
            hr = configureRectangleClip(layer.clip, 0.0f, 0.0f,
                                        static_cast<float>(widths[i]),
                                        static_cast<float>(heights[i]), cornerRadius);
        if (SUCCEEDED(hr))
            hr = layer.visual->SetClip(layer.clip);
        if (SUCCEEDED(hr))
            hr = layer.visual->SetContent(layer.surface);
        if (SUCCEEDED(hr))
            hr = layer.visual->SetEffect(layer.opacity);
        if (SUCCEEDED(hr))
            hr = layer.visual->SetOffsetX(0.0f);
        if (SUCCEEDED(hr))
            hr = layer.visual->SetOffsetY(0.0f);
        if (SUCCEEDED(hr))
            hr = visual_->AddVisual(layer.visual, TRUE, nullptr);
        if (FAILED(hr)) {
            releaseTransitionLayers();
            return false;
        }
        layer.width = widths[i];
        layer.height = heights[i];
    }
    return true;
}

bool CompositionRenderer::ensureTransitionBackdrop(int width, int height, float offsetY,
                                                   float cornerRadius) {
    if (!dcomp_ || !visual_ || !transitionLayers_[0].visual || !transitionLayers_[1].visual ||
        width <= 0 || height <= 0)
        return false;

    if (transitionBackdrop_.surface && transitionBackdrop_.visual &&
        transitionBackdrop_.opacity && transitionBackdrop_.width == width &&
        transitionBackdrop_.height == height && transitionBackdrop_.clip) {
        return SUCCEEDED(transitionBackdrop_.visual->SetOffsetX(0.0f)) &&
               SUCCEEDED(transitionBackdrop_.visual->SetOffsetY(offsetY)) &&
               SUCCEEDED(transitionBackdrop_.opacity->SetOpacity(0.0f)) &&
               SUCCEEDED(configureRectangleClip(transitionBackdrop_.clip, 0.0f, 0.0f,
                                                static_cast<float>(width),
                                                static_cast<float>(height), cornerRadius));
    }

    auto releaseBackdrop = [&]() {
        if (visual_ && transitionBackdrop_.visual)
            visual_->RemoveVisual(transitionBackdrop_.visual);
        if (transitionBackdrop_.visual) {
            transitionBackdrop_.visual->SetContent(nullptr);
            transitionBackdrop_.visual->SetEffect(nullptr);
            transitionBackdrop_.visual->SetClip(nullptr);
            transitionBackdrop_.visual->Release();
            transitionBackdrop_.visual = nullptr;
        }
        if (transitionBackdrop_.clip) {
            transitionBackdrop_.clip->Release();
            transitionBackdrop_.clip = nullptr;
        }
        if (transitionBackdrop_.opacity) {
            transitionBackdrop_.opacity->Release();
            transitionBackdrop_.opacity = nullptr;
        }
        if (transitionBackdrop_.surface) {
            transitionBackdrop_.surface->Release();
            transitionBackdrop_.surface = nullptr;
        }
        transitionBackdrop_.width = 0;
        transitionBackdrop_.height = 0;
    };

    releaseBackdrop();
    HRESULT hr = dcomp_->CreateVisual(&transitionBackdrop_.visual);
    if (SUCCEEDED(hr))
        hr = dcomp_->CreateSurface(static_cast<UINT>(width), static_cast<UINT>(height),
                                   DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED,
                                   &transitionBackdrop_.surface);
    if (SUCCEEDED(hr))
        hr = dcomp_->CreateRectangleClip(&transitionBackdrop_.clip);
    if (SUCCEEDED(hr))
        hr = configureRectangleClip(transitionBackdrop_.clip, 0.0f, 0.0f,
                                    static_cast<float>(width), static_cast<float>(height),
                                    cornerRadius);
    // 透明度初始为 0：挂载提交阶段背景层不可见，待动画提交阶段再转可见，
    // 避免新表面首帧在合成器里显示空白底色（与内容层的两段提交一致）。
    if (SUCCEEDED(hr))
        hr = dcomp_->CreateEffectGroup(&transitionBackdrop_.opacity);
    if (SUCCEEDED(hr))
        hr = transitionBackdrop_.opacity->SetOpacity(0.0f);
    if (SUCCEEDED(hr))
        hr = transitionBackdrop_.visual->SetContent(transitionBackdrop_.surface);
    if (SUCCEEDED(hr))
        hr = transitionBackdrop_.visual->SetEffect(transitionBackdrop_.opacity);
    if (SUCCEEDED(hr))
        hr = transitionBackdrop_.visual->SetClip(transitionBackdrop_.clip);
    if (SUCCEEDED(hr))
        hr = transitionBackdrop_.visual->SetOffsetX(0.0f);
    if (SUCCEEDED(hr))
        hr = transitionBackdrop_.visual->SetOffsetY(offsetY);
    // 内容层以 AddVisual(TRUE, nullptr) 逐个插到所有兄弟层的最底部，因此当前
    // 活动内容层中索引最高的一层才是 z 序最底的一层。固定背景必须以它为参考
    // 插到它后面（insertAbove=FALSE），才能只覆盖根交换链、而不盖住转场内容；
    // 以顶部内容层为参考会把背景压在部分内容之上，收尾时就会出现内容弹出。
    if (SUCCEEDED(hr)) {
        IDCompositionVisual* bottomContent = transitionLayers_[3].visual
                                                  ? transitionLayers_[3].visual
                                                  : transitionLayers_[1].visual;
        hr = visual_->AddVisual(transitionBackdrop_.visual, FALSE, bottomContent);
    }
    if (FAILED(hr)) {
        releaseBackdrop();
        return false;
    }
    transitionBackdrop_.width = width;
    transitionBackdrop_.height = height;
    return true;
}

bool CompositionRenderer::showTransitionBackdrop() {
    if (!transitionBackdrop_.opacity)
        return false;
    return SUCCEEDED(transitionBackdrop_.opacity->SetOpacity(1.0f));
}

ID2D1DeviceContext* CompositionRenderer::beginTransitionBackdropDraw() {
    if (!transitionBackdrop_.surface)
        return nullptr;
    POINT offset{};
    ID2D1DeviceContext* dc = nullptr;
    HRESULT hr = transitionBackdrop_.surface->BeginDraw(
        nullptr, __uuidof(ID2D1DeviceContext), reinterpret_cast<void**>(&dc), &offset);
    if (FAILED(hr) || !dc) {
        if (dc)
            dc->Release();
        return nullptr;
    }
    const float dipX = static_cast<float>(offset.x) * 96.0f / static_cast<float>(dpi_);
    const float dipY = static_cast<float>(offset.y) * 96.0f / static_cast<float>(dpi_);
    prepareSurfaceContext(dc);
    dc->SetTransform(D2D1::Matrix3x2F::Translation(dipX, dipY));
    dc->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    return dc;
}

bool CompositionRenderer::endTransitionBackdropDraw(ID2D1DeviceContext* dc) {
    if (!transitionBackdrop_.surface || !dc)
        return false;
    HRESULT hr = transitionBackdrop_.surface->EndDraw();
    dc->Release();
    return SUCCEEDED(hr);
}

ID2D1DeviceContext* CompositionRenderer::beginTransitionLayerDraw(int index) {
    if (index < 0 || index >= 4 || !transitionLayers_[index].surface)
        return nullptr;
    POINT offset{};
    ID2D1DeviceContext* dc = nullptr;
    HRESULT hr = transitionLayers_[index].surface->BeginDraw(
        nullptr, __uuidof(ID2D1DeviceContext), reinterpret_cast<void**>(&dc), &offset);
    if (FAILED(hr) || !dc) {
        if (dc)
            dc->Release();
        return nullptr;
    }
    const float dipX = static_cast<float>(offset.x) * 96.0f / static_cast<float>(dpi_);
    const float dipY = static_cast<float>(offset.y) * 96.0f / static_cast<float>(dpi_);
    prepareSurfaceContext(dc);
    dc->SetTransform(D2D1::Matrix3x2F::Translation(dipX, dipY));
    dc->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    return dc;
}

bool CompositionRenderer::endTransitionLayerDraw(int index, ID2D1DeviceContext* dc) {
    if (index < 0 || index >= 4 || !transitionLayers_[index].surface || !dc)
        return false;
    HRESULT hr = transitionLayers_[index].surface->EndDraw();
    dc->Release();
    return SUCCEEDED(hr);
}

bool CompositionRenderer::addSmoothStep(IDCompositionAnimation* animation, double begin, double end,
                                  float from, float to) {
    if (!animation || end <= begin)
        return false;
    if (from == to)
        return SUCCEEDED(animation->AddCubic(begin, from, 0.0f, 0.0f, 0.0f));

    const double a = begin;
    const double d = end - begin;
    const double delta = static_cast<double>(to) - from;
    const double cubic = -2.0 * delta / (d * d * d);
    const double quadratic = delta * (3.0 / (d * d) + 6.0 * a / (d * d * d));
    const double linear = delta * (-6.0 * a / (d * d) - 6.0 * a * a / (d * d * d));
    const double constant =
        static_cast<double>(from) + delta * (3.0 * a * a / (d * d) + 2.0 * a * a * a / (d * d * d));
    return SUCCEEDED(animation->AddCubic(begin, static_cast<float>(constant),
                                         static_cast<float>(linear), static_cast<float>(quadratic),
                                         static_cast<float>(cubic)));
}

bool CompositionRenderer::animateTransitionLayer(int index, float fromY, float toY, float fromOpacity,
                                      float toOpacity, float durationSec) {
    if (index < 0 || index >= 4 || !dcomp_ || !transitionLayers_[index].visual ||
        !transitionLayers_[index].opacity || durationSec <= 0.0f)
        return false;

    const double duration = static_cast<double>(durationSec);
    IDCompositionAnimation* offsetAnim = nullptr;
    IDCompositionAnimation* opacityAnim = nullptr;
    HRESULT hr = dcomp_->CreateAnimation(&offsetAnim);
    if (SUCCEEDED(hr))
        hr = dcomp_->CreateAnimation(&opacityAnim);
    if (SUCCEEDED(hr))
        hr = addSmoothStep(offsetAnim, 0.0, duration, fromY, toY) ? S_OK : E_FAIL;
    if (SUCCEEDED(hr))
        hr = offsetAnim->End(duration, toY);
    if (SUCCEEDED(hr)) {
        if (fromOpacity > toOpacity) {
            if (!addSmoothStep(opacityAnim, 0.0, duration * 0.08, fromOpacity, fromOpacity) ||
                !addSmoothStep(opacityAnim, duration * 0.08, duration * 0.90, fromOpacity,
                               toOpacity))
                hr = E_FAIL;
        } else if (fromOpacity < toOpacity) {
            if (!addSmoothStep(opacityAnim, 0.0, duration * 0.14, fromOpacity, fromOpacity) ||
                !addSmoothStep(opacityAnim, duration * 0.14, duration, fromOpacity, toOpacity))
                hr = E_FAIL;
        } else if (!addSmoothStep(opacityAnim, 0.0, duration, fromOpacity, toOpacity)) {
            hr = E_FAIL;
        }
    }
    if (SUCCEEDED(hr))
        hr = opacityAnim->End(duration, toOpacity);
    if (SUCCEEDED(hr))
        hr = transitionLayers_[index].visual->SetOffsetX(0.0f);
    if (SUCCEEDED(hr))
        hr = transitionLayers_[index].visual->SetOffsetY(offsetAnim);
    if (SUCCEEDED(hr))
        hr = transitionLayers_[index].opacity->SetOpacity(opacityAnim);

    if (offsetAnim)
        offsetAnim->Release();
    if (opacityAnim)
        opacityAnim->Release();
    return SUCCEEDED(hr);
}

void CompositionRenderer::clearTransitionLayers() {
    releaseTransitionLayers();
}

bool CompositionRenderer::animateTransitionLayerScale(int index, float fromScale, float centerX,
                                                      float centerY, float fromOpacity,
                                                      float durationSec, float clipRight) {
    if (index < 0 || index >= 4 || !dcomp_ || !transitionLayers_[index].visual ||
        !transitionLayers_[index].opacity || !transitionLayers_[index].clip || durationSec <= 0.0f)
        return false;

    auto& layer = transitionLayers_[index];
    const double duration = static_cast<double>(durationSec);
    Microsoft::WRL::ComPtr<IDCompositionScaleTransform> transform;
    Microsoft::WRL::ComPtr<IDCompositionAnimation> scaleAnim;
    Microsoft::WRL::ComPtr<IDCompositionAnimation> opacityAnim;
    HRESULT hr = dcomp_->CreateScaleTransform(&transform);
    if (SUCCEEDED(hr))
        hr = dcomp_->CreateAnimation(&scaleAnim);
    if (SUCCEEDED(hr))
        hr = dcomp_->CreateAnimation(&opacityAnim);
    if (SUCCEEDED(hr))
        hr = addEaseOutCubic(scaleAnim.Get(), duration, fromScale, 1.0f);
    if (SUCCEEDED(hr))
        hr = addEaseOutCubic(opacityAnim.Get(), duration, fromOpacity, 1.0f);
    if (SUCCEEDED(hr))
        hr = transform->SetCenterX(centerX);
    if (SUCCEEDED(hr))
        hr = transform->SetCenterY(centerY);
    if (SUCCEEDED(hr))
        hr = transform->SetScaleX(scaleAnim.Get());
    if (SUCCEEDED(hr))
        hr = transform->SetScaleY(scaleAnim.Get());
    if (SUCCEEDED(hr))
        hr = layer.visual->SetOffsetX(0.0f);
    if (SUCCEEDED(hr))
        hr = layer.visual->SetOffsetY(0.0f);
    if (SUCCEEDED(hr) && clipRight > 0.0f)
        hr = layer.clip->SetRight(clipRight);
    if (SUCCEEDED(hr))
        hr = layer.visual->SetTransform(transform.Get());
    if (SUCCEEDED(hr))
        hr = layer.opacity->SetOpacity(opacityAnim.Get());
    return SUCCEEDED(hr);
}

bool CompositionRenderer::animateTransitionLayerX(int index, float fromX, float toX, float baseY,
                                       float fromOpacity, float toOpacity,
                                       float durationSec, float fixedClipRight) {
    if (index < 0 || index >= 4 || !dcomp_ || !transitionLayers_[index].visual ||
        !transitionLayers_[index].opacity || durationSec <= 0.0f)
        return false;

    const double duration = static_cast<double>(durationSec);
    IDCompositionAnimation* offsetAnim = nullptr;
    IDCompositionAnimation* opacityAnim = nullptr;
    IDCompositionAnimation* clipRightAnim = nullptr;
    HRESULT hr = dcomp_->CreateAnimation(&offsetAnim);
    if (SUCCEEDED(hr))
        hr = dcomp_->CreateAnimation(&opacityAnim);
    if (SUCCEEDED(hr))
        hr = addSmoothStep(offsetAnim, 0.0, duration, fromX, toX) ? S_OK : E_FAIL;
    if (SUCCEEDED(hr))
        hr = offsetAnim->End(duration, toX);
    if (SUCCEEDED(hr))
        hr = addSmoothStep(opacityAnim, 0.0, duration, fromOpacity, toOpacity)
                     ? S_OK
                     : E_FAIL;
    if (SUCCEEDED(hr))
        hr = opacityAnim->End(duration, toOpacity);
    if (SUCCEEDED(hr))
        hr = transitionLayers_[index].visual->SetOffsetX(offsetAnim);
    if (SUCCEEDED(hr))
        hr = transitionLayers_[index].visual->SetOffsetY(baseY);
    if (SUCCEEDED(hr))
        hr = transitionLayers_[index].opacity->SetOpacity(opacityAnim);

    if (SUCCEEDED(hr) && fixedClipRight > 0.0f) {
        hr = dcomp_->CreateAnimation(&clipRightAnim);
        if (SUCCEEDED(hr))
            hr = addSmoothStep(clipRightAnim, 0.0, duration,
                               fixedClipRight - fromX, fixedClipRight - toX) ? S_OK : E_FAIL;
        if (SUCCEEDED(hr))
            hr = clipRightAnim->End(duration, fixedClipRight - toX);
        if (SUCCEEDED(hr))
            hr = transitionLayers_[index].clip->SetRight(clipRightAnim);
    }

    if (offsetAnim)
        offsetAnim->Release();
    if (opacityAnim)
        opacityAnim->Release();
    if (clipRightAnim)
        clipRightAnim->Release();
    return SUCCEEDED(hr);
}

bool CompositionRenderer::animateTransitionLayerClipSlide(int index, float offsetX, float fromY,
                                               float toY, float clipFromBottom,
                                               float clipToBottom, float durationSec,
                                               float fromOpacity, float toOpacity) {
    if (index < 0 || index >= 4 || !dcomp_ || !transitionLayers_[index].visual ||
        !transitionLayers_[index].opacity || !transitionLayers_[index].clip || durationSec <= 0.0f)
        return false;

    auto& layer = transitionLayers_[index];
    const double duration = static_cast<double>(durationSec);
    IDCompositionAnimation* opacityAnim = nullptr;
    // 显式写入动画起点。尤其是收起时，层通常刚从隐藏的挂载状态进入动画，
    // 不能依赖上一批合成命令的基础透明度，否则 tab 可能在首帧短暂闪现。
    HRESULT hr = layer.opacity->SetOpacity(fromOpacity);
    if (SUCCEEDED(hr))
        hr = layer.visual->SetOffsetX(offsetX);
    if (fromY == toY) {
        if (SUCCEEDED(hr))
            hr = layer.visual->SetOffsetY(toY);
    } else {
        IDCompositionAnimation* offsetAnim = nullptr;
        if (SUCCEEDED(hr))
            hr = dcomp_->CreateAnimation(&offsetAnim);
        if (SUCCEEDED(hr))
            hr = addSmoothStep(offsetAnim, 0.0, duration, fromY, toY) ? S_OK : E_FAIL;
        if (SUCCEEDED(hr))
            hr = offsetAnim->End(duration, toY);
        if (SUCCEEDED(hr))
            hr = layer.visual->SetOffsetY(offsetAnim);
        if (offsetAnim)
            offsetAnim->Release();
    }
    if (SUCCEEDED(hr))
        hr = layer.clip->SetLeft(0.0f);
    if (SUCCEEDED(hr))
        hr = layer.clip->SetTop(0.0f);
    if (SUCCEEDED(hr))
        hr = layer.clip->SetRight(static_cast<float>(layer.width));
    if (clipFromBottom == clipToBottom) {
        if (SUCCEEDED(hr))
            hr = layer.clip->SetBottom(clipToBottom);
    } else {
        IDCompositionAnimation* clipAnim = nullptr;
        if (SUCCEEDED(hr))
            hr = dcomp_->CreateAnimation(&clipAnim);
        if (SUCCEEDED(hr))
            hr = addSmoothStep(clipAnim, 0.0, duration, clipFromBottom, clipToBottom)
                     ? S_OK
                     : E_FAIL;
        if (SUCCEEDED(hr))
            hr = clipAnim->End(duration, clipToBottom);
        if (SUCCEEDED(hr))
            hr = layer.clip->SetBottom(clipAnim);
        if (clipAnim)
            clipAnim->Release();
    }
    if (SUCCEEDED(hr)) {
        if (fromOpacity == toOpacity) {
            hr = layer.opacity->SetOpacity(toOpacity);
        } else {
            hr = dcomp_->CreateAnimation(&opacityAnim);
            if (SUCCEEDED(hr)) {
                // 展开和收起使用同一条透明度曲线，并与位移、裁剪贯穿相同的
                // 动画时长。这样内容不会在展开时延迟出现，也不会在收起时提前消失，
                // 视觉上的淡入淡出速度保持一致。
                if (!addSmoothStep(opacityAnim, 0.0, duration, fromOpacity, toOpacity))
                    hr = E_FAIL;
            }
            if (SUCCEEDED(hr))
                hr = opacityAnim->End(duration, toOpacity);
            if (SUCCEEDED(hr))
                hr = layer.opacity->SetOpacity(opacityAnim);
        }
    }
    if (opacityAnim)
        opacityAnim->Release();
    return SUCCEEDED(hr);
}

bool CompositionRenderer::animateRoot(float fromX, float toX, float fromY, float toY,
                                float fromOpacity, float toOpacity, float durationSec,
                                RootAnimationCurve curve) {
    if (!dcomp_ || !visual_ || !rootOpacity_ || durationSec <= 0.0f)
        return false;

    const double duration = static_cast<double>(durationSec);
    auto addSegment = [&](IDCompositionAnimation* animation, float from, float to) {
        if (curve == RootAnimationCurve::SmoothStep)
            return addSmoothStep(animation, 0.0, duration, from, to);
        const double delta = static_cast<double>(to) - from;
        const bool cubic = curve == RootAnimationCurve::EaseOutCubic;
        return SUCCEEDED(animation->AddCubic(
            0.0, from, static_cast<float>((cubic ? 3.0 : 2.0) * delta / duration),
            static_cast<float>(-(cubic ? 3.0 : 1.0) * delta / (duration * duration)),
            cubic ? static_cast<float>(delta / (duration * duration * duration)) : 0.0f));
    };
    IDCompositionAnimation* xAnim = nullptr;
    IDCompositionAnimation* yAnim = nullptr;
    IDCompositionAnimation* opacityAnim = nullptr;
    HRESULT hr = dcomp_->CreateAnimation(&xAnim);
    if (SUCCEEDED(hr))
        hr = dcomp_->CreateAnimation(&yAnim);
    if (SUCCEEDED(hr))
        hr = dcomp_->CreateAnimation(&opacityAnim);
    if (SUCCEEDED(hr))
        hr = addSegment(xAnim, fromX, toX) ? S_OK : E_FAIL;
    if (SUCCEEDED(hr))
        hr = addSegment(yAnim, fromY, toY) ? S_OK : E_FAIL;
    if (SUCCEEDED(hr))
        hr = addSegment(opacityAnim, fromOpacity, toOpacity) ? S_OK : E_FAIL;
    if (SUCCEEDED(hr))
        hr = xAnim->End(duration, toX);
    if (SUCCEEDED(hr))
        hr = yAnim->End(duration, toY);
    if (SUCCEEDED(hr))
        hr = opacityAnim->End(duration, toOpacity);
    if (SUCCEEDED(hr))
        hr = animatedRoot()->SetOffsetX(xAnim);
    if (SUCCEEDED(hr))
        hr = animatedRoot()->SetOffsetY(yAnim);
    if (SUCCEEDED(hr))
        hr = rootOpacity_->SetOpacity(opacityAnim);

    if (xAnim)
        xAnim->Release();
    if (yAnim)
        yAnim->Release();
    if (opacityAnim)
        opacityAnim->Release();
    return SUCCEEDED(hr);
}

bool CompositionRenderer::clearRootContent() {
    if (!dcomp_ || !visual_)
        return false;
    visual_->SetContent(nullptr);
    if (rootShadow_.visual)
        rootShadow_.visual->SetContent(nullptr);
    return SUCCEEDED(dcomp_->Commit());
}

void CompositionRenderer::resetRoot() {
    if (!visual_)
        return;
    animatedRoot()->SetOffsetX(0.0f);
    animatedRoot()->SetOffsetY(0.0f);
    animatedRoot()->SetTransform(D2D1::Matrix3x2F::Identity());
    if (rootOpacity_)
        rootOpacity_->SetOpacity(1.0f);
}

bool CompositionRenderer::animateRootScale(float fromScale, float centerX, float centerY,
                                           float fromOpacity, float durationSec) {
    if (!dcomp_ || !visual_ || !rootOpacity_ || durationSec <= 0.0f)
        return false;

    const double duration = static_cast<double>(durationSec);
    Microsoft::WRL::ComPtr<IDCompositionScaleTransform> transform;
    Microsoft::WRL::ComPtr<IDCompositionAnimation> scaleAnim;
    Microsoft::WRL::ComPtr<IDCompositionAnimation> opacityAnim;
    HRESULT hr = dcomp_->CreateScaleTransform(&transform);
    if (SUCCEEDED(hr))
        hr = dcomp_->CreateAnimation(&scaleAnim);
    if (SUCCEEDED(hr))
        hr = dcomp_->CreateAnimation(&opacityAnim);
    if (SUCCEEDED(hr))
        hr = addEaseOutCubic(scaleAnim.Get(), duration, fromScale, 1.0f);
    if (SUCCEEDED(hr))
        hr = addEaseOutCubic(opacityAnim.Get(), duration, fromOpacity, 1.0f);
    if (SUCCEEDED(hr))
        hr = transform->SetCenterX(centerX);
    if (SUCCEEDED(hr))
        hr = transform->SetCenterY(centerY);
    if (SUCCEEDED(hr))
        hr = transform->SetScaleX(scaleAnim.Get());
    if (SUCCEEDED(hr))
        hr = transform->SetScaleY(scaleAnim.Get());
    if (SUCCEEDED(hr))
        hr = animatedRoot()->SetTransform(transform.Get());
    if (SUCCEEDED(hr))
        hr = rootOpacity_->SetOpacity(opacityAnim.Get());
    return SUCCEEDED(hr);
}

void CompositionRenderer::setRootOpacity(float opacity) {
    if (rootOpacity_)
        rootOpacity_->SetOpacity(std::clamp(opacity, 0.0f, 1.0f));
}

void CompositionRenderer::setRootOffsetY(float offset) {
    if (visual_)
        animatedRoot()->SetOffsetY(offset);
}

bool CompositionRenderer::animateRootScroll(float from, float to, float velocity, float frequency) {
    if (!dcomp_ || !visual_ || frequency <= 0.0f)
        return false;
    IDCompositionAnimation* animation = nullptr;
    HRESULT hr = dcomp_->CreateAnimation(&animation);
    if (FAILED(hr))
        return false;
    constexpr int segmentCount = 32;
    const double duration = std::clamp(12.0 / static_cast<double>(frequency), 0.5, 1.2);
    const double step = duration / segmentCount;
    const double displacement = static_cast<double>(from) - to;
    const double coefficient = velocity + frequency * displacement;
    const auto positionAt = [&](double time) {
        return to + (displacement + coefficient * time) * std::exp(-frequency * time);
    };
    const auto velocityAt = [&](double time) {
        return (velocity - frequency * coefficient * time) * std::exp(-frequency * time);
    };
    for (int segment = 0; segment < segmentCount && SUCCEEDED(hr); ++segment) {
        const double begin = segment * step;
        const double start = positionAt(begin);
        const double end = positionAt(begin + step);
        const double startVelocity = velocityAt(begin);
        const double endVelocity = velocityAt(begin + step);
        const double quadratic =
            (3.0 * (end - start) / step - 2.0 * startVelocity - endVelocity) / step;
        const double cubic =
            (2.0 * (start - end) / step + startVelocity + endVelocity) / (step * step);
        hr = animation->AddCubic(begin, static_cast<float>(start),
                                 static_cast<float>(startVelocity), static_cast<float>(quadratic),
                                 static_cast<float>(cubic));
    }
    if (SUCCEEDED(hr))
        hr = animation->End(duration, to);
    if (SUCCEEDED(hr))
        hr = animatedRoot()->SetOffsetY(animation);
    animation->Release();
    return SUCCEEDED(hr);
}

bool CompositionRenderer::commit() {
    return dcomp_ && SUCCEEDED(dcomp_->Commit());
}

bool CompositionRenderer::captureOutgoingFrame(bool keepFlipInCover) {
    Microsoft::WRL::ComPtr<IDCompositionSurface> coverPatch;
    if (keepFlipInCover)
        coverPatch = outgoing_.flipInSurface;
    clearOutgoingFrame();
    if (!dcomp_ || !visual_ || width_ <= 0 || height_ <= 0)
        return false;
    if (!swapchain_) {
        // 合成表面模式：根视觉在新表面提交前仍显示旧表面，覆盖层直接接管它，
        // 下一次 bindSurface() 因 surface_ 为空而创建新表面。
        if (!surface_)
            return false;
        outgoing_.surface.Attach(surface_);
        surface_ = nullptr;
        outgoing_.coverPatch = coverPatch;
        outgoing_.width = width_;
        outgoing_.height = height_;
        return true;
    }
    if (!framePresented_ || !dc_)
        return false;

    // 顺序翻转交换链每次 Present 后轮转缓冲，最近上屏的一张位于最后一个索引，只读。
    DXGI_SWAP_CHAIN_DESC1 desc{};
    HRESULT hr = swapchain_->GetDesc1(&desc);
    if (SUCCEEDED(hr) && desc.BufferCount < 2)
        hr = E_UNEXPECTED;
    Microsoft::WRL::ComPtr<IDXGISurface> presented;
    if (SUCCEEDED(hr))
        hr = swapchain_->GetBuffer(desc.BufferCount - 1, IID_PPV_ARGS(&presented));
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> source;
    if (SUCCEEDED(hr)) {
        const auto props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f,
            96.0f);
        hr = dc_->CreateBitmapFromDxgiSurface(presented.Get(), &props, &source);
    }
    Microsoft::WRL::ComPtr<IDCompositionSurface> surface;
    if (SUCCEEDED(hr))
        hr = dcomp_->CreateSurface(static_cast<UINT>(width_), static_cast<UINT>(height_),
                                   DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED,
                                   &surface);
    ID2D1DeviceContext* dc = nullptr;
    POINT offset{};
    if (SUCCEEDED(hr))
        hr = surface->BeginDraw(nullptr, __uuidof(ID2D1DeviceContext),
                                reinterpret_cast<void**>(&dc), &offset);
    if (SUCCEEDED(hr) && dc) {
        // 旧画面按物理像素原样复制，不经过 DPI 缩放。
        dc->SetDpi(96.0f, 96.0f);
        dc->SetTransform(D2D1::Matrix3x2F::Translation(static_cast<float>(offset.x),
                                                       static_cast<float>(offset.y)));
        dc->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
        dc->DrawBitmap(source.Get(),
                       D2D1::RectF(0.0f, 0.0f, static_cast<float>(width_),
                                   static_cast<float>(height_)),
                       1.0f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        hr = surface->EndDraw();
    } else if (SUCCEEDED(hr)) {
        hr = E_FAIL;
    }
    if (dc)
        dc->Release();
    if (FAILED(hr)) {
        runtime_log::writef(L"[dcomp] outgoing frame capture failed hr=0x%08X",
                            static_cast<unsigned>(hr));
        return false;
    }
    outgoing_.surface = surface;
    outgoing_.coverPatch = coverPatch;
    outgoing_.width = width_;
    outgoing_.height = height_;
    return true;
}

ID2D1DeviceContext* CompositionRenderer::beginOutgoingFlipInDraw() {
    outgoing_.flipInSurface.Reset();
    if (!dcomp_ || !outgoing_.surface || outgoing_.width <= 0 || outgoing_.height <= 0)
        return nullptr;
    Microsoft::WRL::ComPtr<IDCompositionSurface> surface;
    if (FAILED(dcomp_->CreateSurface(static_cast<UINT>(outgoing_.width),
                                     static_cast<UINT>(outgoing_.height),
                                     DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED,
                                     &surface)))
        return nullptr;
    POINT offset{};
    ID2D1DeviceContext* dc = nullptr;
    const HRESULT hr = surface->BeginDraw(nullptr, __uuidof(ID2D1DeviceContext),
                                          reinterpret_cast<void**>(&dc), &offset);
    if (FAILED(hr) || !dc) {
        if (dc)
            dc->Release();
        return nullptr;
    }
    const float dipX = static_cast<float>(offset.x) * 96.0f / static_cast<float>(dpi_);
    const float dipY = static_cast<float>(offset.y) * 96.0f / static_cast<float>(dpi_);
    prepareSurfaceContext(dc);
    dc->SetTransform(D2D1::Matrix3x2F::Translation(dipX, dipY));
    dc->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    outgoing_.flipInSurface = surface;
    return dc;
}

bool CompositionRenderer::endOutgoingFlipInDraw(ID2D1DeviceContext* dc) {
    if (!dc)
        return false;
    const HRESULT hr =
        outgoing_.flipInSurface ? outgoing_.flipInSurface->EndDraw() : E_UNEXPECTED;
    dc->Release();
    if (FAILED(hr)) {
        outgoing_.flipInSurface.Reset();
        return false;
    }
    return true;
}

HRESULT CompositionRenderer::createFlipVisual(IDCompositionSurface* content, const RECT* clipRect,
                                              const D2D1_RECT_F& pivot, float fromAngle,
                                              float toAngle, bool visibleFirstHalf,
                                              double duration,
                                              Microsoft::WRL::ComPtr<IDCompositionVisual>& out) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IDCompositionVisual> visual;
    HRESULT hr = dcomp_->CreateVisual(&visual);
    if (SUCCEEDED(hr))
        hr = visual->SetContent(content);
    if (SUCCEEDED(hr) && clipRect) {
        ComPtr<IDCompositionRectangleClip> clip;
        hr = dcomp_->CreateRectangleClip(&clip);
        if (SUCCEEDED(hr))
            hr = configureRectangleClip(clip.Get(), static_cast<float>(clipRect->left),
                                        static_cast<float>(clipRect->top),
                                        static_cast<float>(clipRect->right),
                                        static_cast<float>(clipRect->bottom), 0.0f);
        if (SUCCEEDED(hr))
            hr = visual->SetClip(clip.Get());
    }

    // 视觉偏移为 0，变换中心直接使用根视觉坐标；透视按中心点构造，近大远小。
    const float centerX = (pivot.left + pivot.right) * 0.5f;
    const float centerY = (pivot.top + pivot.bottom) * 0.5f;
    const float depth =
        std::max(1.0f, std::max(pivot.right - pivot.left, pivot.bottom - pivot.top) * 3.0f);
    ComPtr<IDCompositionRotateTransform3D> rotate;
    ComPtr<IDCompositionAnimation> angle;
    if (SUCCEEDED(hr))
        hr = dcomp_->CreateRotateTransform3D(&rotate);
    if (SUCCEEDED(hr))
        hr = rotate->SetAxisX(0.0f);
    if (SUCCEEDED(hr))
        hr = rotate->SetAxisY(1.0f);
    if (SUCCEEDED(hr))
        hr = rotate->SetAxisZ(0.0f);
    if (SUCCEEDED(hr))
        hr = rotate->SetCenterX(centerX);
    if (SUCCEEDED(hr))
        hr = rotate->SetCenterY(centerY);
    if (SUCCEEDED(hr))
        hr = rotate->SetCenterZ(0.0f);
    if (SUCCEEDED(hr))
        hr = dcomp_->CreateAnimation(&angle);
    if (SUCCEEDED(hr))
        hr = addSmoothStep(angle.Get(), 0.0, duration, fromAngle, toAngle) ? S_OK : E_FAIL;
    if (SUCCEEDED(hr))
        hr = angle->End(duration, toAngle);
    if (SUCCEEDED(hr))
        hr = rotate->SetAngle(angle.Get());

    ComPtr<IDCompositionMatrixTransform3D> perspective;
    if (SUCCEEDED(hr))
        hr = dcomp_->CreateMatrixTransform3D(&perspective);
    if (SUCCEEDED(hr)) {
        const float p = -1.0f / depth;
        D3DMATRIX matrix{};
        matrix._11 = 1.0f;
        matrix._22 = 1.0f;
        matrix._33 = 1.0f;
        matrix._44 = 1.0f;
        matrix._31 = p * centerX;
        matrix._32 = p * centerY;
        matrix._34 = p;
        hr = perspective->SetMatrix(matrix);
    }
    ComPtr<IDCompositionTransform3D> transform;
    if (SUCCEEDED(hr)) {
        IDCompositionTransform3D* parts[] = {rotate.Get(), perspective.Get()};
        hr = dcomp_->CreateTransform3DGroup(parts, 2, &transform);
    }

    // 越过 90° 后平面背向观察者，按半程切换可见性，避免露出镜像内容。
    ComPtr<IDCompositionEffectGroup> effect;
    ComPtr<IDCompositionAnimation> opacity;
    const float firstHalf = visibleFirstHalf ? 1.0f : 0.0f;
    const float secondHalf = 1.0f - firstHalf;
    if (SUCCEEDED(hr))
        hr = dcomp_->CreateEffectGroup(&effect);
    if (SUCCEEDED(hr))
        hr = dcomp_->CreateAnimation(&opacity);
    if (SUCCEEDED(hr))
        hr = opacity->AddCubic(0.0, firstHalf, 0.0f, 0.0f, 0.0f);
    if (SUCCEEDED(hr))
        hr = opacity->AddCubic(duration * 0.5, secondHalf, 0.0f, 0.0f, 0.0f);
    if (SUCCEEDED(hr))
        hr = opacity->End(duration, secondHalf);
    if (SUCCEEDED(hr))
        hr = effect->SetOpacity(opacity.Get());
    if (SUCCEEDED(hr))
        hr = effect->SetTransform3D(transform.Get());
    if (SUCCEEDED(hr))
        hr = visual->SetEffect(effect.Get());
    if (SUCCEEDED(hr))
        out = visual;
    return hr;
}

bool CompositionRenderer::animateOutgoingFrame(const OutgoingFrameAnimation& animation) {
    if (!dcomp_ || !visual_ || !outgoing_.surface || outgoing_.container ||
        animation.durationSec <= 0.0f)
        return false;

    using Microsoft::WRL::ComPtr;
    const double duration = static_cast<double>(animation.durationSec);
    const LONG width = outgoing_.width;
    const LONG height = outgoing_.height;
    const RECT flipRect{std::clamp<LONG>(animation.flipRect.left, 0, width),
                        std::clamp<LONG>(animation.flipRect.top, 0, height),
                        std::clamp<LONG>(animation.flipRect.right, 0, width),
                        std::clamp<LONG>(animation.flipRect.bottom, 0, height)};
    const bool flip = animation.effect == OutgoingFrameEffect::Flip &&
                      flipRect.right > flipRect.left && flipRect.bottom > flipRect.top;

    // 容器承载旧画面的整体透明度与擦除裁剪；翻转区域从旧画面中挖出，由翻转层接管。
    ComPtr<IDCompositionVisual> container;
    ComPtr<IDCompositionEffectGroup> effect;
    ComPtr<IDCompositionRectangleClip> clip;
    ComPtr<IDCompositionAnimation> progress;
    HRESULT hr = dcomp_->CreateVisual(&container);
    if (SUCCEEDED(hr))
        hr = dcomp_->CreateEffectGroup(&effect);
    if (SUCCEEDED(hr))
        hr = dcomp_->CreateRectangleClip(&clip);
    if (SUCCEEDED(hr))
        hr = configureRectangleClip(clip.Get(), 0.0f, 0.0f, static_cast<float>(width),
                                    static_cast<float>(height), 0.0f);
    if (SUCCEEDED(hr))
        hr = dcomp_->CreateAnimation(&progress);
    if (SUCCEEDED(hr)) {
        switch (animation.effect) {
        case OutgoingFrameEffect::WipeHorizontal:
        case OutgoingFrameEffect::WipeVertical: {
            const bool horizontal = animation.effect == OutgoingFrameEffect::WipeHorizontal;
            const float extent = static_cast<float>(horizontal ? width : height);
            hr = addSmoothStep(progress.Get(), 0.0, duration, 0.0f, extent) ? S_OK : E_FAIL;
            if (SUCCEEDED(hr))
                hr = progress->End(duration, extent);
            if (SUCCEEDED(hr))
                hr = horizontal ? clip->SetLeft(progress.Get()) : clip->SetTop(progress.Get());
            if (SUCCEEDED(hr))
                hr = effect->SetOpacity(1.0f);
            break;
        }
        case OutgoingFrameEffect::Fade:
        case OutgoingFrameEffect::Flip:
            hr = addSmoothStep(progress.Get(), 0.0, duration, 1.0f, 0.0f) ? S_OK : E_FAIL;
            if (SUCCEEDED(hr))
                hr = progress->End(duration, 0.0f);
            if (SUCCEEDED(hr))
                hr = effect->SetOpacity(progress.Get());
            break;
        }
    }
    if (SUCCEEDED(hr))
        hr = container->SetEffect(effect.Get());
    if (SUCCEEDED(hr))
        hr = container->SetClip(clip.Get());

    // 旧画面由根内容和上一段入场封面两层组成时，封面层作为子视觉随各片段一同裁剪与翻转。
    const auto addCoverPatch = [&](IDCompositionVisual* parent) {
        if (!outgoing_.coverPatch)
            return S_OK;
        ComPtr<IDCompositionVisual> patch;
        HRESULT patchHr = dcomp_->CreateVisual(&patch);
        if (SUCCEEDED(patchHr))
            patchHr = patch->SetContent(outgoing_.coverPatch.Get());
        if (SUCCEEDED(patchHr))
            patchHr = parent->AddVisual(patch.Get(), FALSE, nullptr);
        return patchHr;
    };

    RECT strips[4]{};
    int stripCount = 0;
    if (flip) {
        const RECT candidates[4] = {{0, 0, flipRect.left, height},
                                    {flipRect.right, 0, width, height},
                                    {flipRect.left, 0, flipRect.right, flipRect.top},
                                    {flipRect.left, flipRect.bottom, flipRect.right, height}};
        for (const RECT& candidate : candidates) {
            if (candidate.right > candidate.left && candidate.bottom > candidate.top)
                strips[stripCount++] = candidate;
        }
    } else {
        strips[stripCount++] = {0, 0, width, height};
    }
    for (int i = 0; i < stripCount && SUCCEEDED(hr); ++i) {
        ComPtr<IDCompositionVisual> piece;
        ComPtr<IDCompositionRectangleClip> pieceClip;
        hr = dcomp_->CreateVisual(&piece);
        if (SUCCEEDED(hr))
            hr = piece->SetContent(outgoing_.surface.Get());
        if (SUCCEEDED(hr))
            hr = dcomp_->CreateRectangleClip(&pieceClip);
        if (SUCCEEDED(hr))
            hr = configureRectangleClip(pieceClip.Get(), static_cast<float>(strips[i].left),
                                        static_cast<float>(strips[i].top),
                                        static_cast<float>(strips[i].right),
                                        static_cast<float>(strips[i].bottom), 0.0f);
        if (SUCCEEDED(hr))
            hr = piece->SetClip(pieceClip.Get());
        if (SUCCEEDED(hr))
            hr = addCoverPatch(piece.Get());
        if (SUCCEEDED(hr))
            hr = container->AddVisual(piece.Get(), FALSE, nullptr);
    }

    ComPtr<IDCompositionVisual> flipOut;
    ComPtr<IDCompositionVisual> flipIn;
    if (SUCCEEDED(hr) && flip) {
        const D2D1_RECT_F pivot = D2D1::RectF(
            static_cast<float>(flipRect.left), static_cast<float>(flipRect.top),
            static_cast<float>(flipRect.right), static_cast<float>(flipRect.bottom));
        hr = createFlipVisual(outgoing_.surface.Get(), &flipRect, pivot, 0.0f, 180.0f, true,
                              duration, flipOut);
        if (SUCCEEDED(hr))
            hr = addCoverPatch(flipOut.Get());
        if (SUCCEEDED(hr) && outgoing_.flipInSurface)
            hr = createFlipVisual(outgoing_.flipInSurface.Get(), nullptr, pivot, -180.0f, 0.0f,
                                  false, duration, flipIn);
    }

    // 与转场层的插入约定一致，AddVisual(FALSE, nullptr) 放到所有兄弟层最上方，
    // 覆盖根内容与歌词转场层；翻转层再按显式参考依次叠在容器之上。
    if (SUCCEEDED(hr))
        hr = visual_->AddVisual(container.Get(), FALSE, nullptr);
    if (SUCCEEDED(hr))
        outgoing_.container = container;
    if (SUCCEEDED(hr) && flipOut)
        hr = visual_->AddVisual(flipOut.Get(), TRUE, container.Get());
    if (SUCCEEDED(hr) && flipOut)
        outgoing_.flipOut = flipOut;
    if (SUCCEEDED(hr) && flipIn)
        hr = visual_->AddVisual(flipIn.Get(), TRUE, flipOut.Get());
    if (SUCCEEDED(hr) && flipIn)
        outgoing_.flipIn = flipIn;
    if (FAILED(hr)) {
        runtime_log::writef(L"[dcomp] outgoing frame animation failed hr=0x%08X",
                            static_cast<unsigned>(hr));
        clearOutgoingFrame();
        return false;
    }
    return true;
}

void CompositionRenderer::clearOutgoingFrame() {
    if (visual_) {
        for (IDCompositionVisual* layer :
             {outgoing_.flipIn.Get(), outgoing_.flipOut.Get(), outgoing_.container.Get()}) {
            if (layer)
                visual_->RemoveVisual(layer);
        }
    }
    if (outgoing_.container)
        outgoing_.container->RemoveAllVisuals();
    outgoing_ = {};
}

void CompositionRenderer::waitForCommitCompletion() {
    if (dcomp_)
        dcomp_->WaitForCommitCompletion();
}

bool CompositionRenderer::setRootShadow(int padding, float top, float bottom,
                                        float cornerRadius, float opacity,
                                        int contentOffsetX, int contentOffsetY) {
    if (!dcomp_ || !target_ || !visual_ || !rootOpacity_ || padding <= 0 || bottom <= top)
        return false;
    const int width = width_ + padding * 2;
    const int height = height_ + padding * 2;
    const bool surfaceUnchanged =
        rootShadow_.surface && rootShadow_.width == width && rootShadow_.height == height &&
        rootShadow_.padding == padding && rootShadow_.top == top && rootShadow_.bottom == bottom &&
        rootShadow_.radius == cornerRadius && rootShadow_.opacity == opacity;
    if (surfaceUnchanged && rootShadow_.contentOffsetX == contentOffsetX &&
        rootShadow_.contentOffsetY == contentOffsetY)
        return true;

    const auto fail = [this](HRESULT hr, const wchar_t* stage) {
        runtime_log::writef(L"[dcomp] root shadow failed stage=%s hr=0x%08X",
                            stage, static_cast<unsigned>(hr));
        discard();
        return false;
    };
    if (!rootShadow_.container) {
        HRESULT hr = dcomp_->CreateVisual(&rootShadow_.container);
        if (SUCCEEDED(hr))
            hr = dcomp_->CreateVisual(&rootShadow_.visual);
        // 已绑定为窗口根节点的视觉不能直接成为子节点。先解绑，再把完整
        // 阴影树设为新根；中间不提交，避免出现可见的空白帧。
        if (SUCCEEDED(hr))
            hr = target_->SetRoot(nullptr);
        if (SUCCEEDED(hr))
            hr = rootShadow_.container->AddVisual(visual_, TRUE, nullptr);
        if (SUCCEEDED(hr))
            hr = rootShadow_.container->AddVisual(rootShadow_.visual, FALSE, visual_);
        if (SUCCEEDED(hr))
            hr = visual_->SetEffect(nullptr);
        if (SUCCEEDED(hr))
            hr = rootShadow_.container->SetEffect(rootOpacity_);
        if (SUCCEEDED(hr))
            hr = target_->SetRoot(rootShadow_.container);
        if (FAILED(hr))
            return fail(hr, L"attach-root-tree");
    }
    HRESULT hr = visual_->SetOffsetX(static_cast<float>(contentOffsetX));
    if (SUCCEEDED(hr))
        hr = visual_->SetOffsetY(static_cast<float>(contentOffsetY));
    if (SUCCEEDED(hr))
        hr = rootShadow_.visual->SetOffsetX(static_cast<float>(contentOffsetX - padding));
    if (SUCCEEDED(hr))
        hr = rootShadow_.visual->SetOffsetY(static_cast<float>(contentOffsetY - padding));
    if (FAILED(hr))
        return fail(hr, L"content-offset");
    rootShadow_.contentOffsetX = contentOffsetX;
    rootShadow_.contentOffsetY = contentOffsetY;
    if (surfaceUnchanged)
        return true;

    IDCompositionSurface* surface = nullptr;
    hr = dcomp_->CreateSurface(static_cast<UINT>(width), static_cast<UINT>(height),
                                       DXGI_FORMAT_B8G8R8A8_UNORM,
                                       DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
    if (FAILED(hr))
        return fail(hr, L"create-surface");
    POINT offset{};
    ID2D1DeviceContext* dc = nullptr;
    hr = surface->BeginDraw(nullptr, __uuidof(ID2D1DeviceContext),
                             reinterpret_cast<void**>(&dc), &offset);
    if (SUCCEEDED(hr) && dc) {
        // 阴影表面直接使用物理像素；外层统一负责 DPI 换算和动画。
        dc->SetDpi(96.0f, 96.0f);
        dc->SetTransform(D2D1::Matrix3x2F::Translation(
            static_cast<float>(offset.x), static_cast<float>(offset.y)));
        dc->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
        ID2D1SolidColorBrush* brush = nullptr;
        hr = dc->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Black, opacity), &brush);
        if (SUCCEEDED(hr)) {
            constexpr int rings = 12;
            const float inset = static_cast<float>(padding);
            const float drop = inset * 0.12f;
            for (int ring = rings; ring >= 1; --ring) {
                const float spread = inset * 0.72f * static_cast<float>(ring) / rings;
                dc->FillRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(inset - spread, inset + top + drop - spread,
                                inset + static_cast<float>(width_) + spread,
                                inset + bottom + drop + spread),
                    cornerRadius + spread, cornerRadius + spread), brush);
            }
            brush->Release();
        }
        const HRESULT endResult = surface->EndDraw();
        dc->Release();
        if (SUCCEEDED(hr))
            hr = endResult;
    } else {
        if (dc)
            dc->Release();
        if (SUCCEEDED(hr))
            hr = E_FAIL;
    }
    if (SUCCEEDED(hr))
        hr = rootShadow_.visual->SetContent(surface);
    if (FAILED(hr)) {
        surface->Release();
        return fail(hr, L"draw-shadow");
    }
    if (rootShadow_.surface)
        rootShadow_.surface->Release();
    rootShadow_.surface = surface;
    rootShadow_.width = width;
    rootShadow_.height = height;
    rootShadow_.padding = padding;
    rootShadow_.top = top;
    rootShadow_.bottom = bottom;
    rootShadow_.radius = cornerRadius;
    rootShadow_.opacity = opacity;
    return true;
}

bool CompositionRenderer::setRootRoundedClip(float top, float bottom, float cornerRadius) {
    if (!dcomp_ || !visual_ || width_ <= 0 || height_ <= 0)
        return false;
    if (!rootClip_ && FAILED(dcomp_->CreateRectangleClip(&rootClip_)))
        return false;
    if (FAILED(configureRectangleClip(rootClip_, 0.0f, top, static_cast<float>(width_), bottom,
                                      cornerRadius)))
        return false;
    return SUCCEEDED(visual_->SetClip(rootClip_));
}

bool CompositionRenderer::setRootTransform3D(const D2D1_MATRIX_4X4_F* matrix) {
    if (!matrix) {
        if (!rootTransform3DSet_)
            return true;
        rootTransform3DSet_ = false;
        return applyRootTransform3D();
    }
    if (rootTransform3DSet_ && std::memcmp(&rootTransform3D_, matrix, sizeof(*matrix)) == 0)
        return true;
    rootTransform3D_ = *matrix;
    rootTransform3DSet_ = true;
    return applyRootTransform3D();
}

bool CompositionRenderer::applyRootTransform3D() {
    // 根效果组尚未创建时只记录目标值，创建后由 ensureSwapchain()/bindSurface() 补上。
    if (!dcomp_ || !rootOpacity_)
        return false;
    if (!rootTransform3DSet_)
        return SUCCEEDED(rootOpacity_->SetTransform3D(nullptr));
    IDCompositionMatrixTransform3D* transform = nullptr;
    HRESULT hr = dcomp_->CreateMatrixTransform3D(&transform);
    if (SUCCEEDED(hr)) {
        D3DMATRIX value{};
        static_assert(sizeof(value) == sizeof(rootTransform3D_));
        std::memcpy(&value, &rootTransform3D_, sizeof(value));
        hr = transform->SetMatrix(value);
    }
    if (SUCCEEDED(hr))
        hr = rootOpacity_->SetTransform3D(transform);
    if (transform)
        transform->Release();
    if (FAILED(hr))
        runtime_log::writef(L"[dcomp] root transform3d failed hr=0x%08X",
                            static_cast<unsigned>(hr));
    return SUCCEEDED(hr);
}

void CompositionRenderer::releaseWindowResources() {
    releaseBackBuffer();
    releaseTransitionLayers();
    clearOutgoingFrame();
    framePresented_ = false;
    auto release = [](auto*& p) {
        if (p) {
            p->Release();
            p = nullptr;
        }
    };
    if (animatedRoot() && rootOpacity_)
        animatedRoot()->SetEffect(nullptr);
    if (visual_ && rootClip_)
        visual_->SetClip(nullptr);
    if (visual_)
        visual_->SetContent(nullptr);
    if (target_)
        target_->SetRoot(nullptr);
    if (rootShadow_.container)
        rootShadow_.container->RemoveAllVisuals();
    if (rootShadow_.visual)
        rootShadow_.visual->SetContent(nullptr);
    release(rootShadow_.surface);
    release(rootShadow_.visual);
    release(rootShadow_.container);
    rootShadow_ = {};
    release(rootOpacity_);
    release(rootClip_);
    release(visual_);
    release(target_);
    release(swapchain_);
    release(surface_);
    release(surfaceStagingBmp_);
    surfaceStagingWidth_ = 0;
    surfaceStagingHeight_ = 0;
    surfaceStagingDpi_ = 0;
    surfaceDrawStaged_ = false;
    hwnd_ = nullptr;
    width_ = 0;
    height_ = 0;
    surfaceClipPushed_ = false;
}

void CompositionRenderer::discard() {
    // EndDraw 也可能先于 Present 报设备丢失；此时不能再次借回旧 D3D 设备。
    if (sharedDevice_ && d3d_) {
        const HRESULT reason = d3d_->GetDeviceRemovedReason();
        if (FAILED(reason)) {
            sharedDevice_->invalid = true;
            runtime_log::writef(L"[dcomp] device removed on discard: 0x%08X thread=%lu",
                                static_cast<unsigned>(reason), GetCurrentThreadId());
        }
    }
    releaseWindowResources();
    // releaseWindowResources() 只记录合成树变更，普通隐藏仍由调用方提交。
    // 完整销毁由设备拥有者提交撤层；借用者不能把父层的半帧一起提交。
    // 父层已换代时，借用者持有的是旧合成设备，可以独立提交旧树的撤除。
    if (dcomp_ && (!drawingDeviceSource_ || drawingDeviceSource_->dcomp_ != dcomp_) &&
        (!sharedDevice_ || !sharedDevice_->invalid)) {
        const HRESULT hr = dcomp_->Commit();
        if (FAILED(hr)) {
            const HRESULT removed = d3d_ ? d3d_->GetDeviceRemovedReason() : S_OK;
            if (sharedDevice_ && (isDeviceLost(hr) || FAILED(removed)))
                sharedDevice_->invalid = true;
            runtime_log::writef(
                L"[dcomp] teardown commit failed id=%llu thread=%lu hr=0x%08X removed=0x%08X",
                static_cast<unsigned long long>(sharedDevice_ ? sharedDevice_->id : 0),
                GetCurrentThreadId(), static_cast<unsigned>(hr), static_cast<unsigned>(removed));
        }
    }
    if (dcomp_) {
        dcomp_->Release();
        dcomp_ = nullptr;
    }
    if (dc_) {
        dc_->Release();
        dc_ = nullptr;
        textMonitor_ = nullptr;
    }
    if (d2dDevice_) {
        d2dDevice_->Release();
        d2dDevice_ = nullptr;
    }
    // 同线程仍有其他绘制器持有共享设备时，让驱动交还本窗口释放后留下的临时分配；
    // 最后一个持有者退出时设备整体销毁，无需裁剪。
    if (sharedDevice_ && !sharedDevice_->invalid && sharedDevice_.use_count() > 1 &&
        sharedDevice_->dxgi) {
        IDXGIDevice3* trimmable = nullptr;
        if (SUCCEEDED(sharedDevice_->dxgi->QueryInterface(__uuidof(IDXGIDevice3),
                                                          reinterpret_cast<void**>(&trimmable)))) {
            trimmable->Trim();
            trimmable->Release();
        }
    }
    dxgiDevice_ = nullptr;
    d3d_ = nullptr;
    sharedDevice_.reset();
}

void CompositionRenderer::releaseAll() {
    discard();
    if (dwrite_) {
        dwrite_->Release();
        dwrite_ = nullptr;
    }
    if (d2d1_) {
        d2d1_->Release();
        d2d1_ = nullptr;
    }
}
