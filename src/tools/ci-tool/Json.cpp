/* SPDX-License-Identifier: MIT */

#include "Json.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace synergy::json {

namespace {

constexpr int kMaxDepth = 200;

class Parser
{
public:
  Parser(const std::string &text, std::string &error) : m_text(text), m_error(error) { }

  bool run(Value &out)
  {
    skipWhitespace();
    if(!parseValue(out))
      return false;
    skipWhitespace();
    if(m_pos != m_text.size())
      return fail("trailing data");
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
    while(m_pos < m_text.size())
    {
      const char c = m_text[m_pos];
      if(c == ' ' || c == '\t' || c == '\n' || c == '\r')
        ++m_pos;
      else
        break;
    }
  }

  bool literal(const char *word)
  {
    const std::string text(word);
    if(m_text.compare(m_pos, text.size(), text) != 0)
      return fail("invalid literal");
    m_pos += text.size();
    return true;
  }

  bool parseValue(Value &out)
  {
    if(m_depth >= kMaxDepth)
      return fail("nesting too deep");
    if(m_pos >= m_text.size())
      return fail("unexpected end");
    const char c = m_text[m_pos];
    switch(c)
    {
    case '{':
      return parseObject(out);
    case '[':
      return parseArray(out);
    case '"':
    {
      std::string text;
      if(!parseString(text))
        return false;
      out = Value::makeString(std::move(text));
      return true;
    }
    case 't':
      if(!literal("true"))
        return false;
      out = Value::makeBool(true);
      return true;
    case 'f':
      if(!literal("false"))
        return false;
      out = Value::makeBool(false);
      return true;
    case 'n':
      if(!literal("null"))
        return false;
      out = Value::makeNull();
      return true;
    default:
      return parseNumber(out);
    }
  }

  bool parseNumber(Value &out)
  {
    const std::size_t start = m_pos;
    if(m_pos < m_text.size() && (m_text[m_pos] == '-' || m_text[m_pos] == '+'))
      ++m_pos;
    bool digits = false;
    while(m_pos < m_text.size() && std::isdigit(static_cast<unsigned char>(m_text[m_pos])))
    {
      ++m_pos;
      digits = true;
    }
    if(m_pos < m_text.size() && m_text[m_pos] == '.')
    {
      ++m_pos;
      while(m_pos < m_text.size() && std::isdigit(static_cast<unsigned char>(m_text[m_pos])))
      {
        ++m_pos;
        digits = true;
      }
    }
    if(!digits)
      return fail("invalid value");
    if(m_pos < m_text.size() && (m_text[m_pos] == 'e' || m_text[m_pos] == 'E'))
    {
      ++m_pos;
      if(m_pos < m_text.size() && (m_text[m_pos] == '-' || m_text[m_pos] == '+'))
        ++m_pos;
      while(m_pos < m_text.size() && std::isdigit(static_cast<unsigned char>(m_text[m_pos])))
        ++m_pos;
    }
    out = Value::makeNumber(std::stod(m_text.substr(start, m_pos - start)));
    return true;
  }

  static void appendUtf8(std::string &out, unsigned int code)
  {
    if(code < 0x80)
    {
      out.push_back(static_cast<char>(code));
    }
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

  bool parseHex4(unsigned int &out)
  {
    if(m_pos + 4 > m_text.size())
      return fail("truncated escape");
    out = 0;
    for(int i = 0; i < 4; ++i)
    {
      const char c = m_text[m_pos++];
      out <<= 4;
      if(c >= '0' && c <= '9')
        out |= static_cast<unsigned int>(c - '0');
      else if(c >= 'a' && c <= 'f')
        out |= static_cast<unsigned int>(c - 'a' + 10);
      else if(c >= 'A' && c <= 'F')
        out |= static_cast<unsigned int>(c - 'A' + 10);
      else
        return fail("invalid escape");
    }
    return true;
  }

  bool parseString(std::string &out)
  {
    if(m_pos >= m_text.size() || m_text[m_pos] != '"')
      return fail("expected string");
    ++m_pos;
    out.clear();
    while(true)
    {
      if(m_pos >= m_text.size())
        return fail("unterminated string");
      const char c = m_text[m_pos++];
      if(c == '"')
        return true;
      if(c != '\\')
      {
        out.push_back(c);
        continue;
      }
      if(m_pos >= m_text.size())
        return fail("unterminated escape");
      const char escape = m_text[m_pos++];
      switch(escape)
      {
      case '"':
        out.push_back('"');
        break;
      case '\\':
        out.push_back('\\');
        break;
      case '/':
        out.push_back('/');
        break;
      case 'b':
        out.push_back('\b');
        break;
      case 'f':
        out.push_back('\f');
        break;
      case 'n':
        out.push_back('\n');
        break;
      case 'r':
        out.push_back('\r');
        break;
      case 't':
        out.push_back('\t');
        break;
      case 'u':
      {
        unsigned int code = 0;
        if(!parseHex4(code))
          return false;
        // 代理对
        if(code >= 0xD800 && code <= 0xDBFF && m_pos + 6 <= m_text.size() && m_text[m_pos] == '\\' &&
           m_text[m_pos + 1] == 'u')
        {
          m_pos += 2;
          unsigned int low = 0;
          if(!parseHex4(low))
            return false;
          if(low >= 0xDC00 && low <= 0xDFFF)
            code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
        }
        appendUtf8(out, code);
        break;
      }
      default:
        return fail("invalid escape");
      }
    }
  }

  bool parseArray(Value &out)
  {
    ++m_pos;  // [
    ++m_depth;
    out = Value::makeArray();
    skipWhitespace();
    if(m_pos < m_text.size() && m_text[m_pos] == ']')
    {
      ++m_pos;
      --m_depth;
      return true;
    }
    while(true)
    {
      Value item;
      skipWhitespace();
      if(!parseValue(item))
        return false;
      out.push(std::move(item));
      skipWhitespace();
      if(m_pos >= m_text.size())
        return fail("unterminated array");
      if(m_text[m_pos] == ',')
      {
        ++m_pos;
        continue;
      }
      if(m_text[m_pos] == ']')
      {
        ++m_pos;
        --m_depth;
        return true;
      }
      return fail("expected , or ]");
    }
  }

  bool parseObject(Value &out)
  {
    ++m_pos;  // {
    ++m_depth;
    out = Value::makeObject();
    skipWhitespace();
    if(m_pos < m_text.size() && m_text[m_pos] == '}')
    {
      ++m_pos;
      --m_depth;
      return true;
    }
    while(true)
    {
      skipWhitespace();
      std::string key;
      if(!parseString(key))
        return false;
      skipWhitespace();
      if(m_pos >= m_text.size() || m_text[m_pos] != ':')
        return fail("expected :");
      ++m_pos;
      skipWhitespace();
      Value value;
      if(!parseValue(value))
        return false;
      out.set(std::move(key), std::move(value));
      skipWhitespace();
      if(m_pos >= m_text.size())
        return fail("unterminated object");
      if(m_text[m_pos] == ',')
      {
        ++m_pos;
        continue;
      }
      if(m_text[m_pos] == '}')
      {
        ++m_pos;
        --m_depth;
        return true;
      }
      return fail("expected , or }");
    }
  }

  const std::string &m_text;
  std::string &m_error;
  std::size_t m_pos = 0;
  int m_depth = 0;
};

void escapeInto(std::string &out, const std::string &text)
{
  out.push_back('"');
  for(const char c : text)
  {
    switch(c)
    {
    case '"':
      out += "\\\"";
      break;
    case '\\':
      out += "\\\\";
      break;
    case '\n':
      out += "\\n";
      break;
    case '\r':
      out += "\\r";
      break;
    case '\t':
      out += "\\t";
      break;
    case '\b':
      out += "\\b";
      break;
    case '\f':
      out += "\\f";
      break;
    default:
      if(static_cast<unsigned char>(c) < 0x20)
      {
        char buffer[8];
        std::snprintf(buffer, sizeof(buffer), "\\u%04x", static_cast<unsigned char>(c));
        out += buffer;
      }
      else
      {
        out.push_back(c);
      }
    }
  }
  out.push_back('"');
}

void numberInto(std::string &out, double value)
{
  // 整数按整数输出，避免 SBOM 里出现 1.0 这种形态。
  if(std::isfinite(value) && value == std::floor(value) && std::fabs(value) < 1e15)
  {
    out += std::to_string(static_cast<long long>(value));
    return;
  }
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "%.17g", value);
  out += buffer;
}

}  // namespace

Value Value::makeNull()
{
  return Value();
}

Value Value::makeBool(bool value)
{
  Value out;
  out.m_kind = Kind::Bool;
  out.m_bool = value;
  return out;
}

Value Value::makeString(std::string value)
{
  Value out;
  out.m_kind = Kind::String;
  out.m_string = std::move(value);
  return out;
}

Value Value::makeNumber(double value)
{
  Value out;
  out.m_kind = Kind::Number;
  out.m_number = value;
  return out;
}

Value Value::makeArray()
{
  Value out;
  out.m_kind = Kind::Array;
  return out;
}

Value Value::makeObject()
{
  Value out;
  out.m_kind = Kind::Object;
  return out;
}

const Value *Value::find(const std::string &key) const
{
  if(m_kind != Kind::Object)
    return nullptr;
  for(const auto &member : m_members)
  {
    if(member.first == key)
      return &member.second;
  }
  return nullptr;
}

Value *Value::find(const std::string &key)
{
  return const_cast<Value *>(static_cast<const Value *>(this)->find(key));
}

std::string Value::stringAt(const std::string &key) const
{
  const Value *member = find(key);
  if(!member || !member->isString())
    return {};
  return member->stringValue();
}

double Value::numberAt(const std::string &key) const
{
  const Value *member = find(key);
  if(!member || !member->isNumber())
    return 0.0;
  return member->numberValue();
}

bool Value::boolAt(const std::string &key) const
{
  const Value *member = find(key);
  if(!member || !member->isBool())
    return false;
  return member->boolValue();
}

void Value::push(Value value)
{
  if(m_kind != Kind::Array)
    return;
  m_items.push_back(std::move(value));
}

void Value::set(std::string key, Value value)
{
  if(m_kind != Kind::Object)
    return;
  for(auto &member : m_members)
  {
    if(member.first == key)
    {
      member.second = std::move(value);
      return;
    }
  }
  m_members.emplace_back(std::move(key), std::move(value));
}

std::string Value::dump(int indent) const
{
  std::string out;
  dumpInto(out, indent, 0);
  return out;
}

void Value::dumpInto(std::string &out, int indent, int depth) const
{
  const bool pretty = indent > 0;
  const auto newline = [&](int level) {
    if(!pretty)
      return;
    out.push_back('\n');
    out.append(static_cast<std::size_t>(indent * level), ' ');
  };

  switch(m_kind)
  {
  case Kind::Null:
    out += "null";
    break;
  case Kind::Bool:
    out += m_bool ? "true" : "false";
    break;
  case Kind::Number:
    numberInto(out, m_number);
    break;
  case Kind::String:
    escapeInto(out, m_string);
    break;
  case Kind::Array:
    if(m_items.empty())
    {
      out += "[]";
      break;
    }
    out.push_back('[');
    for(std::size_t i = 0; i < m_items.size(); ++i)
    {
      if(i)
        out.push_back(',');
      newline(depth + 1);
      m_items[i].dumpInto(out, indent, depth + 1);
    }
    newline(depth);
    out.push_back(']');
    break;
  case Kind::Object:
    if(m_members.empty())
    {
      out += "{}";
      break;
    }
    out.push_back('{');
    for(std::size_t i = 0; i < m_members.size(); ++i)
    {
      if(i)
        out.push_back(',');
      newline(depth + 1);
      escapeInto(out, m_members[i].first);
      out.push_back(':');
      if(pretty)
        out.push_back(' ');
      m_members[i].second.dumpInto(out, indent, depth + 1);
    }
    newline(depth);
    out.push_back('}');
    break;
  }
}

bool parse(const std::string &text, Value &out, std::string &error)
{
  Parser parser(text, error);
  return parser.run(out);
}

bool parseFile(const std::string &path, Value &out, std::string &error)
{
  std::ifstream stream(path, std::ios::binary);
  if(!stream)
  {
    error = "cannot open " + path;
    return false;
  }
  std::ostringstream buffer;
  buffer << stream.rdbuf();
  return parse(buffer.str(), out, error);
}

}  // namespace synergy::json
