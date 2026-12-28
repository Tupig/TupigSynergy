/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2002 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include "IScreenSaver.h"

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

class Thread;

//! Microsoft Windows 屏保实现
class MSWindowsScreenSaver : public IScreenSaver
{
public:
  MSWindowsScreenSaver();
  ~MSWindowsScreenSaver() override;

  //! @name 修改器
  //@{

  //! 检查屏保是否已启动
  /*!
  检查屏保是不是真启动了。没启动返回 false，启动了返回 true。
  屏保停下时，\c msg 会带着给定参数投到当前线程的消息队列里。
  */
  bool checkStarted(UINT msg, WPARAM, LPARAM);

  //@}

  // IScreenSaver 接口实现
  void enable() override;
  void disable() override;
  void activate() override;
  void deactivate() override;
  bool isActive() const override;

private:
  class FindScreenSaverInfo
  {
  public:
    HDESK m_desktop;
    HWND m_window;
  };

  static BOOL CALLBACK killScreenSaverFunc(HWND hwnd, LPARAM lParam);

  void watchDesktop();
  void watchProcess(HANDLE process);
  void unwatchProcess();
  void watchDesktopThread(const void *);
  void watchProcessThread(const void *);

private:
  BOOL m_wasEnabled;

  HANDLE m_process = nullptr;
  Thread *m_watch = nullptr;
  DWORD m_threadID = 0;
  UINT m_msg = 0;
  WPARAM m_wParam = 0;
  LPARAM m_lParam = 0;

  // checkActive 状态。屏保正被盯着停用时为 true（所以也就说明它活动着）。
  bool m_active = false;
};
