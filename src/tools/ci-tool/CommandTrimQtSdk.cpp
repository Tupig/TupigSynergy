/* SPDX-License-Identifier: MIT */

// 把装好的 Qt SDK 裁到构建与运行真正需要的部分。对应原
// scripts/ci/trim-qt-sdk.py。
//
// 官方 Qt SDK 带的比本项目用的多：整套 QML/Quick、Designer、测试工具、
// 文档和示例源码。留着会把约 1 GiB 无用字节塞进仓库，其中两个未使用的
// 导入库还超过仓库主机对单文件的上限。
//
// 副本保留：release 导入库、运行时加载的共享库、描述它们的 CMake 包、
// 头文件、模块定义、被保留组件的运行时插件、翻译和元类型。
//
// 为什么按组件整体剔
// ------------------
// 一个组件包描述 Qt 的一个组件，它的 CMake 文件点名该组件的导入库，包会
// 检查自己点名的每个文件都存在。组件的库同时被该组件的变体文件点名，而
// 变体文件是某些目标位置的唯一出处：主 targets 文件只创建目标，位置留给
// 它通过 glob 加载的变体文件。
//
// 所以单独删一个库会破坏描述它的包，除非把点名它的变体文件也删掉；单独删
// 变体文件又会破坏它放置的目标。唯一不会破坏的形态是「组件包连同它的库和
// 变体文件一起删」，因此本命令以组件包为单位工作，并保留被请求组件的依赖闭包。
//
// 用法：synergy-ci trim-qt-sdk <源 SDK> <目标目录> [--platform <名字>]
//                               [--components <名字> ...]

#include "Commands.h"
#include "Pe.h"
#include "QtPackages.h"
#include "Text.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <vector>

namespace synergy::ci {
namespace {

// 文档与短语手册整体丢弃。
const char *const kDropDirectories[] = {"doc", "phrasebooks"};

// 有 debug 与 release 两种形态的产物后缀。
const char *const kVariantSuffixes[] = {".lib", ".prl", ".exe"};

// 本项目请求的 Qt 组件。
const char *const kDefaultComponents[] = {"Core", "Gui", "Widgets", "Network", "DBus", "Xml", "LinguistTools"};

// 伞包的名字。它创建组件包链接的目标（如 Qt6::Platform），所以永远保留。
const char *const kUmbrellaPackage = "Qt6";

// 调试变体文件只在 lib/ 下点名库。
const std::regex &debugLocationPattern()
{
  static const std::regex pattern(
      R"RX((?:IMPORTED_LOCATION_DEBUG|IMPORTED_IMPLIB_DEBUG)\s+"\$\{_IMPORT_PREFIX\}/(lib/[^"'\s]+)")RX"
  );
  return pattern;
}

// 不论配置，导入目标的位置。
const std::regex &importedLocationPattern()
{
  static const std::regex pattern(
      R"RX(IMPORTED_(?:LOCATION|IMPLIB)(?:_[A-Z]+)?\s+"\$\{_IMPORT_PREFIX\}/(lib/[^"'\s]+)")RX"
  );
  return pattern;
}

std::set<std::string> collectMatches(const std::string &text, const std::regex &pattern)
{
  std::set<std::string> out;
  for (std::sregex_iterator it(text.begin(), text.end(), pattern), end; it != end; ++it)
    out.insert((*it)[1].str());
  return out;
}

// 构建这些组件所需的组件包闭包。
//
// 闭包从被请求组件的包出发，沿五类边扩展：
//   1. dependencies 文件点名的组件包；
//   2. 同一文件点名的工具包；
//   3. targets 文件里链接的目标所属的包；
//   4. 与包同目录的插件包（Qt 通过 glob 全部加载）；
//   5. 该包运行时库的导入表点名的库所属的包。
//
// 第 3 类边重要，因为伞包持有没有组件包依赖的目标（如 Qt6::Platform），
// 而 Qt6Core 链接它。第 4 类重要，因为组件插件不是可选的。第 5 类重要，
// 因为插件包根本不声明自己加载什么（图标引擎插件加载 SVG 库）。
std::set<std::string>
requiredPackages(const fs::path &root, const std::vector<std::string> &components, const qt::PackageIndex &index)
{
  if (index.empty())
    return {};

  // 每个目标的归属，用于跟随链接。
  std::map<std::string, std::string> ownerOf;
  for (const auto &[name, files] : index) {
    for (const auto &target : qt::packageTargetsOf(files))
      ownerOf.emplace(target, name);
  }

  // 每个运行时库的归属。导入表写的是文件名而非路径，所以键用文件名。
  std::map<std::string, std::string> libraryOwner;
  for (const auto &[name, files] : index) {
    for (const auto &relative : qt::packageRuntimeOf(files))
      libraryOwner.emplace(fs::path(relative).filename().string(), name);
  }

  std::set<std::string> required{kUmbrellaPackage};
  std::vector<std::string> pending{kUmbrellaPackage};

  for (const auto &component : components) {
    const std::string name = "Qt6" + component;
    if (index.count(name) > 0) {
      if (required.insert(name).second)
        pending.push_back(name);
    } else {
      std::fprintf(stderr, "[WARN] the tree has no component package for %s\n", component.c_str());
    }
  }

  std::error_code code;
  while (!pending.empty()) {
    const std::string name = pending.back();
    pending.pop_back();
    const auto found = index.find(name);
    const std::vector<fs::path> files = found == index.end() ? std::vector<fs::path>() : found->second;

    for (const auto &dependency : qt::packageDependenciesOf(files)) {
      if (index.count(dependency) > 0 && required.insert(dependency).second)
        pending.push_back(dependency);
    }
    for (const auto &target : qt::packageLinkedTargetsOf(files)) {
      const auto owner = ownerOf.find(target);
      if (owner == ownerOf.end() || required.count(owner->second) > 0)
        continue;
      required.insert(owner->second);
      pending.push_back(owner->second);
    }
    for (const auto &plugin : qt::pluginPackagesOf(root, name)) {
      if (required.insert(plugin).second)
        pending.push_back(plugin);
    }
    for (const auto &relative : qt::packageRuntimeOf(files)) {
      const fs::path path = root / relative;
      if (!fs::is_regular_file(path, code))
        continue;
      for (const auto &loaded : peImportedLibraries(path)) {
        const auto owner = libraryOwner.find(loaded);
        if (owner == libraryOwner.end() || required.count(owner->second) > 0)
          continue;
        required.insert(owner->second);
        pending.push_back(owner->second);
      }
    }
  }
  return required;
}

// 只被 debug 变体点名的库。它们与变体文件一起离开，因为包会检查点名的
// 每个文件都存在。
std::set<fs::path> debugArtefacts(const fs::path &root, const std::set<fs::path> &debugVariants)
{
  std::set<fs::path> artefacts;
  std::error_code code;
  for (const auto &variant : debugVariants) {
    const auto text = readFile(variant);
    if (!text)
      continue;
    for (const auto &relative : collectMatches(*text, debugLocationPattern())) {
      const fs::path path = root / relative;
      if (fs::is_regular_file(path, code))
        artefacts.insert(path);
    }
  }
  return artefacts;
}

// CMake 描述 debug 配置的文件。
std::set<fs::path> debugVariantFiles(const fs::path &root)
{
  std::set<fs::path> variants;
  std::error_code code;
  const fs::path cmakeRoot = root / "lib" / "cmake";
  if (!fs::is_directory(cmakeRoot, code))
    return variants;
  fs::recursive_directory_iterator it(cmakeRoot, code);
  const fs::recursive_directory_iterator end;
  for (; it != end; it.increment(code)) {
    if (code)
      break;
    std::error_code entryCode;
    if (!it->is_regular_file(entryCode))
      continue;
    if (endsWith(it->path().filename().string(), "-debug.cmake"))
      variants.insert(it->path());
  }
  return variants;
}

// 每个变体文件点名的库文件。
std::map<fs::path, std::set<fs::path>> variantFiles(const fs::path &root)
{
  std::map<fs::path, std::set<fs::path>> named;
  std::error_code code;
  const fs::path cmakeRoot = root / "lib" / "cmake";
  if (!fs::is_directory(cmakeRoot, code))
    return named;
  fs::recursive_directory_iterator it(cmakeRoot, code);
  const fs::recursive_directory_iterator end;
  for (; it != end; it.increment(code)) {
    if (code)
      break;
    std::error_code entryCode;
    if (!it->is_regular_file(entryCode))
      continue;
    const std::string name = it->path().filename().string();
    if (name.find("Targets-") == std::string::npos || !endsWith(name, ".cmake"))
      continue;
    const auto text = readFile(it->path());
    if (!text)
      continue;
    std::set<fs::path> files;
    for (const auto &relative : collectMatches(*text, importedLocationPattern()))
      files.insert(root / relative);
    named[it->path()] = files;
  }
  return named;
}

// 变体文件所属的包。
std::string variantOwner(const fs::path &variant)
{
  const std::string name = variant.filename().string();
  static const char *const suffixes[] = {"-debug.cmake", "-relwithdebinfo.cmake", "-release.cmake"};
  for (const char *suffix : suffixes) {
    if (endsWith(name, suffix)) {
      const std::string stem = name.substr(0, name.size() - std::char_traits<char>::length(suffix));
      if (endsWith(stem, "Targets"))
        return stem.substr(0, stem.size() - std::char_traits<char>::length("Targets"));
      return stem;
    }
  }
  if (endsWith(name, "Targets.cmake"))
    return name.substr(0, name.size() - std::char_traits<char>::length("Targets.cmake"));
  return name;
}

// 带尾部 d 的 debug 形态产物，且它的 release 孪生存在。
bool isDebugArtefact(const fs::path &path)
{
  const std::string name = path.filename().string();
  std::error_code code;
  for (const char *suffix : kVariantSuffixes) {
    if (!endsWith(toLower(name), suffix))
      continue;
    const std::string stem = name.substr(0, name.size() - std::char_traits<char>::length(suffix));
    if (stem.empty())
      continue;
    const char last = stem.back();
    if (last != 'd' && last != 'D')
      continue;
    // 尾部 d 本身不够：Qt6BundledFreetype.lib 以 d.lib 结尾但不是 debug
    // 变体，Qt6Guid.lib 也是。只有 release 孪生存在才算。
    const fs::path release = path.parent_path() / (stem.substr(0, stem.size() - 1) + suffix);
    if (fs::exists(release, code))
      return true;
  }
  return false;
}

int runTrimQtSdk(const std::vector<std::string> &args)
{
  if (args.size() < 2) {
    std::fprintf(
        stderr, "usage: synergy-ci trim-qt-sdk <source-sdk-dir> <destination-dir> "
                "[--platform <name>] [--components <name> ...]\n"
    );
    return 2;
  }

  const std::string sourceArg = args[0];
  const std::string destinationArg = args[1];
  std::string platform = "windows-amd64";
  std::vector<std::string> components(std::begin(kDefaultComponents), std::end(kDefaultComponents));

  for (std::size_t i = 2; i < args.size(); ++i) {
    const std::string &arg = args[i];
    if (arg == "--platform") {
      if (i + 1 >= args.size()) {
        std::fprintf(stderr, "error: --platform needs a value\n");
        return 2;
      }
      platform = args[++i];
      continue;
    }
    if (arg == "--components") {
      components.clear();
      while (i + 1 < args.size() && !startsWith(args[i + 1], "--"))
        components.push_back(args[++i]);
      if (components.empty()) {
        std::fprintf(stderr, "error: --components needs at least one name\n");
        return 2;
      }
      continue;
    }
    std::fprintf(stderr, "error: unknown option %s\n", arg.c_str());
    return 2;
  }

  std::error_code code;
  const fs::path source = fs::weakly_canonical(sourceArg, code);
  const fs::path destination = fs::weakly_canonical(destinationArg, code);

  if (!fs::is_directory(source, code)) {
    std::fprintf(stderr, "[ERROR] source is not a directory: %s\n", source.string().c_str());
    return 1;
  }
  if (fs::exists(destination, code)) {
    std::fprintf(stderr, "[ERROR] destination already exists: %s\n", destination.string().c_str());
    return 1;
  }
  // 目标不能在源树里，否则复制会把自己套进去。
  for (fs::path parent = destination.parent_path(); !parent.empty(); parent = parent.parent_path()) {
    if (parent == source) {
      std::fprintf(stderr, "[ERROR] destination must be outside the source tree\n");
      return 1;
    }
    if (parent == parent.root_path())
      break;
  }
  if (platform != "windows-amd64" && platform != "macos-arm64") {
    std::fprintf(stderr, "[ERROR] unsupported platform: %s\n", platform.c_str());
    return 1;
  }

  const qt::PackageIndex index = qt::packageIndex(source);
  const auto required = requiredPackages(source, components, index);

  std::set<std::string> dropped;
  for (const auto &[name, files] : index) {
    (void)files;
    if (required.count(name) == 0)
      dropped.insert(name);
  }
  std::printf("keeping %zu component packages, dropping %zu\n", required.size(), dropped.size());

  // 被丢弃包的文件随包一起离开。
  std::set<fs::path> droppedPaths;
  for (const auto &name : dropped) {
    for (const auto &path : qt::packageFiles(source, name))
      droppedPaths.insert(path);
    const fs::path directory = source / "lib" / "cmake" / name;
    if (fs::is_directory(directory, code))
      droppedPaths.insert(directory);
  }

  // 被丢弃包的导入库、运行时库、插件与工具。
  std::set<fs::path> runtimeLibraries;
  for (const auto &name : dropped) {
    const auto found = index.find(name);
    if (found == index.end())
      continue;
    for (const auto &relative : qt::packageLibrariesOf(found->second)) {
      const fs::path path = source / relative;
      if (fs::is_regular_file(path, code))
        droppedPaths.insert(path);
    }
    for (const auto &relative : qt::packageRuntimeOf(found->second)) {
      const fs::path path = source / relative;
      if (fs::is_regular_file(path, code)) {
        runtimeLibraries.insert(path);
        droppedPaths.insert(path);
      }
    }
  }

  // 加载了已删库的插件与工具一起离开：名字说明不了它们加载什么
  // （qsvgicon.dll 在图标引擎目录，却加载 SVG 库）。
  std::set<std::string> gone;
  for (const auto &path : runtimeLibraries)
    gone.insert(path.filename().string());

  const auto dropLoadersOfGone = [&](const fs::path &directory, const std::string &extension) {
    std::error_code iterCode;
    if (!fs::is_directory(directory, iterCode))
      return;
    fs::recursive_directory_iterator it(directory, iterCode);
    const fs::recursive_directory_iterator end;
    for (; it != end; it.increment(iterCode)) {
      if (iterCode)
        break;
      std::error_code entryCode;
      if (!it->is_regular_file(entryCode) || !endsWith(toLower(it->path().filename().string()), extension))
        continue;
      const auto imported = peImportedLibraries(it->path());
      for (const auto &name : imported) {
        if (gone.count(name) > 0) {
          droppedPaths.insert(it->path());
          break;
        }
      }
    }
  };
  dropLoadersOfGone(source / "plugins", ".dll");
  dropLoadersOfGone(source / "bin", ".dll");
  dropLoadersOfGone(source / "bin", ".exe");

  // 被丢弃包的变体文件也走：它们点名被丢弃组件的库。
  for (const auto &[variant, files] : variantFiles(source)) {
    if (dropped.count(variantOwner(variant)) == 0)
      continue;
    droppedPaths.insert(variant);
    droppedPaths.insert(files.begin(), files.end());
  }

  // debug 变体文件与只被它们点名的库一起离开。
  const auto debugVariants = debugVariantFiles(source);
  const auto debugOnly = debugArtefacts(source, debugVariants);

  // 运行时与工具里链接调试版 C 运行时的也离开。调试版 CRT 能判定 debug
  // 构建，不靠文件名叫什么。
  std::set<fs::path> debugRuntime;
  for (const char *sub : {"bin", "plugins", "qml"}) {
    const fs::path directory = source / sub;
    std::error_code iterCode;
    if (!fs::is_directory(directory, iterCode))
      continue;
    fs::recursive_directory_iterator it(directory, iterCode);
    const fs::recursive_directory_iterator end;
    for (; it != end; it.increment(iterCode)) {
      if (iterCode)
        break;
      std::error_code entryCode;
      if (!it->is_regular_file(entryCode) || toLower(it->path().extension().string()) != ".dll")
        continue;
      if (linksDebugCrt(it->path()))
        debugRuntime.insert(it->path());
    }
  }
  std::set<fs::path> debugTools;
  {
    const fs::path bin = source / "bin";
    std::error_code iterCode;
    if (fs::is_directory(bin, iterCode)) {
      for (const auto &entry : fs::directory_iterator(bin, iterCode)) {
        std::error_code entryCode;
        if (!entry.is_regular_file(entryCode) || toLower(entry.path().extension().string()) != ".exe")
          continue;
        if (linksDebugCrt(entry.path()))
          debugTools.insert(entry.path());
      }
    }
  }

  // 复制保留的文件。
  std::size_t kept = 0;
  std::size_t droppedCount = 0;
  const auto isUnderDroppedParent = [&droppedPaths, &source](const fs::path &path) {
    for (fs::path parent = path.parent_path(); !parent.empty() && parent != source; parent = parent.parent_path()) {
      if (droppedPaths.count(parent) > 0)
        return true;
      if (parent == parent.root_path())
        break;
    }
    return false;
  };

  std::error_code walkCode;
  fs::recursive_directory_iterator it(source, walkCode);
  const fs::recursive_directory_iterator end;
  for (; it != end; it.increment(walkCode)) {
    if (walkCode) {
      std::fprintf(stderr, "[ERROR] cannot walk %s: %s\n", source.string().c_str(), walkCode.message().c_str());
      return 1;
    }
    const fs::path path = it->path();
    // 只做词法相对路径：fs::relative 会解析符号链接，于是 framework 的
    // Versions/Current/… 会被解析成 Versions/A/…，两个不同的源路径落到
    // 同一个目标上，复制时报「File exists」。
    fs::path relative = path.lexically_relative(source);

    // 整目录丢弃：doc、phrasebooks。
    if (!relative.empty() && relative.begin() != relative.end()) {
      const auto first = relative.begin()->string();
      bool inDropDirectory = false;
      for (const char *dir : kDropDirectories) {
        if (first == dir)
          inDropDirectory = true;
      }
      if (inDropDirectory) {
        ++droppedCount;
        std::error_code skipCode;
        if (it->is_directory(skipCode))
          it.disable_recursion_pending();
        continue;
      }
    }

    if (debugVariants.count(path) > 0 || debugRuntime.count(path) > 0 || debugTools.count(path) > 0) {
      ++droppedCount;
      continue;
    }
    if (isUnderDroppedParent(path)) {
      ++droppedCount;
      continue;
    }
    if (debugOnly.count(path) > 0 || droppedPaths.count(path) > 0) {
      ++droppedCount;
      continue;
    }
    // lib/ 下的 debug 形态产物，以及 bin/Debug。
    if (!relative.empty()) {
      const auto first = relative.begin()->string();
      if (first == "lib" && isDebugArtefact(path)) {
        ++droppedCount;
        continue;
      }
      if (first == "bin" && std::distance(relative.begin(), relative.end()) == 2) {
        auto second = relative.begin();
        std::advance(second, 1);
        if (second->string() == "Debug") {
          ++droppedCount;
          continue;
        }
      }
    }

    const fs::path target = destination / relative;
    std::error_code dirCode;
    // 父目录可能正是刚建好的链接（framework 的 Versions/Current 指向 A），
    // 此时不能也不该再创建目录。
    std::error_code linkCheck;
    if (!fs::is_symlink(target.parent_path(), linkCheck))
      fs::create_directories(target.parent_path(), dirCode);
    // 目标已存在说明同一路径被两次映射到（词法相对路径之后不该发生），
    // 但符号链接本身可能已占位，先移除再重建以免「File exists」。
    std::error_code existsCode;
    if (fs::exists(fs::symlink_status(target, existsCode)) || fs::is_symlink(target, existsCode))
      fs::remove(target, existsCode);

    std::error_code linkCode;
    if (fs::is_symlink(path, linkCode)) {
      const fs::path linkTarget = fs::read_symlink(path, linkCode);
      if (linkCode) {
        std::fprintf(stderr, "[ERROR] cannot read the link %s\n", path.string().c_str());
        return 1;
      }
      std::error_code createCode;
      fs::create_symlink(linkTarget, target, createCode);
      if (createCode) {
        std::fprintf(
            stderr, "[ERROR] cannot create the link %s: %s\n", target.string().c_str(), createCode.message().c_str()
        );
        return 1;
      }
      // 链接的计数走上面统一的那一处，这里不重复加。
    } else if (fs::is_directory(path, linkCode)) {
      // 保留的目录要显式创建：空目录不会因为它的内容被复制而出现，而
      // framework 的 Headers 链接指向的正是这样一个目录，漏建就会悬空。
      std::error_code mkdirCode;
      fs::create_directories(target, mkdirCode);
      if (mkdirCode) {
        std::fprintf(stderr, "[ERROR] cannot create %s: %s\n", target.string().c_str(), mkdirCode.message().c_str());
        return 1;
      }
      continue;
    } else {
      std::error_code copyCode;
      fs::copy_file(path, target, fs::copy_options::overwrite_existing, copyCode);
      if (copyCode) {
        std::fprintf(stderr, "[ERROR] cannot copy %s: %s\n", path.string().c_str(), copyCode.message().c_str());
        return 1;
      }
    }
    ++kept;
  }

  std::printf("kept %zu files, dropped %zu\n", kept, droppedCount);
  return 0;
}

} // namespace

CommandEntry trimQtSdkEntry()
{
  return {"trim-qt-sdk", runTrimQtSdk, "Trim an installed Qt SDK down to the parts a build and a run need."};
}

} // namespace synergy::ci
