#pragma once

namespace process_elevation {

// 当前进程令牌是否已提升（以管理员权限运行）。进程生命周期内不变。
bool isElevated();

} // namespace process_elevation
