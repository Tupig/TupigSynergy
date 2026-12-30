/* SPDX-License-Identifier: MIT */

// Qt SDK 的 CMake 包索引。
//
// 一个组件包由它的 targets 文件和各配置的变体文件描述，包名写在文件名里。
// 包不一定有独立目录：插件包就放在它所属组件的目录里，GUI 模块的图标引擎
// 插件与 GUI 模块的文件相邻。
//
// 这些规则被 check-qt-tree 与 trim-qt-sdk 共用，所以放在一处，避免两边
// 对「什么算同一个包」有分歧。

#pragma once

#include "Text.h"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace synergy::ci::qt {

// 包名 → 描述该包的文件列表。
using PackageIndex = std::map<std::string, std::vector<fs::path>>;

// 文件名所属的包名；不属于任何包时返回空串。
//
// 版本无关文件要先匹配，否则名字会先被 Targets 后缀截断。
std::string packageNameOf(const std::string &fileName);

// 索引 lib/cmake 下的全部 Qt6 包。
PackageIndex packageIndex(const fs::path &root);

// 描述某个包的全部文件。
//
// 文件名必须与包名完全一致而不只是前缀：翻译工具包的文件以翻译库包的名字
// 开头，按前缀匹配会把它们错误地算进来。文件本身不带包名时，归属它所在的
// 目录——例如生成翻译工具工程文件的脚本。
std::vector<fs::path> packageFiles(const fs::path &root, const std::string &name);

// 一个文件是否在描述某个包的 targets。
bool isTargetsFile(const fs::path &path);

// 包创建的 Qt6:: 目标。
std::set<std::string> packageTargetsOf(const std::vector<fs::path> &files);

// 包点名的导入库（相对树根的路径）。
std::set<std::string> packageLibrariesOf(const std::vector<fs::path> &files);

// 包点名的运行时库（相对树根的路径）。
std::set<std::string> packageRuntimeOf(const std::vector<fs::path> &files);

// 包依赖的组件包与工具包。
std::set<std::string> packageDependenciesOf(const std::vector<fs::path> &files);

// 包链接的 Qt6:: 目标。
std::set<std::string> packageLinkedTargetsOf(const std::vector<fs::path> &files);

// 组件目录里的插件包（Qt 通过 glob 加载它们，所以每个都必须留）。
std::set<std::string> pluginPackagesOf(const fs::path &root, const std::string &component);

// 运行时库文件名 → 拥有它的包。
std::map<std::string, std::string> runtimeLibraryOwners(const fs::path &root);

}  // namespace synergy::ci::qt
