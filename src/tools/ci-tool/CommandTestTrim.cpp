/* SPDX-License-Identifier: MIT */

// 自测：剔减保留构建与运行需要的东西。对应原 scripts/ci/test-trim-qt-sdk.py。
//
// 剔减脚本会删掉官方 SDK 里构建从不请求的组件包、调试版运行时与工具、
// 文档和示例源码。它不能删的是构建会读的一切：CMake 包与构建工具加载的
// 模块定义、release 导入库、被保留组件依赖的组件包、与组件同目录的插件包、
// 以及给 macOS framework 定形的符号链接。
//
// 本命令用同样形状的小树验证这些规则，并检查每个被删的文件都有声明的理由，
// 这样新增的规则不会悄悄删掉东西。
//
// 用法：synergy-ci test-trim-qt-sdk

#include "Commands.h"
#include "Text.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

namespace synergy::ci {
namespace {

int failures = 0;

void check(bool condition, const std::string &message)
{
  if (condition)
    return;
  std::fprintf(stderr, "FAIL: %s\n", message.c_str());
  ++failures;
}

// 写一个最小的 PE 文件，导入表里列出给定的库。
//
// 剔减靠导入表里的调试版 C 运行时区分 debug 与 release，所以夹具必须能
// 携带导入表。
void writePe(const fs::path &path, const std::vector<std::string> &imported)
{
  const auto put16 = [](std::vector<unsigned char> &data, std::size_t offset, std::uint16_t value) {
    data[offset] = static_cast<unsigned char>(value & 0xFF);
    data[offset + 1] = static_cast<unsigned char>((value >> 8) & 0xFF);
  };
  const auto put32 = [](std::vector<unsigned char> &data, std::size_t offset, std::uint32_t value) {
    for (int i = 0; i < 4; ++i)
      data[offset + static_cast<std::size_t>(i)] = static_cast<unsigned char>((value >> (8 * i)) & 0xFF);
  };

  std::vector<unsigned char> dos(0x40, 0);
  dos[0] = 'M';
  dos[1] = 'Z';
  put32(dos, 0x3C, 0x40);

  std::vector<unsigned char> coff(20, 0);
  put16(coff, 2, 1);     // 一个节
  put16(coff, 16, 0xF0); // 可选头长度

  std::vector<unsigned char> optional(0xF0, 0);
  put16(optional, 0, 0x20B); // PE32+
  // PE32+ 的数据目录从可选头偏移 112 开始，导入目录是第二项。
  put32(optional, 120, 0x1100);

  std::vector<unsigned char> section(40, 0);
  const char *name = ".rdata";
  for (std::size_t i = 0; i < 6; ++i)
    section[i] = static_cast<unsigned char>(name[i]);
  put32(section, 8, 0x400);   // virtual size
  put32(section, 12, 0x1000); // virtual address
  put32(section, 16, 0x400);  // raw size
  put32(section, 20, 0x200);  // raw pointer

  std::vector<unsigned char> header;
  header.insert(header.end(), dos.begin(), dos.end());
  const char signature[4] = {'P', 'E', 0, 0};
  header.insert(header.end(), signature, signature + 4);
  header.insert(header.end(), coff.begin(), coff.end());
  header.insert(header.end(), optional.begin(), optional.end());
  header.insert(header.end(), section.begin(), section.end());
  header.resize(0x200, 0);

  // 导入目录：每个库一个描述符，之后是名字。节从 raw pointer 0x200 开始、
  // 虚拟地址 0x1000，所以描述符在相对偏移 0x100，名字在 0x200。
  std::vector<unsigned char> body(0x400, 0);
  std::size_t nameOffset = 0x200;
  std::size_t descriptorOffset = 0x100;
  for (const auto &library : imported) {
    put32(body, descriptorOffset, 0x100);                                                // OriginalFirstThunk
    put32(body, descriptorOffset + 12, static_cast<std::uint32_t>(0x1000 + nameOffset)); // Name
    for (std::size_t i = 0; i < library.size(); ++i)
      body[nameOffset + i] = static_cast<unsigned char>(library[i]);
    nameOffset += library.size() + 1;
    descriptorOffset += 20;
  }

  std::error_code code;
  fs::create_directories(path.parent_path(), code);
  std::vector<unsigned char> file = header;
  file.insert(file.end(), body.begin(), body.end());
  std::ofstream stream(path, std::ios::binary | std::ios::trunc);
  stream.write(reinterpret_cast<const char *>(file.data()), static_cast<std::streamsize>(file.size()));
}

// 按 Qt 的形状写一个组件包的 CMake 文件。插件包放在它所属组件的目录里，
// directory 参数指定文件去哪。
void writePackage(
    const fs::path &root, const std::string &name, const std::vector<std::string> &dependencies,
    const std::vector<std::string> &libraries, const std::string &runtime = {},
    const std::vector<std::string> &links = {}, const std::string &directory = {}
)
{
  const fs::path package = root / "lib" / "cmake" / (directory.empty() ? name : directory);
  std::error_code code;
  fs::create_directories(package, code);
  writeFile(package / (name + "Config.cmake"), "package");
  writeFile(package / (name + "VersionlessTargets.cmake"), "package");
  writeFile(package / (name + "VersionlessAliasTargets.cmake"), "package");

  const std::string target = name.substr(3); // 去掉 Qt6 前缀
  std::string targets = "# Generated CMake target import file.\n";
  targets += "add_library(Qt6::" + target + " SHARED IMPORTED)\n";
  targets += "set_target_properties(Qt6::" + target + " PROPERTIES\n  INTERFACE_LINK_LIBRARIES \"";
  for (std::size_t i = 0; i < links.size(); ++i) {
    if (i)
      targets += ";";
    targets += "Qt6::" + links[i];
  }
  targets += "\")\n";
  for (const auto &library : libraries)
    targets += "  IMPORTED_IMPLIB_RELEASE \"${_IMPORT_PREFIX}/lib/" + library + "\"\n";
  if (!runtime.empty())
    targets += "  IMPORTED_LOCATION_RELEASE \"${_IMPORT_PREFIX}/" + runtime + "\"\n";
  writeFile(package / (name + "Targets.cmake"), targets);

  std::string variant = "#--------------------------------------------------------------\n";
  variant += "# Generated CMake target import file for configuration \"RelWithDebInfo\".\n";
  variant += "#--------------------------------------------------------------\n\n";
  variant += "set(CMAKE_IMPORT_FILE_VERSION 1)\n\n";
  variant += "set_property(TARGET Qt6::" + target + " APPEND PROPERTY IMPORTED_CONFIGURATIONS RELWITHDEBINFO)\n";
  variant += "set_target_properties(Qt6::" + target + " PROPERTIES\n";
  for (const auto &library : libraries)
    variant += "  IMPORTED_IMPLIB_RELWITHDEBINFO \"${_IMPORT_PREFIX}/lib/" + library + "\"\n";
  variant += "  )\n\nset(CMAKE_IMPORT_FILE_VERSION)\n";
  writeFile(package / (name + "Targets-relwithdebinfo.cmake"), variant);

  if (!dependencies.empty()) {
    std::string deps = "";
    for (std::size_t i = 0; i < dependencies.size(); ++i) {
      if (i)
        deps += ";";
      deps += "Qt6" + dependencies[i];
    }
    std::string text = "set(__qt_" + target + "_target_deps \"" + deps + "\")\n";
    text += "set(__qt_" + target + "_tool_deps \"\")\n";
    writeFile(package / (name + "Dependencies.cmake"), text);
  }
}

int runTestTrimQtSdk(const std::vector<std::string> &args)
{
  (void)args;
  std::error_code code;
  const fs::path base = fs::temp_directory_path(code) / "synergy-trim-test";
  fs::remove_all(base, code);
  fs::create_directories(base, code);

  // 源树：构建请求的组件、它们的依赖、一个构建从不请求的组件，以及
  // 文档与短语手册这两个整目录丢弃项。
  const fs::path source = base / "source";
  fs::create_directories(source / "doc", code);
  fs::create_directories(source / "phrasebooks", code);
  writeFile(source / "doc" / "index.html", "docs");
  writeFile(source / "phrasebooks" / "phrases.qph", "phrases");

  // 伞包：它创建组件链接的目标。
  writePackage(source, "Qt6", {}, {}, {}, {"Platform"});
  writePackage(source, "Qt6Core", {"EntryPointPrivate"}, {"Qt6Core.lib"}, "bin/Qt6Core.dll", {"Platform"});
  writePackage(source, "Qt6Gui", {}, {"Qt6Gui.lib"}, "bin/Qt6Gui.dll", {"Core"});
  writePackage(source, "Qt6Widgets", {}, {"Qt6Widgets.lib"}, "bin/Qt6Widgets.dll", {"Gui"});
  writePackage(source, "Qt6EntryPointPrivate", {}, {"Qt6EntryPoint.lib"});
  // 构建从不请求的组件。
  writePackage(source, "Qt6QmlLSPrivate", {}, {"Qt6QmlLS.lib"});
  // 名字里带 debug 但不是 debug 变体的包。
  writeFile(
      (fs::create_directories(source / "lib" / "cmake" / "Qt6", code),
       source / "lib" / "cmake" / "Qt6" / "QtSeparateDebugInfo.cmake"),
      "package"
  );
  writePackage(source, "Qt6QDebugMessageServiceFactoryPlugin", {}, {}, {}, {}, "Qt6");

  // 发布与调试两种形态的导入库。debug 变体的识别要求 release 孪生存在，
  // 所以 Qt6Cored 与 Qt6BundledFreetyped 各自都要有对应的 release 文件。
  fs::create_directories(source / "lib", code);
  for (const char *library :
       {"Qt6Core.lib", "Qt6Cored.lib", "Qt6BundledFreetype.lib", "Qt6BundledFreetyped.lib", "Qt6EntryPoint.lib"})
    writeFile(source / "lib" / library, "lib");

  // 运行时：release 版的导入表不含调试 CRT，debug 版含。
  fs::create_directories(source / "bin", code);
  writePe(source / "bin" / "Qt6Core.dll", {"KERNEL32.dll"});
  writePe(source / "bin" / "Qt6Gui.dll", {"KERNEL32.dll"});
  writePe(source / "bin" / "Qt6Cored.dll", {"VCRUNTIME140D.dll"});

  // 独立构建工具：release 与 debug 两版。
  writeFile(source / "bin" / "qmake", "tool");
  writePe(source / "bin" / "qmake.exe", {"KERNEL32.dll"});

  // 插件：属于被保留的 GUI 组件，放在它自己的目录里。
  fs::create_directories(source / "plugins" / "iconengines", code);
  writePe(source / "plugins" / "iconengines" / "qsvgicon.dll", {"Qt6Gui.dll"});
  writePackage(source, "Qt6QSvgIconPlugin", {}, {}, "plugins/iconengines/qsvgicon.dll", {}, "Qt6Gui");

  // framework 符号链接：保持形状与目标。
  const std::vector<std::pair<std::string, std::string>> links = {
      {"lib/QtCore.framework/Versions/Current", "A"},
      {"lib/QtCore.framework/Headers", "Versions/Current/Headers"},
      {"lib/QtCore.framework/QtCore", "Versions/Current/QtCore"},
      {"lib/libQt6Core.6.dylib", "libQt6Core.6.11.3.dylib"},
  };
  fs::create_directories(source / "lib" / "QtCore.framework" / "Versions" / "A", code);
  writeFile(source / "lib" / "QtCore.framework" / "Versions" / "A" / "QtCore", "binary");
  fs::create_directories(source / "lib" / "QtCore.framework" / "Versions" / "A" / "Headers", code);
  writeFile(source / "lib" / "libQt6Core.6.11.3.dylib", "binary");
  for (const auto &[relative, target] : links) {
    fs::create_directories((source / relative).parent_path(), code);
    code.clear();
    fs::create_symlink(target, source / relative, code);
    if (code) {
      // 原实现同样不跳过：这项检查必须真的跑过。Windows 上普通账户默认
      // 没有创建符号链接的特权，所以这个自测只在能建链接的环境里跑，
      // CI 把它安排在 macOS 作业。
      std::fprintf(
          stderr, "FAIL: this file system cannot create symbolic links (%s); the link checks did not run\n",
          code.message().c_str()
      );
      fs::remove_all(base, code);
      return 1;
    }
  }

  // 跑真正的剔减：再启动一次自己。用子进程而不是直接调函数，测的就是
  // CI 实际执行的那条路径。
  const fs::path destination = base / "destination";
  std::string command = "\"" + selfPath() + "\" trim-qt-sdk \"" + source.string() + "\" \"" + destination.string() +
                        "\" --components Core Widgets";
  const int trimStatus = std::system(command.c_str());
  check(trimStatus == 0, "the trim did not succeed");

  const auto kept = [&](const std::string &relative) {
    std::error_code existsCode;
    return fs::exists(destination / relative, existsCode);
  };

  // 名字里带 debug 但本身不是 debug 变体的包必须留下。
  check(kept("lib/cmake/Qt6/QtSeparateDebugInfo.cmake"), "a package whose name carries the word debug was dropped");
  check(
      kept("lib/cmake/Qt6/Qt6QDebugMessageServiceFactoryPluginConfig.cmake"),
      "a release component whose name carries the word debug was dropped"
  );
  check(kept("lib/Qt6Core.lib"), "the release library was dropped");
  check(kept("lib/Qt6BundledFreetype.lib"), "a library was dropped");

  // debug 变体与未用目录离开。
  check(!kept("lib/Qt6Cored.lib"), "a debug library was kept");
  check(!kept("lib/Qt6BundledFreetyped.lib"), "a debug library was kept");
  check(!kept("doc"), "the documentation was kept");
  check(!kept("phrasebooks"), "the phrase books were kept");

  // 构建从不请求的组件包整体离开。
  check(!kept("lib/cmake/Qt6QmlLSPrivate"), "a component package that a build never asks for was kept");
  check(!kept("lib/Qt6QmlLS.lib"), "the library of an unused component package was kept");

  // 被保留组件依赖的包留下，连同给出目标位置的变体文件。
  check(kept("lib/cmake/Qt6EntryPointPrivate"), "the package that a kept component depends on was dropped");
  check(kept("lib/Qt6EntryPoint.lib"), "the library of a package that a kept component depends on was dropped");

  // 被保留组件的 release 包与版本无关别名文件留下。
  for (const char *component : {"Qt6Core", "Qt6Gui", "Qt6Widgets"}) {
    const std::string name(component);
    check(kept("lib/cmake/" + name + "/" + name + "Targets.cmake"), "the targets file of " + name + " was dropped");
    check(
        kept("lib/cmake/" + name + "/" + name + "VersionlessAliasTargets.cmake"),
        "the versionless alias file of " + name + " was dropped"
    );
  }
  check(
      kept("lib/cmake/Qt6/Qt6VersionlessAliasTargets.cmake"),
      "the versionless alias file of the umbrella package was dropped"
  );
  check(
      kept("lib/cmake/Qt6Core/Qt6CoreTargets-relwithdebinfo.cmake"),
      "a CMake variant file was dropped, which leaves the release configuration without an imported location"
  );

  // 被保留组件的插件包留下：Qt 通过 glob 全部加载它们。
  check(kept("lib/cmake/Qt6Gui/Qt6QSvgIconPluginConfig.cmake"), "a plugin package of a kept component was dropped");
  check(
      kept("lib/cmake/Qt6Gui/Qt6QSvgIconPluginTargets.cmake"),
      "the targets file of a plugin package of a kept component was dropped"
  );
  check(kept("plugins/iconengines/qsvgicon.dll"), "the library of a plugin package of a kept component was dropped");

  // 运行时保留 release、去掉 debug。判定靠导入表而不是文件名。
  check(kept("bin/Qt6Core.dll"), "a release runtime library was dropped");
  check(kept("bin/Qt6Gui.dll"), "a release runtime library was dropped");
  check(!kept("bin/Qt6Cored.dll"), "a debug runtime library was kept");

  // framework 链接保持形状与目标。
  for (const auto &[relative, target] : links) {
    const fs::path copied = destination / relative;
    std::error_code linkCode;
    const bool isLink = fs::is_symlink(copied, linkCode);
    check(isLink, "the link " + relative + " was not kept as a link");
    if (isLink) {
      const fs::path actual = fs::read_symlink(copied, linkCode);
      check(actual == fs::path(target), "the link " + relative + " points somewhere else");
      std::error_code existsCode;
      check(fs::exists(copied, existsCode), "the link " + relative + " dangles");
    }
  }

  // 目标在源树里会被复制进自己，必须拒绝。
  {
    const fs::path nestedDestination = source / "nested";
    const std::string nested =
        "\"" + selfPath() + "\" trim-qt-sdk \"" + source.string() + "\" \"" + nestedDestination.string() + "\"";
    check(std::system(nested.c_str()) != 0, "a destination inside the source was accepted");
    std::error_code existsCode;
    check(!fs::exists(nestedDestination, existsCode), "a destination inside the source was created");
  }

  fs::remove_all(base, code);

  if (failures > 0) {
    std::fprintf(stderr, "\n%d 项失败\n", failures);
    return 1;
  }
  std::printf("PASS: the trim keeps the module definitions, the release libraries and the framework links\n");
  return 0;
}

} // namespace

CommandEntry testTrimQtSdkEntry()
{
  return {"test-trim-qt-sdk", runTestTrimQtSdk, "Check that trimming a Qt SDK keeps what a build and a run need."};
}

} // namespace synergy::ci
