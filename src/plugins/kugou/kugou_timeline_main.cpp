// 酷狗音乐进度插件：只读访问酷狗主进程内存，取得当前播放位置与总时长，
// 按 kugou_timeline_protocol.h 的定长帧写入标准输出管道。
// 只以 PROCESS_QUERY_INFORMATION | PROCESS_VM_READ 打开酷狗进程，不写入、不注入。
#include "plugins/kugou/kugou_timeline_protocol.h"

#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <optional>
#include <set>
#include <vector>

namespace {

using kugou_timeline::Frame;
using kugou_timeline::FrameState;

constexpr DWORD kAttachedIntervalMs = 200;
constexpr DWORD kIdleIntervalMs = 1000;
constexpr ULONGLONG kRescanIntervalMs = 5000;

// 播放器对象字段（20.1.71 实测）：+0x40 当前播放位置，+0xF8 总时长，单位均为 100 纳秒。
// 对象首个 8 字节为虚表指针，用于确认对象仍然有效。
constexpr size_t kPositionOffset = 0x40;
constexpr size_t kDurationOffset = 0xF8;
constexpr size_t kObjectReadBytes = 0x100;
constexpr int64_t kTicksPerMs = 10000;
constexpr int64_t kMaxTrackTicks = 4LL * 3600 * 1000 * kTicksPerMs;

constexpr SIZE_T kMaxRegionBytes = 256u * 1024 * 1024;
constexpr SIZE_T kScanChunkBytes = 4u * 1024 * 1024;
constexpr size_t kMaxTextBytes = 128u * 1024 * 1024;

// 播放器对象构造函数：依次写入 4 个虚表指针，再初始化 +0x20 / +0x28 / +0x30 / +0x38。
// -1 为通配字节（RIP 相对位移）；首条 lea 的位移位于偏移 3，指令结束于偏移 7。
constexpr int16_t kCtorPattern[] = {
    0x48, 0x8D, 0x05, -1,   -1,   -1,   -1,   0x48, 0x89, 0x01,
    0x48, 0x8D, 0x05, -1,   -1,   -1,   -1,   0x48, 0x89, 0x41, 0x08,
    0x48, 0x8D, 0x05, -1,   -1,   -1,   -1,   0x48, 0x89, 0x41, 0x10,
    0x48, 0x8D, 0x05, -1,   -1,   -1,   -1,   0x48, 0x89, 0x41, 0x18,
    0x44, 0x89, 0x71, 0x20, 0x4C, 0x89, 0x71, 0x28, 0x4C, 0x89, 0x71, 0x30,
    0xC7, 0x41, 0x38, 0x64, 0x00, 0x00, 0x00,
};
constexpr size_t kCtorPatternBytes = sizeof(kCtorPattern) / sizeof(kCtorPattern[0]);
constexpr size_t kFirstVtableDisplacement = 3;
constexpr size_t kFirstVtableInstructionEnd = 7;

struct Target {
    DWORD processId = 0;
    HANDLE process = nullptr;
    uintptr_t kugouBase = 0;
    DWORD kugouSize = 0;
};

struct ObjectSample {
    int64_t positionTicks = 0;
    int64_t durationTicks = 0;
};

int64_t nowUtcMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

bool writeFrame(HANDLE out, FrameState state, DWORD processId, int64_t positionMs,
                int64_t durationMs) {
    Frame frame{};
    frame.magic = kugou_timeline::kFrameMagic;
    frame.version = kugou_timeline::kProtocolVersion;
    frame.state = static_cast<uint16_t>(state);
    frame.processId = processId;
    frame.sampleUtcMs = nowUtcMs();
    frame.positionMs = positionMs;
    frame.durationMs = durationMs;
    const auto* bytes = reinterpret_cast<const uint8_t*>(&frame);
    DWORD sent = 0;
    while (sent < sizeof(frame)) {
        DWORD chunk = 0;
        if (!WriteFile(out, bytes + sent, static_cast<DWORD>(sizeof(frame) - sent), &chunk,
                       nullptr) ||
            chunk == 0)
            return false;
        sent += chunk;
    }
    return true;
}

bool readMemory(HANDLE process, uintptr_t address, void* buffer, size_t size) {
    SIZE_T read = 0;
    return ReadProcessMemory(process, reinterpret_cast<LPCVOID>(address), buffer, size, &read) &&
           read == size;
}

void closeTarget(std::optional<Target>& target) {
    if (target && target->process)
        CloseHandle(target->process);
    target.reset();
}

// 酷狗为 CEF 多进程结构，只有加载了播放引擎 kgplayer.dll 的主进程持有播放器对象。
bool findPlayerModules(DWORD processId, uintptr_t& kugouBase, DWORD& kugouSize) {
    HANDLE snapshot = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 5; ++attempt) {
        snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, processId);
        if (snapshot != INVALID_HANDLE_VALUE || GetLastError() != ERROR_BAD_LENGTH)
            break;
    }
    if (snapshot == INVALID_HANDLE_VALUE)
        return false;
    bool hasPlayer = false;
    bool hasKugou = false;
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Module32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szModule, L"kgplayer.dll") == 0) {
                hasPlayer = true;
            } else if (_wcsicmp(entry.szModule, L"kugou.dll") == 0) {
                hasKugou = true;
                kugouBase = reinterpret_cast<uintptr_t>(entry.modBaseAddr);
                kugouSize = entry.modBaseSize;
            }
        } while (Module32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return hasPlayer && hasKugou;
}

std::optional<Target> findKugou() {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return std::nullopt;
    std::optional<Target> found;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, L"KuGou.exe") != 0)
                continue;
            Target target;
            target.processId = entry.th32ProcessID;
            if (!findPlayerModules(target.processId, target.kugouBase, target.kugouSize))
                continue;
            target.process = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | SYNCHRONIZE,
                                         FALSE, target.processId);
            if (!target.process)
                continue;
            found = target;
            break;
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return found;
}

bool readTextSection(const Target& target, uint32_t& textRva, std::vector<uint8_t>& text) {
    uint8_t header[0x1000];
    if (!readMemory(target.process, target.kugouBase, header, sizeof(header)))
        return false;
    uint32_t peOffset = 0;
    std::memcpy(&peOffset, header + 0x3C, sizeof(peOffset));
    if (peOffset > sizeof(header) - 24 || std::memcmp(header + peOffset, "PE\0\0", 4) != 0)
        return false;
    uint16_t sectionCount = 0;
    uint16_t optionalSize = 0;
    std::memcpy(&sectionCount, header + peOffset + 6, sizeof(sectionCount));
    std::memcpy(&optionalSize, header + peOffset + 20, sizeof(optionalSize));
    const size_t sectionTable = static_cast<size_t>(peOffset) + 24 + optionalSize;
    for (uint16_t i = 0; i < sectionCount; ++i) {
        const size_t entry = sectionTable + static_cast<size_t>(i) * 40;
        if (entry + 40 > sizeof(header))
            return false;
        if (std::memcmp(header + entry, ".text\0\0\0", 8) != 0)
            continue;
        uint32_t virtualSize = 0;
        std::memcpy(&virtualSize, header + entry + 8, sizeof(virtualSize));
        std::memcpy(&textRva, header + entry + 12, sizeof(textRva));
        if (virtualSize == 0 || virtualSize > kMaxTextBytes ||
            static_cast<uint64_t>(textRva) + virtualSize > target.kugouSize)
            return false;
        text.resize(virtualSize);
        return readMemory(target.process, target.kugouBase + textRva, text.data(), text.size());
    }
    return false;
}

bool matchesPattern(const uint8_t* bytes) {
    for (size_t i = 0; i < kCtorPatternBytes; ++i) {
        if (kCtorPattern[i] >= 0 && bytes[i] != static_cast<uint8_t>(kCtorPattern[i]))
            return false;
    }
    return true;
}

// 构造与析构函数都会写入同一组虚表；只有全部命中指向同一个虚表时才认为版本兼容。
std::optional<uintptr_t> locateVtable(const Target& target) {
    uint32_t textRva = 0;
    std::vector<uint8_t> text;
    if (!readTextSection(target, textRva, text) || text.size() < kCtorPatternBytes)
        return std::nullopt;
    std::set<uint64_t> vtableRvas;
    for (size_t i = 0; i + kCtorPatternBytes <= text.size(); ++i) {
        if (text[i] != 0x48 || !matchesPattern(text.data() + i))
            continue;
        int32_t displacement = 0;
        std::memcpy(&displacement, text.data() + i + kFirstVtableDisplacement,
                    sizeof(displacement));
        const int64_t rva = static_cast<int64_t>(textRva) + static_cast<int64_t>(i) +
                            static_cast<int64_t>(kFirstVtableInstructionEnd) + displacement;
        if (rva > 0 && rva + 8 <= static_cast<int64_t>(target.kugouSize))
            vtableRvas.insert(static_cast<uint64_t>(rva));
    }
    if (vtableRvas.size() != 1)
        return std::nullopt;
    return target.kugouBase + static_cast<uintptr_t>(*vtableRvas.begin());
}

std::optional<ObjectSample> readObject(HANDLE process, uintptr_t object, uintptr_t vtable) {
    uint8_t bytes[kObjectReadBytes];
    if (!readMemory(process, object, bytes, sizeof(bytes)))
        return std::nullopt;
    uint64_t head = 0;
    std::memcpy(&head, bytes, sizeof(head));
    if (head != vtable)
        return std::nullopt;
    ObjectSample sample;
    std::memcpy(&sample.positionTicks, bytes + kPositionOffset, sizeof(sample.positionTicks));
    std::memcpy(&sample.durationTicks, bytes + kDurationOffset, sizeof(sample.durationTicks));
    if (sample.positionTicks < 0 || sample.positionTicks > kMaxTrackTicks ||
        sample.durationTicks < 0 || sample.durationTicks > kMaxTrackTicks)
        return std::nullopt;
    return sample;
}

// 在可读写的私有内存中查找以该虚表开头且字段取值合理的对象；有时长的对象优先。
std::optional<uintptr_t> findObject(const Target& target, uintptr_t vtable) {
    std::optional<uintptr_t> fallback;
    std::vector<uint8_t> chunk;
    MEMORY_BASIC_INFORMATION info{};
    uintptr_t address = 0;
    while (VirtualQueryEx(target.process, reinterpret_cast<LPCVOID>(address), &info,
                          sizeof(info)) == sizeof(info)) {
        const uintptr_t base = reinterpret_cast<uintptr_t>(info.BaseAddress);
        const uintptr_t next = base + info.RegionSize;
        if (next <= address)
            break;
        const bool candidate = info.State == MEM_COMMIT && info.Type == MEM_PRIVATE &&
                               (info.Protect & 0xFF) == PAGE_READWRITE &&
                               !(info.Protect & PAGE_GUARD) &&
                               info.RegionSize <= kMaxRegionBytes;
        if (candidate) {
            for (uintptr_t offset = 0; offset < info.RegionSize; offset += kScanChunkBytes) {
                const size_t size =
                    static_cast<size_t>(std::min<uintptr_t>(kScanChunkBytes,
                                                            info.RegionSize - offset));
                chunk.resize(size);
                if (!readMemory(target.process, base + offset, chunk.data(), size))
                    continue;
                for (size_t i = 0; i + sizeof(uint64_t) <= size; i += sizeof(uint64_t)) {
                    uint64_t value = 0;
                    std::memcpy(&value, chunk.data() + i, sizeof(value));
                    if (value != vtable)
                        continue;
                    const uintptr_t object = base + offset + i;
                    const auto sample = readObject(target.process, object, vtable);
                    if (!sample)
                        continue;
                    if (sample->durationTicks > 0)
                        return object;
                    if (!fallback)
                        fallback = object;
                }
            }
        }
        address = next;
    }
    return fallback;
}

int run(HANDLE out) {
    std::optional<Target> target;
    uintptr_t vtable = 0;
    uintptr_t object = 0;
    bool unsupported = false;
    ULONGLONG nextScanAt = 0;
    for (;;) {
        if (target && WaitForSingleObject(target->process, 0) == WAIT_OBJECT_0) {
            closeTarget(target);
            vtable = 0;
            object = 0;
            unsupported = false;
            nextScanAt = 0;
        }
        const ULONGLONG now = GetTickCount64();
        if (!object && now >= nextScanAt) {
            nextScanAt = now + kRescanIntervalMs;
            if (!target)
                target = findKugou();
            if (target && !vtable && !unsupported) {
                if (const auto located = locateVtable(*target))
                    vtable = *located;
                else
                    unsupported = true;
            }
            if (target && vtable) {
                if (const auto found = findObject(*target, vtable))
                    object = *found;
            }
        }
        if (target && object) {
            if (const auto sample = readObject(target->process, object, vtable)) {
                if (!writeFrame(out, FrameState::Attached, target->processId,
                                sample->positionTicks / kTicksPerMs,
                                sample->durationTicks / kTicksPerMs))
                    return 0;
                Sleep(kAttachedIntervalMs);
                continue;
            }
            // 对象已释放或被复用：立即重新查找。
            object = 0;
            nextScanAt = 0;
            continue;
        }
        const FrameState state = unsupported ? FrameState::Unsupported : FrameState::Searching;
        if (!writeFrame(out, state, target ? target->processId : 0, 0, 0))
            return 0;
        Sleep(kIdleIntervalMs);
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    SetErrorMode(GetErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    // 只能由主程序通过管道启动；直接双击运行时没有可写的管道，立即退出。
    if (!out || out == INVALID_HANDLE_VALUE || GetFileType(out) != FILE_TYPE_PIPE)
        return 1;
    return run(out);
}
