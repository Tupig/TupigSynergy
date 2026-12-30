/* SPDX-License-Identifier: MIT */

// 最小 JSON 读写。
//
// 只为 CI 工具服务：解析配置文件与 CVE 报告，产出 SBOM。不支持 JSON5、
// 重复键以最后一次出现为准（与 Python json 模块一致）。读写都保持插入顺序，
// 这样会签出的 SBOM 字段顺序稳定。

#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace synergy::json {

class Value
{
public:
  enum class Kind
  {
    Null,
    Bool,
    Number,
    String,
    Array,
    Object
  };

  Value() = default;

  static Value makeNull();
  static Value makeBool(bool value);
  static Value makeString(std::string value);
  static Value makeNumber(double value);
  static Value makeArray();
  static Value makeObject();

  Kind kind() const
  {
    return m_kind;
  }
  bool isNull() const
  {
    return m_kind == Kind::Null;
  }
  bool isArray() const
  {
    return m_kind == Kind::Array;
  }
  bool isObject() const
  {
    return m_kind == Kind::Object;
  }
  bool isString() const
  {
    return m_kind == Kind::String;
  }
  bool isNumber() const
  {
    return m_kind == Kind::Number;
  }
  bool isBool() const
  {
    return m_kind == Kind::Bool;
  }

  const std::string &stringValue() const
  {
    return m_string;
  }
  bool boolValue() const
  {
    return m_bool;
  }
  double numberValue() const
  {
    return m_number;
  }

  // 数组元素；非数组时返回空。
  const std::vector<Value> &items() const
  {
    return m_items;
  }
  std::vector<Value> &items()
  {
    return m_items;
  }

  // 对象成员按插入顺序保存。
  const std::vector<std::pair<std::string, Value>> &members() const
  {
    return m_members;
  }
  std::vector<std::pair<std::string, Value>> &members()
  {
    return m_members;
  }

  // 查找对象成员；不存在返回 nullptr。键名区分大小写。
  const Value *find(const std::string &key) const;
  Value *find(const std::string &key);

  // 便捷读取：取不到的成员返回空字符串 / 0 / false。
  std::string stringAt(const std::string &key) const;
  double numberAt(const std::string &key) const;
  bool boolAt(const std::string &key) const;

  void push(Value value);
  void set(std::string key, Value value);

  // 序列化。indent 为 0 时输出紧凑形式。
  std::string dump(int indent) const;

private:
  void dumpInto(std::string &out, int indent, int depth) const;

  Kind m_kind = Kind::Null;
  bool m_bool = false;
  double m_number = 0.0;
  std::string m_string;
  std::vector<Value> m_items;
  std::vector<std::pair<std::string, Value>> m_members;
};

// 解析失败时 error 给出字节偏移与原因。
bool parse(const std::string &text, Value &out, std::string &error);

// 读文件并解析。读取或解析失败时返回 false。
bool parseFile(const std::string &path, Value &out, std::string &error);

} // namespace synergy::json
