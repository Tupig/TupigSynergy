/* SPDX-License-Identifier: MIT */

#include "QtPackages.h"

#include <algorithm>
#include <regex>

namespace synergy::ci::qt {
namespace {

// 文件名后缀 → 它属于同名的包。版本无关文件必须先匹配。
const char *const kVersionlessSuffixes[] = {"VersionlessAliasTargets.cmake", "VersionlessTargets.cmake"};

const char *const kPackageSuffixes[] = {
    "Targets.cmake",
    "Targets-debug.cmake",
    "Targets-relwithdebinfo.cmake",
    "Targets-release.cmake",
    "Config.cmake",
    "ConfigVersion.cmake",
    "ConfigVersionImpl.cmake",
    "AdditionalTargetInfo.cmake",
    "Dependencies.cmake",
    "Macros.cmake",
};

// 导入目标的位置声明：导入库在 lib/ 下，运行时库在 bin/ 或 plugins/ 下。
// 原始字符串含 )" 序列，所以用自定义分隔符。
const std::regex &importedLocationPattern()
{
  static const std::regex pattern(
      R"RX(IMPORTED_(?:LOCATION|IMPLIB)(?:_[A-Z]+)?\s+"\$\{_IMPORT_PREFIX\}/(lib/[^"'\s]+)")RX"
  );
  return pattern;
}

const std::regex &runtimeLocationPattern()
{
  static const std::regex pattern(
      R"RX(IMPORTED_LOCATION(?:_[A-Z]+)?\s+"\$\{_IMPORT_PREFIX\}/((?:bin|plugins)/[^"'\s]+)")RX"
  );
  return pattern;
}

const std::regex &targetDepsPattern()
{
  static const std::regex pattern(R"RX(set\(__qt_\w+_target_deps\s+"([^"]*)"\))RX");
  return pattern;
}

const std::regex &toolDepsPattern()
{
  static const std::regex pattern(R"RX(set\(__qt_\w+_tool_deps\s+"([^"]*)"\))RX");
  return pattern;
}

const std::regex &linkedTargetPattern()
{
  static const std::regex pattern(R"RX(INTERFACE_LINK_LIBRARIES\s+"([^"]*)")RX");
  return pattern;
}

const std::regex &addedTargetPattern()
{
  static const std::regex pattern(R"(add_library\(Qt6::([A-Za-z0-9_]+))");
  return pattern;
}

const std::regex &qt6TargetPattern()
{
  static const std::regex pattern(R"(Qt6::([A-Za-z0-9_]+))");
  return pattern;
}

fs::path cmakePackageDir(const fs::path &root)
{
  return root / "lib" / "cmake";
}

// 遍历 root 下匹配扩展名的文件。调用方负责排序。
std::vector<fs::path> collectFiles(const fs::path &base, const std::string &extension)
{
  std::vector<fs::path> files;
  std::error_code code;
  if(!fs::is_directory(base, code))
    return files;
  fs::recursive_directory_iterator it(base, code);
  const fs::recursive_directory_iterator end;
  for(; it != end; it.increment(code))
  {
    if(code)
      break;
    std::error_code entryCode;
    if(!it->is_regular_file(entryCode))
      continue;
    if(endsWith(it->path().filename().string(), extension))
      files.push_back(it->path());
  }
  std::sort(files.begin(), files.end());
  return files;
}

// 收集正则第一捕获组。
void collectMatches(const std::string &text, const std::regex &pattern, std::set<std::string> &out)
{
  for(std::sregex_iterator it(text.begin(), text.end(), pattern), end; it != end; ++it)
    out.insert((*it)[1].str());
}

}  // namespace

std::string packageNameOf(const std::string &fileName)
{
  if(!startsWith(fileName, "Qt6"))
    return {};
  for(const char *suffix : kVersionlessSuffixes)
  {
    if(endsWith(fileName, suffix))
      return fileName.substr(0, fileName.size() - std::char_traits<char>::length(suffix));
  }
  for(const char *suffix : kPackageSuffixes)
  {
    if(endsWith(fileName, suffix))
      return fileName.substr(0, fileName.size() - std::char_traits<char>::length(suffix));
  }
  return {};
}

PackageIndex packageIndex(const fs::path &root)
{
  PackageIndex index;
  for(const auto &path : collectFiles(cmakePackageDir(root), ".cmake"))
  {
    const std::string name = packageNameOf(path.filename().string());
    if(name.empty())
      continue;
    index[name].push_back(path);
  }
  return index;
}

std::vector<fs::path> packageFiles(const fs::path &root, const std::string &name)
{
  std::vector<fs::path> files;
  for(const auto &path : collectFiles(cmakePackageDir(root), ".cmake"))
  {
    const std::string owner = packageNameOf(path.filename().string());
    if(owner == name)
    {
      files.push_back(path);
      continue;
    }
    if(owner.empty() && path.parent_path().filename().string() == name)
      files.push_back(path);
  }
  return files;
}

bool isTargetsFile(const fs::path &path)
{
  const std::string name = path.filename().string();
  return startsWith(name, "Qt6") && name.find("Targets") != std::string::npos && endsWith(name, ".cmake");
}

std::set<std::string> packageTargetsOf(const std::vector<fs::path> &files)
{
  std::set<std::string> targets;
  for(const auto &path : files)
  {
    if(!isTargetsFile(path))
      continue;
    const auto text = readFile(path);
    if(!text)
      continue;
    collectMatches(*text, addedTargetPattern(), targets);
  }
  return targets;
}

std::set<std::string> packageLibrariesOf(const std::vector<fs::path> &files)
{
  std::set<std::string> libraries;
  for(const auto &path : files)
  {
    if(!isTargetsFile(path))
      continue;
    const auto text = readFile(path);
    if(!text)
      continue;
    collectMatches(*text, importedLocationPattern(), libraries);
  }
  return libraries;
}

std::set<std::string> packageRuntimeOf(const std::vector<fs::path> &files)
{
  std::set<std::string> libraries;
  for(const auto &path : files)
  {
    if(!isTargetsFile(path))
      continue;
    const auto text = readFile(path);
    if(!text)
      continue;
    collectMatches(*text, runtimeLocationPattern(), libraries);
  }
  return libraries;
}

std::set<std::string> packageDependenciesOf(const std::vector<fs::path> &files)
{
  std::set<std::string> dependencies;
  for(const auto &path : files)
  {
    if(path.filename().string().find("Dependencies") == std::string::npos)
      continue;
    const auto text = readFile(path);
    if(!text)
      continue;

    const auto collect = [&](const std::regex &pattern) {
      for(std::sregex_iterator it(text->begin(), text->end(), pattern), end; it != end; ++it)
      {
        // 依赖列表用分号分隔；条目去掉转义反斜杠，数字开头的是版本号。
        const std::string list = (*it)[1].str();
        std::string item;
        for(std::size_t i = 0; i <= list.size(); ++i)
        {
          if(i == list.size() || list[i] == ';')
          {
            const std::string_view trimmed = trim(item);
            std::string cleaned;
            for(const char c : trimmed)
            {
              if(c != '\\')
                cleaned.push_back(c);
            }
            if(!cleaned.empty() && (cleaned.front() < '0' || cleaned.front() > '9'))
              dependencies.insert(cleaned);
            item.clear();
            continue;
          }
          item.push_back(list[i]);
        }
      }
    };
    collect(targetDepsPattern());
    collect(toolDepsPattern());
  }
  return dependencies;
}

std::set<std::string> packageLinkedTargetsOf(const std::vector<fs::path> &files)
{
  std::set<std::string> targets;
  for(const auto &path : files)
  {
    if(!isTargetsFile(path))
      continue;
    const auto text = readFile(path);
    if(!text)
      continue;
    for(std::sregex_iterator it(text->begin(), text->end(), linkedTargetPattern()), end; it != end; ++it)
      collectMatches((*it)[1].str(), qt6TargetPattern(), targets);
  }
  return targets;
}

std::set<std::string> pluginPackagesOf(const fs::path &root, const std::string &component)
{
  std::set<std::string> plugins;
  const fs::path directory = cmakePackageDir(root) / component;
  std::error_code code;
  if(!fs::is_directory(directory, code))
    return plugins;
  for(const auto &entry : fs::directory_iterator(directory, code))
  {
    std::error_code entryCode;
    if(!entry.is_regular_file(entryCode))
      continue;
    const std::string name = entry.path().filename().string();
    if(!startsWith(name, "Qt6") || !endsWith(name, "PluginConfig.cmake"))
      continue;
    const std::string package = name.substr(0, name.size() - std::char_traits<char>::length("Config.cmake"));
    if(!package.empty())
      plugins.insert(package);
  }
  return plugins;
}

std::map<std::string, std::string> runtimeLibraryOwners(const fs::path &root)
{
  std::map<std::string, std::string> owners;
  for(const auto &path : collectFiles(cmakePackageDir(root), ".cmake"))
  {
    const std::string fileName = path.filename().string();
    if(!startsWith(fileName, "Qt6") || fileName.find("Targets") == std::string::npos)
      continue;
    const auto text = readFile(path);
    if(!text)
      continue;

    std::set<std::string> matches;
    collectMatches(*text, runtimeLocationPattern(), matches);
    if(matches.empty())
      continue;

    // 文件名里包名之后的 Target-<配置>.cmake 部分要去掉。
    std::string owner;
    static const char *const variantSuffixes[] = {"Targets-relwithdebinfo.cmake", "Targets-debug.cmake",
                                                  "Targets.cmake"};
    for(const char *suffix : variantSuffixes)
    {
      if(endsWith(fileName, suffix))
      {
        owner = fileName.substr(0, fileName.size() - std::char_traits<char>::length(suffix));
        break;
      }
    }
    if(owner.empty())
      continue;
    for(const auto &relative : matches)
      owners.emplace(fs::path(relative).filename().string(), owner);
  }
  return owners;
}

}  // namespace synergy::ci::qt
