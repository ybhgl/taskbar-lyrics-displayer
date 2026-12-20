#include "media/smtc_ipc.h"

#include <algorithm>
#include <cstring>
#include <limits>

namespace smtc_ipc {

namespace {

static_assert(sizeof(wchar_t) == 2, "IPC 文本按 UTF-16 编码单元传输");

constexpr size_t kFrameHeaderBytes = 4;

bool validPlayer(uint8_t value) {
    return value <= static_cast<uint8_t>(SmtcPlayerType::Generic);
}

bool validStatus(uint8_t value) {
    return value <= static_cast<uint8_t>(PlaybackStatus::Other);
}

void writePlayback(Writer& writer, const smtc::PlaybackSample& sample) {
    writer.boolean(sample.valid);
    writer.u8(static_cast<uint8_t>(sample.status));
    writer.boolean(sample.hasControls);
    writer.boolean(sample.canPrev);
    writer.boolean(sample.canPlayPause);
    writer.boolean(sample.canNext);
    writer.boolean(sample.canSeek);
    writer.boolean(sample.canRepeat);
}

bool readPlayback(Reader& reader, smtc::PlaybackSample& sample) {
    uint8_t status = 0;
    if (!reader.boolean(sample.valid) || !reader.u8(status) || !validStatus(status) ||
        !reader.boolean(sample.hasControls) || !reader.boolean(sample.canPrev) ||
        !reader.boolean(sample.canPlayPause) || !reader.boolean(sample.canNext) ||
        !reader.boolean(sample.canSeek) || !reader.boolean(sample.canRepeat))
        return false;
    sample.status = static_cast<PlaybackStatus>(status);
    return true;
}

void writeTimeline(Writer& writer, const smtc::TimelineSample& sample) {
    writer.boolean(sample.valid);
    writer.i64(sample.positionMs);
    writer.i64(sample.durationMs);
    writer.i64(sample.anchorUtcMs);
    writer.boolean(sample.settled);
}

bool readTimeline(Reader& reader, smtc::TimelineSample& sample) {
    return reader.boolean(sample.valid) && reader.i64(sample.positionMs) &&
           reader.i64(sample.durationMs) && reader.i64(sample.anchorUtcMs) &&
           reader.boolean(sample.settled);
}

void writeRules(Writer& writer, const std::vector<GenericSmtcAppRule>& rules) {
    writer.u32(static_cast<uint32_t>(rules.size()));
    for (const auto& rule : rules) {
        writer.text(rule.sourceId);
        writer.text(rule.processName);
        writer.text(rule.packageFamilyName);
    }
}

bool readRules(Reader& reader, std::vector<GenericSmtcAppRule>& rules) {
    uint32_t count = 0;
    if (!reader.u32(count))
        return false;
    rules.clear();
    for (uint32_t i = 0; i < count; ++i) {
        GenericSmtcAppRule rule;
        if (!reader.text(rule.sourceId) || !reader.text(rule.processName) ||
            !reader.text(rule.packageFamilyName))
            return false;
        rules.push_back(std::move(rule));
    }
    return true;
}

void writeTexts(Writer& writer, const std::vector<std::wstring>& values) {
    writer.u32(static_cast<uint32_t>(values.size()));
    for (const auto& value : values)
        writer.text(value);
}

bool readTexts(Reader& reader, std::vector<std::wstring>& values) {
    uint32_t count = 0;
    if (!reader.u32(count))
        return false;
    values.clear();
    for (uint32_t i = 0; i < count; ++i) {
        std::wstring value;
        if (!reader.text(value))
            return false;
        values.push_back(std::move(value));
    }
    return true;
}

bool readAll(HANDLE pipe, void* buffer, size_t size) {
    auto* out = static_cast<uint8_t*>(buffer);
    size_t received = 0;
    while (received < size) {
        DWORD chunk = 0;
        const DWORD wanted = static_cast<DWORD>(
            std::min<size_t>(size - received, std::numeric_limits<DWORD>::max()));
        if (!ReadFile(pipe, out + received, wanted, &chunk, nullptr) || chunk == 0)
            return false;
        received += chunk;
    }
    return true;
}

template <typename Decode>
bool decodeWhole(const std::vector<uint8_t>& payload, Decode&& decode) {
    Reader reader(payload.data(), payload.size());
    return decode(reader) && reader.done();
}

} // namespace

Writer::Writer(MessageType type) {
    buffer_.resize(kFrameHeaderBytes);
    buffer_.push_back(static_cast<uint8_t>(type));
}

void Writer::raw(const void* data, size_t size) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    buffer_.insert(buffer_.end(), bytes, bytes + size);
}

void Writer::u8(uint8_t value) { buffer_.push_back(value); }
void Writer::u32(uint32_t value) { raw(&value, sizeof(value)); }
void Writer::u64(uint64_t value) { raw(&value, sizeof(value)); }
void Writer::i32(int32_t value) { raw(&value, sizeof(value)); }
void Writer::i64(int64_t value) { raw(&value, sizeof(value)); }
void Writer::boolean(bool value) { buffer_.push_back(value ? 1 : 0); }

void Writer::text(const std::wstring& value) {
    u32(static_cast<uint32_t>(value.size()));
    raw(value.data(), value.size() * sizeof(wchar_t));
}

void Writer::bytes(const std::vector<uint8_t>& value) {
    u32(static_cast<uint32_t>(value.size()));
    raw(value.data(), value.size());
}

const std::vector<uint8_t>& Writer::frame() {
    const uint32_t length = static_cast<uint32_t>(buffer_.size() - kFrameHeaderBytes);
    std::memcpy(buffer_.data(), &length, sizeof(length));
    return buffer_;
}

bool Reader::raw(void* out, size_t size) {
    if (size > size_ - offset_)
        return false;
    std::memcpy(out, data_ + offset_, size);
    offset_ += size;
    return true;
}

bool Reader::u8(uint8_t& value) { return raw(&value, sizeof(value)); }
bool Reader::u32(uint32_t& value) { return raw(&value, sizeof(value)); }
bool Reader::u64(uint64_t& value) { return raw(&value, sizeof(value)); }
bool Reader::i32(int32_t& value) { return raw(&value, sizeof(value)); }
bool Reader::i64(int64_t& value) { return raw(&value, sizeof(value)); }

bool Reader::boolean(bool& value) {
    uint8_t byte = 0;
    if (!u8(byte) || byte > 1)
        return false;
    value = byte != 0;
    return true;
}

bool Reader::text(std::wstring& value) {
    uint32_t count = 0;
    if (!u32(count) || count > (size_ - offset_) / sizeof(wchar_t))
        return false;
    value.resize(count);
    return raw(value.data(), static_cast<size_t>(count) * sizeof(wchar_t));
}

bool Reader::bytes(std::vector<uint8_t>& value) {
    uint32_t count = 0;
    if (!u32(count) || count > size_ - offset_)
        return false;
    value.resize(count);
    return raw(value.data(), count);
}

Writer encodeSelectionConfig(const SmtcSelectionConfig& config) {
    Writer writer(MessageType::SelectionConfig);
    const auto& filter = config.genericFilter;
    writer.boolean(filter.enabled);
    writer.u8(static_cast<uint8_t>(filter.mode));
    writeRules(writer, filter.allowList);
    writeRules(writer, filter.blockList);
    writeTexts(writer, config.highPrioritySources);
    return writer;
}

bool decodeSelectionConfig(const std::vector<uint8_t>& payload, SmtcSelectionConfig& config) {
    return decodeWhole(payload, [&](Reader& reader) {
        auto& filter = config.genericFilter;
        uint8_t mode = 0;
        if (!reader.boolean(filter.enabled) || !reader.u8(mode) ||
            mode > static_cast<uint8_t>(GenericSmtcFilterMode::BlockList))
            return false;
        filter.mode = static_cast<GenericSmtcFilterMode>(mode);
        return readRules(reader, filter.allowList) && readRules(reader, filter.blockList) &&
               readTexts(reader, config.highPrioritySources);
    });
}

Writer encodeSelectSource(const std::wstring& appUserModelId) {
    Writer writer(MessageType::SelectSource);
    writer.text(appUserModelId);
    return writer;
}

bool decodeSelectSource(const std::vector<uint8_t>& payload, std::wstring& appUserModelId) {
    return decodeWhole(payload, [&](Reader& reader) { return reader.text(appUserModelId); });
}

Writer encodeControl(const ControlCommand& command) {
    Writer writer(MessageType::Control);
    writer.u8(static_cast<uint8_t>(command.action));
    writer.u64(command.hostSession);
    writer.i64(command.positionMs);
    writer.i32(command.repeatMode);
    writer.boolean(command.shuffle);
    writer.i32(command.playMode);
    writer.i32(command.baseMode);
    writer.u8(static_cast<uint8_t>(command.player));
    writer.u8(static_cast<uint8_t>(command.status));
    writer.boolean(command.canPrev);
    writer.boolean(command.canPlayPause);
    writer.boolean(command.canNext);
    return writer;
}

bool decodeControl(const std::vector<uint8_t>& payload, ControlCommand& command) {
    return decodeWhole(payload, [&](Reader& reader) {
        uint8_t action = 0;
        uint8_t player = 0;
        uint8_t status = 0;
        if (!reader.u8(action) || action > static_cast<uint8_t>(ControlAction::Seek) ||
            !reader.u64(command.hostSession) || !reader.i64(command.positionMs) ||
            !reader.i32(command.repeatMode) || !reader.boolean(command.shuffle) ||
            !reader.i32(command.playMode) || !reader.i32(command.baseMode) ||
            !reader.u8(player) || !validPlayer(player) || !reader.u8(status) ||
            !validStatus(status) || !reader.boolean(command.canPrev) ||
            !reader.boolean(command.canPlayPause) || !reader.boolean(command.canNext))
            return false;
        command.action = static_cast<ControlAction>(action);
        command.player = static_cast<SmtcPlayerType>(player);
        command.status = static_cast<PlaybackStatus>(status);
        return true;
    });
}

Writer encodeThumbnailRequest(const ThumbnailRequest& request) {
    Writer writer(MessageType::ThumbnailRequest);
    writer.u64(request.generation);
    writer.text(request.source);
    writer.text(request.title);
    writer.text(request.artist);
    writer.text(request.album);
    return writer;
}

bool decodeThumbnailRequest(const std::vector<uint8_t>& payload, ThumbnailRequest& request) {
    return decodeWhole(payload, [&](Reader& reader) {
        return reader.u64(request.generation) && reader.text(request.source) &&
               reader.text(request.title) && reader.text(request.artist) &&
               reader.text(request.album);
    });
}

Writer encodeReady() {
    return Writer(MessageType::Ready);
}

Writer encodeSessionAttached(const SessionAttached& message) {
    Writer writer(MessageType::SessionAttached);
    writer.u64(message.hostSession);
    writer.boolean(message.alive);
    return writer;
}

bool decodeSessionAttached(const std::vector<uint8_t>& payload, SessionAttached& message) {
    return decodeWhole(payload, [&](Reader& reader) {
        return reader.u64(message.hostSession) && reader.boolean(message.alive);
    });
}

Writer encodePlaybackReport(const PlaybackReport& report) {
    Writer writer(MessageType::PlaybackReport);
    writer.u64(report.hostSession);
    writer.i64(report.readUtcMs);
    writePlayback(writer, report.playback);
    writeTimeline(writer, report.timeline);
    return writer;
}

bool decodePlaybackReport(const std::vector<uint8_t>& payload, PlaybackReport& report) {
    return decodeWhole(payload, [&](Reader& reader) {
        return reader.u64(report.hostSession) && reader.i64(report.readUtcMs) &&
               readPlayback(reader, report.playback) && readTimeline(reader, report.timeline);
    });
}

Writer encodeFullReport(const FullReport& report) {
    Writer writer(MessageType::FullReport);
    writer.u64(report.hostSession);
    writer.i64(report.readUtcMs);
    writer.u8(static_cast<uint8_t>(report.identity.player));
    writer.text(report.identity.neteaseSongId);
    writer.text(report.identity.sourceAppUserModelId);
    writer.boolean(report.identity.enhancedSmtc);
    writer.boolean(report.mediaPropertiesChanged);
    writer.boolean(report.metadataRead);
    writer.boolean(report.metadataFieldsRead);
    writer.text(report.title);
    writer.text(report.artist);
    writer.text(report.album);
    writer.text(report.albumArtist);
    writer.boolean(report.hasNeteaseSongId);
    writer.text(report.neteaseSongId);
    writer.boolean(report.samplesRead);
    writeTimeline(writer, report.timeline);
    writePlayback(writer, report.playback);
    writer.boolean(report.playbackInfoPresent);
    writer.boolean(report.repeatRead);
    writer.i32(report.reportedRepeat);
    writer.boolean(report.shuffleReported);
    writer.boolean(report.shuffle);
    return writer;
}

bool decodeFullReport(const std::vector<uint8_t>& payload, FullReport& report) {
    return decodeWhole(payload, [&](Reader& reader) {
        uint8_t player = 0;
        if (!reader.u64(report.hostSession) || !reader.i64(report.readUtcMs) ||
            !reader.u8(player) || !validPlayer(player) ||
            !reader.text(report.identity.neteaseSongId) ||
            !reader.text(report.identity.sourceAppUserModelId) ||
            !reader.boolean(report.identity.enhancedSmtc) ||
            !reader.boolean(report.mediaPropertiesChanged) ||
            !reader.boolean(report.metadataRead) || !reader.boolean(report.metadataFieldsRead) ||
            !reader.text(report.title) || !reader.text(report.artist) ||
            !reader.text(report.album) || !reader.text(report.albumArtist) ||
            !reader.boolean(report.hasNeteaseSongId) || !reader.text(report.neteaseSongId) ||
            !reader.boolean(report.samplesRead) || !readTimeline(reader, report.timeline) ||
            !readPlayback(reader, report.playback) ||
            !reader.boolean(report.playbackInfoPresent) || !reader.boolean(report.repeatRead) ||
            !reader.i32(report.reportedRepeat) || !reader.boolean(report.shuffleReported) ||
            !reader.boolean(report.shuffle))
            return false;
        report.identity.player = static_cast<SmtcPlayerType>(player);
        return true;
    });
}

Writer encodeSourceList(const SmtcSourceSelection& selection) {
    Writer writer(MessageType::SourceList);
    writer.u32(static_cast<uint32_t>(selection.available.size()));
    for (const auto& source : selection.available) {
        writer.text(source.appUserModelId);
        writer.u8(static_cast<uint8_t>(source.player));
    }
    writer.text(selection.preferredAppUserModelId);
    return writer;
}

bool decodeSourceList(const std::vector<uint8_t>& payload, SmtcSourceSelection& selection) {
    return decodeWhole(payload, [&](Reader& reader) {
        uint32_t count = 0;
        if (!reader.u32(count))
            return false;
        selection.available.clear();
        for (uint32_t i = 0; i < count; ++i) {
            SmtcPlaybackSource source;
            uint8_t player = 0;
            if (!reader.text(source.appUserModelId) || !reader.u8(player) || !validPlayer(player))
                return false;
            source.player = static_cast<SmtcPlayerType>(player);
            selection.available.push_back(std::move(source));
        }
        return reader.text(selection.preferredAppUserModelId);
    });
}

Writer encodeObservedGenericSources(const std::vector<std::wstring>& sources) {
    Writer writer(MessageType::ObservedGenericSources);
    writeTexts(writer, sources);
    return writer;
}

bool decodeObservedGenericSources(const std::vector<uint8_t>& payload,
                                  std::vector<std::wstring>& sources) {
    return decodeWhole(payload, [&](Reader& reader) { return readTexts(reader, sources); });
}

Writer encodeThumbnail(const ThumbnailResult& result) {
    Writer writer(MessageType::Thumbnail);
    writer.u64(result.generation);
    writer.u64(result.sequence);
    writer.u8(static_cast<uint8_t>(result.outcome));
    writer.bytes(result.bytes ? *result.bytes : std::vector<uint8_t>{});
    return writer;
}

bool decodeThumbnail(const std::vector<uint8_t>& payload, ThumbnailResult& result) {
    return decodeWhole(payload, [&](Reader& reader) {
        uint8_t outcome = 0;
        auto bytes = std::make_shared<std::vector<uint8_t>>();
        if (!reader.u64(result.generation) || !reader.u64(result.sequence) ||
            !reader.u8(outcome) || outcome > static_cast<uint8_t>(ThumbnailOutcome::Loaded) ||
            !reader.bytes(*bytes))
            return false;
        result.outcome = static_cast<ThumbnailOutcome>(outcome);
        // 只有成功读取的封面携带字节，其余结果的负载必须为空。
        if ((result.outcome == ThumbnailOutcome::Loaded) == bytes->empty())
            return false;
        result.bytes = result.outcome == ThumbnailOutcome::Loaded ? std::move(bytes) : nullptr;
        return true;
    });
}

Writer encodeControlResult(const ControlResult& result) {
    Writer writer(MessageType::ControlResult);
    writer.i32(result.failedPlayMode);
    return writer;
}

bool decodeControlResult(const std::vector<uint8_t>& payload, ControlResult& result) {
    return decodeWhole(payload, [&](Reader& reader) { return reader.i32(result.failedPlayMode); });
}

Writer encodeLog(const std::wstring& line) {
    Writer writer(MessageType::Log);
    writer.text(line);
    return writer;
}

bool decodeLog(const std::vector<uint8_t>& payload, std::wstring& line) {
    return decodeWhole(payload, [&](Reader& reader) { return reader.text(line); });
}

Writer encodeKugouTimelineConfig(const std::wstring& executablePath) {
    Writer writer(MessageType::KugouTimelineConfig);
    writer.text(executablePath);
    return writer;
}

bool decodeKugouTimelineConfig(const std::vector<uint8_t>& payload, std::wstring& executablePath) {
    return decodeWhole(payload, [&](Reader& reader) { return reader.text(executablePath); });
}

Writer encodeKugouTimelineStatus(KugouTimelineState state) {
    Writer writer(MessageType::KugouTimelineStatus);
    writer.u8(static_cast<uint8_t>(state));
    return writer;
}

bool decodeKugouTimelineStatus(const std::vector<uint8_t>& payload, KugouTimelineState& state) {
    return decodeWhole(payload, [&](Reader& reader) {
        uint8_t value = 0;
        if (!reader.u8(value) || value > static_cast<uint8_t>(KugouTimelineState::Failed))
            return false;
        state = static_cast<KugouTimelineState>(value);
        return true;
    });
}

bool writeFrame(HANDLE pipe, const std::vector<uint8_t>& frame) {
    size_t sent = 0;
    while (sent < frame.size()) {
        DWORD chunk = 0;
        const DWORD wanted = static_cast<DWORD>(
            std::min<size_t>(frame.size() - sent, std::numeric_limits<DWORD>::max()));
        if (!WriteFile(pipe, frame.data() + sent, wanted, &chunk, nullptr) || chunk == 0)
            return false;
        sent += chunk;
    }
    return true;
}

bool readFrame(HANDLE pipe, MessageType& type, std::vector<uint8_t>& payload) {
    uint32_t length = 0;
    if (!readAll(pipe, &length, sizeof(length)) || length == 0 || length > kMaxFrameBytes)
        return false;
    std::vector<uint8_t> body(length);
    if (!readAll(pipe, body.data(), body.size()))
        return false;
    type = static_cast<MessageType>(body.front());
    payload.assign(body.begin() + 1, body.end());
    return true;
}

bool parseFrame(const std::vector<uint8_t>& frame, MessageType& type,
                std::vector<uint8_t>& payload) {
    uint32_t length = 0;
    if (frame.size() < kFrameHeaderBytes)
        return false;
    std::memcpy(&length, frame.data(), sizeof(length));
    if (length == 0 || length > kMaxFrameBytes || length != frame.size() - kFrameHeaderBytes)
        return false;
    type = static_cast<MessageType>(frame[kFrameHeaderBytes]);
    payload.assign(frame.begin() + kFrameHeaderBytes + 1, frame.end());
    return true;
}

} // namespace smtc_ipc
