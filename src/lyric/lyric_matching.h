#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace lyric_detail {

constexpr int kScoreThreshold = 80;
constexpr int kImmediateAcceptScore = 95;
// 跨文字系统歌手（如纯拉丁 vs 纯 CJK）视为未验证的别名假设，封顶在立即录用线之下，
// 避免其压过歌手证据确凿的同语言候选。
constexpr int kCrossScriptArtistMaxScore = kImmediateAcceptScore - 1;

struct MatchQuery {
    std::wstring title;
    std::wstring artist;
    int64_t durationMs = 0;
    std::vector<std::wstring> versionTags; // 从原始（未净化）标题提取
};

struct SearchVariant {
    std::wstring title;
    std::wstring artist;
};

using ArtistAliases = std::vector<std::wstring>;

enum class ArtistScriptKind {
    None,
    Latin,
    Cjk,
};

struct PreparedArtistQuery {
    std::wstring raw;
    bool useful = false;
    bool valid = false;
    ArtistScriptKind pureScript = ArtistScriptKind::None;
    std::wstring normalized;
    std::wstring normalizedWithSlashes;
    std::vector<ArtistAliases> entries;
    std::vector<std::wstring> flatAliases; // 排序去重，用于零交集快速剪枝
};

struct PreparedMatchQuery {
    MatchQuery raw;
    bool validTitle = false;
    std::wstring normalizedTitle;
    std::vector<std::wstring> sortedVersionTags;
    PreparedArtistQuery artist;
};

std::wstring trimW(const std::wstring& s);
std::wstring lowerW(std::wstring value);
void replaceAllW(std::wstring& s, const std::wstring& from, const std::wstring& to);
std::wstring simplifiedChinese(const std::wstring& text);

void stripTrailingBrackets(std::wstring& s, std::vector<std::wstring>* tagsOut);
std::wstring stripVersionSuffix(std::wstring s);
std::wstring stripDelimitedVersionSuffix(const std::wstring& s);
std::wstring normalizeTitle(const std::wstring& s);
std::vector<std::wstring> extractVersionTags(const std::wstring& s);
bool titleEndsWithArtist(const std::wstring& title, const std::wstring& artist);

double jaroWinkler(const std::wstring& a, const std::wstring& b);
int titleSimilarity(const std::wstring& a, const std::wstring& b);
int titleSimilarityNormalized(const std::wstring& na, const std::wstring& nb);
int singerSimilarity(const std::wstring& a, const std::wstring& b);
PreparedArtistQuery prepareArtistQuery(const std::wstring& artist);
PreparedMatchQuery prepareMatchQuery(const MatchQuery& q);
int singerSimilarityPrepared(const PreparedArtistQuery& left, const std::wstring& right);
double durationSimilarity(int64_t queryMs, int64_t candMs);

void addSearchVariant(std::vector<SearchVariant>& variants, std::wstring title,
                      std::wstring artist);
std::wstring primaryArtist(const std::wstring& artist);
std::vector<SearchVariant> buildSearchVariants(const MatchQuery& q);
std::wstring makeSearchQuery(const SearchVariant& variant);

int scoreCandidate(const MatchQuery& q, const std::wstring& name, const std::wstring& singer,
                   int64_t candDurationMs);
int scoreCandidate(const PreparedMatchQuery& q, const std::wstring& name,
                   const std::wstring& singer, int64_t candDurationMs);
int scoreCandidatePrepared(const PreparedMatchQuery& q, const std::wstring& candNormalizedTitle,
                           const std::vector<std::wstring>& candSortedVersionTags,
                           const std::wstring& singer, int64_t candDurationMs);

} // namespace lyric_detail
