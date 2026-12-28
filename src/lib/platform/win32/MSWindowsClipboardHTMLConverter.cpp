/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2004 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "MSWindowsClipboardHTMLConverter.h"

#include <base/String.h>

//
// MSWindowsClipboardHTMLConverter
//

MSWindowsClipboardHTMLConverter::MSWindowsClipboardHTMLConverter()
{
  m_format = RegisterClipboardFormat(L"HTML Format");
}

IClipboard::Format MSWindowsClipboardHTMLConverter::getFormat() const
{
  return IClipboard::Format::HTML;
}

UINT MSWindowsClipboardHTMLConverter::getWin32Format() const
{
  return m_format;
}

std::string MSWindowsClipboardHTMLConverter::doFromIClipboard(const std::string &data) const
{
  // 准备 CF_HTML 格式的前缀和后缀。
  std::string prefix(
      "Version:0.9\r\nStartHTML:0000000105\r\n"
      "EndHTML:ZZZZZZZZZZ\r\n"
      "StartFragment:XXXXXXXXXX\r\nEndFragment:YYYYYYYYYY\r\n"
      "<!DOCTYPE><HTML><BODY><!--StartFragment-->"
  );
  std::string suffix("<!--EndFragment--></BODY></HTML>\r\n");

  // 取表头的字节偏移。
  uint32_t StartFragment = (uint32_t)prefix.size();
  uint32_t EndFragment = StartFragment + (uint32_t)data.size();
  // 按前缀的设计，StartHTML 是固定值。
  uint32_t EndHTML = EndFragment + (uint32_t)suffix.size();

  prefix.replace(prefix.find("XXXXXXXXXX"), 10, synergy::string::sprintf("%010u", StartFragment));
  prefix.replace(prefix.find("YYYYYYYYYY"), 10, synergy::string::sprintf("%010u", EndFragment));
  prefix.replace(prefix.find("ZZZZZZZZZZ"), 10, synergy::string::sprintf("%010u", EndHTML));

  // 拼接。
  prefix += data;
  prefix += suffix;
  return prefix;
}

std::string MSWindowsClipboardHTMLConverter::doToIClipboard(const std::string &data) const
{
  // 取片段起止参数。
  std::string startArg = findArg(data, "StartFragment");
  std::string endArg = findArg(data, "EndFragment");
  if (startArg.empty() || endArg.empty()) {
    return std::string();
  }

  // 把参数转成整数。
  int32_t start = (int32_t)atoi(startArg.c_str());
  int32_t end = (int32_t)atoi(endArg.c_str());
  if (start <= 0 || end <= 0 || start >= end) {
    return std::string();
  }

  // 取出片段。
  return data.substr(start, end - start);
}

std::string MSWindowsClipboardHTMLConverter::findArg(const std::string &data, const std::string &name) const
{
  std::string::size_type i = data.find(name);
  if (i == std::string::npos) {
    return std::string();
  }

  i = data.find_first_of(":\r\n", i);
  if (i == std::string::npos || data[i] != ':') {
    return std::string();
  }
  i = data.find_first_of("0123456789\r\n", i + 1);
  if (i == std::string::npos || data[i] == '\r' || data[i] == '\n') {
    return std::string();
  }

  std::string::size_type j = data.find_first_not_of("0123456789", i);
  if (j == std::string::npos) {
    j = data.size();
  }
  return data.substr(i, j - i);
}
