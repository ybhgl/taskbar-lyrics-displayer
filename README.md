<div align="center">
   <img src="asset/logo-dark.png" width="96" alt="logo">
   <h1>Windows 任务栏歌词</h1>
   <p>Windows Taskbar Lyrics</p>
   <p>把 QQ 音乐、网易云音乐、汽水音乐、Spotify、椒盐音乐和酷狗音乐的歌词嵌入 Windows 10/11 任务栏——滚动歌词、每日一言、逐字高亮、播放控制、音频频谱，支持 Windows 11 任务栏上、下、左、右四边布局，程序本体为 C++ 原生实现，无 Electron、WebView 和 .NET/WPF 运行时，秉持工具软件应尽可能少占内存的原则</p>
   <p>
      <a href="https://github.com/ybhgl/taskbar-lyrics-displayer/releases/latest"><img src="https://img.shields.io/github/v/release/ybhgl/taskbar-lyrics-displayer?display_name=tag&amp;sort=semver" alt="最新版本"></a>
      <a href="LICENSE"><img src="https://img.shields.io/github/license/ybhgl/taskbar-lyrics-displayer" alt="许可证"></a>
      <img src="https://img.shields.io/badge/Windows-10%20%7C%2011-0078D4?logo=windows11&amp;logoColor=white" alt="Windows 10/11">
   </p>
   <p>
      <img src="https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&amp;logoColor=white" alt="C++20">
      <img src="https://img.shields.io/badge/UI-Win32-0078D4?logo=windows11&amp;logoColor=white" alt="Win32">
      <img src="https://img.shields.io/badge/Rendering-DirectComposition%20%2B%20Direct2D-5C2D91" alt="DirectComposition + Direct2D">
      <img src="https://img.shields.io/badge/Build-CMake-064F8C?logo=cmake&amp;logoColor=white" alt="CMake">
      <img src="https://img.shields.io/badge/Dependencies-vcpkg-85EA2D" alt="vcpkg">
   </p>
   <p>
      <a href="https://ybhgl.github.io/taskbar-lyrics-displayer">官方网站</a> ·
      <a href="https://ybhgl.github.io/taskbar-lyrics-displayer/docs.html">文档中心</a> ·
      <a href="https://github.com/ybhgl/taskbar-lyrics-displayer/releases/latest">GitHub 下载</a> ·
      <a href="https://github.com/ybhgl/taskbar-lyrics-displayer/releases">更新日志</a> ·
      <a href="https://ybhgl.github.io/taskbar-lyrics-displayer/feedback.html">问题反馈</a>
   </p>
   <p align="center">
      <a href="https://ybhgl.github.io/taskbar-lyrics-displayer/#product-video"><img src="asset/social-preview.png" width="100%" alt="点击观看任务栏歌词产品介绍视频"></a>
   </p>
   <p>
      <a href="https://ybhgl.github.io/taskbar-lyrics-displayer/#product-video">▶ 观看产品介绍视频</a> ·
      <a href="asset/taskbar-lyrics-promo.mp4">视频文件</a> ·
      <a href="https://ybhgl.github.io/taskbar-lyrics-displayer/showcase.html">截图与功能示例</a>
   </p>
</div>

## 项目核心功能

- **任务栏内嵌歌词**：以接近 Windows 11 原生媒体卡片的样式，把专辑封面、歌名歌手和当前歌词嵌入任务栏空闲区，自动避开任务栏按钮（含 Windows 10 经典任务栏原生兜底探测），可拖动换位，支持上、下、左、右四边任务栏与竖排歌词；支持自定义歌曲信息显示内容、位置（独立分栏或歌词上方／旁侧）与对齐，以及暂停时隐藏歌词、封面或歌曲信息
- **四种展示模式**：内嵌、沉浸（覆盖整条任务栏并居中显示歌词）、Dock（屏幕顶部或底部的独立歌词栏）和悬浮（桌面上的透明歌词条、胶囊，或可平行、扇形排列、左右转向、上下仰俯并支持景深模糊、物理弹簧阻尼滚动、滚轮浏览与点击跳转进度的多行滚动歌词面板），多显示器可分别配置
- **多播放器支持**：适配 QQ 音乐、网易云音乐、汽水音乐、Spotify、椒盐音乐和酷狗音乐（歌词同步需安装随软件附带的进度插件），支持手动指定、自动选择（最新播放优先）和自定义播放优先顺序；开启通用 SMTC 识别后，也能识别浏览器等其他应用
- **多来源歌词**：受控并发检索酷狗、QQ 音乐、网易云音乐、LRCLIB 和汽水音乐五个在线来源并按高可信度择优匹配，也支持本地 `.lrc`、音频内嵌歌词和 QQ 音乐本地缓存，在线歌词与专辑封面均接入磁盘 LRU 缓存；繁体曲目信息可以匹配简体歌词，开启「繁体转简体显示」后，歌曲信息、歌词与翻译中的繁体字按词组转为简体显示（日文歌曲保留原文）
- **手动搜索歌词**：自动匹配不准时，可跨来源并发流式搜索（先返回的结果即时展示）、预览候选并微调时间轴，选择结果按歌曲保存
- **逐字高亮与歌词特效**：逐字歌词平滑填充，各来源逐字时间轴中缺失或过短的词会在显示前自动修正，逐行歌词可模拟逐字推进；提供星尘跟唱、跟唱流光、笔触下划线、字间涟漪、逐字浮波、长音辉光、唱词聚光、逐字弹入与逐字液态填充共九项可组合使用的歌词特效，以及长前奏与长间奏进唱指示器（呼吸点、倒计时细条、浮起音符、音量律动）
- **翻译与罗马音**：显示歌词源提供的翻译或罗马音，没有辅助歌词时可用双行歌词预览下一句
- **AI 辅助服务**：接入自备的 OpenAI 兼容接口，为外文歌词生成翻译（含诗意和多种方言版本）与罗马音，估算逐字节奏，在找不到歌词时识别实际歌名，根据歌词语境触发彩蛋动画，并驱动伴听宠物随歌表演与头顶气泡评论；支持按功能独立配置模型，彩蛋、随歌表演与评论使用同一模型时自动合并请求
- **播放控制与媒体卡片**：通过内嵌播放控件或展开的媒体卡片切歌、切换播放模式、跳转进度，并可单独调节音乐播放器的音量，开启「音量控制显示其他应用」后还能同时调节其他正在播放的应用；开启「媒体卡片歌词面板」后可在卡片中浏览歌词，播放器支持跳转进度时点击歌词即可跳到该句；点击专辑封面可打开播放器，也能为个别播放器指定点击时运行的程序
- **音频频谱**：只捕获当前播放器的音频，提供五种频谱样式和可叠加的频谱特效
- **外观定制**：可自定义字体、颜色、光晕描边、翻译与罗马音颜色和深浅色主题，专辑取色接入 Oklch 与 APCA 感知对比度自适应并支持 Oklab 平滑色彩过渡；全界面跑马灯支持惯性缓动与 S 曲线边缘羽化；提供黑胶唱片、呼吸光晕、叠放卡片、进度环等封面效果，以及封面模糊、动态凝光、播放进度和动态背景
- **切歌动画与弹窗**：切歌时可选滑入、缩放、淡化、擦除或封面翻转的内容过渡；切歌弹窗支持六方位停靠、底边倒计时进度条、无描边圆角卡片（样式与低电量提醒一致），以及可选悬停暂停与切歌控制
- **空闲内容**：没有播放音乐时显示每日一言或欢迎语（关闭空闲文字时快捷启动与滴答清单以简洁音符图标占位），提供常用应用快速打开和滴答清单今日任务；伴听宠物可在沉浸、Dock 与横向内嵌任务栏中陪伴，支持随时关闭
- **资源监视**：在 Dock 或内嵌模式中显示 CPU、内存、网速、GPU 等系统指标，监控标签可选文字、图标或隐藏
- **性能与存储**：提供正常、低渲染、完全停止和极简四档性能模式，帧调度在 Windows 11 上对齐合成器时钟，自动适配锁屏、息屏、休眠与系统节电模式，有全屏应用时可自动切换；内存紧张时可开启「省内存渲染」；媒体缓存与 AI 缓存支持统一 LRU 容量上限治理与分类清理
- **运行与维护**：提供运行日志、一键导出脱敏诊断包（含异常自愈报告，可选附带崩溃／卡死 MiniDump 转储）、开机自启动（普通／管理员权限），以及 GitHub 更新检查

## 本分支独有功能

除上游功能外，本分支额外提供以下特性：

- **资源监视扩展**：
  - 在 CPU、内存、上行、下行、GPU、CPU 频率之外新增「磁盘使用率」与「电池电量」两项监控指标（默认关闭），8 项指标均可独立勾选与排序，顺序按显示器分别保存；「显示监控项」和「监视的电池」菜单支持行首勾选显隐、行尾手柄拖拽排序，超出一页时可在资源区滚轮翻页
  - 「监视的 GPU / 网卡 / 磁盘 / 电池」硬件选择全局保存；电池可同时勾选电脑电池与已连接的电池外设并调整显示顺序，断开的设备保留配置，重新连接后沿用
  - 鼠标悬停资源监视区域弹出资源悬浮卡片，与快捷启动统一浮窗并支持快捷启动 ↔ 资源监视双卡互切；资源悬浮卡片、资源详情弹窗及统一媒体卡片的位置跟随鼠标位置（以触发瞬间的鼠标位置为中心弹出），并自动限制在当前显示器工作区内（保留 12 DIP 安全边距）；资源详情弹窗固定在屏幕后可通过标题栏自由拖动，支持拖出屏幕或工作区且松手不回弹，亚克力背景在部分越界时持续实时模糊；浮窗与详情弹窗的进出动画按任务栏所在边自适应方向（顶部任务栏从上方滑入、向上收回）；资源监视区域支持双击启动指定应用
  - 资源详情弹窗提供 CPU、内存、GPU、磁盘、网络、电池页签，支持切换具体设备并查看各自的历史曲线与高占用进程 Top 列表，进程行显示真实图标；网络页展示 WLAN、网关延迟、公网延迟与公网 IPv4（公网探测默认关闭，开启后才会访问公共 IP 查询服务），IP 可点击复制。布局与交互参考 [TaskMonitor](https://github.com/linesoft2/TaskMonitor)（按本分支原生实现重写）
  - 电池全量接入：支持电脑电池、PnP/蓝牙/XInput 设备以及大量 HID/串口外设驱动与蓝牙 GATT 设备，按设备去重并识别品牌与设备类型，详情页展示充电趋势。设备电量读取与设备表驱动参考 [battery-hub](https://github.com/battery-hub/battery-hub)（已按本分支原生实现移植）
  - GPU 传感器除通用指标外，还通过 DXCore 与厂商接口（NVIDIA NVML、Intel IGCL、AMD ADLX）读取核心/显存频率、温度、功耗与电压
  - 网速只采样默认出口的物理网卡，跳过代理 TUN 等虚拟网络接口，避免重复或镜像计数
  - 网络详情展示按进程网络流量：优先请求管理员范围实时统计，失败时自动回退到普通权限范围并定期重试；未以管理员权限运行时，卡片底部显示「以管理员权限启动」按钮，点击并确认 UAC 后以管理员权限重启应用
  - 设置窗口在「内容 → 资源监视」集中管理上述资源监视开关、监控项、硬件选择与低电量提醒
- **开机自启动与管理员权限**：开机启动方式分为关闭、普通权限（写入当前用户 Run 键）与管理员权限（创建登录触发、最高权限的计划任务，登录时静默提权不弹 UAC），两种方式互斥切换并以系统真实状态为准；设置窗口「显示」页提供三选一「开机启动方式」，托盘菜单提供两项互斥勾选，切换管理员权限方式时如当前非管理员会请求 UAC 提权辅助进程完成写入
- **低电量提醒**：与切歌弹窗各自独立存储、互不共享的开关、显示时长、全屏应用时关闭弹窗、显示器选择、六方位停靠位置（左上/中上/右上/左下/中下/右下）与效果预览设置；按设备配置是否提醒及电量阈值，充电中的设备不提醒，每个设备每次程序运行只提醒一次；全屏期间跳过提醒且不消耗提醒次数，退出全屏后仍低于阈值时补提醒；预览始终可用示例设备展示，提醒以独立浮窗按顺序展示
- **卡片背景与材质**：媒体卡片、每日一言、快捷启动卡片、资源悬浮窗、切歌弹窗与低电量提醒弹窗统一支持纯色、Mica、Mica Alt、亚克力与动态凝光背景；Mica/Mica Alt 使用模糊桌面壁纸与官方 Tint/Luminosity 配色混合，颜色随卡片在壁纸上的位置实时变化，其中 Mica 更接近不透明纯色底、Mica Alt 更通透并保留更多壁纸色彩；亚克力实时模糊后方内容，支持卡片部分拖出屏幕后继续绘制并在抓屏失败时保留上一份背景；卡片材质与动态凝光按显示器刷新率刷新，并受性能模式上限约束（极简最高 60Hz，低渲染与完全停止最高 30Hz）；关闭透明效果、节电模式、高对比度或固定资源详情卡片失去焦点时回退官方中性纯色（Mica 用 `#F3F3F3` / `#202020`，Mica Alt 用 `#DADADA` / `#0A0A0A`）；按背景明暗自动切换黑白文字，纯色背景可跟随专辑主色
- **歌词字体字重**：歌词字重可在 100–900 之间独立调节（步进 10），斜体开关独立生效；字体窗口会自动定位到当前字体设置。界面字体仍沿用原有样式选择
- **内嵌内容长度控制**：「自动长度」跟随任务栏可用空白区；关闭后可通过「最大宽度」（160–1200 DIP）与百分比滑块限制内嵌内容长度，空间不足时仍自动压缩、换位或隐藏
- **伴听宠物默认关闭**：保留「显示伴听宠物」开关，本分支默认不显示，可按需开启
- **仅 GitHub 更新与下载**：移除 Gitee 更新源入口，项目链接与更新检查统一指向 GitHub
- **分支 CI 验证**：本分支提供 `.github/workflows/ci.yml`，在任意分支推送、Pull Request 或手动触发时执行 Windows x64 Debug 构建与测试（不打包、不发布）；发布流程仍只在推送 `v*` 标签时执行

## 工作原理

- **播放状态**：通过 Windows SMTC（System Media Transport Controls）监听已适配的播放器会话。QQ 音乐按来源标识识别；网易云音乐按 InfLink-rs 写入 SMTC `Genres` 的 `NCM-{歌曲ID}` 标识识别；汽水音乐按 `SourceAppUserModelId=汽水音乐` 识别；Spotify 忽略大小写识别 `Spotify.exe`、`Spotify`，以及形如 `SpotifyAB.SpotifyMusic_<发布者标识>!Spotify` 的会话；椒盐音乐同样忽略大小写识别 `Salt Player for Windows.exe`，并识别形如 `Sakawish.SaltPlayerforWindows_<发布者标识>!SaltPlayerforWindows` 的微软商店会话；酷狗音乐按来源标识 `kugou` 识别。时间线按播放器独立维护，支持播放进度插值、暂停／恢复和切歌
- **酷狗音乐进度插件**：酷狗音乐向 SMTC 上报的播放进度与总时长始终为 0。随软件附带的进度插件 `kugou-timeline.exe` 是独立进程，以只读方式读取酷狗主进程内存中的播放位置和总时长，不写入、不注入；插件由 SMTC 子进程启动，随其一同退出。原理与适配说明见 [插件说明](src/plugins/kugou/README.md)
- **歌词来源**：结合手动选词、本地歌词（自定义单层目录与 QQ 音乐本地 QRC 缓存）和五个跨播放器在线来源（酷狗、QQ 音乐、网易云音乐、LRCLIB、汽水音乐），自动匹配采用分波受控并发检索与高可信度择优早停，详见下方「歌词读取顺序」。在线歌词与专辑封面均接入磁盘 LRU 缓存，与各类 AI 缓存统一按容量上限治理，避免重复联网请求
- **专辑封面来源**：优先使用 SMTC 原生缩略图。Spotify、椒盐音乐和酷狗音乐原生封面缺失时先匹配 QQ 音乐专辑，仍未命中则按专辑名与专辑艺人查询 MusicBrainz，并从 Cover Art Archive 获取正面缩略图；运行日志显示实际采用的封面来源
- **滴答清单任务**：通过 Dida365 Open API 读取未关闭的任务项目，筛选当前日期范围内的未完成任务并按优先级、标题和截止信息排序；API 口令由 Windows 凭据管理器保存，任务详情通过滴答清单网页打开，完成任务时调用对应 API
- **音频频谱**：WASAPI 进程级回环捕获（`ActivateAudioInterfaceAsync`，根据当前来源捕获 QQ 音乐、网易云音乐、汽水音乐、Spotify、椒盐音乐或酷狗音乐的进程树，Win10 2004+ 原生支持，无驱动无注入）→ 1024 点 FFT（50% 重叠）→ 60Hz~14kHz 对数分 12 频段 →「上升立即、下降平滑」，按所选动画帧率绘制，音频采样独立运行
- **SMTC 适配结构**：QQ 音乐和网易云音乐分别处理专属时间线；汽水音乐、Spotify 与椒盐音乐复用离散采样适配器，各实例独立维护进度状态；酷狗音乐在离散采样适配器之上处理插件进度在切歌与拖动后的过渡。公共层负责会话监听、来源选择和控制转发
- **SMTC 独立子进程**：全部 Windows.Media.Control 调用（会话选择、事件监听、播放信息与封面读取、控制命令）运行在同一可执行文件以 `--smtc-host` 参数启动的子进程中，主进程只通过管道消息接收快照并转发控制命令，系统媒体组件异常不会让主程序崩溃。子进程意外退出后按 1 秒起、最长 30 秒的退避间隔自动重启，期间保留最后一份播放快照；子进程放在作业对象中，随主程序退出一起结束，因此任务管理器中会看到两个 `WindowsTaskbarLyrics.exe` 进程
- **任务栏承载结构**：内嵌模式和沉浸模式使用任务栏宿主窗口；沉浸模式覆盖当前任务栏客户区，Dock 模式则切换为 Shell 管理的独立 AppBar，通过 Windows AppBar 协议协商顶部或底部工作区
- **资源监控**：Dock 模式及开启资源监视的内嵌模式通过独立采样线程获取系统 CPU、内存、已连接网络接口的上行/下行速率、GPU 使用率、CPU 当前频率、磁盘使用率与电池电量；8 项指标均可独立开关，全部关闭时停止后台采样并折叠占位，超出一页时在资源区滚轮翻页查看；UI 只读取最近一次快照，不在绘制线程执行系统查询

### 歌词与来源读取顺序

1. **多播放器来源选择**：在「播放来源」可手动指定播放器，或切换「自动选择（最新优先）」和「自定义顺序」。手动指定保持到切回自动模式或目标播放器退出。没有自定义名单时，默认跟随最近开始或恢复播放的播放器。设置名单后默认采用自定义顺序，优先跟随名单中正在播放且排名最靠前的播放器。手动切到最新优先后，软件会保留该选择和原有名单。名单在「设置 → 识别播放器 → 播放器优先顺序」管理。如果都暂停了，保留当前仍有效的会话。浏览器等通用来源须开启「通用 SMTC 识别」并符合白名单或黑名单规则。
2. **默认歌词读取顺序**（从高到低，命中即停）：
   - **① 手动搜索保存的歌词**：按播放平台与曲目标识读取已持久化的手动选词结果，始终最优先，不受本地/在线版本切换影响。
   - **② 自定义本地歌词**（已开启、目录有效且命中当前播放器生效范围时）：仅扫描指定单层目录，同曲优先外部 `.lrc`，其次音频内嵌同步歌词（不读取无时间戳的静态纯文本）。
   - **③ QQ 音乐本地歌词**（仅 QQ 音乐且已开启并配置目录时）：递归查找本地 QRC 缓存，并合并对应的翻译与罗马音。
   - **④ 在线多源歌词**：网易云音乐优先按歌曲 ID 获取原生 YRC／LRC，汽水音乐优先匹配原生歌词并按试听片段起点对齐；未命中后（以及 QQ 音乐、Spotify、椒盐音乐、酷狗音乐与通用 SMTC 应用），第一波受控并发检索 **酷狗 KRC、QQ 音乐 QRC／LRC 与网易云音乐**，优先在高可信匹配中按「酷狗 → QQ 音乐 → 网易云」择优早停；仍未命中时再发起第二波并发检索 **LRCLIB 与汽水音乐**（按「LRCLIB → 汽水音乐」择优），自动跳过已尝试过的原生来源。
3. **切换本地／在线版本后的顺序**：通过托盘或快捷菜单切为「在线优先」后，该曲目改为 **手动选词 → 在线歌词 → 本地歌词**（在线全部未命中时仍自动回退本地）；开启「记住本地歌词版本选择」后会按曲目持久化记住该顺序。
4. **手动搜索候选展示顺序**：命中自定义本地歌词范围时，本地 `.lrc` 与音频内嵌候选排在最前；随后为当前播放器原生在线源（汽水音乐／网易云音乐）→ 酷狗 → QQ 音乐 → LRCLIB（逐字与逐行分别分组）→ 其余在线来源。

## 项目技术栈

| 层 | 技术 |
| --- | --- |
| 语言 / 标准 | C++20（MSVC） |
| 窗口 / 渲染 | Win32 分层窗口（UpdateLayeredWindow）、DirectComposition、Direct2D、DirectWrite |
| 系统接口 | C++/WinRT（SMTC）、WASAPI 进程级回环捕获、UI Automation（任务栏按钮避让） |
| 网络 / 数据 | libcurl、nlohmann/json、zlib、yaml-cpp（Lyricsfile 解析）、TagLib（音频内嵌歌词解析）、OpenCC（繁体转简体显示） |
| 构建 | CMake + Ninja + vcpkg |

## 构建

### 安装构建工具 (Windows 10/11)
- Visual Studio 2022（MSVC + Windows SDK）
- [vcpkg](https://github.com/microsoft/vcpkg)
- CMake ≥ 3.25
- Ninja (Generator)

### 使用 CMake 构建

1. 复制本机 CMake preset，并将其中的 `VCPKG_ROOT` 修改为本机 vcpkg 根目录，比如 `D:/vcpkg`
   ```powershell
   Copy-Item CMakeUserPresets.example.json CMakeUserPresets.json
   ```
2. 配置并构建 Release：
   ```powershell
   cmake --preset local-windows-msvc-release
   cmake --build --preset local-windows-msvc-release
   cmake --install build/local-windows-msvc-release --prefix dist/package --config Release
   ```
3. 如需构建 Debug：
   ```powershell
   cmake --preset local-windows-msvc-debug
   cmake --build --preset local-windows-msvc-debug
   ```

CMake 在 configure 阶段会通过 `vcpkg.json` 自动检查并安装缺失依赖，无需单独执行 `vcpkg install`；`vcpkg.json` 通过 overlay triplet 引用仓库内的 `triplets/x64-windows.cmake`，仅将 OpenCC 依赖的 marisa-trie 改为静态链接。`cmake --install` 会在 `dist/package` 生成包含主程序、运行时 DLL、`opencc` 繁简转换词典和许可证的完整发布目录，Inno Setup 仅负责将该目录封装为安装包。首次切换 preset 或 toolchain 时，可在 configure 命令中添加 `--fresh` 以清除旧的 CMake cache。

## CI/CD 与发布

GitHub Actions 仅在推送 `v*` 版本标签时执行 Windows x64 Release 构建、测试和发布构建校验，生成安装包、独立 PDB 符号归档并发布 GitHub Release。普通分支推送和 Pull Request 会由本分支的 `ci.yml` 执行 Windows x64 Debug 构建与测试，但不打包、不发布；发布流程不提供手动构建入口。构建产物可在对应的 Actions 运行记录中下载；网站仍由独立的 Pages 工作流部署。

Release 正文来自仓库中的 `.github/release-notes.md`。每次发版前，将更新说明写入该文件并随版本修改一起提交，再推送对应标签。Actions 会将文件中的 Markdown 原文用作 Release 内容，不再自动生成默认发布说明。应用内关于页的更新日志也读取同一份 Release 内容。

创建 GitHub Release 时，先同步修改 `src/app_info.h` 与 `installer/WindowsTaskbarLyrics.iss` 中的版本号，然后推送同版本标签，例如：

```powershell
git tag v2.7.0
git push origin v2.7.0
```

标签中的核心版本必须与源码版本一致。带后缀的标签（例如 `v2.7.0-fork.1`）会自动发布为 prerelease，适合在 fork 仓库验证；不带后缀的标签会发布为正式版本。

## 安装包

可以从 [GitHub Releases](https://github.com/ybhgl/taskbar-lyrics-displayer/releases/latest) 获取 x64 安装包

## 使用

完整的使用说明、各项设置及其限制见网站的[文档中心](https://ybhgl.github.io/taskbar-lyrics-displayer/docs.html)。软件运行后，也可以右键托盘图标进入「设置…」，点击设置窗口左下角的「文档中心」直接打开。

## 网易云音乐适配

网易云音乐桌面版需要额外的 SMTC 增强插件才能提供歌曲 ID 和可靠的播放进度。使用网易云音乐前必须安装 BetterNCM 和 InfLink-rs：

1. 从 [BetterNCM Installer](https://github.com/std-microblock/BetterNCM-Installer/releases/latest) 下载并安装 BetterNCM。
2. 打开网易云音乐的 BetterNCM 插件商店，搜索并安装 **InfLink-rs**。
   > 如果插件商店不可用，也可以从 [InfLink-rs Releases](https://github.com/apoint123/inflink-rs/releases/latest) 下载插件后手动安装。
3. 按提示重启网易云音乐，再运行或重启 `WindowsTaskbarLyrics.exe`。

> 只安装 **InfLink-rs**，不要同时安装旧版 InfLink。网易云适配的可用性受 BetterNCM、InfLink-rs 以及网易云音乐客户端版本影响，不保证所有版本均可用。

## 酷狗音乐适配

酷狗音乐桌面版无需额外配置即可识别标题、歌手、封面和播放状态，但它不向 SMTC 上报播放进度，歌词无法随播放滚动。软件安装目录的 `plugins` 下附带了酷狗音乐进度插件，启用步骤如下：

1. 打开「设置 → 识别播放器」，在「插件」分组的「播放器插件」列表中找到「酷狗音乐进度插件」，点击「安装」。
2. 安装后插件自动开启，播放酷狗音乐时状态显示「正在读取酷狗音乐的播放进度」。之后可随时在同一项中关闭或卸载。

首次播放酷狗音乐且尚未安装插件时，软件会通过系统通知提示一次，点击通知可直接跳到上述设置。

也可以在安装程序的附加任务中勾选「安装酷狗音乐进度插件」（默认不勾选），软件下次启动时会自动安装并开启插件；已安装旧版插件时会更新为安装包附带的版本。插件安装到运行安装程序的 Windows 用户的配置目录。

> 插件只读读取酷狗进程中的播放进度，字段布局随酷狗版本变化，新版本可能需要更新插件；酷狗不响应 SMTC 跳转请求，因此无法在任务栏歌词中拖动酷狗的进度。

## 兼容性矩阵

### 播放器与服务

| 对象 | 支持内容 | 额外要求 | 验证状态 |
| --- | --- | --- | --- |
| QQ 音乐桌面版 | SMTC 播放信息、逐字/逐行歌词、手动搜索、频谱、播放控制 | 在 QQ 音乐设置中开启「显示系统媒体传输控件（SMTC）」 | 已测试 2252 ~ 2282 |
| 网易云音乐桌面版 | SMTC 播放信息、原生 YRC／LRC 优先、多源歌词匹配、手动搜索、频谱、播放控制、进度跳转、播放模式切换 | 安装 BetterNCM + InfLink-rs，且不要同时安装旧版 InfLink | 已测试 3.1.38（64 位，Build 205386，Patch 5ca9ba0） ~ 3.1.43(64 位)(Build: 205627) Patch:5d77cd4，具体适配范围以 InfLink-rs 为准 |
| 汽水音乐桌面版 | SMTC 播放信息、原生歌词优先、多源歌词匹配、试听歌词时间对齐、手动搜索、频谱、独立音量、播放控制、进度跳转与应用唤起 | 客户端提供原生 SMTC 会话 | 已测试 3.7.0 ~ 3.8.0 |
| Spotify Windows（64 位） | SMTC 播放信息、多源逐字／逐行歌词、手动搜索、频谱、独立音量、播放控制、进度跳转、播放模式切换与应用唤起 | 使用原生 SMTC；歌词按曲目元数据匹配五个在线来源 | 已测试 1.3.9.2055.g806b5b278de8~1.3.10.2586.g81a118a22460 |
| 椒盐音乐 Salt Player for Windows | SMTC 播放信息、多源逐字／逐行歌词、手动搜索、频谱、独立音量、播放控制、进度跳转、播放模式切换与应用唤起 | 使用客户端原生 SMTC，无需安装任何插件；微软商店版与桌面版均可识别 | 已测试微软商店版 1.19.3 |
| 滴答清单（Dida365） | 同步今日未完成任务、打开网页详情、在任务卡片中完成任务 | 在[滴答清单网页版](https://dida365.com/webapp/)创建普通用户 API 口令；不依赖本地客户端 | 可选集成 |
| 其他上报 SMTC 的应用（含浏览器） | 通用会话识别、多源歌词匹配；歌词同步依赖应用提供的播放进度 | 在「设置 → 识别播放器」开启「通用 SMTC 识别」，按需配置识别范围 | 取决于应用上报的媒体信息 |
| 酷狗音乐桌面版 | SMTC 播放信息、多源逐字／逐行歌词、手动搜索、频谱、播放控制与应用唤起；安装进度插件后歌词随播放进度同步 | 在设置中安装随软件附带的酷狗音乐进度插件；不支持进度跳转 | 已测试 20.1.71.28046 |

### Windows 系统

| 系统 | 支持情况 | 测试版本 |
| --- | --- | --- |
| Windows 10 x64 | 核心功能基本可用；已加入经典任务栏兜底避让探测（待 Windows 10 22H2 实机验证）；沉浸模式与 Dock 模式尚未在 Windows 10 22H2 实机验证；频谱要求 Windows 10 2004 及以上 | Windows 10 22H2 |
| Windows 11 x64 | 支持任务栏歌词与自动避让 | Windows 11 25H2（OS build 26200.9168） |
| Windows 11 26H2 x64 | 支持上、下、左、右四边任务栏；左右侧使用竖向歌词布局 | OS build 26300.9278 ~ 29695.1001 |

目前仅提供 64 位 Windows 版本。

任务栏展示模式限制：每台显示器可独立设置内嵌、沉浸、Dock 或悬浮模式及其背景、Dock 位置、悬浮样式与资源监视，并在该屏右键菜单或拖动时仅影响对应屏幕。内嵌与沉浸模式要求对应显示器已开启系统任务栏（沉浸还要求横向任务栏，竖向时自动回退为内嵌布局），无歌曲播放时沉浸与 Dock 模式同样常驻显示空闲内容；Dock 模式不依赖系统任务栏，只能停靠在目标显示器的顶部或底部并通过 Windows AppBar 占用对应工作区；悬浮模式同样不依赖系统任务栏，窗口可拖动到目标显示器的任意位置，不显示频谱。多显示器下若启用的外接屏断开或异常，软件会保留其配置并在所有已连接屏均未启用时自动回退到主显示器。

展示模式页以外的设置为全部显示器共用。其中封面与歌曲信息、进度与封面背景、媒体控件、悬浮卡片、频谱、歌词对齐与双行歌词、AI 歌词彩蛋、切歌动画等受显示模式影响的选项，按设置窗口中「当前配置显示器」的模式判断能否调整；调整结果对所有支持该功能的显示器生效，暂不支持的显示器保留配置，切换到支持的模式后直接沿用。

### UI Automation 注意事项

Windows 10 22H2 的任务栏 UI Automation 树与 Windows 11 不完全一致。程序的任务栏防遮挡会优先在后台通过 `TaskbarFrame` 的 UI Automation 子树读取开始、搜索、任务视图和应用按钮的矩形；当该路径未返回有效按钮时，会自动回退到经典 Win32 任务栏子窗口层级（枚举直接可见控件与工具栏，并对 `ReBarWindow32` / `WorkerW` 下的 `MSTaskListWClass` 读取实际应用按钮矩形）推导安全空闲区。该兜底路径尚未在 Windows 10 22H2 实机复测，在特殊工具栏布局或自定义任务栏环境下仍可能存在偏差。

该限制主要影响任务栏防遮挡；沉浸模式的歌词、播放控件、完整托盘菜单与让出任务栏交互，以及 Dock 模式的 Windows AppBar 工作区不使用这条 UI Automation 查找链。

## 常见问题

### 播放歌曲后为什么没有显示歌词？

先确认托盘菜单中的任务栏歌词处于开启状态，性能模式不是「完全停止」。QQ 音乐需要在自身设置中开启「显示系统媒体传输控件（SMTC）」；网易云音乐需要正确安装 BetterNCM 与 InfLink-rs。如果任务栏没有足够的安全空间，歌词会自动隐藏，并在空间恢复后重新显示。

### 为什么网易云音乐必须安装额外插件？

网易云音乐官方软件提供的SMTC信息没有进度显示，为了保证完整的使用体验，网易云音乐桌面版需要 InfLink-rs 补充歌曲 ID 和可靠的播放进度，程序才能匹配歌词并保持时间轴同步。安装步骤见[网易云音乐适配](#网易云音乐适配)。

### 为什么酷狗音乐要安装进度插件？

酷狗音乐向 SMTC 上报的播放进度始终为 0，也没有可用的插件接口，歌词只能停在开头。进度插件以只读方式读取酷狗进程中的播放位置，让歌词随播放滚动；不安装插件时仍可识别歌曲并显示歌名与歌手。安装步骤见[酷狗音乐适配](#酷狗音乐适配)。

### 为什么频谱没有显示？

频谱只捕获当前音乐播放器进程的音频，并要求 Windows 10 2004 或更高版本。请确认播放器正在发声、频谱已在设置中开启，并切换到「正常」性能模式；低渲染、完全停止和极简模式会暂停频谱捕获，竖向任务栏模式也会关闭频谱，悬浮模式不显示频谱。

### 任务管理器中为什么有三个 WindowsTaskbarLyrics.exe 进程？

其中一个是专门负责读取 Windows 系统媒体会话（SMTC）的子进程，用于隔离系统媒体组件的异常，避免主程序崩溃。子进程随主程序启动和退出，异常退出后会自动重启，无需手动结束。

播放酷狗音乐且已开启进度插件时，还会看到由该子进程启动的 `kugou-timeline.exe`，切换到其他播放器或关闭插件后它会自动结束。

## 许可证

[Apache-2.0](LICENSE)

## 免责声明

1. **开源协议适用范围**：本项目的 [Apache-2.0](LICENSE) 许可证仅适用于本仓库中的自研源代码，不涵盖且不构成对任何第三方接口、服务数据、媒体内容、字体、图标或第三方软件的授权。
2. **非官方关联与商标声明**：本项目为独立开发的桌面辅助工具，与 QQ 音乐、网易云音乐、汽水音乐、酷狗音乐、Spotify、椒盐音乐、滴答清单（Dida365）以及 BetterNCM、InfLink-rs、LRCLIB、MusicBrainz 等第三方产品、平台或服务均无任何官方关联、合作或背书。文中及程序中涉及的第三方产品名称、品牌标识及运行时从用户本地客户端读取的图标，其商标权与版权均归原权利方所有。
3. **内容权属与接口说明**：本项目自身及仓库不存储、托管或分发任何音乐文件、歌词文本、专辑封面或任务数据。程序仅在用户本地运行时，按需读取本机已播放软件的公开媒体会话、用户本地缓存目录，或向第三方公开接口发起实时展示请求。歌词、专辑封面及文案等内容的著作权归词曲作者、唱片公司及原服务提供方所有；第三方接口的可用性及格式随时可能发生变更，本项目不保证各在线来源长期稳定可用。
4. **使用与再分发责任**：任何个人或组织在使用、修改或再分发本项目（包括基于 Apache-2.0 协议进行的各类商业或非商业分发）时，均须自行确保其行为符合所在国家或地区的法律法规以及相关第三方平台的服务条款，且不得以本项目或原作者名义进行虚假宣传或商业背书。因违反第三方服务条款、接口风控或版权争议所产生的任何后果，均由实际使用方或再分发方自行承担。
5. **无担保与责任限制**：本软件按「现状（AS IS）」提供，不附带任何明示或暗示的适用性或稳定性担保。程序涉及 Windows 系统媒体控制、音频回环捕获、UI Automation 及任务栏窗口交互等系统级操作，在任何情况下，作者均不对因使用、无法使用、修改或分发本软件而导致的任何直接或间接损失（包括但不限于系统异常、数据丢失、账号受限或商业损失）承担法律责任。

## 致谢

- QQ 音乐歌词与封面数据来自 QQ 音乐公开接口
- 网易云音乐 SMTC 增强依赖 [BetterNCM](https://github.com/std-microblock/BetterNCM-Installer) 和 [InfLink-rs](https://github.com/apoint123/inflink-rs)
- 海外同步歌词来自 [LRCLIB](https://lrclib.net/)，词级时间轴使用 [Lyricsfile](https://github.com/tranxuanthang/lyricsfile) 格式，由 [yaml-cpp](https://github.com/jbeder/yaml-cpp) 解析
- 本地音频文件内嵌歌词读取依赖 [TagLib](https://taglib.org/)
- 繁体转简体显示使用 [OpenCC](https://github.com/BYVoid/OpenCC) 的词典与转换
- 海外专辑信息与封面来自 [MusicBrainz](https://musicbrainz.org/) 和 [Cover Art Archive](https://coverartarchive.org/)
- 资源详情弹窗的布局与交互参考 [TaskMonitor](https://github.com/linesoft2/TaskMonitor)
- 设备电量读取、外设驱动与设备数据表参考 [battery-hub](https://github.com/battery-hub/battery-hub)
- 云母材质配色配方参考 Windows 公开 WinRT API `TryCreateBlurredWallpaperBackdropBrush` 以及 [DWMBlurGlass](https://github.com/Maplespe/DWMBlurGlass) / [Win32Acrylic](https://github.com/ALTaleX531/Win32Acrylic) 的实现思路
- 频谱捕获方案参考微软 [Application Loopback Audio 官方示例](https://learn.microsoft.com/en-us/samples/microsoft/windows-classic-samples/applicationloopbackaudio-sample/)
- 部分歌词操作参考[Lyricify-Lyrics-Helper](https://github.com/WXRIW/Lyricify-Lyrics-Helper)
- 灵感来自各类任务栏歌词/系统监控工具（如 TrafficMonitor）的任务栏嵌入思路
