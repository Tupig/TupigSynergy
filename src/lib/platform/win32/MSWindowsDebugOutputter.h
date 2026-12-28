/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2012 Nick Bolton
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include "base/ILogOutputter.h"

//! 把日志写到调试器。
/*!
这个输出器把输出交给调试器。在 Visual Studio 里可以在「输出」窗口看到。
*/
class MSWindowsDebugOutputter : public ILogOutputter
{
public:
  MSWindowsDebugOutputter() = default;
  ~MSWindowsDebugOutputter() override = default;

  // ILogOutputter overrides
  void open(const QString &title) override;
  void close() override;
  bool write(LogLevel::Level level, const QString &message) override;
  void flush();
};
