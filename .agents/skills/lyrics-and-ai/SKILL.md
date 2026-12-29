---
name: lyrics-and-ai
description: >-
  歌词逐字时间轴、占位词修复、节日与 AI 歌词彩蛋、AI 客户端凭据/缓存及切歌代次一致性规则。
  修改 src/lyric/（宠物相关除外）、src/idle/holiday_festival.*、src/ui/taskbar/karaoke_timeline.*、
  ai_marker_inline.*、src/util/credential_store.*、ManualSearchDialog，或涉及逐字修复、AI 开关、
  缓存失效与 requestGeneration_ 时使用。
---

# 歌词时间轴、AI 辅助服务与缓存一致性

## 逐字时间轴与辅助标记

- `src/ui/taskbar/karaoke_timeline.*` 统一提供逐字 token 的命中测试几何与按时间定位、插值；`KaraokeTracker` 与歌词特效各自持有缓存，不再各自实现查找和插值。
- `src/ui/taskbar/ai_marker_inline.*` 仅对辅助歌词绑定行首标识，不参与逐字时间轴。
- `src/lyric/word_timing.*` 统一修复各来源逐字时间轴中缺失或过短的词（不足 15 毫秒的占位词按前后空隙或相邻词分配，远短于本行平均词长且后接空闲的词适度延长，空白词不参与），只在歌词进入展示前调用：`PlaybackController` 接收自动与手动歌词时，以及手动搜索预览 `setLines`。各来源解析器、在线缓存与手动歌词文件保持原始数据，不在解析器中各自修补；新增歌词展示入口须接入同一修复。

## 节日外观与 AI 歌词彩蛋

- `src/idle/holiday_festival.*` 仅按本地日期与节假日数据推导运行期节日外观枚举（`LyricEggFestival`），不保存配置。
- `src/lyric/ai_easter_eggs.*` 负责由 AI 结合歌词语境判定彩蛋片段，本地关键词仅作为 AI 候选提示，`LyricEasterEggs` 绘制层只消费歌词行中 AI 判定的 `easterEggs` 片段，不在绘制层直接按关键词触发。

## 凭据、对话窗口与缓存路径

- `src/util/credential_store.*` 与 `src/lyric/ai_chat_client.*` 属于共享基础能力。API Key 只经 Windows 凭据管理器读写，绝不写入设置文件或运行日志，仅在发起请求时按值传给后台线程。
- 对话窗口（如 `ManualSearchDialog`）不得直接持有 `PlaybackController` 内部 Provider 的可变引用，应通过受控服务回调委派。
- AI 缓存文件名统一经 `ai_chat::hashCacheField` 与 `ai_chat::cacheFilePath` 生成，改动计算方式会使已有缓存失效。

## 请求代次、AI 开关与中止语义

- 完整展示帧、异步歌词、AI 识别/补全/音节估算/歌词彩蛋和封面结果按版本及请求代次接收，所有切歌路径（含 QQ 防抖分支）在变更曲目键时立即递增 `requestGeneration_`，旧曲目的迟到结果不能覆盖新曲目。暂停 seek、快速切歌和同曲元数据补齐保持原有语义。
- 关闭 AI 总开关或对应子开关时必须立即撤下正在展示/预览的 AI 结果、作废在途请求并保留原有持久偏好。
- 手动搜索应用的歌词默认不受「始终使用 AI 翻译」自动覆盖。
- AI 业务请求在切歌、切换版本或关闭功能时支持按请求代次通过 curl 回调中止，磁盘缓存写入采用临时文件原子替换并在落盘前确认未退出、未取消。
- 清除内存或磁盘缓存时在删盘前同步取消对应在途请求（防止结果回写刚清理的目录）并作废请求代次与尝试标记（保留当前已展示歌词不受影响）。Provider 线程管理与 `stopAndJoin` 见 `win32-threading-and-lifecycle`。
