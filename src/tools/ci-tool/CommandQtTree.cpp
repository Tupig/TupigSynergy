/* SPDX-License-Identifier: MIT */

// 对仓库内 Qt 树做有限静态检查。对应原 scripts/ci/check-qt-tree.py。
//
// 检查：被请求的包名是否存在、Windows 风格的导入库路径是否在位、release
// 变体文件是否齐全。这不是依赖闭包、插件、macOS framework、运行时或构建
// 验证；通过不代表这棵树能服务一次构建。
//
// 用法：synergy-ci check-qt-tree <sdk-dir> [--components <name> ...]

#include "Commands.h"
#include "QtPackages.h"
#include "Text.h"

#include <algorithm>
#include <cstdio>
#include <regex>
#include <string>
#include <vector>

namespace synergy::ci {
namespace {

// 构建默认请求的 Qt 组件。与原实现的 trim.DEFAULT_COMPONENTS 一致。
const char *const kDefaultComponents[] = {"Core", "Gui", "Widgets", "Network", "Svg", "DBus"};

// 从包的变体文件里取出它登记的库路径（相对树根）。
std::vector<std::string> referencedFiles(const fs::path &variant)
{
  std::vector<std::string> files;
  const auto content = readFile(variant);
  if(!content)
    return files;

  // 只认 _IMPORT_PREFIX 前缀的登记，与 Qt 自己的存在性检查同型。
  // 正则里含 )" 序列，所以原始字符串用自定义分隔符。
  static const std::regex locationPattern(
      R"RX(IMPORTED_(?:LOCATION|IMPLIB)[A-Z_]*\s+"\$\{_IMPORT_PREFIX\}/([^"]+)")RX"
  );
  static const std::regex checkPattern(
      R"RX(list\(APPEND\s+_cmake_import_check_files_for_[A-Za-z0-9_:]+\s+"?\$\{_IMPORT_PREFIX\}/([^" )]+))RX"
  );

  for(const auto &line : splitLines(*content))
  {
    std::smatch match;
    if(std::regex_search(line, match, checkPattern) || std::regex_search(line, match, locationPattern))
      files.push_back(match[1].str());
  }
  return files;
}

int runCheckQtTree(const std::vector<std::string> &args)
{
  if(args.empty())
  {
    std::fprintf(stderr, "usage: synergy-ci check-qt-tree <sdk-dir> [--components <name> ...]\n");
    return 2;
  }

  std::vector<std::string> components(std::begin(kDefaultComponents), std::end(kDefaultComponents));
  std::string sdkArg;

  for(std::size_t i = 0; i < args.size(); ++i)
  {
    const std::string &arg = args[i];
    if(arg == "--components")
    {
      components.clear();
      while(i + 1 < args.size() && !startsWith(args[i + 1], "--"))
        components.push_back(args[++i]);
      if(components.empty())
      {
        std::fprintf(stderr, "error: --components needs at least one name\n");
        return 2;
      }
      continue;
    }
    if(startsWith(arg, "--"))
    {
      std::fprintf(stderr, "error: unknown option %s\n", arg.c_str());
      return 2;
    }
    if(!sdkArg.empty())
    {
      std::fprintf(stderr, "error: only one SDK directory is accepted\n");
      return 2;
    }
    sdkArg = arg;
  }

  if(sdkArg.empty())
  {
    std::fprintf(stderr, "error: the SDK directory is required\n");
    return 2;
  }

  std::error_code code;
  const fs::path sdk = fs::weakly_canonical(sdkArg, code);
  if(!fs::is_directory(sdk, code))
  {
    std::fprintf(stderr, "[ERROR] the tree is missing: %s\n", sdk.string().c_str());
    return 1;
  }

  const qt::PackageIndex index = qt::packageIndex(sdk);
  if(index.empty())
  {
    std::fprintf(stderr, "[ERROR] the tree has no CMake packages: %s\n", sdk.string().c_str());
    return 1;
  }

  std::vector<std::string> problems;

  // 插件包可能与组件共用目录；按实际索引到的变体路径判断，不假设目录名。
  for(const auto &[name, files] : index)
  {
    const std::string wantedVariant = name + "Targets-relwithdebinfo.cmake";
    for(const auto &variant : files)
    {
      if(variant.filename().string() != wantedVariant)
        continue;
      const fs::path release = variant.parent_path() / (name + "Targets-release.cmake");
      if(!fs::is_regular_file(release, code))
      {
        problems.push_back("the release variant file is missing: " + release.string());
        continue;
      }
      const auto text = readFile(release);
      if(!text)
      {
        problems.push_back("the release variant file cannot be read: " + release.string());
        continue;
      }
      if(text->find("IMPORTED_LOCATION_RELEASE") == std::string::npos &&
         text->find("IMPORTED_IMPLIB_RELEASE") == std::string::npos)
      {
        problems.push_back("the release variant file gives no location: " + release.string());
      }
    }
  }

  // 被保留的包点名的每个文件都必须在树里。CMake 包在配置时会自己检查，
  // 这里的检查在构建开始前就说清是哪个文件缺了。
  for(const auto &[name, files] : index)
  {
    for(const auto &variant : files)
    {
      for(const auto &relative : referencedFiles(variant))
      {
        if(!fs::is_regular_file(sdk / relative, code))
          problems.push_back(name + " names a file that is not in the tree: " + relative);
      }
    }
  }
  std::sort(problems.begin(), problems.end());
  problems.erase(std::unique(problems.begin(), problems.end()), problems.end());

  // 构建请求的组件必须存在。
  for(const auto &component : components)
  {
    const std::string package = "Qt6" + component;
    if(index.count(package) == 0)
      problems.push_back("the tree has no component package for " + component);
  }

  if(!problems.empty())
  {
    for(const auto &problem : problems)
      std::fprintf(stderr, "[ERROR] %s\n", problem.c_str());
    return 1;
  }

  std::printf(
      "OK: limited Qt package and imported-path checks passed for %zu indexed packages; "
      "build and runtime remain unverified\n",
      index.size()
  );
  return 0;
}

}  // namespace

CommandEntry qtTreeEntry()
{
  return {"check-qt-tree", runCheckQtTree,
          "Perform limited static checks on an in-repository Qt tree."};
}

}  // namespace synergy::ci
