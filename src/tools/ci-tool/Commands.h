/* SPDX-License-Identifier: MIT */

// CI 工具集的命令入口。
//
// 每个命令对应原先 scripts/ci/ 下的一个 Python 脚本，参数与输出保持一致，
// 这样 CI 日志和调用方式都不用改。命令名就是脚本名去掉扩展名。

#pragma once

#include <string>
#include <vector>

namespace synergy::ci {

// 每个命令返回进程退出码：0 通过，非 0 失败。
using Command = int (*)(const std::vector<std::string> &args);

struct CommandEntry
{
  const char *name;
  Command run;
  const char *summary;
};

// 命令表。顺序即 --help 的输出顺序。
const std::vector<CommandEntry> &commands();

// 查找命令；找不到返回 nullptr。
Command findCommand(const std::string &name);

// 本可执行文件的路径。自测要用它再启动一次自己来跑剔减。
std::string selfPath();

} // namespace synergy::ci
