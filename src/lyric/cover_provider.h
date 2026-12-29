#pragma once

#include "util/cache_cleanup.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// 专辑封面下载：当 SMTC 没有提供有效缩略图时，从在线来源获取并落盘缓存。
class CoverProvider {
public:
    using ReadyCallback = std::function<void(std::shared_ptr<const std::vector<uint8_t>>)>;

    CoverProvider();
    ~CoverProvider();

    CoverProvider(const CoverProvider&) = delete;
    CoverProvider& operator=(const CoverProvider&) = delete;

    // 设置封面磁盘缓存目录；空路径表示不落盘。
    void setCacheDir(const std::wstring& dir);
    cache_cleanup::FileRule cacheFileRule() const;
    // 清理封面磁盘缓存前调用：阻止已在途的旧下载在删盘后回写缓存。
    void invalidateCacheWrites();

    // QQ 音乐：按 albummid 异步下载封面；callback 在工作线程触发（失败时返回 nullptr）
    void requestAsync(const std::wstring& albummid, ReadyCallback cb);

    // 网易云：按增强 SMTC 提供的歌曲 ID 查询歌曲详情并异步下载专辑封面
    void requestNeteaseAsync(const std::wstring& songId, ReadyCallback cb);

    void requestMusicBrainzAsync(const std::wstring& album, const std::wstring& albumArtist,
                                 ReadyCallback cb);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
