#include "diagnostics/redaction.h"
#include "util/text_encoding.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace diagnostics {
namespace {

std::wstring readEnvVar(const wchar_t* name) {
    const DWORD needed = GetEnvironmentVariableW(name, nullptr, 0);
    if (needed == 0)
        return {};
    std::wstring value(needed, L'\0');
    const DWORD written = GetEnvironmentVariableW(name, value.data(), needed);
    if (written == 0 || written >= needed)
        return {};
    value.resize(written);
    return value;
}

std::string normalizePathForMatch(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (char ch : input) {
        if (ch == '/')
            out.push_back('\\');
        else if (ch >= 'A' && ch <= 'Z')
            out.push_back(static_cast<char>(ch - 'A' + 'a'));
        else
            out.push_back(ch);
    }
    while (out.size() > 3 && out.back() == '\\')
        out.pop_back();
    return out;
}

std::string toAsciiLower(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (unsigned char ch : input)
        out.push_back(static_cast<char>(std::tolower(ch)));
    return out;
}

uint32_t fnv1a32(std::string_view text) {
    uint32_t hash = 2166136261u;
    for (unsigned char ch : text) {
        hash ^= ch;
        hash *= 16777619u;
    }
    return hash;
}

std::string hexHash8(std::string_view text) {
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "%08x", fnv1a32(text));
    return buf;
}

bool isBoundaryChar(char ch) {
    const unsigned char c = static_cast<unsigned char>(ch);
    return c <= 0x20 || ch == '\\' || ch == '/' || ch == ':' || ch == ';' || ch == ',' ||
           ch == '=' || ch == '"' || ch == '\'' || ch == '(' || ch == ')' || ch == '[' ||
           ch == ']' || ch == '<' || ch == '>' || ch == '@' || ch == '|';
}

bool isTokenValueChar(char ch) {
    const unsigned char c = static_cast<unsigned char>(ch);
    if (c <= 0x20)
        return false;
    return ch != '"' && ch != '\'' && ch != ',' && ch != ';' && ch != '&' && ch != ')' &&
           ch != ']' && ch != '}' && ch != '<' && ch != '>';
}

bool isPathValueChar(char ch) {
    const unsigned char c = static_cast<unsigned char>(ch);
    return c > 0x20 && ch != '\\' && ch != '/' && ch != '"' && ch != '\'' && ch != ',' &&
           ch != ';' && ch != ')' && ch != ']' && ch != '>';
}

struct PrefixEntry {
    std::string raw;
    std::string normalized;
    std::string token;
    bool safeRelative = false;
};

std::vector<PrefixEntry> buildPrefixEntries(const RedactionContext& ctx) {
    std::vector<PrefixEntry> entries;
    auto push = [&](const std::wstring& value, const char* token, bool safeRelative) {
        if (value.empty())
            return;
        std::string utf8 = text_encoding::toUtf8(value);
        while (utf8.size() > 3 && (utf8.back() == '\\' || utf8.back() == '/'))
            utf8.pop_back();
        if (utf8.empty())
            return;
        entries.push_back({utf8, normalizePathForMatch(utf8), token, safeRelative});
    };
    push(ctx.configDir, "<CONFIG_DIR>", true);
    push(ctx.installDir, "<APP_DIR>", true);
    push(ctx.logDir, "<LOG_DIR>", true);
    push(ctx.localAppData, "%LOCALAPPDATA%", false);
    push(ctx.roamingAppData, "%APPDATA%", false);
    push(ctx.tempDir, "%TEMP%", false);
    push(ctx.userProfile, "%USERPROFILE%", false);
    push(ctx.programFilesX86, "%PROGRAMFILES(X86)%", true);
    push(ctx.programFiles, "%PROGRAMFILES%", true);
    std::sort(entries.begin(), entries.end(), [](const PrefixEntry& a, const PrefixEntry& b) {
        return a.normalized.size() > b.normalized.size();
    });
    return entries;
}

std::vector<std::string> splitPathSegments(std::string_view text) {
    std::vector<std::string> segments;
    size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && (text[i] == '\\' || text[i] == '/'))
            ++i;
        const size_t start = i;
        while (i < text.size() && text[i] != '\\' && text[i] != '/')
            ++i;
        if (i > start)
            segments.emplace_back(text.substr(start, i - start));
    }
    return segments;
}

void replaceCaseInsensitiveLiteral(std::string& text, std::string_view needle,
                                   std::string_view replacement, bool requireBoundary) {
    if (needle.empty() || text.empty())
        return;
    const std::string lowerNeedle = toAsciiLower(needle);
    std::string lowerText = toAsciiLower(text);
    std::string out;
    out.reserve(text.size());
    size_t pos = 0;
    while (pos < text.size()) {
        const size_t found = lowerText.find(lowerNeedle, pos);
        if (found == std::string::npos) {
            out.append(text, pos, std::string::npos);
            break;
        }
        const bool leftOk = !requireBoundary || found == 0 || isBoundaryChar(text[found - 1]);
        const size_t end = found + needle.size();
        const bool rightOk = !requireBoundary || end >= text.size() || isBoundaryChar(text[end]);
        if (leftOk && rightOk) {
            out.append(text, pos, found - pos);
            out.append(replacement);
            pos = end;
        } else {
            out.append(text, pos, found - pos + 1);
            pos = found + 1;
        }
    }
    text.swap(out);
}

void replaceUsersSegment(std::string& text) {
    const std::array<std::string_view, 2> markers = {"\\users\\", "/users/"};
    for (std::string_view marker : markers) {
        std::string lower = toAsciiLower(text);
        std::string out;
        out.reserve(text.size());
        size_t pos = 0;
        while (pos < text.size()) {
            const size_t found = lower.find(marker, pos);
            if (found == std::string::npos) {
                out.append(text, pos, std::string::npos);
                break;
            }
            const size_t nameStart = found + marker.size();
            size_t nameEnd = nameStart;
            while (nameEnd < text.size() && isPathValueChar(text[nameEnd]))
                ++nameEnd;
            out.append(text, pos, nameStart - pos);
            const std::string_view segment(text.data() + nameStart, nameEnd - nameStart);
            const std::string lowerSeg = toAsciiLower(segment);
            if (segment.empty() || lowerSeg == "public" || lowerSeg == "default" ||
                lowerSeg == "<user>") {
                out.append(segment);
            } else {
                out.append("<user>");
            }
            pos = nameEnd;
        }
        text.swap(out);
    }
}

void redactKeyValueSecrets(std::string& text) {
    static constexpr std::array<std::string_view, 9> kSecretKeys = {
        "authorization: bearer ", "bearer ",  "api_key=",     "apikey=",   "api-key=",
        "access_token=",          "token=",   "secret=",      "password=",
    };
    for (std::string_view key : kSecretKeys) {
        std::string lower = toAsciiLower(text);
        std::string out;
        out.reserve(text.size());
        size_t pos = 0;
        while (pos < text.size()) {
            const size_t found = lower.find(key, pos);
            if (found == std::string::npos) {
                out.append(text, pos, std::string::npos);
                break;
            }
            const bool leftOk = found == 0 || isBoundaryChar(text[found - 1]);
            if (!leftOk) {
                out.append(text, pos, found - pos + 1);
                pos = found + 1;
                continue;
            }
            const size_t valueStart = found + key.size();
            size_t valueEnd = valueStart;
            while (valueEnd < text.size() && isTokenValueChar(text[valueEnd]))
                ++valueEnd;
            out.append(text, pos, valueStart - pos);
            if (valueEnd > valueStart)
                out.append("<redacted>");
            pos = valueEnd;
        }
        text.swap(out);
    }
}

void redactSkTokens(std::string& text) {
    std::string out;
    out.reserve(text.size());
    size_t pos = 0;
    while (pos < text.size()) {
        const size_t found = text.find("sk-", pos);
        if (found == std::string::npos) {
            out.append(text, pos, std::string::npos);
            break;
        }
        const bool leftOk = found == 0 || isBoundaryChar(text[found - 1]);
        size_t end = found + 3;
        while (end < text.size()) {
            const unsigned char ch = static_cast<unsigned char>(text[end]);
            if (std::isalnum(ch) || ch == '_' || ch == '-')
                ++end;
            else
                break;
        }
        if (leftOk && end - (found + 3) >= 12) {
            out.append(text, pos, found - pos);
            out.append("sk-<redacted>");
            pos = end;
        } else {
            out.append(text, pos, found - pos + 3);
            pos = found + 3;
        }
    }
    text.swap(out);
}

void stripUrlQueriesInLog(std::string& text) {
    const std::array<std::string_view, 2> schemes = {"https://", "http://"};
    for (std::string_view scheme : schemes) {
        std::string lower = toAsciiLower(text);
        std::string out;
        out.reserve(text.size());
        size_t pos = 0;
        while (pos < text.size()) {
            const size_t found = lower.find(scheme, pos);
            if (found == std::string::npos) {
                out.append(text, pos, std::string::npos);
                break;
            }
            size_t urlEnd = found + scheme.size();
            while (urlEnd < text.size() && isTokenValueChar(text[urlEnd]))
                ++urlEnd;
            const std::string_view url(text.data() + found, urlEnd - found);
            const size_t queryPos = url.find('?');
            if (queryPos != std::string_view::npos) {
                out.append(text, pos, found - pos + queryPos);
                out.append("?<redacted>");
                pos = urlEnd;
            } else {
                out.append(text, pos, urlEnd - pos);
                pos = urlEnd;
            }
        }
        text.swap(out);
    }
}

nlohmann::json pathProbeMeta(const std::string& utf8Path) {
    if (utf8Path.empty())
        return {{"configured", false}};
    bool hasNonAscii = false;
    for (unsigned char ch : utf8Path) {
        if (ch >= 0x80) {
            hasNonAscii = true;
            break;
        }
    }
    std::error_code ec;
    const std::filesystem::path fsPath(text_encoding::toWide(utf8Path));
    const bool exists = std::filesystem::exists(fsPath, ec) && !ec;
    ec.clear();
    const bool isDir = exists && std::filesystem::is_directory(fsPath, ec) && !ec;
    return {
        {"configured", true},
        {"exists", exists},
        {"isDirectory", isDir},
        {"hasNonAscii", hasNonAscii},
    };
}

} // namespace

RedactionContext captureSystemRedactionContext(const std::wstring& configDir,
                                               const std::wstring& installDir,
                                               const std::wstring& logDir) {
    RedactionContext ctx;
    ctx.userProfile = readEnvVar(L"USERPROFILE");
    ctx.localAppData = readEnvVar(L"LOCALAPPDATA");
    ctx.roamingAppData = readEnvVar(L"APPDATA");
    ctx.tempDir = readEnvVar(L"TEMP");
    ctx.programFiles = readEnvVar(L"ProgramFiles");
    ctx.programFilesX86 = readEnvVar(L"ProgramFiles(x86)");
    ctx.configDir = configDir;
    ctx.installDir = installDir;
    ctx.logDir = logDir;

    wchar_t userBuf[256]{};
    DWORD userLen = static_cast<DWORD>(std::size(userBuf));
    if (GetUserNameW(userBuf, &userLen) && userLen > 1)
        ctx.userName.assign(userBuf, userLen - 1);

    wchar_t compBuf[256]{};
    DWORD compLen = static_cast<DWORD>(std::size(compBuf));
    if (GetComputerNameW(compBuf, &compLen) && compLen > 0)
        ctx.computerName.assign(compBuf, compLen);

    return ctx;
}

std::string redactPath(const std::string& utf8Path, const RedactionContext& ctx,
                       bool keepLeafFileName) {
    if (utf8Path.empty())
        return {};

    const std::string normalized = normalizePathForMatch(utf8Path);
    const auto prefixes = buildPrefixEntries(ctx);

    std::string rootToken;
    std::string remainder;
    bool safeRelative = false;

    for (const auto& entry : prefixes) {
        if (normalized == entry.normalized) {
            return entry.token;
        }
        if (normalized.size() > entry.normalized.size() &&
            normalized.compare(0, entry.normalized.size(), entry.normalized) == 0 &&
            normalized[entry.normalized.size()] == '\\') {
            rootToken = entry.token;
            remainder = utf8Path.substr(entry.raw.size());
            safeRelative = entry.safeRelative;
            break;
        }
    }

    if (rootToken.empty()) {
        if (utf8Path.size() >= 2 &&
            ((utf8Path[0] == '\\' && utf8Path[1] == '\\') ||
             (utf8Path[0] == '/' && utf8Path[1] == '/'))) {
            const auto segs = splitPathSegments(utf8Path);
            rootToken = "\\\\<host>\\<share>";
            if (segs.size() > 2) {
                for (size_t i = 2; i < segs.size(); ++i) {
                    remainder.push_back('\\');
                    remainder.append(segs[i]);
                }
            }
        } else if (utf8Path.size() >= 2 && std::isalpha(static_cast<unsigned char>(utf8Path[0])) &&
                   utf8Path[1] == ':') {
            rootToken.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(utf8Path[0]))));
            rootToken.push_back(':');
            remainder = utf8Path.substr(2);
        } else {
            rootToken = "<relative>";
            remainder = utf8Path;
        }
    }

    const auto segments = splitPathSegments(remainder);
    if (segments.empty())
        return rootToken;

    std::string result = rootToken;
    for (size_t i = 0; i < segments.size(); ++i) {
        result.push_back('\\');
        const bool isLast = i + 1 == segments.size();
        if (safeRelative) {
            result.append(segments[i]);
        } else if (isLast && keepLeafFileName) {
            result.append(segments[i]);
        } else if (i == 0 && toAsciiLower(segments[i]) == "users") {
            result.append("Users");
        } else if (i == 1 && toAsciiLower(segments[0]) == "users") {
            result.append("<user>");
        } else {
            result.append("<dir>");
        }
    }
    return result;
}

std::string redactUrl(const std::string& url) {
    if (url.empty())
        return {};
    const size_t schemeEnd = url.find("://");
    if (schemeEnd == std::string::npos)
        return "<redacted-url:" + hexHash8(url) + ">";

    const std::string scheme = toAsciiLower(std::string_view(url.data(), schemeEnd));
    const size_t authorityStart = schemeEnd + 3;
    size_t authorityEnd = url.find_first_of("/?#", authorityStart);
    if (authorityEnd == std::string::npos)
        authorityEnd = url.size();

    std::string_view authority(url.data() + authorityStart, authorityEnd - authorityStart);
    const size_t atPos = authority.rfind('@');
    if (atPos != std::string_view::npos)
        authority = authority.substr(atPos + 1);

    std::string host;
    std::string port;
    if (!authority.empty() && authority.front() == '[') {
        const size_t closeBracket = authority.find(']');
        if (closeBracket != std::string_view::npos) {
            host = std::string(authority.substr(0, closeBracket + 1));
            if (closeBracket + 1 < authority.size() && authority[closeBracket + 1] == ':')
                port = std::string(authority.substr(closeBracket + 1));
        } else {
            host = std::string(authority);
        }
    } else {
        const size_t colon = authority.rfind(':');
        if (colon != std::string_view::npos) {
            host = std::string(authority.substr(0, colon));
            port = std::string(authority.substr(colon));
        } else {
            host = std::string(authority);
        }
    }

    const std::string lowerHost = toAsciiLower(host);
    const bool isLocal = lowerHost == "localhost" || lowerHost == "127.0.0.1" ||
                         lowerHost == "[::1]" || lowerHost == "::1";
    const std::string hostDisplay =
        isLocal ? (lowerHost + port) : ("<host:" + hexHash8(lowerHost + port) + ">");
    const bool hasPathOrQuery = authorityEnd < url.size() && url[authorityEnd] != '\0';
    return scheme + "://" + hostDisplay + (hasPathOrQuery ? "/<redacted>" : "");
}

std::string redactLogText(const std::string& utf8Text, const RedactionContext& ctx) {
    if (utf8Text.empty())
        return {};
    std::string out = utf8Text;

    const auto prefixes = buildPrefixEntries(ctx);
    for (const auto& entry : prefixes) {
        if (entry.raw.size() >= 4) {
            replaceCaseInsensitiveLiteral(out, entry.raw, entry.token, false);
            std::string slashVariant = entry.raw;
            std::replace(slashVariant.begin(), slashVariant.end(), '\\', '/');
            if (slashVariant != entry.raw)
                replaceCaseInsensitiveLiteral(out, slashVariant, entry.token, false);
        }
    }

    replaceUsersSegment(out);

    const std::string userUtf8 = text_encoding::toUtf8(ctx.userName);
    if (userUtf8.size() >= 3)
        replaceCaseInsensitiveLiteral(out, userUtf8, "<user>", true);

    const std::string compUtf8 = text_encoding::toUtf8(ctx.computerName);
    if (compUtf8.size() >= 3)
        replaceCaseInsensitiveLiteral(out, compUtf8, "<computer>", true);

    redactKeyValueSecrets(out);
    redactSkTokens(out);
    stripUrlQueriesInLog(out);
    return out;
}

nlohmann::json redactSettingsJson(const nlohmann::json& rawSettings, const RedactionContext& ctx,
                                  bool aiApiKeyConfigured, bool tickTickTokenConfigured) {
    nlohmann::json out = rawSettings.is_object() ? rawSettings : nlohmann::json::object();
    nlohmann::json meta = nlohmann::json::object();
    meta["aiApiKeyConfigured"] = aiApiKeyConfigured;
    meta["tickTickTokenConfigured"] = tickTickTokenConfigured;

    if (out.contains("jinrishiciToken") && out["jinrishiciToken"].is_string()) {
        const auto token = out["jinrishiciToken"].get<std::string>();
        meta["jinrishiciTokenConfigured"] = !token.empty();
        if (!token.empty())
            out["jinrishiciToken"] = "<redacted>";
    }

    if (out.contains("aiBaseUrl") && out["aiBaseUrl"].is_string()) {
        const auto url = out["aiBaseUrl"].get<std::string>();
        meta["aiBaseUrlConfigured"] = !url.empty();
        out["aiBaseUrl"] = redactUrl(url);
    }

    for (const char* pathKey : {"qqLocalLyricsPath", "customLocalLyricsPath", "logDirectory"}) {
        if (out.contains(pathKey) && out[pathKey].is_string()) {
            const auto raw = out[pathKey].get<std::string>();
            meta[std::string(pathKey) + "Status"] = pathProbeMeta(raw);
            out[pathKey] = redactPath(raw, ctx, false);
        }
    }

    if (out.contains("idleCustomWelcome") && out["idleCustomWelcome"].is_string()) {
        const auto text = out["idleCustomWelcome"].get<std::string>();
        if (!text.empty())
            out["idleCustomWelcome"] = "<redacted:bytes=" + std::to_string(text.size()) + ">";
    }

    if (out.contains("idleQuoteCache") && out["idleQuoteCache"].is_object()) {
        auto& cache = out["idleQuoteCache"];
        for (const char* key : {"text", "origin", "uuid"}) {
            if (cache.contains(key) && cache[key].is_string()) {
                const auto val = cache[key].get<std::string>();
                if (!val.empty())
                    cache[key] = "<redacted:bytes=" + std::to_string(val.size()) + ">";
            }
        }
    }

    if (out.contains("idleApps") && out["idleApps"].is_array()) {
        for (auto& entry : out["idleApps"]) {
            if (!entry.is_object())
                continue;
            if (entry.contains("path") && entry["path"].is_string()) {
                entry["path"] = redactPath(entry["path"].get<std::string>(), ctx, true);
            }
            if (entry.contains("customName") && entry["customName"].is_string()) {
                const auto name = entry["customName"].get<std::string>();
                if (!name.empty())
                    entry["customName"] = "<redacted:bytes=" + std::to_string(name.size()) + ">";
            }
        }
    }

    if (out.contains("playerOpenRules") && out["playerOpenRules"].is_array()) {
        for (auto& entry : out["playerOpenRules"]) {
            if (!entry.is_object())
                continue;
            if (entry.contains("programPath") && entry["programPath"].is_string()) {
                entry["programPath"] =
                    redactPath(entry["programPath"].get<std::string>(), ctx, true);
            }
        }
    }

    out["_redactionMeta"] = std::move(meta);
    return out;
}

} // namespace diagnostics
