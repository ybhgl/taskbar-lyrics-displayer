---
name: smtc-and-player-plugins
description: >-
  SMTC 独立子进程、IPC、播放器插件协议与安装校验、酷狗音乐内置适配规则。修改 src/media/smtc*、
  src/media/kugou_*、src/plugins/、src/app/application_plugins.cpp、src/ui/settings/plugin_info.h，
  或涉及播放器识别、插件管理、SMTC 跳转限制与酷狗提示时使用。
---

# SMTC 子进程、播放器插件与酷狗适配

## SMTC 独立子进程

- SMTC 访问运行在独立子进程（同一可执行文件以 `--smtc-host` 参数启动，在单实例检查前分流）。
- `src/media/smtc_host.*` 独占 `Windows.Media.Control` 的全部 WinRT 调用：会话选择、事件监听、原始值读取、封面字节读取与控制命令执行；适配器在子进程中只用于 `identifySession`。
- `src/media/smtc_monitor.cpp` 留在主进程，负责适配器进度处理、快照插值、会话与封面代次和变更通知。
- 两者只通过 `src/media/smtc_ipc.*` 的消息通信，`src/media/smtc_host_process.*` 负责子进程启动、作业对象和退避重启。
- 主进程不得重新直接调用 SMTC WinRT 接口；子进程重启期间保留最后一份快照，重连后同来源同曲目沿用原会话代次，子进程退出只写运行日志。

## 播放器插件架构与安装校验

- 播放器插件位于 `src/plugins/`，每个插件是独立可执行文件，只依赖本插件的协议头文件，不链接主程序代码；对其他进程只读，不写入、不注入。
- 插件只由 SMTC 子进程启动和管理（如 `src/media/kugou_timeline_runner.*`），随子进程作业对象一同结束，管道断开时自行退出。
- 子进程只把插件原始采样代入时间线样本（含 `TimelineSample::settled`），切歌、拖动等进度处理仍由主进程适配器完成（如 `src/media/smtc/kugou_smtc_adapter.*`）。主进程只经 `smtc_ipc` 下发插件路径、接收插件状态。
- 插件随安装包放在程序目录的 `plugins/` 下，用户在设置中安装后复制到配置目录才会运行；安装、卸载、启用和提示通知由 `src/app/application_plugins.cpp` 编排，是否附带、是否已安装以插件文件为准，只保存启用偏好与提示记录。
- 安装前只读取版本资源中的 `PluginId` 与 `PluginProtocol` 校验，不执行插件。
- 设置页插件列表只消费 `SettingsPluginInfo`，各项按钮与开关的可用态只由 `src/ui/settings/plugin_info.h` 计算。

## 酷狗音乐内置适配

- 酷狗音乐为内置播放器类型 `SmtcPlayerType::KuGou`，曲目键、歌词请求来源与手动歌词文件名经 `player_source::usesGenericLyricIdentity` 沿用 Generic，保证接入前的歌词缓存与手动选择继续生效，不得单独改名。
- `SmtcPlayerType::Generic` 必须保持为枚举最后一项，IPC 以它作为合法取值上界。
- 酷狗音乐不接受 SMTC 跳转请求，界面进度条对酷狗保持不可拖动；插件不可用时酷狗仍按内置播放器识别，只是进度退回 SMTC 上报值。
- 播放酷狗时的插件提示（未安装提示安装、已安装但关闭提示开启）各只发出一次。
