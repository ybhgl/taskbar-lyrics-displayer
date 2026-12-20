#include "ui/card_material.h"

#include "graphics/gdiplus_runtime.h"
#include "ui/fluent_theme.h"

#include <gdiplus.h>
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

// 把壁纸按 Windows 的填充/适应/拉伸/跨屏规则绘制到 64×36 的显示器网格中。
bool decodeWallpaperToGrid(const std::wstring& path, const RECT& monitorRect, DWORD style,
                           std::vector<D2D1_COLOR_F>& grid) {
    if (graphics::gdiplusStatus() != Gdiplus::Ok)
        return false;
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
        uint64_t checkedAtMs = 0;
        bool valid = false;
        std::wstring path;
        uint64_t writeTime = 0;
        uint64_t fileSize = 0;
        DWORD style = 10;
    };
    static std::mutex mutex;
    static std::vector<WallpaperFieldCacheEntry> cache;
    static WallpaperInfoCache infoCache;
    static uint64_t revisionProduct = 0;
    std::lock_guard lock(mutex);
    // 位置映射每帧都会查询空间场；壁纸路径/样式/文件时间只在缓存过期或
    // 系统设置变更后重新读取，避免拖动时逐帧进行注册表和文件系统调用。
    const uint64_t nowMs = GetTickCount64();
    if (infoCache.checkedAtMs == 0 || nowMs - infoCache.checkedAtMs >= 1000) {
        infoCache.path = currentWallpaperPath();
        infoCache.style = readWallpaperStyle();
        infoCache.valid =
            queryFileStamp(infoCache.path, infoCache.writeTime, infoCache.fileSize);
        infoCache.checkedAtMs = nowMs;
    }
    if (!infoCache.valid)
        return nullptr;
    const std::wstring& path = infoCache.path;
    const uint64_t writeTime = infoCache.writeTime;
    const uint64_t fileSize = infoCache.fileSize;
    const DWORD style = infoCache.style;
    for (const auto& entry : cache) {
        if (EqualRect(&entry.monitorRect, &monitorRect) && entry.path == path &&
            entry.writeTime == writeTime && entry.fileSize == fileSize &&
            entry.style == style && entry.snapshot)
            return entry.snapshot;
    }
    std::vector<D2D1_COLOR_F> raw;
    if (!decodeWallpaperToGrid(path, monitorRect, style, raw))
        return nullptr;
    auto snapshot = std::make_shared<MicaFieldSnapshot>();
    snapshot->monitorRect = monitorRect;
    blurGrid(raw, snapshot->colors);
    snapshot->revision = ++revisionProduct;
    snapshot->valid = true;
    for (auto& entry : cache) {
        if (EqualRect(&entry.monitorRect, &monitorRect)) {
            entry.path = path;
            entry.writeTime = writeTime;
            entry.fileSize = fileSize;
            entry.style = style;
            entry.snapshot = snapshot;
            return snapshot;
        }
    }
    cache.push_back(
        WallpaperFieldCacheEntry{monitorRect, path, writeTime, fileSize, style, snapshot});
    if (cache.size() > 8)
        cache.erase(cache.begin());
    return snapshot;
}

} // namespace card_style
