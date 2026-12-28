/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2002 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "MSWindowsClipboardAnyTextConverter.h"

#include "base/String.h"

//
// MSWindowsClipboardAnyTextConverter
//

IClipboard::Format MSWindowsClipboardAnyTextConverter::getFormat() const
{
  return IClipboard::Format::Text;
}

HANDLE
MSWindowsClipboardAnyTextConverter::fromIClipboard(const std::string &data) const
{
  // 先转换换行符，再转换成目标编码。
  std::string text = doFromIClipboard(synergy::string::convertLinefeedsFromLf(data, "\r\n"));
  uint32_t size = (uint32_t)text.size();

  // 复制到内存句柄。
  HGLOBAL gData = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, size);
  if (gData != nullptr) {
    // 取得已分配内存的指针。
    char *dst = (char *)GlobalLock(gData);
    if (dst != nullptr) {
      memcpy(dst, text.data(), size);
      GlobalUnlock(gData);
    } else {
      GlobalFree(gData);
      gData = nullptr;
    }
  }

  return gData;
}

std::string MSWindowsClipboardAnyTextConverter::toIClipboard(HANDLE data) const
{
  // 取得 data 指针。
  const char *src = (const char *)GlobalLock(data);
  uint32_t srcSize = (uint32_t)GlobalSize(data);
  if (src == nullptr || srcSize <= 1) {
    return std::string();
  }

  // 转换文本。
  std::string text = doToIClipboard(std::string(src, srcSize));

  // 释放句柄。
  GlobalUnlock(data);

  // 共享剪贴板使用 LF 换行。
  return synergy::string::convertLinefeedsToLf(text);
}
