/* SPDX-License-Identifier: MIT */

#include "Xml.h"

#include <cctype>

namespace synergy::xml {

namespace {

std::string decodeEntities(std::string_view text)
{
  std::string out;
  out.reserve(text.size());
  for(std::size_t i = 0; i < text.size(); ++i)
  {
    if(text[i] != '&')
    {
      out.push_back(text[i]);
      continue;
    }
    const std::size_t end = text.find(';', i);
    if(end == std::string_view::npos)
    {
      out.push_back(text[i]);
      continue;
    }
    const std::string_view entity = text.substr(i + 1, end - i - 1);
    if(entity == "lt")
      out.push_back('<');
    else if(entity == "gt")
      out.push_back('>');
    else if(entity == "amp")
      out.push_back('&');
    else if(entity == "quot")
      out.push_back('"');
    else if(entity == "apos")
      out.push_back('\'');
    else if(!entity.empty() && entity.front() == '#')
    {
      unsigned int code = 0;
      if(entity.size() > 1 && (entity[1] == 'x' || entity[1] == 'X'))
      {
        for(std::size_t k = 2; k < entity.size(); ++k)
        {
          const char c = entity[k];
          code <<= 4;
          if(c >= '0' && c <= '9')
            code |= static_cast<unsigned int>(c - '0');
          else if(c >= 'a' && c <= 'f')
            code |= static_cast<unsigned int>(c - 'a' + 10);
          else if(c >= 'A' && c <= 'F')
            code |= static_cast<unsigned int>(c - 'A' + 10);
          else
            code = 0;
        }
      }
      else
      {
        for(std::size_t k = 1; k < entity.size(); ++k)
        {
          if(entity[k] < '0' || entity[k] > '9')
          {
            code = 0;
            break;
          }
          code = code * 10 + static_cast<unsigned int>(entity[k] - '0');
        }
      }
      if(code < 0x80)
        out.push_back(static_cast<char>(code));
      else if(code < 0x800)
      {
        out.push_back(static_cast<char>(0xC0 | (code >> 6)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
      }
      else if(code < 0x10000)
      {
        out.push_back(static_cast<char>(0xE0 | (code >> 12)));
        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
      }
      else
      {
        out.push_back(static_cast<char>(0xF0 | (code >> 18)));
        out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
      }
    }
    else
    {
      // 未知实体原样保留，避免把内容悄悄吃掉。
      out.append(text.substr(i, end - i + 1));
    }
    i = end;
  }
  return out;
}

class Parser
{
public:
  Parser(std::string_view text, std::string &error) : m_text(text), m_error(error) { }

  bool run(Element &root)
  {
    skipProlog();
    if(!parseElement(root))
      return false;
    skipWhitespace();
    // 根之后的注释与其他声明忽略。
    while(m_pos < m_text.size())
    {
      if(m_text.compare(m_pos, 4, "<!--") == 0)
      {
        if(!skipComment())
          return false;
        skipWhitespace();
        continue;
      }
      if(m_text[m_pos] == '<' && m_pos + 1 < m_text.size() && m_text[m_pos + 1] == '?')
      {
        if(!skipProcessingInstruction())
          return false;
        skipWhitespace();
        continue;
      }
      if(std::isspace(static_cast<unsigned char>(m_text[m_pos])) != 0)
      {
        ++m_pos;
        continue;
      }
      return fail("trailing data after root element");
    }
    return true;
  }

private:
  bool fail(const char *reason)
  {
    m_error = std::string(reason) + " at byte " + std::to_string(m_pos);
    return false;
  }

  void skipWhitespace()
  {
    while(m_pos < m_text.size() && std::isspace(static_cast<unsigned char>(m_text[m_pos])) != 0)
      ++m_pos;
  }

  bool skipComment()
  {
    const std::size_t end = m_text.find("-->", m_pos + 4);
    if(end == std::string_view::npos)
      return fail("unterminated comment");
    m_pos = end + 3;
    return true;
  }

  bool skipProcessingInstruction()
  {
    const std::size_t end = m_text.find("?>", m_pos + 2);
    if(end == std::string_view::npos)
      return fail("unterminated processing instruction");
    m_pos = end + 2;
    return true;
  }

  bool skipDoctype()
  {
    // <!DOCTYPE ...> 可能带内部子集，这里按方括号配对跳过。
    int bracket = 0;
    while(m_pos < m_text.size())
    {
      const char c = m_text[m_pos++];
      if(c == '[')
        ++bracket;
      else if(c == ']')
        --bracket;
      else if(c == '>' && bracket <= 0)
        return true;
    }
    return fail("unterminated doctype");
  }

  void skipProlog()
  {
    while(m_pos < m_text.size())
    {
      skipWhitespace();
      if(m_pos >= m_text.size())
        return;
      if(m_text.compare(m_pos, 2, "<?") == 0)
      {
        if(!skipProcessingInstruction())
          return;
        continue;
      }
      if(m_text.compare(m_pos, 4, "<!--") == 0)
      {
        if(!skipComment())
          return;
        continue;
      }
      if(m_text.compare(m_pos, 9, "<!DOCTYPE") == 0)
      {
        if(!skipDoctype())
          return;
        continue;
      }
      return;
    }
  }

  bool parseName(std::string &out)
  {
    out.clear();
    while(m_pos < m_text.size())
    {
      const char c = m_text[m_pos];
      const bool ok = std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '-' || c == ':' ||
                      c == '.';
      if(!ok)
        break;
      out.push_back(c);
      ++m_pos;
    }
    return !out.empty();
  }

  bool parseElement(Element &out)
  {
    if(m_depth >= 200)
      return fail("nesting too deep");
    if(m_pos >= m_text.size() || m_text[m_pos] != '<')
      return fail("expected element");
    ++m_pos;
    if(!parseName(out.name))
      return fail("expected element name");

    // 属性
    while(true)
    {
      skipWhitespace();
      if(m_pos >= m_text.size())
        return fail("unterminated start tag");
      if(m_text.compare(m_pos, 2, "/>") == 0)
      {
        m_pos += 2;
        return true;
      }
      if(m_text[m_pos] == '>')
      {
        ++m_pos;
        break;
      }
      std::string key;
      if(!parseName(key))
        return fail("expected attribute name");
      skipWhitespace();
      if(m_pos >= m_text.size() || m_text[m_pos] != '=')
        return fail("expected = after attribute name");
      ++m_pos;
      skipWhitespace();
      if(m_pos >= m_text.size() || (m_text[m_pos] != '"' && m_text[m_pos] != '\''))
        return fail("expected quoted attribute value");
      const char quote = m_text[m_pos++];
      const std::size_t end = m_text.find(quote, m_pos);
      if(end == std::string_view::npos)
        return fail("unterminated attribute value");
      out.attributes.emplace_back(key, decodeEntities(m_text.substr(m_pos, end - m_pos)));
      m_pos = end + 1;
    }

    // 内容
    ++m_depth;
    std::string text;
    while(m_pos < m_text.size())
    {
      if(m_text[m_pos] == '<')
      {
        if(m_text.compare(m_pos, 4, "<!--") == 0)
        {
          // 注释不进入文本，但前后文本要拼接。
          out.text += decodeEntities(text);
          text.clear();
          if(!skipComment())
            return false;
          continue;
        }
        if(m_text.compare(m_pos, 9, "<![CDATA[") == 0)
        {
          const std::size_t end = m_text.find("]]>", m_pos + 9);
          if(end == std::string_view::npos)
            return fail("unterminated CDATA");
          text.append(m_text.substr(m_pos + 9, end - m_pos - 9));
          m_pos = end + 3;
          continue;
        }
        if(m_text.compare(m_pos, 2, "</") == 0)
        {
          out.text += decodeEntities(text);
          m_pos += 2;
          std::string closing;
          if(!parseName(closing))
            return fail("expected closing tag name");
          skipWhitespace();
          if(m_pos >= m_text.size() || m_text[m_pos] != '>')
            return fail("expected > in closing tag");
          ++m_pos;
          --m_depth;
          if(closing != out.name)
            return fail("mismatched closing tag");
          return true;
        }
        // 子元素：先把累积文本落盘，再递归。
        out.text += decodeEntities(text);
        text.clear();
        Element child;
        if(!parseElement(child))
          return false;
        out.children.push_back(std::move(child));
        continue;
      }
      text.push_back(m_text[m_pos++]);
    }
    return fail("unterminated element");
  }

  std::string_view m_text;
  std::string &m_error;
  std::size_t m_pos = 0;
  int m_depth = 0;
};

}  // namespace

std::string Element::attribute(std::string_view key) const
{
  for(const auto &item : attributes)
  {
    if(item.first == key)
      return item.second;
  }
  return {};
}

const Element *Element::child(std::string_view wanted) const
{
  for(const auto &item : children)
  {
    if(item.name == wanted)
      return &item;
  }
  return nullptr;
}

std::vector<const Element *> Element::childrenNamed(std::string_view wanted) const
{
  std::vector<const Element *> out;
  for(const auto &item : children)
  {
    if(item.name == wanted)
      out.push_back(&item);
  }
  return out;
}

std::string Element::childText(std::string_view wanted) const
{
  const Element *found = child(wanted);
  if(!found)
    return {};
  return found->text;
}

bool parse(std::string_view text, Element &root, std::string &error)
{
  Parser parser(text, error);
  return parser.run(root);
}

}  // namespace synergy::xml
