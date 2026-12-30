/* SPDX-License-Identifier: MIT */

// CI 工具集入口。
//
// 一个可执行承载原先 scripts/ci/ 下多个 Python 脚本，用子命令区分：
//
//   synergy-ci <command> [args...]
//   synergy-ci --list
//
// 这样 CI 只需要构建一次，调用方式与原来的脚本一一对应。

#include "Commands.h"
#include "Text.h"

#include <cstdio>
#include <string>
#include <vector>

namespace synergy::ci {
namespace {
std::string g_selfPath;
} // namespace

std::string selfPath()
{
  return g_selfPath;
}
} // namespace synergy::ci

int main(int argc, char **argv)
{
  if (argc > 0 && argv[0] != nullptr)
    synergy::ci::g_selfPath = argv[0];

  std::vector<std::string> args;
  args.reserve(static_cast<std::size_t>(argc));
  for (int i = 1; i < argc; ++i)
    args.emplace_back(argv[i]);

  if (args.empty() || args.front() == "--help" || args.front() == "-h") {
    std::printf("usage: synergy-ci <command> [args...]\n\ncommands:\n");
    for (const auto &entry : synergy::ci::commands())
      std::printf("  %-30s %s\n", entry.name, entry.summary);
    return args.empty() ? 2 : 0;
  }

  if (args.front() == "--list") {
    for (const auto &entry : synergy::ci::commands())
      std::printf("%s\n", entry.name);
    return 0;
  }

  const std::string name = args.front();
  const auto run = synergy::ci::findCommand(name);
  if (!run) {
    std::fprintf(stderr, "error: unknown command %s\n", name.c_str());
    std::fprintf(stderr, "run 'synergy-ci --help' for the list\n");
    return 2;
  }

  const std::vector<std::string> rest(args.begin() + 1, args.end());
  return run(rest);
}
