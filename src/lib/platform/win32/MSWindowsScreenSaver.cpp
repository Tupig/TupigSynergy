/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2002 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "MSWindowsScreenSaver.h"

#include "MSWindowsScreen.h"
#include "arch/Arch.h"
#include "base/Log.h"
#include "base/TMethodJob.h"
#include "base/mt/Thread.h"

#include <malloc.h>

#if !defined(SPI_GETSCREENSAVERRUNNING)
#define SPI_GETSCREENSAVERRUNNING 114
#endif

//
// MSWindowsScreenSaver
//

MSWindowsScreenSaver::MSWindowsScreenSaver()
{
  // 看屏保有没有启用
  SystemParametersInfo(SPI_GETSCREENSAVEACTIVE, 0, &m_wasEnabled, 0);
}

MSWindowsScreenSaver::~MSWindowsScreenSaver()
{
  unwatchProcess();
}

bool MSWindowsScreenSaver::checkStarted(UINT msg, WPARAM wParam, LPARAM lParam)
{
  // 已经启动的话，就报告它不是刚启动
  if (m_active) {
    return false;
  }

  // 屏保可能启动了。去找它、拿进程；找不到就当它没真启动。
  // 找之前先等一会儿，给屏保一点启动时间。这应该不成问题，
  // 因为只有屏保想启动时才会走到这里——也就是说系统正闲着，
  // 或者用户主动开了屏保。
  Sleep(250);

  // 设好所有屏保处理共用的参数
  m_threadID = GetCurrentThreadId();
  m_msg = msg;
  m_wParam = wParam;
  m_lParam = lParam;

  // 在 windows NT 家族上，我们等桌面切换，直到它既不是屏保桌面、
  // 也不是打不开的桌面（比如登录桌面）。因为就算屏保被禁用了，
  // windows 也会发「请求启动屏保」的消息，所以先确认屏保确实
  // 在跑，再去盯它停。
  if (!isActive()) {
    LOG_VERBOSE("can't open screen saver desktop");
    return false;
  }

  watchDesktop();
  return true;
}

void MSWindowsScreenSaver::enable()
{
  SystemParametersInfo(SPI_SETSCREENSAVEACTIVE, m_wasEnabled, 0, 0);
}

void MSWindowsScreenSaver::disable()
{
  // 注意：只关屏保本身。密码保护重新上锁的设置（ScreenSaverIsSecure）
  // 故意不动：万一这个进程崩了，把那个开关翻过去的结果就是
  // 锁屏保护被悄悄关掉。
  SystemParametersInfo(SPI_GETSCREENSAVEACTIVE, 0, &m_wasEnabled, 0);
  SystemParametersInfo(SPI_SETSCREENSAVEACTIVE, FALSE, 0, 0);
}

void MSWindowsScreenSaver::activate()
{
  // 已经活动就不再激活
  if (!isActive()) {
    // 激活
    HWND hwnd = GetForegroundWindow();
    if (hwnd != nullptr) {
      PostMessage(hwnd, WM_SYSCOMMAND, SC_SCREENSAVE, 0);
    } else {
      // 没有前台窗口。那就装作收到了这个事件。
      DefWindowProc(nullptr, WM_SYSCOMMAND, SC_SCREENSAVE, 0);
    }
  }
}

void MSWindowsScreenSaver::deactivate()
{
  bool killed = false;

  // NT 在另一个桌面上跑屏保
  HDESK desktop = OpenDesktop(L"Screen-saver", 0, FALSE, DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS);
  if (desktop != nullptr) {
    EnumDesktopWindows(desktop, &MSWindowsScreenSaver::killScreenSaverFunc, reinterpret_cast<LPARAM>(&killed));
    CloseDesktop(desktop);
  }

  // 上面没成或者压根没试的话，走 windows 95 那条路
  if (!killed) {
    // 找屏保窗口并关掉
    HWND hwnd = FindWindow(L"WindowsScreenSaverClass", nullptr);
    if (hwnd == nullptr) {
      // win2k 可能用别的类名
      hwnd = FindWindow(L"Default Screen Saver", nullptr);
    }
    if (hwnd != nullptr) {
      PostMessage(hwnd, WM_CLOSE, 0, 0);
    }
  }

  // 强制定时器重启
  SystemParametersInfo(SPI_GETSCREENSAVEACTIVE, 0, &m_wasEnabled, 0);
  SystemParametersInfo(SPI_SETSCREENSAVEACTIVE, !m_wasEnabled, 0, SPIF_SENDWININICHANGE);
  SystemParametersInfo(SPI_SETSCREENSAVEACTIVE, m_wasEnabled, 0, SPIF_SENDWININICHANGE);
}

bool MSWindowsScreenSaver::isActive() const
{
  BOOL running = FALSE;
  if (!SystemParametersInfo(SPI_GETSCREENSAVERRUNNING, 0, &running, 0)) {
    return false;
  }
  return (running != FALSE);
}

BOOL CALLBACK MSWindowsScreenSaver::killScreenSaverFunc(HWND hwnd, LPARAM arg)
{
  if (IsWindowVisible(hwnd)) {
    HINSTANCE instance = (HINSTANCE)GetWindowLongPtr(hwnd, GWLP_HINSTANCE);
    if (instance != MSWindowsScreen::getWindowInstance()) {
      PostMessage(hwnd, WM_CLOSE, 0, 0);
      *reinterpret_cast<bool *>(arg) = true;
    }
  }
  return TRUE;
}

void MSWindowsScreenSaver::watchDesktop()
{
  // 不再盯上一个进程/桌面
  unwatchProcess();

  // 在另一个线程里盯桌面
  LOG_DEBUG("watching screen saver desktop");
  m_active = true;
  m_watch = new Thread(new TMethodJob<MSWindowsScreenSaver>(this, &MSWindowsScreenSaver::watchDesktopThread));
}

void MSWindowsScreenSaver::watchProcess(HANDLE process)
{
  // 不再盯上一个进程/桌面
  unwatchProcess();

  // 在另一个线程里盯新进程
  if (process != nullptr) {
    LOG_DEBUG("watching screen saver process");
    m_process = process;
    m_active = true;
    m_watch = new Thread(new TMethodJob<MSWindowsScreenSaver>(this, &MSWindowsScreenSaver::watchProcessThread));
  }
}

void MSWindowsScreenSaver::unwatchProcess()
{
  if (m_watch != nullptr) {
    LOG_DEBUG("stopped watching screen saver process/desktop");
    m_watch->cancel();
    m_watch->wait();
    delete m_watch;
    m_watch = nullptr;
    m_active = false;
  }
  if (m_process != nullptr) {
    CloseHandle(m_process);
    m_process = nullptr;
  }
}

void MSWindowsScreenSaver::watchDesktopThread(const void *)
{
  for (;;) {
    // 等一小会儿
    Arch::sleep(0.2);

    BOOL running = FALSE;
    if (!SystemParametersInfo(SPI_GETSCREENSAVERRUNNING, 0, &running, 0)) {
      // 状态不明；就当屏保还在跑，继续等
      continue;
    }
    if (running) {
      continue;
    }

    // 发屏保停用消息
    m_active = false;
    PostThreadMessage(m_threadID, m_msg, m_wParam, m_lParam);
    return;
  }
}

void MSWindowsScreenSaver::watchProcessThread(const void *)
{
  for (;;) {
    Thread::testCancel();
    if (WaitForSingleObject(m_process, 50) == WAIT_OBJECT_0) {
      // 进程结束了
      LOG_DEBUG("screen saver died");

      // 发屏保停用消息
      m_active = false;
      PostThreadMessage(m_threadID, m_msg, m_wParam, m_lParam);
      return;
    }
  }
}
