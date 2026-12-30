/* SPDX-License-Identifier: MIT */

// 给库内 Qt SDK 补上缺少的 release 变体文件。对应原
// scripts/ci/add-release-variants.py。
//
// 手上这棵 Windows Qt SDK 提供的是名为 "relwithdebinfo" 的 CMake 变体文件。
// 请求 Release 配置的构建因此找不到 Qt 目标的导入位置，CMake 在生成阶段停下：
//
//   IMPORTED_LOCATION not set for imported target
//   "Qt6::EntryPointImplementation" configuration "Release".
//
// 本命令在已有变体文件旁写出对应的 release 变体，内容引用同一批库文件。
// 这不能证明 SDK 每个组件只有一种构建；分发前仍要用真实构建与部署验证。
//
// 用法：synergy-ci add-release-variants <sdk-dir>

#include "Commands.h"
#include "Text.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace synergy::ci {
namespace {

constexpr const char *kShippedConfiguration = "relwithdebinfo";
constexpr const char *kReleaseConfiguration = "Release";

// 变体文件头部指明它描述哪个配置。
constexpr const char *kHeaderNeedle = "Generated CMake target import file for configuration \"";

// 头部里取到的配置名。
bool shippedConfigurationOf(const std::string &text, std::string &out)
{
  const std::size_t start = text.find(kHeaderNeedle);
  if(start == std::string::npos)
    return false;
  const std::size_t valueStart = start + std::char_traits<char>::length(kHeaderNeedle);
  const std::size_t end = text.find('"', valueStart);
  if(end == std::string::npos)
    return false;
  out = text.substr(valueStart, end - valueStart);
  return true;
}

void replaceAll(std::string &text, const std::string &from, const std::string &to)
{
  if(from.empty())
    return;
  std::size_t pos = 0;
  while((pos = text.find(from, pos)) != std::string::npos)
  {
    text.replace(pos, from.size(), to);
    pos += to.size();
  }
}

std::string upper(std::string_view text)
{
  std::string out;
  out.reserve(text.size());
  for(const char c : text)
  {
    if(c >= 'a' && c <= 'z')
      out.push_back(static_cast<char>(c - 'a' + 'A'));
    else
      out.push_back(c);
  }
  return out;
}

int runAddReleaseVariants(const std::vector<std::string> &args)
{
  if(args.size() != 1)
  {
    std::fprintf(stderr, "usage: synergy-ci add-release-variants <sdk-dir>\n");
    return 2;
  }

  std::error_code code;
  const fs::path sdk = fs::weakly_canonical(args[0], code);
  const fs::path cmakeRoot = sdk / "lib" / "cmake";
  if(!fs::is_directory(cmakeRoot, code))
  {
    std::fprintf(stderr, "[ERROR] the tree has no CMake packages: %s\n", cmakeRoot.string().c_str());
    return 1;
  }

  const std::string suffix = std::string("Targets-") + kShippedConfiguration + ".cmake";
  std::vector<fs::path> variants;
  fs::recursive_directory_iterator it(cmakeRoot, code);
  const fs::recursive_directory_iterator end;
  for(; it != end; it.increment(code))
  {
    if(code)
      break;
    std::error_code entryCode;
    if(!it->is_regular_file(entryCode))
      continue;
    if(endsWith(it->path().filename().string(), suffix))
      variants.push_back(it->path());
  }
  std::sort(variants.begin(), variants.end());

  std::size_t written = 0;
  for(const auto &variant : variants)
  {
    const auto text = readFile(variant);
    if(!text)
    {
      std::fprintf(stderr, "[ERROR] cannot read %s\n", variant.string().c_str());
      return 1;
    }

    std::string shipped;
    if(!shippedConfigurationOf(*text, shipped))
    {
      std::fprintf(stderr, "[ERROR] %s: the variant file has no header\n", variant.string().c_str());
      return 1;
    }
    if(toLower(shipped) != kShippedConfiguration)
    {
      std::fprintf(
          stderr, "[ERROR] %s: unexpected configuration: %s\n", variant.string().c_str(), shipped.c_str()
      );
      return 1;
    }

    std::string name = variant.filename().string();
    name.replace(name.find(suffix), suffix.size(), "Targets-release.cmake");
    const fs::path target = variant.parent_path() / name;
    if(fs::exists(target, code))
      continue;

    // 配置名出现在三处：头部、记录目标配置的属性、命名文件属性的后缀。
    // 前两处是可读拼写，最后一处是大写。
    std::string content = *text;
    replaceAll(content, "configuration \"" + shipped + "\"", std::string("configuration \"") + kReleaseConfiguration + "\"");
    replaceAll(
        content,
        "IMPORTED_CONFIGURATIONS " + upper(shipped),
        std::string("IMPORTED_CONFIGURATIONS ") + upper(kReleaseConfiguration)
    );
    replaceAll(content, "_" + upper(shipped), std::string("_") + upper(kReleaseConfiguration));

    // 与原实现在 Windows 上一致：文本模式写出，LF 转 CRLF。CMake 两种换行
    // 都能读，但产物字节要和升级前的树保持可比。
    //
    // Python 的 read_text 会先把 CRLF 归一成 LF，所以这里先去掉已有的 CR，
    // 再统一转成 CRLF；否则本来就带 CRLF 的输入会变成 CR CR LF。
    std::string textMode;
    textMode.reserve(content.size() + content.size() / 20);
    for(std::size_t i = 0; i < content.size(); ++i)
    {
      if(content[i] == '\r' && i + 1 < content.size() && content[i + 1] == '\n')
        continue;
      if(content[i] == '\n')
        textMode.push_back('\r');
      textMode.push_back(content[i]);
    }
    if(!writeFile(target, textMode))
    {
      std::fprintf(stderr, "[ERROR] cannot write %s\n", target.string().c_str());
      return 1;
    }
    ++written;
  }

  std::printf("wrote %zu release variant files\n", written);
  return 0;
}

}  // namespace

CommandEntry addReleaseVariantsEntry()
{
  return {"add-release-variants", runAddReleaseVariants,
          "Give the in-repository Qt SDK the release variant files it lacks."};
}

}  // namespace synergy::ci
