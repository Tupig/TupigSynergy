/* SPDX-License-Identifier: MIT */

#include "Text.h"

#include <fstream>
#include <sstream>

namespace synergy::ci {

std::optional<std::string> readFile(const fs::path &path)
{
  std::ifstream stream(path, std::ios::binary);
  if(!stream)
    return std::nullopt;
  std::ostringstream buffer;
  buffer << stream.rdbuf();
  if(stream.bad())
    return std::nullopt;
  return buffer.str();
}

bool writeFile(const fs::path &path, std::string_view content)
{
  std::ofstream stream(path, std::ios::binary | std::ios::trunc);
  if(!stream)
    return false;
  stream.write(content.data(), static_cast<std::streamsize>(content.size()));
  return stream.good();
}

std::vector<std::string> splitLines(std::string_view text)
{
  std::vector<std::string> lines;
  std::string current;
  for(const char c : text)
  {
    if(c == '\n')
    {
      lines.push_back(current);
      current.clear();
      continue;
    }
    current.push_back(c);
  }
  if(!current.empty())
  {
    // 末行可能以 CR 结尾（CRLF 文件的最后一行没有 LF）。
    if(!current.empty() && current.back() == '\r')
      current.pop_back();
    lines.push_back(current);
    return lines;
  }
  // 文本以换行结尾时，上面的分支已经 push 过；去掉末尾的空串。
  if(!lines.empty() && lines.back().empty())
    lines.pop_back();
  return lines;
}

std::string_view trim(std::string_view text)
{
  std::size_t begin = 0;
  std::size_t end = text.size();
  const auto isSpace = [](char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
  };
  while(begin < end && isSpace(text[begin]))
    ++begin;
  while(end > begin && isSpace(text[end - 1]))
    --end;
  return text.substr(begin, end - begin);
}

std::string toLower(std::string_view text)
{
  std::string out;
  out.reserve(text.size());
  for(const char c : text)
  {
    if(c >= 'A' && c <= 'Z')
      out.push_back(static_cast<char>(c - 'A' + 'a'));
    else
      out.push_back(c);
  }
  return out;
}

std::string toUpper(std::string_view text)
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

bool endsWith(std::string_view text, std::string_view suffix)
{
  return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool startsWith(std::string_view text, std::string_view prefix)
{
  return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

bool isAscii(std::string_view text)
{
  for(const char c : text)
  {
    if(static_cast<unsigned char>(c) > 127)
      return false;
  }
  return true;
}

bool isValidUtf8(std::string_view text)
{
  std::size_t i = 0;
  while(i < text.size())
  {
    const auto lead = static_cast<unsigned char>(text[i]);
    if(lead < 0x80)
    {
      ++i;
      continue;
    }

    std::size_t extra = 0;
    unsigned int code = 0;
    if((lead & 0xE0) == 0xC0)
    {
      extra = 1;
      code = lead & 0x1F;
    }
    else if((lead & 0xF0) == 0xE0)
    {
      extra = 2;
      code = lead & 0x0F;
    }
    else if((lead & 0xF8) == 0xF0)
    {
      extra = 3;
      code = lead & 0x07;
    }
    else
    {
      return false;
    }

    if(i + extra >= text.size() + (extra == 0 ? 1 : 0) && i + extra > text.size() - 1)
    {
      if(i + extra >= text.size())
        return false;
    }

    for(std::size_t k = 1; k <= extra; ++k)
    {
      if(i + k >= text.size())
        return false;
      const auto next = static_cast<unsigned char>(text[i + k]);
      if((next & 0xC0) != 0x80)
        return false;
      code = (code << 6) | (next & 0x3F);
    }

    // 拒绝超长编码、代理区与超出 Unicode 范围的值。
    if((extra == 1 && code < 0x80) || (extra == 2 && code < 0x800) || (extra == 3 && code < 0x10000))
      return false;
    if(code >= 0xD800 && code <= 0xDFFF)
      return false;
    if(code > 0x10FFFF)
      return false;

    i += extra + 1;
  }
  return true;
}

std::string joinArgs(const std::vector<std::string> &args, std::size_t from)
{
  std::string out;
  for(std::size_t i = from; i < args.size(); ++i)
  {
    if(!out.empty())
      out.push_back(' ');
    out += args[i];
  }
  return out;
}

fs::path repositoryRoot()
{
  // 先看可执行文件所在目录，向上找 vcpkg.json。CI 里工具装在 build 目录下，
  // 从那里上去能命中仓库根；找不到时退回当前工作目录。
  std::error_code code;
  const fs::path exe = fs::read_symlink("/proc/self/exe", code);
  fs::path start;
  if(!code && !exe.empty())
    start = exe.parent_path();
  else
    start = fs::current_path(code);

  for(fs::path dir = start; !dir.empty(); dir = dir.parent_path())
  {
    if(fs::is_regular_file(dir / "vcpkg.json", code))
      return dir;
    if(dir == dir.root_path())
      break;
  }

  const fs::path cwd = fs::current_path(code);
  for(fs::path dir = cwd; !dir.empty(); dir = dir.parent_path())
  {
    if(fs::is_regular_file(dir / "vcpkg.json", code))
      return dir;
    if(dir == dir.root_path())
      break;
  }
  return cwd;
}

}  // namespace synergy::ci
