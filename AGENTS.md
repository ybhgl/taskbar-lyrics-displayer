# 项目协作约束

本文档仅保留全局硬红线、目录索引与交付要求。改动具体子系统前，请按下方索引加载 `.agents/skills/` 中对应的局部 Skill。

## 全局红线与设计原则

- 所有权与接口克制：窗口和绘制器不直接保存应用配置；宿主不因持有字段而堆入新职责；优先通过私有字段和具名操作表达所有权，不公开内部方法，只读借用使用 `const` 引用或 `span`；不用大量回调或宿主可写引用掩盖循环依赖，不引入宏分发表、事件总线或通用框架。
- 线程与设备隔离：任务栏窗口、媒体卡片与切歌弹窗各自拥有专用 UI 线程；跨线程传参按值复制，不返回内部可写指针或引用；单线程 D2D/D3D/DXGI 设备链不跨线程共享，设备资源随设备代次重建；退出须先停工作并关闭回调队列，再销毁窗口与资源。
- 后台与日志红线：禁止新增裸 `.detach()` 线程（`application_dialogs.cpp` 中 STA `IFileDialog` 例外）；禁止在主 UI 线程或持有业务互斥锁期间同步遍历删除磁盘文件；日志锁序为先 I/O 后状态，普通按钮不得调用 `flushSync`。
- 安全与进程边界：API Key 仅经 Windows 凭据管理器读写，绝不写入配置或日志；主进程严禁直接调用 SMTC WinRT 接口。
- 代次与兼容红线：切歌变更曲目键（含 QQ 防抖分支）时立即递增 `requestGeneration_`，迟到结果不得覆盖新曲目；默认字体继续使用 Noto Sans SC；未获允许前不改变已有默认值与配置语义，新增配置以向后兼容可选字段扩展。

## 目录索引与局部 Skill

| 目录 / 模块 | 职责摘要 | 局部 Skill |
| --- | --- | --- |
| `src/app/` | 应用编排、持久化配置的用户操作、异步结果接收与界面发布 | 按具体联动模块加载 |
| `src/ui/taskbar_host.cpp`、`src/ui/taskbar/{placement,floating_*,paused_content}.*` | 宿主编排、任务栏定位、悬浮模式、暂停收起与歌词面板 | `taskbar-layout-and-floating` |
| `src/ui/taskbar/{scene_transition,song_overlay_transition}.*`、`src/ui/song_transition.h`、`src/graphics/` | 场景与切歌转场、批量更新、`RenderState`、D2D 设备与共享图形基础 | `taskbar-transitions-and-render` |
| `src/settings/`、`src/ui/settings/`、`src/ui/onboarding_dialog.*` | 配置解析、设置页、显示器作用域、有效外观与互斥规则 | `settings-and-display-rules` |
| `src/lyric/`（宠物除外）、`src/idle/holiday_festival.*`、`karaoke_timeline.*`、`ai_marker_inline.*`、`credential_store.*` | 逐字修复、歌词彩蛋、AI 客户端/缓存与请求代次 | `lyrics-and-ai` |
| `ai_pet_*`、`pet_choreography*`、`pet_remarks.*`、`DockPet`、`src/ui/pet_bubble.*` | 伴听宠物编排、评论生成与气泡绘制 | `dock-pet` |
| `src/ui/{anchored_popup,app_volume_list,song_toast}.*`、`src/ui/media_popup/`、`src/media/app_volume.*` | 独立浮层、媒体卡片、切歌弹窗与应用音量 | `floating-popups-and-media-ui` |
| `src/media/smtc*`、`src/media/kugou_*`、`src/plugins/`、`application_plugins.cpp`、`plugin_info.h` | SMTC 子进程、播放器插件与酷狗内置适配 | `smtc-and-player-plugins` |
| `src/util/{background_threads,cache_cleanup,text_encoding}.*`、线程/重入/托盘/日志 | UI 线程通信、重入与存活防护、后台回收、缓存清理与日志 | `win32-threading-and-lifecycle` |

## 修改检查与交付

- 新增状态时明确唯一写入者、清理时机及是否需要保存，不重复缓存可直接推导的结果；新增设置项需同时核对 `settings-and-display-rules` 中的核对项。
- 跨文件提取后核对声明、定义、所有调用者、访问权限、头文件依赖和 `CMakeLists.txt` 源文件列表，移除旧实现及失真注释，检查是否引入重复状态、绕过更新入口或扩大接口权限；文件行数只作提示，不作拆分目标。
- 交付时说明完成的修改、实际执行的检查与未验证部分，给出与修改范围对应的人工回归清单；不得把静态检查描述成编译或功能测试通过。
