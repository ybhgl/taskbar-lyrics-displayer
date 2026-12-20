#include "test_support.h"

#include "media/smtc_ipc.h"

#include <cstring>

namespace {

// 编码后经完整帧解析，取回类型与负载，覆盖与管道读取相同的帧校验路径。
std::vector<uint8_t> payloadOf(smtc_ipc::Writer writer, smtc_ipc::MessageType expected) {
    smtc_ipc::MessageType type{};
    std::vector<uint8_t> payload;
    EXPECT_TRUE(smtc_ipc::parseFrame(writer.frame(), type, payload));
    EXPECT_EQ(type, expected);
    return payload;
}

} // namespace

TEST_CASE("smtc_ipc.full_report_round_trip") {
    smtc_ipc::FullReport report;
    report.hostSession = 7;
    report.readUtcMs = 1765000000123;
    report.identity.player = SmtcPlayerType::NetEase;
    report.identity.sourceAppUserModelId = L"cloudmusic.exe";
    report.identity.neteaseSongId = L"12345";
    report.identity.enhancedSmtc = true;
    report.mediaPropertiesChanged = true;
    report.metadataRead = true;
    report.metadataFieldsRead = true;
    report.title = L"崖の上のポニョ";
    report.artist = L"久石让";
    report.album = L"专辑";
    report.albumArtist = L"群星";
    report.hasNeteaseSongId = true;
    report.neteaseSongId = L"67890";
    report.samplesRead = true;
    report.timeline = {true, 61000, 166066, 1765000000000};
    report.timeline.settled = false;
    report.playback.valid = true;
    report.playback.status = PlaybackStatus::Paused;
    report.playback.hasControls = true;
    report.playback.canSeek = true;
    report.playbackInfoPresent = true;
    report.repeatRead = true;
    report.reportedRepeat = 2;
    report.shuffleReported = true;
    report.shuffle = true;

    smtc_ipc::FullReport decoded;
    EXPECT_TRUE(smtc_ipc::decodeFullReport(
        payloadOf(smtc_ipc::encodeFullReport(report), smtc_ipc::MessageType::FullReport), decoded));
    EXPECT_EQ(decoded.hostSession, report.hostSession);
    EXPECT_EQ(decoded.readUtcMs, report.readUtcMs);
    EXPECT_EQ(decoded.identity.player, SmtcPlayerType::NetEase);
    EXPECT_EQ(decoded.identity.sourceAppUserModelId, report.identity.sourceAppUserModelId);
    EXPECT_EQ(decoded.identity.neteaseSongId, report.identity.neteaseSongId);
    EXPECT_TRUE(decoded.identity.enhancedSmtc);
    EXPECT_TRUE(decoded.mediaPropertiesChanged);
    EXPECT_EQ(decoded.title, report.title);
    EXPECT_EQ(decoded.artist, report.artist);
    EXPECT_EQ(decoded.album, report.album);
    EXPECT_EQ(decoded.albumArtist, report.albumArtist);
    EXPECT_EQ(decoded.neteaseSongId, report.neteaseSongId);
    EXPECT_EQ(decoded.timeline.positionMs, 61000);
    EXPECT_EQ(decoded.timeline.durationMs, 166066);
    EXPECT_EQ(decoded.timeline.anchorUtcMs, 1765000000000);
    EXPECT_FALSE(decoded.timeline.settled);
    EXPECT_EQ(decoded.playback.status, PlaybackStatus::Paused);
    EXPECT_TRUE(decoded.playback.canSeek);
    EXPECT_FALSE(decoded.playback.canNext);
    EXPECT_EQ(decoded.reportedRepeat, 2);
    EXPECT_TRUE(decoded.shuffleReported && decoded.shuffle);
}

TEST_CASE("smtc_ipc.control_and_selection_config_round_trip") {
    smtc_ipc::ControlCommand command;
    command.action = smtc_ipc::ControlAction::CycleRepeat;
    command.hostSession = 3;
    command.repeatMode = 1;
    command.shuffle = false;
    command.playMode = 2;
    command.baseMode = 0;
    command.player = SmtcPlayerType::Spotify;
    command.status = PlaybackStatus::Playing;
    command.canNext = true;
    smtc_ipc::ControlCommand decodedCommand;
    EXPECT_TRUE(smtc_ipc::decodeControl(
        payloadOf(smtc_ipc::encodeControl(command), smtc_ipc::MessageType::Control),
        decodedCommand));
    EXPECT_EQ(decodedCommand.action, smtc_ipc::ControlAction::CycleRepeat);
    EXPECT_EQ(decodedCommand.hostSession, 3u);
    EXPECT_EQ(decodedCommand.playMode, 2);
    EXPECT_EQ(decodedCommand.player, SmtcPlayerType::Spotify);
    EXPECT_TRUE(decodedCommand.canNext);
    EXPECT_FALSE(decodedCommand.canPrev);

    SmtcSelectionConfig config;
    config.genericFilter.enabled = true;
    config.genericFilter.mode = GenericSmtcFilterMode::BlockList;
    GenericSmtcAppRule rule;
    rule.sourceId = L"Microsoft.ZuneMusic_8wekyb3d8bbwe!Microsoft.ZuneMusic";
    rule.processName = L"msedge.exe";
    rule.displayName = L"不传输的展示名";
    config.genericFilter.blockList.push_back(rule);
    config.highPrioritySources = {L"Spotify.exe", L"QQMusic.exe"};
    SmtcSelectionConfig decodedConfig;
    EXPECT_TRUE(smtc_ipc::decodeSelectionConfig(
        payloadOf(smtc_ipc::encodeSelectionConfig(config), smtc_ipc::MessageType::SelectionConfig),
        decodedConfig));
    const auto& filter = decodedConfig.genericFilter;
    EXPECT_TRUE(filter.enabled);
    EXPECT_EQ(filter.mode, GenericSmtcFilterMode::BlockList);
    EXPECT_TRUE(filter.allowList.empty());
    EXPECT_EQ(filter.blockList.size(), size_t{1});
    EXPECT_EQ(filter.blockList[0].sourceId, rule.sourceId);
    EXPECT_EQ(filter.blockList[0].processName, rule.processName);
    EXPECT_TRUE(filter.blockList[0].displayName.empty());
    EXPECT_TRUE(decodedConfig.highPrioritySources == config.highPrioritySources);
}

TEST_CASE("smtc_ipc.thumbnail_and_source_list_round_trip") {
    smtc_ipc::ThumbnailResult result;
    result.generation = 76;
    result.sequence = 59;
    result.outcome = smtc_ipc::ThumbnailOutcome::Loaded;
    result.bytes = std::make_shared<const std::vector<uint8_t>>(
        std::vector<uint8_t>{0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10});
    smtc_ipc::ThumbnailResult decoded;
    EXPECT_TRUE(smtc_ipc::decodeThumbnail(
        payloadOf(smtc_ipc::encodeThumbnail(result), smtc_ipc::MessageType::Thumbnail), decoded));
    EXPECT_EQ(decoded.generation, 76u);
    EXPECT_EQ(decoded.sequence, 59u);
    EXPECT_EQ(decoded.outcome, smtc_ipc::ThumbnailOutcome::Loaded);
    EXPECT_TRUE(decoded.bytes && *decoded.bytes == *result.bytes);

    smtc_ipc::ThumbnailResult missing;
    missing.generation = 77;
    EXPECT_TRUE(smtc_ipc::decodeThumbnail(
        payloadOf(smtc_ipc::encodeThumbnail(missing), smtc_ipc::MessageType::Thumbnail), decoded));
    EXPECT_EQ(decoded.outcome, smtc_ipc::ThumbnailOutcome::Missing);
    EXPECT_FALSE(decoded.bytes);

    SmtcSourceSelection selection;
    selection.available.push_back({L"QQMusic.exe", SmtcPlayerType::QQMusic});
    selection.available.push_back({L"Spotify.exe", SmtcPlayerType::Spotify});
    selection.preferredAppUserModelId = L"Spotify.exe";
    SmtcSourceSelection decodedSelection;
    EXPECT_TRUE(smtc_ipc::decodeSourceList(
        payloadOf(smtc_ipc::encodeSourceList(selection), smtc_ipc::MessageType::SourceList),
        decodedSelection));
    EXPECT_EQ(decodedSelection.available.size(), size_t{2});
    EXPECT_EQ(decodedSelection.available[1].player, SmtcPlayerType::Spotify);
    EXPECT_EQ(decodedSelection.preferredAppUserModelId, L"Spotify.exe");
}

TEST_CASE("smtc_ipc.rejects_malformed_payloads") {
    smtc_ipc::SessionAttached attached{5, true};
    auto payload =
        payloadOf(smtc_ipc::encodeSessionAttached(attached), smtc_ipc::MessageType::SessionAttached);
    smtc_ipc::SessionAttached decoded;
    EXPECT_TRUE(smtc_ipc::decodeSessionAttached(payload, decoded));

    auto truncated = payload;
    truncated.pop_back();
    EXPECT_FALSE(smtc_ipc::decodeSessionAttached(truncated, decoded));

    auto trailing = payload;
    trailing.push_back(0);
    EXPECT_FALSE(smtc_ipc::decodeSessionAttached(trailing, decoded));

    auto invalidBool = payload;
    invalidBool.back() = 2;
    EXPECT_FALSE(smtc_ipc::decodeSessionAttached(invalidBool, decoded));

    smtc_ipc::ControlCommand command;
    auto controlPayload =
        payloadOf(smtc_ipc::encodeControl(command), smtc_ipc::MessageType::Control);
    controlPayload[0] = 0x7F;
    EXPECT_FALSE(smtc_ipc::decodeControl(controlPayload, command));

    // 文本长度字段大于剩余字节时不能越界读取。
    std::vector<uint8_t> oversizedText(4, 0);
    const uint32_t count = 0x40000000u;
    std::memcpy(oversizedText.data(), &count, sizeof(count));
    std::wstring line;
    EXPECT_FALSE(smtc_ipc::decodeLog(oversizedText, line));

    // 只有成功读取的封面才允许携带字节。
    smtc_ipc::ThumbnailResult loadedWithoutBytes;
    loadedWithoutBytes.outcome = smtc_ipc::ThumbnailOutcome::Loaded;
    smtc_ipc::ThumbnailResult thumbnail;
    EXPECT_FALSE(smtc_ipc::decodeThumbnail(
        payloadOf(smtc_ipc::encodeThumbnail(loadedWithoutBytes), smtc_ipc::MessageType::Thumbnail),
        thumbnail));
}

TEST_CASE("smtc_ipc.frame_validation_and_pipe_round_trip") {
    smtc_ipc::MessageType type{};
    std::vector<uint8_t> payload;
    EXPECT_FALSE(smtc_ipc::parseFrame({}, type, payload));
    EXPECT_FALSE(smtc_ipc::parseFrame({0, 0, 0, 0}, type, payload));

    auto writer = smtc_ipc::encodeLog(L"[smtc] 日志转发");
    auto frame = writer.frame();
    auto mismatched = frame;
    mismatched.push_back(0);
    EXPECT_FALSE(smtc_ipc::parseFrame(mismatched, type, payload));

    auto oversized = frame;
    const uint32_t length = smtc_ipc::kMaxFrameBytes + 1;
    std::memcpy(oversized.data(), &length, sizeof(length));
    EXPECT_FALSE(smtc_ipc::parseFrame(oversized, type, payload));

    HANDLE readEnd = nullptr;
    HANDLE writeEnd = nullptr;
    EXPECT_TRUE(CreatePipe(&readEnd, &writeEnd, nullptr, 0));
    EXPECT_TRUE(smtc_ipc::writeFrame(writeEnd, frame));
    EXPECT_TRUE(smtc_ipc::readFrame(readEnd, type, payload));
    EXPECT_EQ(type, smtc_ipc::MessageType::Log);
    std::wstring line;
    EXPECT_TRUE(smtc_ipc::decodeLog(payload, line));
    EXPECT_EQ(line, L"[smtc] 日志转发");
    CloseHandle(writeEnd);
    EXPECT_FALSE(smtc_ipc::readFrame(readEnd, type, payload));
    CloseHandle(readEnd);
}

TEST_CASE("smtc_ipc.kugou_timeline_round_trip") {
    std::wstring path;
    EXPECT_TRUE(smtc_ipc::decodeKugouTimelineConfig(
        payloadOf(smtc_ipc::encodeKugouTimelineConfig(L"C:\\插件\\kugou-timeline.exe"),
                  smtc_ipc::MessageType::KugouTimelineConfig),
        path));
    EXPECT_EQ(path, L"C:\\插件\\kugou-timeline.exe");
    EXPECT_TRUE(smtc_ipc::decodeKugouTimelineConfig(
        payloadOf(smtc_ipc::encodeKugouTimelineConfig(L""),
                  smtc_ipc::MessageType::KugouTimelineConfig),
        path));
    EXPECT_TRUE(path.empty());

    KugouTimelineState state = KugouTimelineState::Disabled;
    EXPECT_TRUE(smtc_ipc::decodeKugouTimelineStatus(
        payloadOf(smtc_ipc::encodeKugouTimelineStatus(KugouTimelineState::Attached),
                  smtc_ipc::MessageType::KugouTimelineStatus),
        state));
    EXPECT_EQ(state, KugouTimelineState::Attached);
    EXPECT_FALSE(smtc_ipc::decodeKugouTimelineStatus(
        {static_cast<uint8_t>(KugouTimelineState::Failed) + 1}, state));
}
