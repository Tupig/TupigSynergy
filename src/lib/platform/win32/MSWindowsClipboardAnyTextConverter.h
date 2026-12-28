/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2002 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include "MSWindowsClipboard.h"

//! 在某种文本编码之间来回转换。
class MSWindowsClipboardAnyTextConverter : public IMSWindowsClipboardConverter
{
public:
  MSWindowsClipboardAnyTextConverter() = default;
  ~MSWindowsClipboardAnyTextConverter() override = default;

  // IMSWindowsClipboardConverter overrides
  IClipboard::Format getFormat() const override;
  UINT getWin32Format() const override = 0;
  HANDLE fromIClipboard(const std::string &) const override;
  std::string toIClipboard(HANDLE) const override;

protected:
  //! 从 IClipboard 格式转换过来。
  /*!
  这里只做 UTF-8 转换。内存句柄分配和换行符转换由本类负责。
  doFromIClipboard() 返回的字符串必须带上 nul 终止符（不含 std::string
  自身的 nul 终止符）。
  */
  virtual std::string doFromIClipboard(const std::string &) const = 0;

  //! 转换成 IClipboard 格式。
  /*!
  这里只做 UTF-8 转换。内存句柄分配和换行符转换由本类负责。
  */
  virtual std::string doToIClipboard(const std::string &) const = 0;
};
