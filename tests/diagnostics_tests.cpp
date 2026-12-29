#include "test_support.h"

#include "diagnostics/crash_dump.h"
#include "diagnostics/diagnostic_bundle.h"
#include "diagnostics/redaction.h"
#include "diagnostics/self_healing.h"
#include "diagnostics/zip_writer.h"
#include "settings/app_settings.h"

#include <windows.h>
#include <zlib.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace {

std::filesystem::path makeTestDirectory(const wchar_t* name) {
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() /
        (std::wstring(L"QQMusicLyricDiagTest-") + name + L"-" +
         std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    std::filesystem::create_directories(dir);
    return dir;
}

void removeTestDirectory(const std::filesystem::path& dir) {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

uint16_t readLe16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

uint32_t readLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

// 校验 ZIP 局部文件头、中央目录、EOCD 与 CRC32，并解压所有条目内容返回。
std::map<std::string, std::string> readAndVerifyZip(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    EXPECT_TRUE(static_cast<bool>(in));
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)),
                               std::istreambuf_iterator<char>());
    EXPECT_TRUE(bytes.size() >= 22);

    size_t eocdOffset = bytes.size() - 22;
    EXPECT_EQ(readLe32(bytes.data() + eocdOffset), 0x06054b50u);
    const uint16_t entryCount = readLe16(bytes.data() + eocdOffset + 10);
    const uint32_t cdSize = readLe32(bytes.data() + eocdOffset + 12);
    const uint32_t cdOffset = readLe32(bytes.data() + eocdOffset + 16);
    EXPECT_EQ(cdOffset + cdSize, eocdOffset);

    std::map<std::string, std::string> entries;
    size_t pos = cdOffset;
    for (uint16_t i = 0; i < entryCount; ++i) {
        EXPECT_TRUE(pos + 46 <= eocdOffset);
        EXPECT_EQ(readLe32(bytes.data() + pos), 0x02014b50u);
        const uint16_t method = readLe16(bytes.data() + pos + 10);
        const uint32_t expectedCrc = readLe32(bytes.data() + pos + 16);
        const uint32_t compSize = readLe32(bytes.data() + pos + 20);
        const uint32_t uncompSize = readLe32(bytes.data() + pos + 24);
        const uint16_t nameLen = readLe16(bytes.data() + pos + 28);
        const uint16_t extraLen = readLe16(bytes.data() + pos + 30);
        const uint16_t commentLen = readLe16(bytes.data() + pos + 32);
        const uint32_t localOffset = readLe32(bytes.data() + pos + 42);
        const std::string name(reinterpret_cast<const char*>(bytes.data() + pos + 46), nameLen);
        pos += 46 + nameLen + extraLen + commentLen;

        EXPECT_TRUE(localOffset + 30 <= bytes.size());
        EXPECT_EQ(readLe32(bytes.data() + localOffset), 0x04034b50u);
        const uint16_t localNameLen = readLe16(bytes.data() + localOffset + 26);
        const uint16_t localExtraLen = readLe16(bytes.data() + localOffset + 28);
        const size_t dataOffset = localOffset + 30 + localNameLen + localExtraLen;
        EXPECT_TRUE(dataOffset + compSize <= bytes.size());

        std::string plain;
        if (method == 0) {
            plain.assign(reinterpret_cast<const char*>(bytes.data() + dataOffset), compSize);
        } else {
            EXPECT_EQ(method, 8u);
            plain.resize(uncompSize);
            z_stream zs{};
            EXPECT_EQ(inflateInit2(&zs, -MAX_WBITS), Z_OK);
            zs.next_in = const_cast<Bytef*>(bytes.data() + dataOffset);
            zs.avail_in = compSize;
            zs.next_out = reinterpret_cast<Bytef*>(plain.data());
            zs.avail_out = uncompSize;
            const int rc = inflate(&zs, Z_FINISH);
            inflateEnd(&zs);
            EXPECT_EQ(rc, Z_STREAM_END);
            EXPECT_EQ(zs.total_out, uncompSize);
        }
        const uint32_t actualCrc = static_cast<uint32_t>(::crc32(
            0L, plain.empty() ? Z_NULL : reinterpret_cast<const Bytef*>(plain.data()),
            static_cast<uInt>(plain.size())));
        EXPECT_EQ(actualCrc, expectedCrc);
        entries.emplace(name, std::move(plain));
    }
    return entries;
}

} // namespace

TEST_CASE("diagnostics.redacts_settings_paths_urls_and_tokens") {
    diagnostics::RedactionContext ctx;
    ctx.userProfile = L"C:\\Users\\AliceSecret";
    ctx.localAppData = L"C:\\Users\\AliceSecret\\AppData\\Local";
    ctx.configDir = L"C:\\Users\\AliceSecret\\AppData\\Roaming\\QQMusicLyric";
    ctx.logDir = L"C:\\Users\\AliceSecret\\AppData\\Local\\Temp\\QQMusicLyric\\logs";
    ctx.userName = L"AliceSecret";
    ctx.computerName = L"ALICE-WORKSTATION";

    AppSettings settings;
    settings.jinrishiciToken_ = L"secret-poem-token-999";
    settings.aiBaseUrl_ = L"https://user:pass@private.corp.example:8443/v1/chat?api_key=abc";
    settings.qqLocalLyricsPath_ = L"C:\\Users\\AliceSecret\\Music\\PrivateLyrics";
    settings.customLocalLyricsPath_ = L"D:\\PersonalVault\\Sub\\Lyrics";
    settings.logDirectory_ = ctx.logDir;
    settings.idleCustomWelcome_ = L"Alice 的私有欢迎词";
    settings.idleApps_.push_back({L"D:\\MyTools\\PrivateFolder\\QQMusic.exe", L"我的播放器"});
    PlayerOpenRule openRule;
    openRule.player.sourceId = L"QQMusic.exe";
    openRule.programPath = L"C:\\Users\\AliceSecret\\Apps\\CustomLauncher.exe";
    settings.playerOpenRules_.push_back(openRule);

    const auto redacted =
        diagnostics::redactSettingsJson(settings.toJson(), ctx, true, true);
    const std::string dumped = redacted.dump();

    EXPECT_EQ(dumped.find("AliceSecret"), std::string::npos);
    EXPECT_EQ(dumped.find("secret-poem-token-999"), std::string::npos);
    EXPECT_EQ(dumped.find("private.corp.example"), std::string::npos);
    EXPECT_EQ(dumped.find("PersonalVault"), std::string::npos);
    EXPECT_EQ(dumped.find("PrivateFolder"), std::string::npos);
    EXPECT_EQ(redacted["jinrishiciToken"], "<redacted>");
    EXPECT_EQ(redacted["_redactionMeta"]["aiApiKeyConfigured"], true);
    EXPECT_EQ(redacted["_redactionMeta"]["tickTickTokenConfigured"], true);
    EXPECT_EQ(redacted["logDirectory"], "<LOG_DIR>");
    EXPECT_TRUE(redacted["idleApps"][0]["path"].get<std::string>().find("QQMusic.exe") !=
                std::string::npos);
    EXPECT_TRUE(redacted["playerOpenRules"][0]["programPath"].get<std::string>().find(
                    "CustomLauncher.exe") != std::string::npos);
    EXPECT_TRUE(diagnostics::redactUrl("http://localhost:11434/v1").find("localhost:11434") !=
                std::string::npos);
}

TEST_CASE("diagnostics.redacts_log_text_secrets_and_user_paths") {
    diagnostics::RedactionContext ctx;
    ctx.userProfile = L"C:\\Users\\BobPrivate";
    ctx.userName = L"BobPrivate";
    ctx.computerName = L"BOB-LAPTOP";

    const std::string raw =
        "[action] path=C:\\Users\\BobPrivate\\Music\\test.lrc host=BOB-LAPTOP\n"
        "[http] Authorization: Bearer eyJhbGciOiJIUzI1NiJ9.secret\n"
        "[ai] key=sk-1234567890abcdef12345 url=https://api.example.com/v1?token=xyz987\n"
        "[other] path=C:\\Users\\Charlie\\Desktop\\file.txt\n";

    const std::string redacted = diagnostics::redactLogText(raw, ctx);
    EXPECT_EQ(redacted.find("BobPrivate"), std::string::npos);
    EXPECT_EQ(redacted.find("BOB-LAPTOP"), std::string::npos);
    EXPECT_EQ(redacted.find("eyJhbGciOiJIUzI1NiJ9"), std::string::npos);
    EXPECT_EQ(redacted.find("1234567890abcdef"), std::string::npos);
    EXPECT_EQ(redacted.find("xyz987"), std::string::npos);
    EXPECT_EQ(redacted.find("Charlie"), std::string::npos);
    EXPECT_TRUE(redacted.find("%USERPROFILE%") != std::string::npos);
    EXPECT_TRUE(redacted.find("Bearer <redacted>") != std::string::npos);
    EXPECT_TRUE(redacted.find("sk-<redacted>") != std::string::npos);
    EXPECT_TRUE(redacted.find("?<redacted>") != std::string::npos);
}

TEST_CASE("diagnostics.self_healing_ledger_and_last_hang_round_trip") {
    diagnostics::self_healing::reset();
    diagnostics::self_healing::setStartupRecoveryContext(true, "role=taskbar hung=15000ms");
    diagnostics::self_healing::record(diagnostics::HealingCategory::D3dDeviceLost,
                                      diagnostics::HealingOutcome::Recovered, "recreated",
                                      "removed=0x887A0005");
    const auto snap = diagnostics::self_healing::snapshot();
    EXPECT_TRUE(snap.startedAfterUiHang);
    EXPECT_EQ(snap.totalEvents, 1u);
    EXPECT_EQ(snap.categoryCounts[static_cast<size_t>(diagnostics::HealingCategory::D3dDeviceLost)],
              1u);
    EXPECT_EQ(snap.recentEvents.size(), 1u);

    const auto dir = makeTestDirectory(L"hang");
    const auto path = dir / L"last_recovery.json";
    diagnostics::LastHangRecord rec;
    rec.timestamp = "2026-12-23 09:00:00.000";
    rec.role = "taskbar-host";
    rec.threadId = 4321;
    rec.hungMs = 12345;
    rec.restartLaunched = true;
    EXPECT_TRUE(diagnostics::writeLastHangRecord(path, rec));
    EXPECT_TRUE(std::filesystem::exists(path));

    const auto consumed = diagnostics::consumeLastHangRecord(path);
    EXPECT_TRUE(consumed.has_value());
    EXPECT_EQ(consumed->role, "taskbar-host");
    EXPECT_EQ(consumed->threadId, 4321u);
    EXPECT_EQ(consumed->hungMs, 12345u);
    EXPECT_TRUE(consumed->restartLaunched);
    EXPECT_FALSE(std::filesystem::exists(path));
    removeTestDirectory(dir);
}

TEST_CASE("diagnostics.exports_valid_zip_bundle_with_health_findings") {
    diagnostics::DiagnosticBundleInput input;
    input.generatedAt = "2026-12-23 09:05:00";
    input.appName = "Windows Taskbar Lyrics";
    input.appVersion = "3.4.0";
    input.buildConfig = "Release";
    input.startedAfterUiHang = true;
    input.osVersion = "Windows 11 (10.0)";
    input.osBuild = 26100;
    input.renderBackend.preferredBackend = "hardware";
    input.renderBackend.totalDeviceLost = 2;
    input.renderBackend.lastDeviceLostHr = 0x887A0005u;
    input.smtc.host.running = true;
    input.smtc.host.restartCount = 1;
    input.smtc.host.lastExitCode = 0xC0000005u;
    input.audio.spectrumSettingOn = true;
    input.audio.spectrumRequested = false;
    input.audio.spectrumSkipReason = "所有显示器均处于悬浮模式";

    diagnostics::TaskbarHostDiagnostic host;
    host.monitorDeviceName = "\\\\.\\DISPLAY1";
    host.viewMode = "Embedded";
    host.renderMode = "Normal";
    host.placementStatus = "NoSpace";
    host.uiaButtonCount = 12;
    host.hasTrafficMonitor = true;
    host.occupiedIntervals = {{0, 400}, {1400, 1920}};
    input.taskbarHosts.push_back(host);

    input.redaction.userProfile = L"C:\\Users\\TesterX";
    input.rawSettingsJson = nlohmann::json{{"jinrishiciToken", "tok123"},
                                           {"qqLocalLyricsPath", "C:\\Users\\TesterX\\Lyrics"}};
    input.logFiles.push_back(
        {"QQMusicLyric-20261223.log", "[info] path=C:\\Users\\TesterX\\secret.txt\n", false});

    const auto findings = diagnostics::analyzeHealth(input);
    EXPECT_TRUE(findings.size() >= 4u);

    const auto dir = makeTestDirectory(L"zip");
    const auto zipPath = dir / L"bundle.zip";
    const auto res = diagnostics::exportDiagnosticBundle(input, zipPath);
    EXPECT_TRUE(res.ok);
    EXPECT_TRUE(res.bytesWritten > 0u);
    EXPECT_EQ(res.includedLogCount, 1u);

    const auto entries = readAndVerifyZip(zipPath);
    EXPECT_TRUE(entries.count("summary.md") == 1u);
    EXPECT_TRUE(entries.count("environment.json") == 1u);
    EXPECT_TRUE(entries.count("runtime_state.json") == 1u);
    EXPECT_TRUE(entries.count("settings.redacted.json") == 1u);
    EXPECT_TRUE(entries.count("self_healing.json") == 1u);
    EXPECT_TRUE(entries.count("logs/QQMusicLyric-20261223.log") == 1u);
    EXPECT_EQ(entries.at("settings.redacted.json").find("TesterX"), std::string::npos);
    EXPECT_EQ(entries.at("settings.redacted.json").find("tok123"), std::string::npos);
    EXPECT_EQ(entries.at("logs/QQMusicLyric-20261223.log").find("TesterX"), std::string::npos);
    removeTestDirectory(dir);
}

TEST_CASE("diagnostics.truncate_log_keeps_head_and_tail_on_line_boundaries") {
    std::string raw;
    for (int i = 0; i < 200; ++i)
        raw += "line-" + std::to_string(i) + " 中文日志内容 padding-1234567890\n";
    bool truncated = false;
    const std::string out = diagnostics::truncateLogContent(raw, 1024, truncated);
    EXPECT_TRUE(truncated);
    EXPECT_TRUE(out.find("line-0 ") == 0u);
    EXPECT_TRUE(out.find("diagnostic bundle truncated") != std::string::npos);
    EXPECT_TRUE(out.find("line-199 ") != std::string::npos);
}

TEST_CASE("diagnostics.last_crash_and_hang_dump_fields_round_trip") {
    diagnostics::self_healing::reset();
    const auto dir = makeTestDirectory(L"crash-rec");

    const auto hangPath = dir / L"last_recovery.json";
    diagnostics::LastHangRecord hang;
    hang.timestamp = "2026-12-24 10:00:00.000";
    hang.role = "taskbar-host";
    hang.threadId = 2001;
    hang.hungMs = 15000;
    hang.restartLaunched = true;
    hang.dumpFileName = "hang-main-20261224-100000-pid100.dmp";
    hang.dumpWritten = true;
    EXPECT_TRUE(diagnostics::writeLastHangRecord(hangPath, hang));
    const auto consumedHang = diagnostics::consumeLastHangRecord(hangPath);
    EXPECT_TRUE(consumedHang.has_value());
    EXPECT_EQ(consumedHang->dumpFileName, "hang-main-20261224-100000-pid100.dmp");
    EXPECT_TRUE(consumedHang->dumpWritten);

    const auto crashPath = diagnostics::crash_dump::mainCrashRecordPath(dir);
    diagnostics::LastCrashRecord crash;
    crash.timestamp = "2026-12-24 10:05:00.123";
    crash.processRole = "main";
    crash.kind = "seh";
    crash.exceptionCode = 0xC0000005u;
    crash.exceptionAddress = 0x7FF600012345ull;
    crash.faultModule = "WindowsTaskbarLyrics.exe";
    crash.faultOffset = 0x12345ull;
    crash.threadId = 8888;
    crash.dumpFileName = "crash-main-20261224-100500-pid200.dmp";
    crash.dumpWritten = true;
    EXPECT_TRUE(diagnostics::writeLastCrashRecord(crashPath, crash));
    EXPECT_TRUE(std::filesystem::exists(crashPath));

    const auto consumedCrash = diagnostics::consumeLastCrashRecord(crashPath);
    EXPECT_TRUE(consumedCrash.has_value());
    EXPECT_EQ(consumedCrash->processRole, "main");
    EXPECT_EQ(consumedCrash->kind, "seh");
    EXPECT_EQ(consumedCrash->exceptionCode, 0xC0000005u);
    EXPECT_EQ(consumedCrash->faultModule, "WindowsTaskbarLyrics.exe");
    EXPECT_EQ(consumedCrash->faultOffset, 0x12345ull);
    EXPECT_EQ(consumedCrash->dumpFileName, "crash-main-20261224-100500-pid200.dmp");
    EXPECT_TRUE(consumedCrash->dumpWritten);
    EXPECT_FALSE(std::filesystem::exists(crashPath));

    const std::string summary = diagnostics::formatCrashRecordSummary(*consumedCrash);
    EXPECT_TRUE(summary.find("0xC0000005") != std::string::npos);
    EXPECT_TRUE(summary.find("WindowsTaskbarLyrics.exe+0x12345") != std::string::npos);
    EXPECT_TRUE(summary.find("crash-main-20261224-100500-pid200.dmp") != std::string::npos);
    removeTestDirectory(dir);
}

TEST_CASE("diagnostics.crash_dump_prune_and_hang_capture") {
    const auto dir = makeTestDirectory(L"dump-prune");
    const auto crashesDir = diagnostics::crash_dump::crashesDirectory(dir);
    std::filesystem::create_directories(crashesDir);

    auto writeDummy = [&](const wchar_t* name, const std::string& bytes) {
        std::ofstream out(crashesDir / name, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    };
    writeDummy(L"crash-main-20261220-010000-pid1.dmp", "dump1");
    writeDummy(L"crash-main-20261221-010000-pid2.dmp", "dump22");
    writeDummy(L"crash-main-20261222-010000-pid3.dmp", "dump333");
    writeDummy(L"crash-main-20261223-010000-pid4.dmp", "dump4444");
    writeDummy(L"crash-main-20261224-010000-pid5.dmp.tmp", "partial");

    const size_t removed = diagnostics::crash_dump::pruneDumps(crashesDir, 3);
    EXPECT_EQ(removed, 2u);

    const auto inv = diagnostics::crash_dump::listDumps(crashesDir, 3);
    EXPECT_EQ(inv.count, 3u);
    EXPECT_TRUE(inv.totalBytes > 0u);

    const auto hangDir = makeTestDirectory(L"hang-dump");
    const auto hangRes = diagnostics::crash_dump::writeHangDump(hangDir, GetCurrentThreadId());
    EXPECT_TRUE(hangRes.ok);
    EXPECT_TRUE(hangRes.fileName.rfind("hang-", 0) == 0u);
    const auto dumpPath = hangDir / std::filesystem::path(hangRes.fileName);
    EXPECT_TRUE(std::filesystem::exists(dumpPath));
    std::ifstream in(dumpPath, std::ios::binary);
    char magic[4]{};
    in.read(magic, 4);
    EXPECT_EQ(std::string(magic, 4), "MDMP");

    removeTestDirectory(dir);
    removeTestDirectory(hangDir);
}

TEST_CASE("diagnostics.bundle_includes_binary_dumps_only_when_requested") {
    diagnostics::DiagnosticBundleInput input;
    input.generatedAt = "2026-12-24 11:00:00";
    input.appName = "Windows Taskbar Lyrics";
    input.appVersion = "3.4.0";
    input.buildConfig = "Release";
    input.redaction.userProfile = L"C:\\Users\\SecretUser";
    input.selfHealing.hasPreviousCrash = true;
    input.selfHealing.previousCrashSummary =
        "time=2026-12-24 role=main code=0xC0000005 dump=crash-main.dmp";

    const std::string binaryPayload = std::string("MDMP\0\x01\x02C:\\Users\\SecretUser", 27);
    diagnostics::CrashDumpFileEntry dumpEntry;
    dumpEntry.fileName = "crash-main.dmp";
    dumpEntry.rawBytes = binaryPayload;
    dumpEntry.originalSizeBytes = binaryPayload.size();
    input.localCrashDumpCount = 1;
    input.localCrashDumpBytes = binaryPayload.size();
    input.crashDumpFiles.push_back(dumpEntry);

    const auto dir = makeTestDirectory(L"bundle-dump");

    // 1. 未勾选附带时，不把 .dmp 打进 ZIP。
    input.crashDumpsRequested = false;
    const auto zipWithout = dir / L"without_dumps.zip";
    const auto resWithout = diagnostics::exportDiagnosticBundle(input, zipWithout);
    EXPECT_TRUE(resWithout.ok);
    EXPECT_EQ(resWithout.includedDumpCount, 0u);
    const auto entriesWithout = readAndVerifyZip(zipWithout);
    EXPECT_EQ(entriesWithout.count("crashes/crash-main.dmp"), 0u);
    EXPECT_TRUE(entriesWithout.at("summary.md").find("上一次原生崩溃记录") != std::string::npos);

    // 2. 勾选附带时，二进制 .dmp 原样写入 crashes/，不经文本脱敏破坏内容。
    input.crashDumpsRequested = true;
    const auto zipWith = dir / L"with_dumps.zip";
    const auto resWith = diagnostics::exportDiagnosticBundle(input, zipWith);
    EXPECT_TRUE(resWith.ok);
    EXPECT_EQ(resWith.includedDumpCount, 1u);
    const auto entriesWith = readAndVerifyZip(zipWith);
    EXPECT_EQ(entriesWith.count("crashes/crash-main.dmp"), 1u);
    EXPECT_EQ(entriesWith.at("crashes/crash-main.dmp"), binaryPayload);
    EXPECT_TRUE(entriesWith.at("summary.md").find("二进制内容未脱敏") != std::string::npos);

    removeTestDirectory(dir);
}
