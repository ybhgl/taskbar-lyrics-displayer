#include "lyric/ai_syllable_timing.h"

#include "logging/runtime_logger.h"
#include "lyric/ai_chat_client.h"
#include "lyric/lyric_http.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <thread>
#include <utility>

namespace {

using json = nlohmann::json;

constexpr long kRequestTimeoutMs = 60000;
constexpr int kCacheVersion = 1;
constexpr int kMaxSyllablesPerToken = 16;

uint64_t fnv1a(uint64_t hash, const std::wstring& text) {
    for (const wchar_t c : text) {
        hash ^= static_cast<uint16_t>(c);
        hash *= 1099511628211ull;
    }
    hash ^= 0x0A;
    hash *= 1099511628211ull;
    return hash;
}

// 按行号、词元和模型区分缓存；歌词内容或模型变化后重新估算。
std::wstring cachePath(const AiSyllableRequest& request) {
    if (request.cacheDir.empty())
        return {};
    uint64_t hash = fnv1a(14695981039346656037ull, request.service.model);
    for (size_t i = 0; i < request.lines.size(); ++i) {
        if (request.lines[i].empty())
            continue;
        hash = fnv1a(hash, std::to_wstring(i));
        for (const auto& token : request.lines[i])
            hash = fnv1a(hash, token);
    }
    wchar_t hex[17] = {};
    swprintf_s(hex, L"%016llx", static_cast<unsigned long long>(hash));
    return request.cacheDir + L"\\" + hex + L".json";
}

json countsJson(const std::vector<std::vector<uint8_t>>& counts) {
    json lines = json::array();
    for (size_t i = 0; i < counts.size(); ++i) {
        if (!counts[i].empty())
            lines.push_back({{"i", i}, {"counts", counts[i]}});
    }
    return lines;
}

bool loadCache(const std::wstring& path, const AiSyllableRequest& request,
               AiSyllableResult& result) {
    try {
        std::ifstream file(std::filesystem::path(path), std::ios::binary);
        if (!file)
            return false;
        const std::string content{std::istreambuf_iterator<char>(file),
                                  std::istreambuf_iterator<char>()};
        const json value = json::parse(content, nullptr, false);
        if (value.is_discarded() || !value.is_object() ||
            value.value("version", 0) != kCacheVersion)
            return false;
        return ai_syllable_timing::parseResponse(content, request.lines, result.counts);
    } catch (...) {
        return false;
    }
}

void saveCache(const std::wstring& path, const AiSyllableRequest& request,
               const AiSyllableResult& result) {
    try {
        std::filesystem::create_directories(std::filesystem::path(path).parent_path());
        json value;
        value["version"] = kCacheVersion;
        value["model"] = lyric_detail::toUtf8(request.service.model);
        value["lines"] = countsJson(result.counts);
        ai_chat::writeFileAtomic(path, value.dump(-1, ' ', false, json::error_handler_t::replace));
    } catch (...) {
    }
}

constexpr char kSystemPrompt[] =
    "你为歌词软件估算逐字高亮的演唱节奏。输入的 lines 中每行给出行号 i 和按顺序排列的发音词元 "
    "tokens。请为每个词元给出演唱时的音节数，counts 的顺序和数量必须与 tokens 完全一致，"
    "不要合并或拆分词元：英语等拉丁字母、希腊字母和西里尔字母单词按音节计（例如 beautiful 为 3，"
    "strength 为 1）；日语按拍计，汉字按该行语境中的读音拍数计（例如读作こころ的「心」为 3），"
    "拗音的小写假名ゃゅょぁぃぅぇぉゎ计 0，促音っ、长音ー和拨音ん各计 1；中文汉字、韩文谚文和"
    "其他单字各计 1；数字按读法计。只输出 JSON 对象，格式为 "
    "{\"lines\":[{\"i\":行号,\"counts\":[整数]}]}，不要输出 Markdown 代码块或其他说明。";

void fetchFromService(const AiSyllableRequest& request, std::atomic<bool>& shutdown,
                      const std::atomic<bool>& cancel, AiSyllableResult& result) {
    json lines = json::array();
    for (size_t i = 0; i < request.lines.size(); ++i) {
        if (request.lines[i].empty())
            continue;
        json tokens = json::array();
        for (const auto& token : request.lines[i])
            tokens.push_back(lyric_detail::toUtf8(token));
        lines.push_back({{"i", i}, {"tokens", std::move(tokens)}});
    }
    json input;
    input["lines"] = std::move(lines);

    json systemMessage;
    systemMessage["role"] = "system";
    systemMessage["content"] = kSystemPrompt;
    json userMessage;
    userMessage["role"] = "user";
    userMessage["content"] = input.dump(-1, ' ', false, json::error_handler_t::replace);
    json body;
    body["model"] = lyric_detail::toUtf8(request.service.model);
    body["messages"] = json::array();
    body["messages"].push_back(std::move(systemMessage));
    body["messages"].push_back(std::move(userMessage));

    const ai_chat::HttpResponse response =
        ai_chat::postChatCompletion(request.service, body, shutdown, kRequestTimeoutMs, &cancel);
    result.httpStatus = response.statusCode;
    result.networkError = static_cast<int>(response.curlResult);
    std::string content;
    result.error = ai_chat::responseContent(response, content);
    if (!result.error.empty())
        return;
    if (!ai_syllable_timing::parseResponse(content, request.lines, result.counts)) {
        result.error = L"AI 返回的音节估算格式无法识别";
        return;
    }
    result.ok = true;
}

struct DoneFlag {
    std::shared_ptr<std::atomic<bool>> value;
    ~DoneFlag() { value->store(true); }
};

} // namespace

namespace ai_syllable_timing {

bool parseResponse(const std::string& content,
                   const std::vector<std::vector<std::wstring>>& lines,
                   std::vector<std::vector<uint8_t>>& out) {
    out.assign(lines.size(), {});
    const size_t begin = content.find('{');
    const size_t end = content.rfind('}');
    if (begin == std::string::npos || end == std::string::npos || end < begin)
        return false;
    const json value = json::parse(content.substr(begin, end - begin + 1), nullptr, false);
    if (value.is_discarded() || !value.is_object() || !value.contains("lines") ||
        !value["lines"].is_array())
        return false;
    size_t accepted = 0;
    for (const auto& item : value["lines"]) {
        if (!item.is_object() || !item.contains("i") || !item["i"].is_number_unsigned() ||
            !item.contains("counts") || !item["counts"].is_array())
            continue;
        const auto index = item["i"].get<uint64_t>();
        if (index >= lines.size() || lines[index].empty() || !out[index].empty())
            continue;
        const json& counts = item["counts"];
        if (counts.size() != lines[index].size())
            continue;
        std::vector<uint8_t> parsed;
        parsed.reserve(counts.size());
        for (const auto& count : counts) {
            if (!count.is_number_integer() || count.get<int64_t>() < 0 ||
                count.get<int64_t>() > kMaxSyllablesPerToken)
                break;
            parsed.push_back(static_cast<uint8_t>(count.get<int64_t>()));
        }
        if (parsed.size() != counts.size())
            continue;
        out[index] = std::move(parsed);
        ++accepted;
    }
    return accepted > 0;
}

} // namespace ai_syllable_timing

struct AiSyllableTimingProvider::Impl {
    struct Worker {
        uint64_t id = 0;
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> done = std::make_shared<std::atomic<bool>>(false);
        std::shared_ptr<std::atomic<bool>> cancel = std::make_shared<std::atomic<bool>>(false);
    };

    std::atomic<bool> shutdown{false};
    std::atomic<uint64_t> nextId{0};
    std::mutex mutex;
    std::vector<Worker> workers;

    ~Impl() {
        shutdown.store(true);
        std::vector<Worker> toJoin;
        {
            std::lock_guard<std::mutex> lock(mutex);
            for (auto& worker : workers)
                worker.cancel->store(true);
            toJoin = std::move(workers);
        }
        for (auto& worker : toJoin) {
            if (worker.thread.joinable())
                worker.thread.join();
        }
    }

    void push(Worker worker) {
        std::lock_guard<std::mutex> lock(mutex);
        std::erase_if(workers, [](Worker& value) {
            if (!value.done->load())
                return false;
            if (value.thread.joinable())
                value.thread.join();
            return true;
        });
        workers.push_back(std::move(worker));
    }

    void cancel(uint64_t id) {
        if (id == 0)
            return;
        std::lock_guard<std::mutex> lock(mutex);
        for (auto& worker : workers) {
            if (worker.id == id) {
                worker.cancel->store(true);
                break;
            }
        }
    }
};

AiSyllableTimingProvider::AiSyllableTimingProvider() : impl_(std::make_unique<Impl>()) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
}

AiSyllableTimingProvider::~AiSyllableTimingProvider() = default;

void AiSyllableTimingProvider::cancelRequest(uint64_t id) {
    if (impl_)
        impl_->cancel(id);
}

uint64_t AiSyllableTimingProvider::requestAsync(AiSyllableRequest request, ResultCallback cb) {
    Impl* impl = impl_.get();
    Impl::Worker worker;
    worker.id = ++impl->nextId;
    const uint64_t requestId = worker.id;
    auto done = worker.done;
    auto cancel = worker.cancel;
    worker.thread = std::thread([impl, request = std::move(request), cb = std::move(cb),
                                 done, cancel]() mutable {
        DoneFlag doneFlag{done};
        const auto started = std::chrono::steady_clock::now();
        AiSyllableResult result;
        try {
            const std::wstring path = cachePath(request);
            if (!path.empty() && loadCache(path, request, result)) {
                result.ok = true;
                result.fromCache = true;
            } else {
                result = {};
                fetchFromService(request, impl->shutdown, *cancel, result);
                if (result.ok && !path.empty() && !impl->shutdown.load() && !cancel->load())
                    saveCache(path, request, result);
            }
        } catch (...) {
            result = {};
            result.error = L"AI 音节估算失败";
        }
        result.elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now() - started)
                               .count();
        size_t requested = 0;
        size_t filled = 0;
        for (size_t i = 0; i < request.lines.size(); ++i) {
            requested += request.lines[i].empty() ? 0 : 1;
            filled += i < result.counts.size() && !result.counts[i].empty() ? 1 : 0;
        }
        runtime_log::writef(L"[lyric][ai-syllable] result=%ls source=%ls lines=%zu/%zu "
                            L"elapsed=%lldms http=%ld curl=%d error=\"%ls\"",
                            result.ok ? L"success" : L"failed",
                            result.fromCache ? L"cache" : L"service", filled, requested,
                            static_cast<long long>(result.elapsedMs), result.httpStatus,
                            result.networkError, result.error.c_str());
        if (!impl->shutdown.load() && !cancel->load() && cb)
            cb(std::move(result));
    });
    impl_->push(std::move(worker));
    return requestId;
}
