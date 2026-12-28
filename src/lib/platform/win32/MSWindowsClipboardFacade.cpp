/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2002 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "MSWindowsClipboardFacade.h"

void MSWindowsClipboardFacade::write(HANDLE win32Data, UINT win32Format)
{
  if (SetClipboardData(win32Format, win32Data) == nullptr) {
    // 放不上剪贴板就释放转换后的数据。
    // 注：集成测试里触发不了这条路径。
    GlobalFree(win32Data);
  }
}
