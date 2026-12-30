#include "ui/card_material.h"

#include "graphics/gdiplus_runtime.h"
#include "ui/fluent_theme.h"

#include <gdiplus.h>
#include <shobjidl.h>
#include <winternl.h>

#include <algorithm>
#include <cmath>
#include <mutex>
#include <string>
#include <vector>

namespace card_style {
namespace {

constexpr float kBlurSigmaCells = 3.4f;
constexpr int kBlurRadiusCells = 11;

// COM 消息泵重入保护：壁纸解析与解码会调用 COM/GDI+，期间当前 STA 线程可能被消息泵
// 重入到同一绘制路径；重入时不再递归发起查询，直接返回已有缓存快照或空交由调用方回退。
thread_local bool gWallpaperWorkBusy = false;

struct WallpaperWorkScope {
    bool previous = false;
    WallpaperWorkScope() : previous(gWallpaperWorkBusy) { gWallpaperWorkBusy = true; }
    ~WallpaperWorkScope() { gWallpaperWorkBusy = previous; }
    WallpaperWorkScope(const WallpaperWorkScope&) = delete;
    WallpaperWorkScope& operator=(const WallpaperWorkScope&) = delete;
};

struct WallpaperFieldCacheEntry {
    RECT monitorRect{};
    std::wstring path;
    uint64_t writeTime = 0;
    uint64_t fileSize = 0;
    DWORD style = 10;
    std::shared_ptr<MicaFieldSnapshot> snapshot;
};

std::wstring currentWallpaperPath() {
    wchar_t path[1024]{};
    if (!SystemParametersInfoW(SPI_GETDESKWALLPAPER, static_cast<UINT>(std::size(path)), path,
                               0))
        return {};
    return path;
}

bool queryFileStamp(const std::wstring& path, uint64_t& writeTime, uint64_t& fileSize) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (path.empty() || !GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data))
        return false;
    if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        return false;
    writeTime = (static_cast<uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) |
                data.ftLastWriteTime.dwLowDateTime;
    fileSize = (static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    return true;
}

DWORD readWallpaperStyle() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", 0, KEY_QUERY_VALUE, &key) !=
        ERROR_SUCCESS)
        return 10;
    wchar_t value[32]{};
    DWORD size = sizeof(value);
    DWORD type = 0;
    DWORD style = 10;
    if (RegQueryValueExW(key, L"WallpaperStyle", nullptr, &type,
                         reinterpret_cast<BYTE*>(value), &size) == ERROR_SUCCESS &&
        type == REG_SZ) {
        style = static_cast<DWORD>(_wtoi(value));
    }
    RegCloseKey(key);
    return style;
}

DWORD wallpaperStyleFromPosition(DESKTOP_WALLPAPER_POSITION position) {
    switch (position) {
    case DWPOS_CENTER:
        return 0;
    case DWPOS_TILE:
        return 1;
    case DWPOS_STRETCH:
        return 2;
    case DWPOS_FIT:
        return 6;
    case DWPOS_SPAN:
        return 22;
    case DWPOS_FILL:
    default:
        return 10;
    }
}

struct ComApartment {
    HRESULT hr = E_FAIL;
    ComApartment() { hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); }
    ~ComApartment() {
        if (hr == S_OK || hr == S_FALSE)
            CoUninitialize();
    }
    ComApartment(const ComApartment&) = delete;
    ComApartment& operator=(const ComApartment&) = delete;
    bool usable() const { return SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE; }
};

struct DesktopWallpaperQueryInfo {
    HRESULT comHr = E_FAIL;
    HRESULT createHr = E_FAIL;
    HRESULT wallpaperHr = E_FAIL;
    bool usable = false;
    bool monitorMatched = false;
    bool positionValid = false;
    DESKTOP_WALLPAPER_POSITION position = DWPOS_FILL;
};

// SPI_GETDESKWALLPAPER 返回的 TranscodedWallpaper 在多显示器独立壁纸
// （MultimonBackgrounds=1）或切换壁纸后可能停留在旧图；优先按卡片所在显示器读取真实壁纸。
// 注意必须使用 CLSCTX_ALL：CLSID_DesktopWallpaper 需要壳层注册路径，使用
// CLSCTX_INPROC_SERVER 会返回 REGDB_E_CLASSNOTREG 并让调用方静默回退 SPI 旧图。
bool queryDesktopWallpaper(const RECT& monitorRect, std::wstring& path, DWORD& style,
                           DesktopWallpaperQueryInfo& info) {
    info = DesktopWallpaperQueryInfo{};
    ComApartment com;
    info.comHr = com.hr;
    info.usable = com.usable();
    if (!com.usable())
        return false;
    IDesktopWallpaper* desktop = nullptr;
    const HRESULT createHr =
        CoCreateInstance(CLSID_DesktopWallpaper, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&desktop));
    info.createHr = createHr;
    if (FAILED(createHr) || !desktop)
        return false;

    std::wstring monitorId;
    LONG bestOverlap = 0;
    UINT count = 0;
    if (SUCCEEDED(desktop->GetMonitorDevicePathCount(&count))) {
        std::wstring onlyId;
        for (UINT i = 0; i < count; ++i) {
            LPWSTR id = nullptr;
            if (FAILED(desktop->GetMonitorDevicePathAt(i, &id)) || !id)
                continue;
            if (onlyId.empty())
                onlyId = id;
            RECT monitor{};
            if (SUCCEEDED(desktop->GetMonitorRECT(id, &monitor))) {
                if (EqualRect(&monitor, &monitorRect)) {
                    monitorId = id;
                    bestOverlap = LONG_MAX;
                } else if (bestOverlap != LONG_MAX) {
                    RECT intersection{};
                    if (IntersectRect(&intersection, &monitor, &monitorRect)) {
                        const LONG area = (intersection.right - intersection.left) *
                                          (intersection.bottom - intersection.top);
                        if (area > bestOverlap) {
                            bestOverlap = area;
                            monitorId = id;
                        }
                    }
                }
            }
            CoTaskMemFree(id);
        }
        if (monitorId.empty() && count == 1)
            monitorId = onlyId;
    }
    info.monitorMatched = !monitorId.empty();

    LPWSTR wallpaper = nullptr;
    HRESULT wallHr = monitorId.empty()
                         ? E_FAIL
                         : desktop->GetWallpaper(monitorId.c_str(), &wallpaper);
    if (FAILED(wallHr) || !wallpaper || !*wallpaper) {
        if (wallpaper)
            CoTaskMemFree(wallpaper);
        wallpaper = nullptr;
        wallHr = desktop->GetWallpaper(nullptr, &wallpaper);
    }
    info.wallpaperHr = wallHr;
    bool resolved = false;
    if (SUCCEEDED(wallHr) && wallpaper && *wallpaper) {
        path = wallpaper;
        DESKTOP_WALLPAPER_POSITION position{};
        if (SUCCEEDED(desktop->GetPosition(&position))) {
            info.positionValid = true;
            info.position = position;
            style = wallpaperStyleFromPosition(position);
        } else {
            style = readWallpaperStyle();
        }
        resolved = true;
    }
    if (wallpaper)
        CoTaskMemFree(wallpaper);
    desktop->Release();
    return resolved;
}

enum class WallpaperSourceKind {
    Unavailable,
    DesktopWallpaper,
    SpiFallback,
};

struct WallpaperSource {
    std::wstring path;
    uint64_t writeTime = 0;
    uint64_t fileSize = 0;
    DWORD style = 10;
    WallpaperSourceKind kind = WallpaperSourceKind::Unavailable;
    DesktopWallpaperQueryInfo queryInfo{};
};

bool resolveWallpaperSource(const RECT& monitorRect, WallpaperSource& source) {
    if (gWallpaperWorkBusy) {
        source = WallpaperSource{};
        return false;
    }
    WallpaperWorkScope workScope;
    std::wstring path;
    DWORD style = 10;
    uint64_t writeTime = 0;
    uint64_t fileSize = 0;
    DesktopWallpaperQueryInfo queryInfo;
    bool ok = queryDesktopWallpaper(monitorRect, path, style, queryInfo) &&
              queryFileStamp(path, writeTime, fileSize);
    WallpaperSourceKind kind =
        ok ? WallpaperSourceKind::DesktopWallpaper : WallpaperSourceKind::Unavailable;
    if (!ok) {
        path = currentWallpaperPath();
        style = readWallpaperStyle();
        ok = !path.empty() && queryFileStamp(path, writeTime, fileSize);
        if (ok)
            kind = WallpaperSourceKind::SpiFallback;
    }
    if (!ok) {
        source.queryInfo = queryInfo;
        return false;
    }
    source.path = std::move(path);
    source.writeTime = writeTime;
    source.fileSize = fileSize;
    source.style = style;
    source.kind = kind;
    source.queryInfo = queryInfo;
    return true;
}

// 把壁纸按 Windows 的填充/适应/拉伸/跨屏规则绘制到 64×36 的显示器网格中。
bool decodeWallpaperToGrid(const std::wstring& path, const RECT& monitorRect, DWORD style,
                           std::vector<D2D1_COLOR_F>& grid) {
    if (gWallpaperWorkBusy || graphics::gdiplusStatus() != Gdiplus::Ok)
        return false;
    WallpaperWorkScope workScope;
    Gdiplus::Bitmap source(path.c_str(), FALSE);
    if (source.GetLastStatus() != Gdiplus::Ok)
        return false;
    const UINT imgW = source.GetWidth();
    const UINT imgH = source.GetHeight();
    if (imgW == 0 || imgH == 0)
        return false;

    constexpr int W = MicaFieldSnapshot::kWidth;
    constexpr int H = MicaFieldSnapshot::kHeight;
    Gdiplus::Bitmap gridBitmap(W, H, PixelFormat32bppARGB);
    if (gridBitmap.GetLastStatus() != Gdiplus::Ok)
        return false;
    Gdiplus::Graphics graphics(&gridBitmap);
    if (graphics.GetLastStatus() != Gdiplus::Ok)
        return false;
    graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBilinear);
    graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);

    const float monW = static_cast<float>(std::max<LONG>(1, monitorRect.right - monitorRect.left));
    const float monH = static_cast<float>(std::max<LONG>(1, monitorRect.bottom - monitorRect.top));
    const COLORREF desktop = GetSysColor(COLOR_DESKTOP);
    const Gdiplus::Color clearColor(255, GetRValue(desktop), GetGValue(desktop),
                                    GetBValue(desktop));
    graphics.Clear(clearColor);

    RECT destScreen{};
    if (style == 2) { // 拉伸
        destScreen = monitorRect;
    } else if (style == 22) { // 跨屏
        const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
        const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
        const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        const int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        const float scale =
            std::max(static_cast<float>(vw) / static_cast<float>(imgW),
                     static_cast<float>(vh) / static_cast<float>(imgH));
        const float drawW = static_cast<float>(imgW) * scale;
        const float drawH = static_cast<float>(imgH) * scale;
        const float left = vx + (static_cast<float>(vw) - drawW) * 0.5f;
        const float top = vy + (static_cast<float>(vh) - drawH) * 0.5f;
        destScreen = {static_cast<LONG>(std::lround(left)),
                      static_cast<LONG>(std::lround(top)),
                      static_cast<LONG>(std::lround(left + drawW)),
                      static_cast<LONG>(std::lround(top + drawH))};
    } else {
        const float scale =
            style == 6
                ? std::min(monW / static_cast<float>(imgW), monH / static_cast<float>(imgH))
                : std::max(monW / static_cast<float>(imgW), monH / static_cast<float>(imgH));
        const float drawW = static_cast<float>(imgW) * scale;
        const float drawH = static_cast<float>(imgH) * scale;
        const float left = monitorRect.left + (monW - drawW) * 0.5f;
        const float top = monitorRect.top + (monH - drawH) * 0.5f;
        destScreen = {static_cast<LONG>(std::lround(left)),
                      static_cast<LONG>(std::lround(top)),
                      static_cast<LONG>(std::lround(left + drawW)),
                      static_cast<LONG>(std::lround(top + drawH))};
    }

    const float sx = static_cast<float>(W) / monW;
    const float sy = static_cast<float>(H) / monH;
    const Gdiplus::RectF dest(static_cast<float>(destScreen.left - monitorRect.left) * sx,
                              static_cast<float>(destScreen.top - monitorRect.top) * sy,
                              static_cast<float>(destScreen.right - destScreen.left) * sx,
                              static_cast<float>(destScreen.bottom - destScreen.top) * sy);
    if (dest.Width <= 0.0f || dest.Height <= 0.0f)
        return false;
    if (graphics.DrawImage(&source, dest, 0.0f, 0.0f, static_cast<float>(imgW),
                           static_cast<float>(imgH), Gdiplus::UnitPixel) != Gdiplus::Ok)
        return false;

    Gdiplus::Rect lockRect(0, 0, W, H);
    Gdiplus::BitmapData data{};
    if (gridBitmap.LockBits(&lockRect, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &data) !=
            Gdiplus::Ok ||
        !data.Scan0)
        return false;
    grid.resize(W * H);
    const auto* base = static_cast<const uint8_t*>(data.Scan0);
    for (int y = 0; y < H; ++y) {
        const auto* row = base + static_cast<size_t>(y) * static_cast<size_t>(data.Stride);
        for (int x = 0; x < W; ++x) {
            grid[y * W + x] = D2D1::ColorF(row[x * 4 + 2] / 255.0f, row[x * 4 + 1] / 255.0f,
                                           row[x * 4 + 0] / 255.0f, 1.0f);
        }
    }
    gridBitmap.UnlockBits(&data);
    return true;
}

void blurGrid(const std::vector<D2D1_COLOR_F>& src,
              std::array<D2D1_COLOR_F, MicaFieldSnapshot::kWidth * MicaFieldSnapshot::kHeight>& dst) {
    constexpr int W = MicaFieldSnapshot::kWidth;
    constexpr int H = MicaFieldSnapshot::kHeight;
    std::vector<float> kernel(static_cast<size_t>(kBlurRadiusCells * 2 + 1));
    float total = 0.0f;
    for (int i = -kBlurRadiusCells; i <= kBlurRadiusCells; ++i) {
        const float weight =
            std::exp(-(static_cast<float>(i * i)) / (2.0f * kBlurSigmaCells * kBlurSigmaCells));
        kernel[static_cast<size_t>(i + kBlurRadiusCells)] = weight;
        total += weight;
    }
    for (float& weight : kernel)
        weight /= total;

    std::vector<D2D1_COLOR_F> horizontal(W * H);
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            float r = 0.0f;
            float g = 0.0f;
            float b = 0.0f;
            for (int k = -kBlurRadiusCells; k <= kBlurRadiusCells; ++k) {
                const int sx = std::clamp(x + k, 0, W - 1);
                const float weight = kernel[static_cast<size_t>(k + kBlurRadiusCells)];
                const D2D1_COLOR_F& c = src[static_cast<size_t>(y * W + sx)];
                r += c.r * weight;
                g += c.g * weight;
                b += c.b * weight;
            }
            horizontal[static_cast<size_t>(y * W + x)] = D2D1::ColorF(r, g, b, 1.0f);
        }
    }
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            float r = 0.0f;
            float g = 0.0f;
            float b = 0.0f;
            for (int k = -kBlurRadiusCells; k <= kBlurRadiusCells; ++k) {
                const int sy = std::clamp(y + k, 0, H - 1);
                const float weight = kernel[static_cast<size_t>(k + kBlurRadiusCells)];
                const D2D1_COLOR_F& c = horizontal[static_cast<size_t>(sy * W + x)];
                r += c.r * weight;
                g += c.g * weight;
                b += c.b * weight;
            }
            dst[static_cast<size_t>(y * W + x)] = D2D1::ColorF(r, g, b, 1.0f);
        }
    }
}

bool windowsMicaSupported() {
    using RtlGetVersionFn = LONG(WINAPI*)(RTL_OSVERSIONINFOW*);
    static const RtlGetVersionFn fn = [] {
        return reinterpret_cast<RtlGetVersionFn>(
            GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
    }();
    if (!fn)
        return false;
    RTL_OSVERSIONINFOW version{};
    version.dwOSVersionInfoSize = sizeof(version);
    if (fn(&version) != 0)
        return false;
    return version.dwMajorVersion > 10 ||
           (version.dwMajorVersion == 10 && version.dwBuildNumber >= 22000);
}

} // namespace

bool micaMaterialAvailable() {
    if (!windowsMicaSupported())
        return false;
    if (!fluent::transparencyEffectsEnabled())
        return false;
    HIGHCONTRASTW highContrast{};
    highContrast.cbSize = sizeof(highContrast);
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(highContrast), &highContrast, 0) &&
        (highContrast.dwFlags & HCF_HIGHCONTRASTON))
        return false;
    SYSTEM_POWER_STATUS power{};
    if (GetSystemPowerStatus(&power) && power.SystemStatusFlag == 1)
        return false;
    return true;
}

std::shared_ptr<const MicaFieldSnapshot> wallpaperFieldForRect(const RECT& cardRectPx) {
    HMONITOR monitor = MonitorFromRect(&cardRectPx, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!monitor || !GetMonitorInfoW(monitor, &info))
        return nullptr;
    const RECT monitorRect = info.rcMonitor;

    struct WallpaperInfoCache {
        RECT monitorRect{};
        uint64_t checkedAtMs = 0;
        bool valid = false;
        WallpaperSource source;
    };
    static std::mutex mutex;
    static std::vector<WallpaperFieldCacheEntry> cache;
    static std::vector<WallpaperInfoCache> infoCaches;
    static uint64_t revisionProduct = 0;
    std::unique_lock lock(mutex);
    auto findInfoCache = [&]() -> WallpaperInfoCache* {
        for (auto& entry : infoCaches) {
            if (EqualRect(&entry.monitorRect, &monitorRect))
                return &entry;
        }
        return nullptr;
    };
    auto findCachedSnapshot = [&](const WallpaperSource& source)
        -> std::shared_ptr<const MicaFieldSnapshot> {
        for (const auto& entry : cache) {
            if (EqualRect(&entry.monitorRect, &monitorRect) && entry.path == source.path &&
                entry.writeTime == source.writeTime && entry.fileSize == source.fileSize &&
                entry.style == source.style && entry.snapshot)
                return entry.snapshot;
        }
        return std::shared_ptr<const MicaFieldSnapshot>{};
    };

    // 同线程 COM 消息泵重入：不再递归查询或解码，返回已有快照或空交由调用方回退。
    if (gWallpaperWorkBusy) {
        if (WallpaperInfoCache* info = findInfoCache()) {
            if (info->valid) {
                if (auto existing = findCachedSnapshot(info->source))
                    return existing;
            }
        }
        for (const auto& entry : cache) {
            if (EqualRect(&entry.monitorRect, &monitorRect) && entry.snapshot)
                return entry.snapshot;
        }
        return nullptr;
    }

    // 位置映射每帧都会查询空间场；壁纸路径/样式/文件时间按显示器分别缓存，
    // 只在缓存过期或系统设置变更后重新读取，避免拖动时逐帧进行 COM 与文件系统调用。
    // 解析与解码可能经过 COM 消息泵，必须放在锁外，避免同线程重入时重复锁定互斥量。
    const uint64_t nowMs = GetTickCount64();
    WallpaperInfoCache* infoCache = findInfoCache();
    const bool needResolve = !infoCache || infoCache->checkedAtMs == 0 ||
                             nowMs - infoCache->checkedAtMs >= 1000;
    WallpaperSource source;
    if (!needResolve) {
        if (!infoCache->valid)
            return nullptr;
        if (auto cached = findCachedSnapshot(infoCache->source))
            return cached;
        source = infoCache->source;
    } else {
        lock.unlock();
        WallpaperSource resolved;
        const bool valid = resolveWallpaperSource(monitorRect, resolved);
        lock.lock();
        infoCache = findInfoCache();
        if (!infoCache) {
            if (infoCaches.size() >= 8)
                infoCaches.erase(infoCaches.begin());
            infoCaches.push_back(WallpaperInfoCache{});
            infoCache = &infoCaches.back();
            infoCache->monitorRect = monitorRect;
        }
        infoCache->checkedAtMs = GetTickCount64();
        infoCache->valid = valid;
        infoCache->source = valid ? std::move(resolved) : WallpaperSource{};
        if (!infoCache->valid)
            return nullptr;
        if (auto cached = findCachedSnapshot(infoCache->source))
            return cached;
        source = infoCache->source;
    }

    lock.unlock();
    std::vector<D2D1_COLOR_F> raw;
    if (!decodeWallpaperToGrid(source.path, monitorRect, source.style, raw))
        return nullptr;
    auto snapshot = std::make_shared<MicaFieldSnapshot>();
    snapshot->monitorRect = monitorRect;
    blurGrid(raw, snapshot->colors);

    lock.lock();
    snapshot->revision = ++revisionProduct;
    snapshot->valid = true;
    for (auto& entry : cache) {
        if (EqualRect(&entry.monitorRect, &monitorRect)) {
            entry.path = source.path;
            entry.writeTime = source.writeTime;
            entry.fileSize = source.fileSize;
            entry.style = source.style;
            entry.snapshot = snapshot;
            return snapshot;
        }
    }
    cache.push_back(WallpaperFieldCacheEntry{monitorRect, source.path, source.writeTime,
                                             source.fileSize, source.style, snapshot});
    if (cache.size() > 8)
        cache.erase(cache.begin());
    return snapshot;
}

#if defined(_DEBUG)
namespace {

bool decodeWallpaperPreview(const std::wstring& path, int width, int height,
                            std::vector<uint8_t>& pixels) {
    if (path.empty() || width <= 0 || height <= 0 || graphics::gdiplusStatus() != Gdiplus::Ok)
        return false;
    Gdiplus::Bitmap source(path.c_str(), FALSE);
    if (source.GetLastStatus() != Gdiplus::Ok)
        return false;
    Gdiplus::Bitmap scaled(width, height, PixelFormat32bppARGB);
    if (scaled.GetLastStatus() != Gdiplus::Ok)
        return false;
    Gdiplus::Graphics graphics(&scaled);
    if (graphics.GetLastStatus() != Gdiplus::Ok)
        return false;
    graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBilinear);
    graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    graphics.Clear(Gdiplus::Color(255, 0, 0, 0));
    if (graphics.DrawImage(&source, 0, 0, width, height) != Gdiplus::Ok)
        return false;
    Gdiplus::Rect lockRect(0, 0, width, height);
    Gdiplus::BitmapData data{};
    if (scaled.LockBits(&lockRect, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &data) !=
            Gdiplus::Ok ||
        !data.Scan0)
        return false;
    pixels.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
    const auto* base = static_cast<const uint8_t*>(data.Scan0);
    for (int y = 0; y < height; ++y) {
        const auto* row = base + static_cast<size_t>(y) * static_cast<size_t>(data.Stride);
        for (int x = 0; x < width; ++x) {
            auto* dst = pixels.data() + (static_cast<size_t>(y) * width + x) * 4;
            dst[0] = row[x * 4 + 0];
            dst[1] = row[x * 4 + 1];
            dst[2] = row[x * 4 + 2];
            dst[3] = 255;
        }
    }
    scaled.UnlockBits(&data);
    return true;
}

} // namespace

DebugWallpaperSnapshot debugWallpaperSnapshotForRect(const RECT& referenceRect) {
    DebugWallpaperSnapshot snapshot;
    HMONITOR monitor = MonitorFromRect(&referenceRect, MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitorInfo{};
    monitorInfo.cbSize = sizeof(monitorInfo);
    if (!monitor || !GetMonitorInfoW(monitor, &monitorInfo))
        return snapshot;
    const RECT monitorRect = monitorInfo.rcMonitor;
    snapshot.monitorRect = monitorRect;

    WallpaperSource source;
    const bool resolved = resolveWallpaperSource(monitorRect, source);
    snapshot.comHr = source.queryInfo.comHr;
    snapshot.desktopCreateHr = source.queryInfo.createHr;
    snapshot.desktopWallpaperHr = source.queryInfo.wallpaperHr;
    snapshot.monitorMatched = source.queryInfo.monitorMatched;
    snapshot.position =
        source.queryInfo.positionValid ? static_cast<int>(source.queryInfo.position) : -1;
    if (!resolved)
        return snapshot;

    snapshot.source = source.kind == WallpaperSourceKind::DesktopWallpaper
                          ? DebugWallpaperSnapshot::Source::DesktopWallpaper
                      : source.kind == WallpaperSourceKind::SpiFallback
                          ? DebugWallpaperSnapshot::Source::SpiFallback
                          : DebugWallpaperSnapshot::Source::Unavailable;
    snapshot.path = source.path;
    snapshot.style = source.style;

    snapshot.field = wallpaperFieldForRect(monitorRect);
    if (snapshot.field && snapshot.field->valid) {
        float sumR = 0.0f;
        float sumG = 0.0f;
        float sumB = 0.0f;
        for (const auto& color : snapshot.field->colors) {
            sumR += color.r;
            sumG += color.g;
            sumB += color.b;
        }
        const float count = static_cast<float>(snapshot.field->colors.size());
        snapshot.averageColor =
            D2D1::ColorF(sumR / count, sumG / count, sumB / count, 1.0f);
        snapshot.averageLuminance = colorLuminance(snapshot.averageColor);
        snapshot.fieldAvailable = true;
    }

    const int thumbWidth = 256;
    const int monWidth = std::max<LONG>(1, monitorRect.right - monitorRect.left);
    const int monHeight = std::max<LONG>(1, monitorRect.bottom - monitorRect.top);
    const int thumbHeight = std::max(
        1, static_cast<int>(std::lround(thumbWidth * static_cast<double>(monHeight) /
                                        static_cast<double>(monWidth))));
    if (decodeWallpaperPreview(source.path, thumbWidth, thumbHeight, snapshot.previewBgra)) {
        snapshot.previewWidth = thumbWidth;
        snapshot.previewHeight = thumbHeight;
    }
    return snapshot;
}
#endif

} // namespace card_style
