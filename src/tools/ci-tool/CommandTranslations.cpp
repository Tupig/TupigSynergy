/* SPDX-License-Identifier: MIT */

// 中文翻译完整性检查。对应原 scripts/ci/check-translations.py。
//
// .ts 目录由构建时的 lupdate 更新，但 lupdate 只把新字符串标成未完成；
// 没有这道检查，新对话框会在中文系统上悄悄显示英文。这里扫描 src/ 下
// C++/Objective-C++ 源码里的 tr()、QObject::tr()、QCoreApplication::translate()、
// QT_TR_NOOP()、QT_TRANSLATE_NOOP()，要求每个源串在
// src/translations/synergy_zh_CN.ts 里有非空译文。
//
// 用法：synergy-ci check-translations [--root <dir>] [--catalogue <path>]

#include "Commands.h"
#include "Text.h"
#include "Xml.h"

#include <algorithm>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

namespace synergy::ci {
namespace {

// C++ 字符串字面量的转义，与 lupdate 读取字面量的规则一致。
char decodeEscape(char escape)
{
  switch(escape)
  {
  case 'n':
    return '\n';
  case 't':
    return '\t';
  case 'r':
    return '\r';
  case '\\':
    return '\\';
  case '"':
    return '"';
  case '\'':
    return '\'';
  case '0':
    return '\0';
  default:
    return escape;
  }
}

std::string decodeLiteral(std::string_view token)
{
  // token 含两端的双引号。
  if(token.size() < 2)
    return {};
  const std::string_view body = token.substr(1, token.size() - 2);
  std::string out;
  out.reserve(body.size());
  for(std::size_t i = 0; i < body.size(); ++i)
  {
    if(body[i] != '\\')
    {
      out.push_back(body[i]);
      continue;
    }
    ++i;
    if(i >= body.size())
      break;
    out.push_back(decodeEscape(body[i]));
  }
  return out;
}

bool isIdentStart(char c)
{
  return std::isalpha(static_cast<unsigned char>(c)) != 0 || c == '_';
}

bool isIdentChar(char c)
{
  return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
}

// 从 pos 起跳过注释；返回新位置（不是注释则原样返回）。
std::size_t skipComment(std::string_view text, std::size_t pos)
{
  if(text.compare(pos, 2, "//") == 0)
  {
    const std::size_t newline = text.find('\n', pos);
    return newline == std::string_view::npos ? text.size() : newline + 1;
  }
  if(text.compare(pos, 2, "/*") == 0)
  {
    const std::size_t end = text.find("*/", pos + 2);
    return end == std::string_view::npos ? text.size() : end + 2;
  }
  return pos;
}

struct Call
{
  std::size_t line;
  bool takesContext;
  std::vector<std::string> literals;
};

// 找出所有翻译调用。注释与字符串在词法上先被区分开，避免把 URL 里的
// "//" 当成注释、或把注释里的 tr( 当成调用。
std::vector<Call> findCalls(const std::string &text)
{
  std::vector<Call> calls;
  std::size_t pos = 0;
  while(pos < text.size())
  {
    const char c = text[pos];
    if(c == '/' && pos + 1 < text.size() && (text[pos + 1] == '/' || text[pos + 1] == '*'))
    {
      pos = skipComment(text, pos);
      continue;
    }
    if(c == '"')
    {
      // 普通字符串：直接跳过。
      std::size_t i = pos + 1;
      while(i < text.size())
      {
        if(text[i] == '\\')
        {
          i += 2;
          continue;
        }
        if(text[i] == '"')
        {
          ++i;
          break;
        }
        ++i;
      }
      pos = i;
      continue;
    }
    // 原始字符串 R"delim( ... )delim"
    if(c == 'R' && pos + 1 < text.size() && text[pos + 1] == '"')
    {
      const std::size_t paren = text.find('(', pos + 2);
      if(paren == std::string::npos)
      {
        ++pos;
        continue;
      }
      const std::string delim = text.substr(pos + 2, paren - pos - 2);
      const std::string closing = ")" + delim + "\"";
      const std::size_t end = text.find(closing, paren + 1);
      pos = end == std::string::npos ? text.size() : end + closing.size();
      continue;
    }

    if(isIdentStart(c))
    {
      const std::size_t start = pos;
      while(pos < text.size() && isIdentChar(text[pos]))
        ++pos;
      const std::string ident = text.substr(start, pos - start);

      // 允许 QObject:: 之类的限定前缀：往回看是否紧跟 "::" 且前面是类名。
      bool isTranslate = false;
      bool takesContext = false;
      if(ident == "tr" || ident == "QT_TR_NOOP")
      {
        isTranslate = true;
      }
      else if(ident == "translate" || ident == "QT_TRANSLATE_NOOP")
      {
        isTranslate = true;
        takesContext = true;
      }
      if(!isTranslate)
        continue;

      // 必须是调用：跳过空白后是 '('。
      std::size_t after = pos;
      while(after < text.size() && (text[after] == ' ' || text[after] == '\t' || text[after] == '\n' ||
                                    text[after] == '\r'))
      {
        ++after;
      }
      // QT_TR_NOOP 等宏后面也可能直接跟括号。
      if(after >= text.size() || text[after] != '(')
        continue;

      Call call;
      call.line = static_cast<std::size_t>(std::count(text.begin(), text.begin() + static_cast<long>(start), '\n')) + 1;
      call.takesContext = takesContext;

      // 扫描参数列表，收集字面量。
      int depth = 0;
      std::size_t i = after;
      while(i < text.size())
      {
        const char ch = text[i];
        if(ch == '(')
        {
          ++depth;
          ++i;
          continue;
        }
        if(ch == ')')
        {
          --depth;
          ++i;
          if(depth == 0)
            break;
          continue;
        }
        if(ch == '/' && i + 1 < text.size() && (text[i + 1] == '/' || text[i + 1] == '*'))
        {
          i = skipComment(text, i);
          continue;
        }
        if(ch == '"' && !(i > 0 && text[i - 1] == 'R'))
        {
          std::size_t k = i + 1;
          while(k < text.size())
          {
            if(text[k] == '\\')
            {
              k += 2;
              continue;
            }
            if(text[k] == '"')
            {
              ++k;
              break;
            }
            ++k;
          }
          call.literals.push_back(decodeLiteral(text.substr(i, k - i)));
          i = k;
          continue;
        }
        if(ch == 'R' && i + 1 < text.size() && text[i + 1] == '"')
        {
          const std::size_t paren = text.find('(', i + 2);
          if(paren != std::string::npos)
          {
            const std::string delim = text.substr(i + 2, paren - i - 2);
            const std::string closing = ")" + delim + "\"";
            const std::size_t end = text.find(closing, paren + 1);
            if(end != std::string::npos)
            {
              call.literals.push_back(text.substr(paren + 1, end - paren - 1));
              i = end + closing.size();
              continue;
            }
          }
        }
        ++i;
      }
      calls.push_back(std::move(call));
      pos = i;
      continue;
    }
    ++pos;
  }
  return calls;
}

struct Catalogue
{
  std::set<std::string> translated;
  std::vector<std::pair<std::string, std::string>> unfinished;
};

bool loadCatalogue(const fs::path &path, Catalogue &catalogue)
{
  const auto content = readFile(path);
  if(!content)
  {
    std::fprintf(stderr, "could not read catalogue %s\n", path.string().c_str());
    return false;
  }
  xml::Element root;
  std::string error;
  if(!xml::parse(*content, root, error))
  {
    std::fprintf(stderr, "could not parse %s: %s\n", path.string().c_str(), error.c_str());
    return false;
  }
  for(const auto *context : root.childrenNamed("context"))
  {
    const std::string name = context->childText("name");
    for(const auto *message : context->childrenNamed("message"))
    {
      const std::string source = message->childText("source");
      const xml::Element *translation = message->child("translation");
      if(!translation)
        continue;
      if(translation->attribute("type") == "vanished")
        continue;
      const bool hasNumerus = !translation->childrenNamed("numerusform").empty();
      if(!trim(translation->text).empty() || hasNumerus)
        catalogue.translated.insert(source);
      else
        catalogue.unfinished.emplace_back(name, source);
    }
  }
  return true;
}

int runCheckTranslations(const std::vector<std::string> &args)
{
  fs::path root = ".";
  fs::path cataloguePath = "src/translations/synergy_zh_CN.ts";

  for(std::size_t i = 0; i < args.size(); ++i)
  {
    const std::string &arg = args[i];
    const auto value = [&](const char *name) -> std::optional<std::string> {
      if(i + 1 >= args.size())
      {
        std::fprintf(stderr, "error: %s needs a value\n", name);
        return std::nullopt;
      }
      return args[++i];
    };
    if(arg == "--root")
    {
      const auto text = value("--root");
      if(!text)
        return 2;
      root = *text;
    }
    else if(arg == "--catalogue")
    {
      const auto text = value("--catalogue");
      if(!text)
        return 2;
      cataloguePath = *text;
    }
    else
    {
      std::fprintf(stderr, "error: unknown option %s\n", arg.c_str());
      return 2;
    }
  }

  std::error_code code;
  root = fs::weakly_canonical(root, code);
  const fs::path catalogue = root / cataloguePath;
  Catalogue loaded;
  if(!loadCatalogue(catalogue, loaded))
    return 1;

  std::vector<std::string> missing;
  std::error_code walkCode;
  const fs::path srcRoot = root / "src";
  if(fs::is_directory(srcRoot, walkCode))
  {
    fs::recursive_directory_iterator it(srcRoot, walkCode);
    const fs::recursive_directory_iterator end;
    std::vector<fs::path> sources;
    for(; it != end; it.increment(walkCode))
    {
      if(walkCode)
        break;
      std::error_code entryCode;
      if(!it->is_regular_file(entryCode))
        continue;
      const std::string extension = toLower(it->path().extension().string());
      if(extension == ".cpp" || extension == ".h" || extension == ".mm" || extension == ".cc" || extension == ".cxx")
        sources.push_back(it->path());
    }
    std::sort(sources.begin(), sources.end());

    for(const auto &path : sources)
    {
      const auto content = readFile(path);
      if(!content)
        continue;
      std::error_code relativeCode;
      const fs::path relative = fs::relative(path, root, relativeCode);
      const std::string display = relativeCode ? path.string() : relative.generic_string();
      for(const auto &call : findCalls(*content))
      {
        if(call.literals.empty())
          continue;
        std::string source;
        const auto begin = call.takesContext ? call.literals.begin() + 1 : call.literals.begin();
        for(auto item = begin; item != call.literals.end(); ++item)
          source += *item;
        if(source.empty() || loaded.translated.count(source) > 0)
          continue;
        missing.push_back(display + ":" + std::to_string(call.line) + ": \"" + source + "\"");
      }
    }
  }

  for(const auto &[name, source] : loaded.unfinished)
    std::fprintf(stderr, "EMPTY TRANSLATION [%s] \"%s\"\n", name.c_str(), source.c_str());
  for(const auto &item : missing)
    std::fprintf(stderr, "MISSING TRANSLATION %s\n", item.c_str());

  if(!missing.empty() || !loaded.unfinished.empty())
  {
    std::fprintf(
        stderr,
        "FAIL: %zu missing, %zu empty Chinese translations\n",
        missing.size(),
        loaded.unfinished.size()
    );
    return 1;
  }

  std::printf(
      "translations OK: every tr() source has a Chinese catalogue entry (%zu sources)\n",
      loaded.translated.size()
  );
  return 0;
}

}  // namespace

CommandEntry translationsEntry()
{
  return {"check-translations", runCheckTranslations,
          "Fail when a user-visible tr() string has no Chinese catalogue entry."};
}

}  // namespace synergy::ci
