#pragma once

#include "lyric/lyric_http.h"
#include "lyric/lyric_matching.h"
#include "lyric/lyric_provider.h"

#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace lyric_detail {

nlohmann::json getLrclib(CURL* curl, const std::string& resource,
                       const LyricRequest* request = nullptr,
                       const std::atomic<bool>* cancel = nullptr, long timeoutMs = 0);

std::vector<LyricLine> parseLrclibLyrics(const nlohmann::json& record);

bool selectLrclibSearchRecord(const nlohmann::json& records, const PreparedMatchQuery& prepared,
                              std::vector<LyricLine>& out, SongInfo& info,
                              bool* instrumentalOut = nullptr);

std::vector<LyricLine> fetchLrclib(const std::wstring& title, const std::wstring& artist,
                                   const std::wstring& album, int64_t durationMs,
                                   const LyricRequest& request, SongInfo& info,
                                   const std::atomic<bool>* cancel = nullptr,
                                   long timeoutMs = 0);

void searchLrclib(CURL* curl, const std::wstring& title, const std::wstring& artist,
                  std::vector<SearchCandidate>& out, const LyricRequest* request = nullptr,
                  const std::atomic<bool>* cancel = nullptr, long timeoutMs = 0);

} // namespace lyric_detail
