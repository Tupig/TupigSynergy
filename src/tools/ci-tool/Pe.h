/* SPDX-License-Identifier: MIT */

// 读 PE 文件的导入表。
//
// Windows 可执行文件与库的导入表列出它链接的共享库。读它能判断一个文件
// 是 debug 还是 release 构建，而不靠文件名猜：C 运行时的 debug 版名字里
// 带 D。例如检查过的 SDK 里 Qt6Guid.dll 是 Qt6Gui.dll 的调试变体。
//
// 导入表证据能帮助识别 debug 构建，但不能证明每个 PE 文件都是哪个配置。
// 非 PE 文件（macOS 的 Mach-O、静态库、文本）一律返回空集——调用方必须
// 把这当作「未知」而不是「没有依赖」。

#pragma once

#include <filesystem>
#include <set>
#include <string>

namespace synergy::ci {

// 解析失败或不是 PE 时返回空集。
std::set<std::string> peImportedLibraries(const std::filesystem::path &path);

// 文件是否链接调试版 C 运行时。
bool linksDebugCrt(const std::filesystem::path &path);

// 调试版 C 运行时的文件名集合（供调用方比对）。
const std::set<std::string> &debugCrtLibraries();

}  // namespace synergy::ci
