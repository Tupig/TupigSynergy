/* SPDX-License-Identifier: MIT */

// 精简 XML 解析。
//
// 只覆盖 .ts 目录文件需要的部分：元素、属性、文本、注释、处理指令。
// 不处理 DTD 与自定义实体，遇到未知结构返回错误而不是猜测。这样调用方
// 能确定失败原因，不会因为解析含糊而误判翻译缺失。

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace synergy::xml {

struct Element
{
  std::string name;
  std::vector<std::pair<std::string, std::string>> attributes;
  std::string text;               // 直接文本，不含子元素内容
  std::vector<Element> children;

  // 取属性；不存在返回空串。
  std::string attribute(std::string_view key) const;

  // 第一个同名子元素；没有返回 nullptr。
  const Element *child(std::string_view wanted) const;

  // 所有同名子元素。
  std::vector<const Element *> childrenNamed(std::string_view wanted) const;

  // 第一个同名子元素的直接文本；没有子元素时返回空串。
  std::string childText(std::string_view wanted) const;
};

bool parse(std::string_view text, Element &root, std::string &error);

}  // namespace synergy::xml
