/* SPDX-License-Identifier: MIT */

// 源文件编码检查。对应原 scripts/ci/check-encoding.py。
//
// 默认策略：UTF-8 无 BOM；ASCII 视为 UTF-8 的子集同样通过。扫描根、扩展名、
// 跳过目录、违规是否失败都在 encoding-check.json 里。
//
// 用法：synergy-ci check-encoding [--config <path>] [--root <dir>]
//                                [--allow a,b] [--exclude d1,d2] [--warn|--fail]

#include "Commands.h"
#include "Json.h"
#include "Text.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

namespace synergy::ci {
namespace {

// 认识但不在白名单里的编码短名。
//
// BOM 含 NUL 字节，不能用 C 字符串字面量存：那会被第一个 \0 截断成空串，
// 于是每个文件都「匹配」空 BOM。这里用定长数组加显式长度。
struct Bom
{
  std::array<unsigned char, 4> bytes;
  std::size_t length;
  const char *name;
};

// 长的在前，否则 UTF-32 会被当成 UTF-16 报出来。
constexpr Bom kBoms[] = {
    {{{0xFF, 0xFE, 0x00, 0x00}}, 4, "utf-32-le"},
    {{{0x00, 0x00, 0xFE, 0xFF}}, 4, "utf-32-be"},
    {{{0xEF, 0xBB, 0xBF, 0x00}}, 3, "utf-8-bom"},
    {{{0xFF, 0xFE, 0x00, 0x00}}, 2, "utf-16-le"},
    {{{0xFE, 0xFF, 0x00, 0x00}}, 2, "utf-16-be"},
};

bool startsWithBytes(std::string_view text, const Bom &bom)
{
  if(text.size() < bom.length)
    return false;
  for(std::size_t i = 0; i < bom.length; ++i)
  {
    if(static_cast<unsigned char>(text[i]) != bom.bytes[i])
      return false;
  }
  return true;
}

std::string canonicalName(std::string_view name)
{
  std::string folded = toLower(trim(name));
  std::replace(folded.begin(), folded.end(), '_', '-');
  if(folded == "utf-8-sig" || folded == "utf-8-with-bom")
    return "utf-8-bom";
  if(folded == "us-ascii")
    return "ascii";
  return folded;
}

// 判定文件实际使用什么编码。先看 BOM 与 NUL，再按 UTF-8 逐段解码。
std::string detectEncoding(const fs::path &path)
{
  const auto content = readFile(path);
  if(!content)
    return "unreadable";

  for(const auto &bom : kBoms)
  {
    if(startsWithBytes(*content, bom))
      return bom.name;
  }

  // NUL 字节只在开头一段里判定：二进制文件不必读完。
  const std::size_t sampleSize = std::min<std::size_t>(4096, content->size());
  if(content->find('\0', 0) < sampleSize)
    return "binary";

  if(isValidUtf8(*content))
    return isAscii(*content) ? "ascii" : "utf-8";

  // 不是 UTF-8：用长度与零字节区分 UTF-16，再试 GB18030。
  if(content->size() % 2 == 0 && content->find('\0') != std::string::npos)
  {
    // 偶数位为 0 视为 UTF-16-LE，奇数位为 0 视为 UTF-16-BE。
    std::size_t evenZeros = 0;
    std::size_t oddZeros = 0;
    for(std::size_t i = 0; i < content->size(); i += 2)
    {
      if((*content)[i] == '\0')
        ++evenZeros;
      if(i + 1 < content->size() && (*content)[i + 1] == '\0')
        ++oddZeros;
    }
    if(oddZeros > evenZeros)
      return "utf-16-le";
    if(evenZeros > oddZeros)
      return "utf-16-be";
  }
  return "unknown";
}

bool isAllowed(const std::string &detected, const std::set<std::string> &allowed)
{
  if(allowed.count(detected))
    return true;
  return detected == "ascii" && allowed.count("utf-8") > 0;
}

std::string normalizeExtension(std::string_view extension)
{
  std::string normalized = toLower(extension);
  if(normalized.empty())
    return normalized;
  if(normalized.front() != '.')
    normalized.insert(normalized.begin(), '.');
  return normalized;
}

struct Config
{
  std::vector<std::string> roots;
  std::set<std::string> extensions;
  std::set<std::string> names;
  std::vector<std::string> allowed;
  std::set<std::string> excludeDirs;
  std::string onViolation = "fail";
};

bool loadConfig(const fs::path &path, Config &config)
{
  json::Value data;
  std::string error;
  if(!json::parseFile(path.string(), data, error))
  {
    std::fprintf(stderr, "encoding config %s: %s\n", path.string().c_str(), error.c_str());
    return false;
  }

  const auto requireList = [&](const char *key) -> bool {
    const json::Value *member = data.find(key);
    if(!member || !member->isArray() || member->items().empty())
    {
      std::fprintf(
          stderr, "encoding config %s is missing a non-empty %s list\n", path.string().c_str(), key
      );
      return false;
    }
    return true;
  };
  for(const char *key : {"roots", "extensions", "names", "allowed", "exclude_dirs"})
  {
    if(!requireList(key))
      return false;
  }

  for(const auto &item : data.find("roots")->items())
    config.roots.push_back(item.stringValue());
  for(const auto &item : data.find("extensions")->items())
    config.extensions.insert(normalizeExtension(item.stringValue()));
  for(const auto &item : data.find("names")->items())
    config.names.insert(item.stringValue());
  for(const auto &item : data.find("allowed")->items())
    config.allowed.push_back(canonicalName(item.stringValue()));
  for(const auto &item : data.find("exclude_dirs")->items())
    config.excludeDirs.insert(item.stringValue());

  const std::string mode = data.stringAt("on_violation");
  if(!mode.empty())
    config.onViolation = mode;
  if(config.onViolation != "fail" && config.onViolation != "warn")
  {
    std::fprintf(
        stderr, "encoding config %s on_violation must be fail or warn\n", path.string().c_str()
    );
    return false;
  }
  return true;
}

std::vector<fs::path> collectFiles(const fs::path &root, const Config &config)
{
  std::vector<fs::path> found;
  std::error_code code;
  for(const auto &relative : config.roots)
  {
    const fs::path base = root / relative;
    if(!fs::is_directory(base, code))
    {
      std::printf("encoding SKIP missing=%s\n", relative.c_str());
      continue;
    }

    fs::recursive_directory_iterator it(base, fs::directory_options::skip_permission_denied, code);
    if(code)
      continue;
    const fs::recursive_directory_iterator end;
    for(; it != end; it.increment(code))
    {
      if(code)
        break;
      const fs::directory_entry &entry = *it;
      std::error_code entryCode;
      if(entry.is_directory(entryCode))
      {
        // 剪枝：跳过目录不进入。
        if(config.excludeDirs.count(entry.path().filename().string()) > 0)
          it.disable_recursion_pending();
        continue;
      }
      if(!entry.is_regular_file(entryCode))
        continue;
      const std::string filename = entry.path().filename().string();
      if(config.names.count(filename) == 0 &&
         config.extensions.count(normalizeExtension(entry.path().extension().string())) == 0)
      {
        continue;
      }
      found.push_back(entry.path());
    }
  }
  std::sort(found.begin(), found.end());
  return found;
}

std::string joinAllowed(const std::vector<std::string> &allowed)
{
  std::string text;
  for(const auto &item : allowed)
  {
    if(!text.empty())
      text.push_back(',');
    text += item;
  }
  return text;
}

int runCheckEncoding(const std::vector<std::string> &args)
{
  fs::path configPath;
  fs::path root = repositoryRoot();
  std::string allowOverride;
  std::string excludeExtra;
  bool forceWarn = false;
  bool forceFail = false;

  for(std::size_t i = 0; i < args.size(); ++i)
  {
    const std::string &arg = args[i];
    const auto value = [&](const char *name) -> std::string {
      if(i + 1 >= args.size())
      {
        std::fprintf(stderr, "error: %s needs a value\n", name);
        return {};
      }
      return args[++i];
    };
    if(arg == "--config")
    {
      configPath = value("--config");
      if(configPath.empty())
        return 2;
    }
    else if(arg == "--root")
    {
      const std::string text = value("--root");
      if(text.empty())
        return 2;
      root = text;
    }
    else if(arg == "--allow")
    {
      allowOverride = value("--allow");
    }
    else if(arg == "--exclude")
    {
      excludeExtra = value("--exclude");
    }
    else if(arg == "--warn")
    {
      forceWarn = true;
    }
    else if(arg == "--fail")
    {
      forceFail = true;
    }
    else
    {
      std::fprintf(stderr, "error: unknown option %s\n", arg.c_str());
      return 2;
    }
  }
  if(forceWarn && forceFail)
  {
    std::fprintf(stderr, "error: --warn and --fail are mutually exclusive\n");
    return 2;
  }

  std::error_code code;
  root = fs::weakly_canonical(root, code);
  if(!configPath.empty())
    configPath = fs::weakly_canonical(configPath, code);
  else
    configPath = root / "scripts" / "ci" / "encoding-check.json";

  Config config;
  if(!loadConfig(configPath, config))
    return 1;

  if(!allowOverride.empty())
  {
    config.allowed.clear();
    std::string item;
    for(std::size_t i = 0; i <= allowOverride.size(); ++i)
    {
      if(i == allowOverride.size() || allowOverride[i] == ',')
      {
        const std::string_view trimmed = trim(item);
        if(!trimmed.empty())
          config.allowed.push_back(canonicalName(trimmed));
        item.clear();
        continue;
      }
      item.push_back(allowOverride[i]);
    }
  }
  if(!excludeExtra.empty())
  {
    std::string item;
    for(std::size_t i = 0; i <= excludeExtra.size(); ++i)
    {
      if(i == excludeExtra.size() || excludeExtra[i] == ',')
      {
        const std::string_view trimmed = trim(item);
        if(!trimmed.empty())
          config.excludeDirs.insert(std::string(trimmed));
        item.clear();
        continue;
      }
      item.push_back(excludeExtra[i]);
    }
  }
  if(forceWarn)
    config.onViolation = "warn";
  else if(forceFail)
    config.onViolation = "fail";

  const std::set<std::string> allowed(config.allowed.begin(), config.allowed.end());
  const std::vector<fs::path> files = collectFiles(root, config);
  if(files.empty())
  {
    std::printf("encoding FAIL no files under %s\n", root.string().c_str());
    return 1;
  }

  std::vector<std::pair<std::string, std::string>> violations;
  for(const auto &path : files)
  {
    const std::string detected = detectEncoding(path);
    if(isAllowed(detected, allowed))
      continue;
    std::error_code relativeCode;
    const fs::path relative = fs::relative(path, root, relativeCode);
    violations.emplace_back(relativeCode ? path.string() : relative.generic_string(), detected);
  }

  const std::string allowedText = joinAllowed(config.allowed);
  const std::string &mode = config.onViolation;
  const std::size_t checked = files.size();

  if(violations.empty())
  {
    std::printf(
        "encoding OK checked=%zu violations=0 allowed=%s mode=%s\n",
        checked,
        allowedText.c_str(),
        mode.c_str()
    );
    return 0;
  }

  const char *kind = mode == "warn" ? "WARN" : "FAIL";
  const char *level = mode == "warn" ? "warning" : "error";
  for(const auto &[relative, detected] : violations)
  {
    std::printf(
        "encoding %s %s detected=%s allowed=%s\n", kind, relative.c_str(), detected.c_str(), allowedText.c_str()
    );
    std::printf(
        "::%s file=%s,line=1::detected %s; allowed: %s\n",
        level,
        relative.c_str(),
        detected.c_str(),
        allowedText.c_str()
    );
  }
  std::printf(
      "encoding %s count=%zu checked=%zu allowed=%s mode=%s\n",
      kind,
      violations.size(),
      checked,
      allowedText.c_str(),
      mode.c_str()
  );
  return mode == "warn" ? 0 : 1;
}

}  // namespace

CommandEntry encodingEntry()
{
  return {"check-encoding", runCheckEncoding, "Check that source files use an allowed character encoding."};
}

}  // namespace synergy::ci
