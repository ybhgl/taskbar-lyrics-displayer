#include "audio_spectrum.h"

#include "diagnostics/self_healing.h"
#include "logging/runtime_logger.h"
#include "util/com_release.h"
#include "util/text_encoding.h"

#include <windows.h>
#include <appmodel.h>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <condition_variable>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

constexpr int kSampleRate = 48000;
constexpr int kFftSize = 1024;                 // 频率分辨率 ~46.9Hz
constexpr int kFftHop = 512;                   // 50% 重叠，~94 次 FFT/s
constexpr float kBandLowHz = 60.0f;            // 频段下界（以下为 DC/轰头区，丢弃）
constexpr float kBandHighHz = 14000.0f;        // 频段上界
constexpr float kMinDb = -50.0f;               // 电平映射：minDb..maxDb -> 0..1
constexpr float kMaxDb = -6.0f;
constexpr float kRelease = 0.90f;              // 每个 FFT 帧的回落系数（~150ms 时间常数）
constexpr ULONGLONG kNoDataRebuildMs = 2000;  // 连续无音频包约 2s 后重建捕获会话
constexpr auto kStopJoinTimeout = std::chrono::milliseconds(1500);

bool matchesTargetProcessName(const wchar_t* exeName, const AudioSessionTarget& target) {
    if (!exeName || !*exeName)
        return false;
    for (const auto& name : target.processNames) {
        if (_wcsicmp(exeName, name.c_str()) == 0)
            return true;
    }
    return false;
}

bool isTargetProcess(DWORD pid, const AudioSessionTarget& target) {
    if (target.empty())
        return false;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return false;

    bool matched = false;
    if (!target.processNames.empty()) {
        wchar_t path[MAX_PATH]{};
        DWORD length = static_cast<DWORD>(sizeof(path) / sizeof(path[0]));
        if (QueryFullProcessImageNameW(process, 0, path, &length) != FALSE) {
            const wchar_t* name = wcsrchr(path, L'\\');
            matched = matchesTargetProcessName(name ? name + 1 : path, target);
        }
    }
    if (!matched && !target.packageFamilyName.empty()) {
        wchar_t family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1]{};
        UINT32 length = static_cast<UINT32>(_countof(family));
        if (GetPackageFamilyName(process, &length, family) == ERROR_SUCCESS &&
            _wcsicmp(family, target.packageFamilyName.c_str()) == 0) {
            matched = true;
        }
    }
    CloseHandle(process);
    return matched;
}

// 从活跃音频会话的 PID 沿着同名父进程向上追溯至该实例的进程树根，
// 确保浏览器（Chrome/Edge/Firefox）与 Electron 应用的音频子进程被 INCLUDE 模式完整覆盖。
DWORD resolveProcessTreeRootPid(DWORD activePid) {
    if (activePid == 0)
        return 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return activePid;

    struct ProcInfo {
        DWORD parent = 0;
        std::wstring exeName;
    };
    std::unordered_map<DWORD, ProcInfo> procs;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        procs.emplace(pe.th32ProcessID, ProcInfo{pe.th32ParentProcessID, pe.szExeFile});
    }
    CloseHandle(snap);

    const auto selfIt = procs.find(activePid);
    if (selfIt == procs.end())
        return activePid;
    const std::wstring targetExe = selfIt->second.exeName;
    DWORD current = activePid;
    for (int depth = 0; depth < 16; ++depth) {
        const auto it = procs.find(current);
        if (it == procs.end())
            break;
        const DWORD parent = it->second.parent;
        if (parent == 0 || parent == current)
            break;
        const auto parentIt = procs.find(parent);
        if (parentIt == procs.end() ||
            _wcsicmp(parentIt->second.exeName.c_str(), targetExe.c_str()) != 0)
            break;
        current = parent;
    }
    return current;
}

std::wstring describeTarget(const AudioSessionTarget& target) {
    std::wstring text;
    for (size_t i = 0; i < target.processNames.size(); ++i) {
        if (i > 0)
            text += L',';
        text += target.processNames[i];
    }
    if (!target.packageFamilyName.empty()) {
        if (!text.empty())
            text += L'|';
        text += target.packageFamilyName;
    }
    return text.empty() ? L"<empty>" : text;
}

std::wstring processExeName(DWORD pid) {
    if (pid == 0)
        return L"<none>";
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return L"<unknown>";
    wchar_t path[MAX_PATH]{};
    DWORD length = static_cast<DWORD>(_countof(path));
    std::wstring result = L"<unknown>";
    if (QueryFullProcessImageNameW(process, 0, path, &length) != FALSE) {
        const wchar_t* name = wcsrchr(path, L'\\');
        result = name ? name + 1 : path;
    }
    CloseHandle(process);
    return result;
}

// 找目标播放器进程树根：父进程不属于同一目标的那个进程。
// 进程级回环捕获 INCLUDE 模式覆盖目标进程及其子进程，从树根捕获最完整。
// 优先匹配显式进程名，避免被同包族的启动器壳进程（如 SpotifyLauncher.exe、AiStub.exe）截胡。
DWORD findProcessRootPid(const AudioSessionTarget& target) {
    if (target.empty())
        return 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return 0;

    struct Proc { DWORD pid; DWORD parent; };
    std::vector<Proc> nameMatched;
    std::vector<Proc> familyMatched;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (matchesTargetProcessName(pe.szExeFile, target))
            nameMatched.push_back({pe.th32ProcessID, pe.th32ParentProcessID});
        else if (!target.packageFamilyName.empty() && isTargetProcess(pe.th32ProcessID, target))
            familyMatched.push_back({pe.th32ProcessID, pe.th32ParentProcessID});
    }
    CloseHandle(snap);

    auto pickRoot = [](const std::vector<Proc>& list) -> DWORD {
        for (const auto& p : list) {
            bool parentMatched = std::any_of(list.begin(), list.end(),
                                             [&](const Proc& q) { return q.pid == p.parent; });
            if (!parentMatched)
                return p.pid;
        }
        return list.empty() ? 0 : list.front().pid;
    };
    if (!nameMatched.empty())
        return pickRoot(nameMatched);
    return pickRoot(familyMatched);
}

// 从当前默认输出设备的音频会话中找真正产生声音的目标播放器进程。
// 优先选 Active 会话，其次选 Inactive 会话，避免暂停态切源时误落到无关启动器进程。
DWORD findPlayerAudioPid(const AudioSessionTarget& target, const wchar_t*& sourceTag) {
    sourceTag = L"none";
    if (target.empty())
        return 0;
    IMMDeviceEnumerator* devices = nullptr;
    IMMDevice* device = nullptr;
    IAudioSessionManager2* manager = nullptr;
    IAudioSessionEnumerator* sessions = nullptr;
    DWORD activePid = 0;
    DWORD inactivePid = 0;

    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                  __uuidof(IMMDeviceEnumerator),
                                  reinterpret_cast<void**>(&devices));
    if (SUCCEEDED(hr))
        hr = devices->GetDefaultAudioEndpoint(eRender, eConsole, &device);
    if (SUCCEEDED(hr))
        hr = device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr,
                              reinterpret_cast<void**>(&manager));
    if (SUCCEEDED(hr))
        hr = manager->GetSessionEnumerator(&sessions);

    int count = 0;
    if (SUCCEEDED(hr))
        hr = sessions->GetCount(&count);
    for (int i = 0; SUCCEEDED(hr) && i < count && !activePid; ++i) {
        IAudioSessionControl* control = nullptr;
        IAudioSessionControl2* control2 = nullptr;
        AudioSessionState state = AudioSessionStateExpired;
        DWORD pid = 0;

        HRESULT itemHr = sessions->GetSession(i, &control);
        if (SUCCEEDED(itemHr) && control)
            itemHr = control->GetState(&state);
        if (SUCCEEDED(itemHr) &&
            (state == AudioSessionStateActive ||
             (state == AudioSessionStateInactive && inactivePid == 0))) {
            itemHr = control->QueryInterface(__uuidof(IAudioSessionControl2),
                                             reinterpret_cast<void**>(&control2));
            if (SUCCEEDED(itemHr) && control2 && SUCCEEDED(control2->GetProcessId(&pid)) &&
                pid != 0 && isTargetProcess(pid, target)) {
                if (state == AudioSessionStateActive)
                    activePid = pid;
                else
                    inactivePid = pid;
            }
        }

        if (control2)
            control2->Release();
        if (control)
            control->Release();
    }

    if (sessions)
        sessions->Release();
    if (manager)
        manager->Release();
    if (device)
        device->Release();
    if (devices)
        devices->Release();
    if (activePid != 0) {
        sourceTag = L"active-session";
        return resolveProcessTreeRootPid(activePid);
    }
    if (inactivePid != 0) {
        sourceTag = L"inactive-session";
        return resolveProcessTreeRootPid(inactivePid);
    }
    return 0;
}

// ActivateAudioInterfaceAsync 完成回调：把结果转交给等待中的捕获线程
class ActivateHandler : public IActivateAudioInterfaceCompletionHandler {
public:
    ActivateHandler() : done_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}

    STDMETHOD(QueryInterface)(REFIID riid, void** ppv) override {
        if (riid == __uuidof(IUnknown) ||
            riid == __uuidof(IActivateAudioInterfaceCompletionHandler) ||
            riid == __uuidof(IAgileObject)) {
            *ppv = static_cast<IActivateAudioInterfaceCompletionHandler*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHOD_(ULONG, AddRef)() override { return InterlockedIncrement(&ref_); }
    STDMETHOD_(ULONG, Release)() override {
        ULONG r = InterlockedDecrement(&ref_);
        if (r == 0)
            delete this;
        return r;
    }

    STDMETHOD(ActivateCompleted)(IActivateAudioInterfaceAsyncOperation* op) override {
        HRESULT hrAct = E_FAIL;
        IUnknown* unk = nullptr;
        IAudioClient* client = nullptr;
        HRESULT hr = op->GetActivateResult(&hrAct, &unk);
        if (SUCCEEDED(hr))
            hr = hrAct;
        if (SUCCEEDED(hr) && unk)
            hr = unk->QueryInterface(__uuidof(IAudioClient),
                                     reinterpret_cast<void**>(&client));
        if (unk)
            unk->Release();
        HANDLE eventToSet = nullptr;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            if (abandoned_) {
                releaseCom(client);
                return S_OK;
            }
            hr_ = hr;
            client_ = client;
            eventToSet = done_;
        }
        if (eventToSet)
            SetEvent(eventToSet);
        return S_OK;
    }

    void waitAndTake(DWORD timeoutMs, HANDLE stopEvent, HRESULT& hrOut, IAudioClient*& clientOut) {
        if (done_) {
            if (stopEvent) {
                HANDLE handles[2] = {stopEvent, done_};
                WaitForMultipleObjects(2, handles, FALSE, timeoutMs);
            } else {
                WaitForSingleObject(done_, timeoutMs);
            }
        }
        std::lock_guard<std::mutex> lk(mutex_);
        abandoned_ = true;
        hrOut = hr_;
        clientOut = client_;
        client_ = nullptr;
    }

    HANDLE eventHandle() const noexcept { return done_; }

private:
    ~ActivateHandler() {
        releaseCom(client_);
        if (done_)
            CloseHandle(done_);
    }

    std::mutex mutex_;
    HANDLE done_ = nullptr;
    HRESULT hr_ = E_FAIL;
    IAudioClient* client_ = nullptr;
    bool abandoned_ = false;
    ULONG ref_ = 1;
};

// 迭代 radix-2 FFT（输入长度必须是 2 的幂）
void fft(std::vector<std::complex<float>>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) { // 位反转重排
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j)
            std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        float ang = -2.0f * 3.14159265358979f / static_cast<float>(len);
        std::complex<float> wlen(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<float> w(1.0f, 0.0f);
            for (size_t j = 0; j < len / 2; ++j) {
                auto u = a[i + j];
                auto v = a[i + j + len / 2] * w;
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
                w *= wlen;
            }
        }
    }
}

// 捕获线程内部分析器：攒采样 -> 加窗 FFT -> 对数分频段 -> 平滑 -> 发布
struct Analyzer {
    std::array<std::atomic<float>, AudioSpectrum::kBandCount>* out;
    float window[kFftSize];
    float ring[kFftSize]{};      // 单声道环形缓冲
    int writePos = 0;
    int sinceFft = 0;
    float smooth[AudioSpectrum::kBandCount]{};
    // 各频段对应的 FFT bin 区间 [lo, hi]
    int binLo[AudioSpectrum::kBandCount];
    int binHi[AudioSpectrum::kBandCount];

    explicit Analyzer(decltype(out) o) : out(o) {
        for (int i = 0; i < kFftSize; ++i) // Hann 窗
            window[i] = 0.5f - 0.5f * std::cos(2.0f * 3.14159265358979f * i / (kFftSize - 1));
        constexpr int bands = AudioSpectrum::kBandCount;
        const float ratio = kBandHighHz / kBandLowHz;
        for (int b = 0; b < bands; ++b) {
            float f0 = kBandLowHz * std::pow(ratio, static_cast<float>(b) / bands);
            float f1 = kBandLowHz * std::pow(ratio, static_cast<float>(b + 1) / bands);
            binLo[b] = std::max(1, static_cast<int>(f0 * kFftSize / kSampleRate));
            binHi[b] = std::max(binLo[b], static_cast<int>(f1 * kFftSize / kSampleRate) - 1);
        }
    }

    // interleaved float32 立体声 -> 单声道入环
    void push(const float* interleaved, UINT32 frames) {
        for (UINT32 i = 0; i < frames; ++i) {
            ring[writePos] = (interleaved[i * 2] + interleaved[i * 2 + 1]) * 0.5f;
            writePos = (writePos + 1) % kFftSize;
            if (++sinceFft >= kFftHop) {
                sinceFft = 0;
                analyze();
            }
        }
    }

    void pushSilence(UINT32 frames) {
        for (UINT32 i = 0; i < frames; ++i) {
            ring[writePos] = 0.0f;
            writePos = (writePos + 1) % kFftSize;
            if (++sinceFft >= kFftHop) {
                sinceFft = 0;
                analyze();
            }
        }
    }

    void analyze() {
        std::vector<std::complex<float>> buf(kFftSize);
        for (int i = 0; i < kFftSize; ++i) { // 最旧采样在前
            int idx = (writePos + i) % kFftSize;
            buf[i] = ring[idx] * window[i];
        }
        fft(buf);
        constexpr int bands = AudioSpectrum::kBandCount;
        for (int b = 0; b < bands; ++b) {
            float sum = 0.0f;
            for (int k = binLo[b]; k <= binHi[b]; ++k)
                sum += std::abs(buf[k]);
            // Hann 窗相干增益 0.5、单侧谱乘 2：mag 近似正弦分量幅值（满幅 = 1）
            float mag = sum / (binHi[b] - binLo[b] + 1) * 4.0f / kFftSize;
            float db = 20.0f * std::log10(mag + 1e-9f) + b * 2.0f; // 高频补偿粉噪倾斜
            float level = std::clamp((db - kMinDb) / (kMaxDb - kMinDb), 0.0f, 1.0f);
            // 上升立即、下降平滑
            smooth[b] = level > smooth[b] ? level
                                          : smooth[b] * kRelease + level * (1.0f - kRelease);
            (*out)[b].store(smooth[b], std::memory_order_relaxed);
        }
    }

    void publishZeros() {
        for (auto& v : *out)
            v.store(0.0f, std::memory_order_relaxed);
        for (auto& s : smooth)
            s = 0.0f;
    }
};

} // namespace

struct AudioSpectrum::SessionState {
    explicit SessionState(AudioSessionTarget initialTarget)
        : target(std::move(initialTarget)),
          stopEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}

    ~SessionState() {
        if (stopEvent)
            CloseHandle(stopEvent);
    }

    std::atomic<bool> stop{false};
    std::atomic<bool> reconnectRequested{false};
    HANDLE stopEvent = nullptr;
    std::array<std::atomic<float>, AudioSpectrum::kBandCount> bands{};
    mutable std::mutex targetMutex;
    AudioSessionTarget target;
    mutable std::mutex diagMutex;
    AudioSpectrumDiagnostics diag;
    std::mutex doneMutex;
    std::condition_variable doneCv;
    bool finished = false;
};

AudioSpectrum::~AudioSpectrum() {
    stop();
}

void AudioSpectrum::start() {
    if (thread_.joinable())
        return;
    std::shared_ptr<SessionState> state;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        state = std::make_shared<SessionState>(target_);
        state_ = state;
    }
    thread_ = std::thread([state = std::move(state)] { runSession(state); });
}

void AudioSpectrum::stop() {
    std::shared_ptr<SessionState> state;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        state = std::move(state_);
        if (state) {
            std::lock_guard<std::mutex> diagLock(state->diagMutex);
            lastDiag_ = state->diag;
            lastDiag_.audioActive = false;
        }
    }
    if (state) {
        state->stop.store(true, std::memory_order_release);
        if (state->stopEvent)
            SetEvent(state->stopEvent);
        for (auto& v : state->bands)
            v.store(0.0f, std::memory_order_relaxed);
    }
    if (!thread_.joinable())
        return;
    bool exited = true;
    if (state) {
        std::unique_lock<std::mutex> lock(state->doneMutex);
        exited =
            state->doneCv.wait_for(lock, kStopJoinTimeout, [&] { return state->finished; });
    }
    if (exited) {
        thread_.join();
    } else {
        // 进程级回环 COM 调用在系统音频服务异常或长时间运行后可能阻塞不返回；
        // 捕获线程仅访问共享状态、不持有 this，超时后分离以避免锁死主线程和退出流程。
        runtime_log::writef(L"[spectrum] stop timed out after %lldms; detaching capture thread",
                            static_cast<long long>(kStopJoinTimeout.count()));
        thread_.detach();
    }
}

void AudioSpectrum::setTarget(AudioSessionTarget target) {
    if (target.empty())
        return;

    std::shared_ptr<SessionState> state;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (target_ != target) {
            target_ = target;
            changed = true;
        }
        state = state_;
    }
    if (changed && state) {
        {
            std::lock_guard<std::mutex> lock(state->targetMutex);
            state->target = std::move(target);
        }
        state->reconnectRequested.store(true, std::memory_order_release);
    }
}

void AudioSpectrum::setTargetProcessName(const std::wstring& processName) {
    if (processName.empty())
        return;
    AudioSessionTarget target;
    target.processNames.push_back(processName);
    setTarget(std::move(target));
}

void AudioSpectrum::requestReconnect() {
    std::shared_ptr<SessionState> state;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        state = state_;
    }
    if (state)
        state->reconnectRequested.store(true, std::memory_order_release);
}

std::array<float, AudioSpectrum::kBandCount> AudioSpectrum::bands() const {
    std::shared_ptr<SessionState> state;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        state = state_;
    }
    std::array<float, kBandCount> r{};
    if (!state || state->stop.load(std::memory_order_acquire))
        return r;
    for (int i = 0; i < kBandCount; ++i)
        r[i] = state->bands[i].load(std::memory_order_relaxed);
    return r;
}

AudioSpectrumDiagnostics AudioSpectrum::diagnostics() const {
    std::shared_ptr<SessionState> state;
    AudioSpectrumDiagnostics fallback;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        state = state_;
        if (!state)
            fallback = lastDiag_;
    }
    if (!state)
        return fallback;
    std::lock_guard<std::mutex> lock(state->diagMutex);
    return state->diag;
}

void AudioSpectrum::runSession(const std::shared_ptr<SessionState>& state) {
    struct FinishedGuard {
        const std::shared_ptr<SessionState>& state;
        ~FinishedGuard() {
            {
                std::lock_guard<std::mutex> lock(state->doneMutex);
                state->finished = true;
            }
            state->doneCv.notify_all();
        }
    } finishedGuard{state};

    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    auto sleepOrStop = [&state](DWORD ms) {
        // 分段等待以便 stop() 与 reconnectRequested 快速响应
        for (DWORD t = 0; t < ms && !state->stop.load(std::memory_order_acquire) &&
                          !state->reconnectRequested.load(std::memory_order_acquire);
             t += 100) {
            const DWORD step = std::min<DWORD>(100, ms - t);
            if (state->stopEvent)
                WaitForSingleObject(state->stopEvent, step);
            else
                Sleep(step);
        }
    };

    std::wstring loggedTarget;
    DWORD loggedPid = 0;
    std::wstring loggedSource;
    HRESULT loggedErrorHr = S_OK;
    DWORD loggedErrorPid = 0;
    DWORD loggedAudioPid = 0;

    while (!state->stop.load(std::memory_order_acquire)) {
        state->reconnectRequested.store(false, std::memory_order_release);
        AudioSessionTarget target;
        {
            std::lock_guard<std::mutex> lock(state->targetMutex);
            target = state->target;
        }
        const std::wstring targetDesc = describeTarget(target);
        // 优先使用当前目标播放器的音频会话，避免命中同包族启动器或同名辅助进程。
        // 尚未创建音频会话时再回退到进程树扫描。
        const wchar_t* sourceTag = L"none";
        DWORD pid = findPlayerAudioPid(target, sourceTag);
        if (state->stop.load(std::memory_order_acquire))
            break;
        if (!pid) {
            pid = findProcessRootPid(target);
            if (pid)
                sourceTag = L"process-root";
        }
        if (state->stop.load(std::memory_order_acquire))
            break;
        if (!pid) {
            {
                std::lock_guard<std::mutex> lock(state->diagMutex);
                state->diag.targetDescription = targetDesc;
                state->diag.attachedPid = 0;
                state->diag.attachedExe.clear();
                state->diag.attachSource = L"none";
                state->diag.audioActive = false;
            }
            if (loggedTarget != targetDesc || loggedPid != 0 || loggedSource != L"none") {
                runtime_log::writef(L"[spectrum] no-target-pid target=%s", targetDesc.c_str());
                loggedTarget = targetDesc;
                loggedPid = 0;
                loggedSource = L"none";
                loggedAudioPid = 0;
            }
            for (auto& v : state->bands)
                v.store(0.0f, std::memory_order_relaxed);
            sleepOrStop(2000);
            continue;
        }
        if (loggedTarget != targetDesc || loggedPid != pid || loggedSource != sourceTag) {
            const std::wstring exe = processExeName(pid);
            {
                std::lock_guard<std::mutex> lock(state->diagMutex);
                state->diag.targetDescription = targetDesc;
                state->diag.attachedPid = pid;
                state->diag.attachedExe = exe;
                state->diag.attachSource = sourceTag;
                state->diag.audioActive = false;
            }
            runtime_log::writef(L"[spectrum] attach pid=%lu source=%s exe=%s target=%s",
                                static_cast<unsigned long>(pid), sourceTag, exe.c_str(),
                                targetDesc.c_str());
            loggedTarget = targetDesc;
            loggedPid = pid;
            loggedSource = sourceTag;
            loggedErrorHr = S_OK;
            loggedErrorPid = 0;
            if (loggedAudioPid != pid)
                loggedAudioPid = 0;
        }

        // ---- 激活进程级回环虚拟设备（仅捕获 pid 进程树）----
        AUDIOCLIENT_ACTIVATION_PARAMS actParams{};
        actParams.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
        actParams.ProcessLoopbackParams.ProcessLoopbackMode =
            PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;
        actParams.ProcessLoopbackParams.TargetProcessId = pid;

        PROPVARIANT pv{};
        pv.vt = VT_BLOB;
        pv.blob.cbSize = sizeof(actParams);
        pv.blob.pBlobData = reinterpret_cast<BYTE*>(&actParams);

        auto* handler = new ActivateHandler();
        IActivateAudioInterfaceAsyncOperation* op = nullptr;
        HRESULT hr = handler->eventHandle()
            ? ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK,
                                          __uuidof(IAudioClient), &pv, handler, &op)
            : E_OUTOFMEMORY;
        IAudioClient* client = nullptr;
        if (SUCCEEDED(hr))
            handler->waitAndTake(5000, state->stopEvent, hr, client);
        handler->Release();
        releaseCom(op);
        if (state->stop.load(std::memory_order_acquire)) {
            releaseCom(client);
            break;
        }
        if (FAILED(hr) || !client) {
            {
                std::lock_guard<std::mutex> lock(state->diagMutex);
                state->diag.lastErrorStage = L"activate";
                state->diag.lastErrorHr = hr;
                state->diag.audioActive = false;
            }
            if (loggedErrorPid != pid || loggedErrorHr != hr) {
                char detail[128]{};
                std::snprintf(detail, sizeof(detail), "stage=activate pid=%lu hr=0x%08lX",
                              static_cast<unsigned long>(pid), static_cast<unsigned long>(hr));
                diagnostics::self_healing::record(diagnostics::HealingCategory::WasapiRebuild,
                                                  diagnostics::HealingOutcome::Failed,
                                                  "activate_loopback_failed", detail);
                runtime_log::writef(L"[spectrum] activate-failed pid=%lu hr=0x%08lX",
                                    static_cast<unsigned long>(pid),
                                    static_cast<unsigned long>(hr));
                loggedErrorPid = pid;
                loggedErrorHr = hr;
            }
            releaseCom(client);
            sleepOrStop(2000);
            continue;
        }

        // ---- 初始化捕获（进程回环不支持 GetMixFormat，格式手工指定 + 系统自动转 PCM）----
        WAVEFORMATEX fmt{};
        fmt.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
        fmt.nChannels = 2;
        fmt.nSamplesPerSec = kSampleRate;
        fmt.wBitsPerSample = 32;
        fmt.nBlockAlign = fmt.nChannels * fmt.wBitsPerSample / 8;
        fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;

        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                AUDCLNT_STREAMFLAGS_LOOPBACK |
                                    AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
                                    AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM,
                                2000000, 0, &fmt, nullptr); // 200ms 缓冲
        HANDLE dataReady = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        IAudioCaptureClient* capture = nullptr;
        if (SUCCEEDED(hr))
            hr = dataReady ? client->SetEventHandle(dataReady) : E_OUTOFMEMORY;
        if (SUCCEEDED(hr))
            hr = client->GetService(__uuidof(IAudioCaptureClient),
                                    reinterpret_cast<void**>(&capture));
        if (SUCCEEDED(hr))
            hr = client->Start();

        Analyzer analyzer(&state->bands);
        bool sessionOk = SUCCEEDED(hr);
        if (!sessionOk) {
            std::lock_guard<std::mutex> lock(state->diagMutex);
            state->diag.lastErrorStage = L"initialize";
            state->diag.lastErrorHr = hr;
            state->diag.audioActive = false;
        }
        if (!sessionOk && (loggedErrorPid != pid || loggedErrorHr != hr)) {
            char detail[128]{};
            std::snprintf(detail, sizeof(detail), "stage=initialize pid=%lu hr=0x%08lX",
                          static_cast<unsigned long>(pid), static_cast<unsigned long>(hr));
            diagnostics::self_healing::record(diagnostics::HealingCategory::WasapiRebuild,
                                              diagnostics::HealingOutcome::Failed,
                                              "init_loopback_failed", detail);
            runtime_log::writef(L"[spectrum] init-failed pid=%lu hr=0x%08lX",
                                static_cast<unsigned long>(pid), static_cast<unsigned long>(hr));
            loggedErrorPid = pid;
            loggedErrorHr = hr;
        }

        // ---- 捕获循环：事件驱动取包；静音/暂停时不投递有效包，用等量静音推进分析让频段自然回落 ----
        ULONGLONG lastPacketTick = GetTickCount64();
        bool rebuildForNoData = false;
        bool hadAudioInSession = false;
        while (sessionOk && !state->stop.load(std::memory_order_acquire) &&
               !state->reconnectRequested.load(std::memory_order_acquire)) {
            DWORD wr = WAIT_FAILED;
            if (state->stopEvent) {
                HANDLE handles[2] = {state->stopEvent, dataReady};
                wr = WaitForMultipleObjects(2, handles, FALSE, 200);
                if (wr == WAIT_OBJECT_0)
                    break;
            } else {
                wr = WaitForSingleObject(dataReady, 200);
            }
            if (wr == WAIT_FAILED) {
                sessionOk = false;
                break;
            }
            if (wr == WAIT_TIMEOUT) {
                analyzer.pushSilence(kSampleRate / 5); // 0.2s 静音 -> 按 release 节奏回落
                // 退出/重启或音频会话重建时，进程回环可能不再来有效数据。
                if (GetTickCount64() - lastPacketTick >= kNoDataRebuildMs) {
                    rebuildForNoData = true;
                    break;
                }
                continue;
            }

            UINT32 packet = 0;
            hr = capture->GetNextPacketSize(&packet);
            while (SUCCEEDED(hr) && packet > 0) {
                BYTE* data = nullptr;
                UINT32 frames = 0;
                DWORD flags = 0;
                hr = capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
                if (FAILED(hr))
                    break;
                const bool silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
                if (silent)
                    analyzer.pushSilence(frames);
                else
                    analyzer.push(reinterpret_cast<const float*>(data), frames);
                capture->ReleaseBuffer(frames);
                if (frames > 0 && !silent) {
                    lastPacketTick = GetTickCount64();
                    if (!hadAudioInSession) {
                        hadAudioInSession = true;
                        std::lock_guard<std::mutex> lock(state->diagMutex);
                        state->diag.audioActive = true;
                        state->diag.lastErrorStage.clear();
                        state->diag.lastErrorHr = S_OK;
                    }
                    if (loggedAudioPid != pid) {
                        runtime_log::writef(L"[spectrum] audio-active pid=%lu",
                                            static_cast<unsigned long>(pid));
                        loggedAudioPid = pid;
                    }
                }
                hr = capture->GetNextPacketSize(&packet);
            }
            if (FAILED(hr)) {
                sessionOk = false;
                std::lock_guard<std::mutex> lock(state->diagMutex);
                state->diag.lastErrorStage = L"capture";
                state->diag.lastErrorHr = hr;
                state->diag.audioActive = false;
            } else if (GetTickCount64() - lastPacketTick >= kNoDataRebuildMs) {
                rebuildForNoData = true;
                break;
            }
        }

        if (rebuildForNoData && !state->stop.load(std::memory_order_acquire)) {
            uint64_t rebuilds = 0;
            {
                std::lock_guard<std::mutex> lock(state->diagMutex);
                state->diag.audioActive = false;
                rebuilds = ++state->diag.noDataRebuildCount;
            }
            if (hadAudioInSession) {
                diagnostics::self_healing::record(
                    diagnostics::HealingCategory::WasapiRebuild,
                    diagnostics::HealingOutcome::Recovered, "no_data_rebuild",
                    "pid=" + std::to_string(pid) + " target=" + text_encoding::toUtf8(targetDesc) +
                        " count=" + std::to_string(rebuilds));
            }
        }

        client->Stop();
        releaseCom(capture);
        releaseCom(client);
        if (dataReady)
            CloseHandle(dataReady);
        analyzer.publishZeros();
        if (!state->stop.load(std::memory_order_acquire) &&
            !state->reconnectRequested.load(std::memory_order_acquire))
            sleepOrStop(1000); // 会话断开（QQ 重启等）后重建
    }

    CoUninitialize();
}
