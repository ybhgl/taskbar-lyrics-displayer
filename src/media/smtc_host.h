#pragma once

#include "media/audio_target.h"

#include <windows.h>

#include <functional>
#include <string>

// SMTC 子进程：独占 Windows.Media.Control 的全部调用，系统组件出错时只结束子进程。
namespace smtc_host {

using SourceTargetResolver = std::function<AudioSessionTarget(const std::wstring&)>;

// 子进程入口：通过继承的两条匿名管道与主进程通信，命令管道关闭时退出。
int run(HANDLE commandPipe, HANDLE eventPipe, SourceTargetResolver resolver);

} // namespace smtc_host
