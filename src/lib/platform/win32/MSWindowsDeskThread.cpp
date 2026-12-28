/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Synergy Developers
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2004 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "MSWindowsDesks.h"

#include "IScreenSaver.h"
#include "MSWindowsHook.h"
#include "MSWindowsScreen.h"
#include "ScreenException.h"
#include "arch/Arch.h"
#include "base/IEventQueue.h"
#include "base/IJob.h"
#include "base/Log.h"
#include "base/TMethodJob.h"
#include "base/mt/Lock.h"
#include "base/mt/Thread.h"
#include "common/Constants.h"
#include "win32/AppUtilWindows.h"

#include <malloc.h>

// 这些常量仅在 WINVER >= 0x0500 时定义。
#if !defined(SPI_GETMOUSESPEED)
#define SPI_GETMOUSESPEED 112
#endif
#if !defined(SPI_SETMOUSESPEED)
#define SPI_SETMOUSESPEED 113
#endif
#if !defined(SPI_GETSCREENSAVERRUNNING)
#define SPI_GETSCREENSAVERRUNNING 114
#endif

#if !defined(MOUSEEVENTF_HWHEEL)
#define MOUSEEVENTF_HWHEEL 0x1000
#endif

// X 键相关
#if !defined(WM_XBUTTONDOWN)
#define WM_XBUTTONDOWN 0x020B
#define WM_XBUTTONUP 0x020C
#define WM_XBUTTONDBLCLK 0x020D
#define WM_NCXBUTTONDOWN 0x00AB
#define WM_NCXBUTTONUP 0x00AC
#define WM_NCXBUTTONDBLCLK 0x00AD
#define MOUSEEVENTF_XDOWN 0x0080
#define MOUSEEVENTF_XUP 0x0100
#define XBUTTON1 0x0001
#define XBUTTON2 0x0002
#endif
#if !defined(VK_XBUTTON1)
#define VK_XBUTTON1 0x05
#define VK_XBUTTON2 0x06
#endif

// 未使用；未使用
#define SYNERGY_MSG_SWITCH SYNERGY_HOOK_LAST_MSG + 1
// 未使用；未使用
#define SYNERGY_MSG_ENTER SYNERGY_HOOK_LAST_MSG + 2
// 未使用；未使用
#define SYNERGY_MSG_LEAVE SYNERGY_HOOK_LAST_MSG + 3
// wParam = 标志位，HIBYTE(lParam) = 虚拟键码，LOBYTE(lParam) = 扫描码
#define SYNERGY_MSG_FAKE_KEY SYNERGY_HOOK_LAST_MSG + 4
// 标志位，XBUTTON 编号
#define SYNERGY_MSG_FAKE_BUTTON SYNERGY_HOOK_LAST_MSG + 5
// x；y
#define SYNERGY_MSG_FAKE_MOVE SYNERGY_HOOK_LAST_MSG + 6
// 横向滚动量；纵向滚动量
#define SYNERGY_MSG_FAKE_WHEEL SYNERGY_HOOK_LAST_MSG + 7
// POINT*；未使用
#define SYNERGY_MSG_CURSOR_POS SYNERGY_HOOK_LAST_MSG + 8
// IKeyState*；未使用
#define SYNERGY_MSG_SYNC_KEYS SYNERGY_HOOK_LAST_MSG + 9
// install；未使用
#define SYNERGY_MSG_SCREENSAVER SYNERGY_HOOK_LAST_MSG + 10
// dx；dy
#define SYNERGY_MSG_FAKE_REL_MOVE SYNERGY_HOOK_LAST_MSG + 11
// enable；未使用
#define SYNERGY_MSG_FAKE_INPUT SYNERGY_HOOK_LAST_MSG + 12

static void send_keyboard_input(WORD wVk, WORD wScan, DWORD dwFlags)
{
  INPUT inp;
  inp.type = INPUT_KEYBOARD;
  inp.ki.wVk = (dwFlags & KEYEVENTF_UNICODE) ? 0 : wVk; // 否则取值范围是 1..254（含端点）
  inp.ki.wScan = wScan;
  inp.ki.dwFlags = dwFlags & 0xF;
  inp.ki.time = 0;
  inp.ki.dwExtraInfo = 0;
  if (SendInput(1, &inp, sizeof(inp)) == 0) {
    static bool s_loggedBlock = false;
    if (!s_loggedBlock) {
      s_loggedBlock = true;
      LOG_WARN(
          QT_TRANSLATE_NOOP("EngineLogMessages", "SendInput blocked, input dropped (target window may run elevated)")
      );
    }
  }
}

void send_mouse_input(DWORD dwFlags, DWORD dx, DWORD dy, DWORD dwData)
{
  INPUT inp;
  inp.type = INPUT_MOUSE;
  inp.mi.dwFlags = dwFlags;
  inp.mi.dx = dx;
  inp.mi.dy = dy;
  inp.mi.mouseData = dwData;
  inp.mi.time = 0;
  inp.mi.dwExtraInfo = 0;
  if (SendInput(1, &inp, sizeof(inp)) == 0) {
    static bool s_loggedBlock = false;
    if (!s_loggedBlock) {
      s_loggedBlock = true;
      LOG_WARN(
          QT_TRANSLATE_NOOP("EngineLogMessages", "SendInput blocked, input dropped (target window may run elevated)")
      );
    }
  }
}

void MSWindowsDesks::deskMouseMove(int32_t x, int32_t y) const
{
  // 用 mouse_event() 做绝对定位时，归一化后的设备坐标
  // 只在主屏范围内取值。
  int32_t w = GetSystemMetrics(SM_CXSCREEN);
  int32_t h = GetSystemMetrics(SM_CYSCREEN);
  send_mouse_input(
      MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE, (DWORD)((65535.0f * x) / (w - 1) + 0.5f),
      (DWORD)((65535.0f * y) / (h - 1) + 0.5f), 0
  );
}

void MSWindowsDesks::deskMouseRelativeMove(int32_t dx, int32_t dy) const
{
  // 相对移动会受光标加速影响，我们不要那个。所以先关掉加速，做相对移动，
  // 再把加速恢复回去。如果用户一边用本机鼠标挪光标、一边在服务端挪鼠标，
  // 那有一点点可能落到错的位置。这等于把 Synergy 的意义搞没了，所以我们
  // 干脆假设不会发生。真发生了，下一次鼠标移动也会把位置纠正过来。
  //
  // 保存鼠标速度和加速度
  int oldSpeed[4];
  bool accelChanged =
      SystemParametersInfo(SPI_GETMOUSE, 0, oldSpeed, 0) && SystemParametersInfo(SPI_GETMOUSESPEED, 0, oldSpeed + 3, 0);

  // 用 1:1 的移动
  if (accelChanged) {
    int newSpeed[4] = {0, 0, 0, 1};
    accelChanged = SystemParametersInfo(SPI_SETMOUSE, 0, newSpeed, 0) ||
                   SystemParametersInfo(SPI_SETMOUSESPEED, 0, newSpeed + 3, 0);
  }

  // 相对于鼠标当前位置移动
  send_mouse_input(MOUSEEVENTF_MOVE, dx, dy, 0);

  // 恢复鼠标速度和加速度
  if (accelChanged) {
    SystemParametersInfo(SPI_SETMOUSE, 0, oldSpeed, 0);
    SystemParametersInfo(SPI_SETMOUSESPEED, 0, oldSpeed + 3, 0);
  }
}

/*!
 * 包一层 `ShowCursor`，反复调用直到光标可见性到达想要的状态。
 * Windows 内部维护着一个光标可见性计数器，只有越过某个阈值才真的显示或隐藏光标。
 */
void setCursorVisibility(bool visible)
{
  LOG_DEBUG("%s cursor", visible ? "showing" : "hiding");

  const int max = 10;
  int attempts = 0;
  while (attempts++ < max) {
    const auto displayCounter = ShowCursor(visible ? TRUE : FALSE);
    LOG_VERBOSE("cursor display counter: %d", displayCounter);

    if (visible) {
      if (displayCounter < 0) {
        LOG_VERBOSE("cursor still hidden, retrying, attempt: %d", attempts);
      } else {
        LOG_VERBOSE("cursor is now visible, attempts: %d", attempts);
        return;
      }
    } else {
      if (displayCounter >= 0) {
        LOG_VERBOSE("cursor still visible, retrying, attempt: %d", attempts);
      } else {
        LOG_VERBOSE("cursor is now hidden, attempts: %d", attempts);
        return;
      }
    }
  }

  LOG_ERR("unable to set cursor visibility after %d attempts", attempts);
}

void MSWindowsDesks::deskEnter(Desk *desk)
{
  if (!m_isPrimary) {
    ReleaseCapture();
  }

  setCursorVisibility(true);

  SetWindowPos(desk->m_window, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_HIDEWINDOW);

  // 恢复前台窗口
  // XXX -- 这会把窗口提到 Z 序最顶层。我们想让它待在原来的位置，
  // 这样才能正确支持 X-mouse（鼠标悬停激活），但我不知道怎么做。
  // 那个显而易见的绕法——提上去之后再用 SetWindowPos() 挪回来——
  // 不管用。
  DWORD thisThread = GetWindowThreadProcessId(desk->m_window, nullptr);
  DWORD thatThread = GetWindowThreadProcessId(desk->m_foregroundWindow, nullptr);
  AttachThreadInput(thatThread, thisThread, TRUE);
  SetForegroundWindow(desk->m_foregroundWindow);
  AttachThreadInput(thatThread, thisThread, FALSE);
  EnableWindow(desk->m_window, desk->m_lowLevel ? FALSE : TRUE);
  desk->m_foregroundWindow = nullptr;
}

void MSWindowsDesks::deskLeave(Desk *desk, HKL keyLayout)
{
  setCursorVisibility(false);

  if (m_isPrimary) {
    // 映射一个窗口，用来隐藏光标，并且使用我们指定的键盘布局，
    // 而不是最后一个活动窗口的键盘布局。
    int x, y, w, h;
    if (desk->m_lowLevel) {
      // 用底层钩子时光标根本不会动，
      // 一个 1x1 的窗口就够了。
      x = m_xCenter;
      y = m_yCenter;
      w = 1;
      h = 1;
    } else {
      // 用普通钩子时光标会先被用户挪走、再被我们挪回中心，一路上会抖。
      // 为了确保永远不弄丢它，用窗口把所有显示器都盖住。
      x = m_x;
      y = m_y;
      w = m_w;
      h = m_h;
    }
    SetWindowPos(desk->m_window, HWND_TOP, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);

    // 切换到请求的键盘布局
    ActivateKeyboardLayout(keyLayout, 0);

    // 不用底层钩子的话，还得把窗口激活，免得丢掉键盘焦点。
    // FIXME -- 看看能不能避免。能避免的话就始终停用该窗口
    // （见 SYNERGY_MSG_SWITCH 的处理）。
    if (!desk->m_lowLevel) {
      SetActiveWindow(desk->m_window);
    }

    // 用底层钩子的话，就停用前台窗口，免得它搅乱我们的键盘事件。
    // 比方说控制台程序，不管 Shift 键什么状态，它都会把字符报成
    // 未按 Shift 的样子。有意思的是我们确实能看到 Shift 键按下又抬起。
    //
    // 注意：要激活窗口必须先启用它，而在 deskEnter 里又得停用它。
    else {
      desk->m_foregroundWindow = getForegroundWindow();
      if (desk->m_foregroundWindow != nullptr) {
        EnableWindow(desk->m_window, TRUE);
        SetActiveWindow(desk->m_window);
        DWORD thisThread = GetWindowThreadProcessId(desk->m_window, nullptr);
        DWORD thatThread = GetWindowThreadProcessId(desk->m_foregroundWindow, nullptr);

        AttachThreadInput(thatThread, thisThread, TRUE);
        SetForegroundWindow(desk->m_window);
        AttachThreadInput(thatThread, thisThread, FALSE);
      }
    }
  } else {
    // 把隐藏用的窗口挪到光标中心下面，提到最前，再显示出来
    SetWindowPos(desk->m_window, HWND_TOP, m_xCenter, m_yCenter, 1, 1, SWP_NOACTIVATE | SWP_SHOWWINDOW);

    // 盯着鼠标动作。只要看到有动作，就把隐藏用的窗口藏起来，
    // 这样用户想用物理接的鼠标时还能用。我们本不想捕获鼠标，
    // 但鼠标离开窗口时系统不通知我们。
    SetCapture(desk->m_window);

    // Windows 藏光标要花点时间，所以先等几毫秒，确保光标藏好了再挪到中心。
    // 这似乎不影响切换的流畅度。不这么等的话，光标会在屏幕中央闪一下，很烦。
    // 更优雅但也更复杂的做法是用定时事件。
    // 30 毫秒够用了，也不会让切换显得卡顿；数字再小点更好，但 10 毫秒明显
    // 不够，还是能看到闪烁。这本质上是个平衡，而且不太由我们控制，
    // 毕竟 Windows 的行为没法预测……
    // 也许还有个思路：反复检查光标可见性，直到它藏起来为止。
    LOG_VERBOSE("centering cursor on leave: %+d,%+d", m_xCenter, m_yCenter);
    ARCH->sleep(0.03);
    deskMouseMove(m_xCenter, m_yCenter);
  }
}

void MSWindowsDesks::deskThread(const void *vdesk)
{
  MSG msg;

  // 本线程使用指定的桌面
  Desk *desk = const_cast<Desk *>(static_cast<const Desk *>(vdesk));
  desk->m_threadID = GetCurrentThreadId();
  desk->m_window = nullptr;
  desk->m_foregroundWindow = nullptr;
  if (desk->m_desk != nullptr && SetThreadDesktop(desk->m_desk) != 0) {
    // 建一个消息队列
    PeekMessage(&msg, nullptr, 0, 0, PM_NOREMOVE);

    // 建一个窗口。这个窗口用来隐藏光标。
    try {
      desk->m_window = createWindow(m_deskClass, kDeskClassNameW);
      LOG_DEBUG("desk %ls window is 0x%08x", desk->m_name.c_str(), desk->m_window);
    } catch (...) {
      // 不管
      LOG_DEBUG("can't create desk window for %ls", desk->m_name.c_str());
    }
  }

  // 告诉主线程我们准备好了
  {
    Lock lock(&m_mutex);
    m_deskReady = true;
    m_deskReady.broadcast();
  }

  while (GetMessage(&msg, nullptr, 0, 0)) {
    switch (msg.message) {
    default:
      TranslateMessage(&msg);
      DispatchMessage(&msg);
      continue;

    case SYNERGY_MSG_SWITCH:
      if (m_useHooks) {
        MSWindowsHook::uninstall();
        if (m_screensaverNotify) {
          MSWindowsHook::uninstallScreenSaver();
          MSWindowsHook::installScreenSaver();
        }
        switch (MSWindowsHook::install()) {
        case kHOOK_FAILED:
          // 在这个桌面上我们干不了活
          desk->m_lowLevel = false;
          break;

        case kHOOK_OKAY:
          desk->m_lowLevel = false;
          break;

        case kHOOK_OKAY_LL:
          desk->m_lowLevel = true;
          break;
        }

        // 主屏上用了底层钩子的窗口，永远不该被激活。
        if (desk->m_window)
          EnableWindow(desk->m_window, desk->m_lowLevel ? FALSE : TRUE);
      }
      break;

    case SYNERGY_MSG_ENTER:
      m_isOnScreen = true;
      deskEnter(desk);
      break;

    case SYNERGY_MSG_LEAVE:
      m_isOnScreen = false;
      m_keyLayout = (HKL)msg.wParam;
      deskLeave(desk, m_keyLayout);
      break;

    case SYNERGY_MSG_FAKE_KEY:
      // 注意，这里要的是高/低字（HI/LOWORD），不是高/低字节（HI/LOBYTE）
      send_keyboard_input(HIWORD(msg.lParam), LOWORD(msg.lParam), (DWORD)msg.wParam);
      break;

    case SYNERGY_MSG_FAKE_BUTTON:
      if (msg.wParam != 0) {
        send_mouse_input((DWORD)msg.wParam, 0, 0, (DWORD)msg.lParam);
      }
      break;

    case SYNERGY_MSG_FAKE_MOVE:
      deskMouseMove(static_cast<int32_t>(msg.wParam), static_cast<int32_t>(msg.lParam));
      break;

    case SYNERGY_MSG_FAKE_REL_MOVE:
      deskMouseRelativeMove(static_cast<int32_t>(msg.wParam), static_cast<int32_t>(msg.lParam));
      break;

    case SYNERGY_MSG_FAKE_WHEEL:
      // XXX -- 补上横轴滚动支持
      if (msg.lParam != 0) {
        send_mouse_input(MOUSEEVENTF_WHEEL, 0, 0, (DWORD)msg.lParam);
      }
      if (msg.wParam != 0) {
        send_mouse_input(MOUSEEVENTF_HWHEEL, 0, 0, (DWORD)msg.wParam);
      }
      break;

    case SYNERGY_MSG_CURSOR_POS: {
      POINT *pos = reinterpret_cast<POINT *>(msg.wParam);
      if (!GetCursorPos(pos)) {
        pos->x = m_xCenter;
        pos->y = m_yCenter;
      }
      break;
    }

    case SYNERGY_MSG_SYNC_KEYS:
      m_updateKeys->run();
      break;

    case SYNERGY_MSG_SCREENSAVER:
      if (m_useHooks) {
        if (msg.wParam != 0) {
          MSWindowsHook::installScreenSaver();
        } else {
          MSWindowsHook::uninstallScreenSaver();
        }
      }
      break;

    case SYNERGY_MSG_FAKE_INPUT:
      send_keyboard_input(
          SYNERGY_HOOK_FAKE_INPUT_VIRTUAL_KEY, SYNERGY_HOOK_FAKE_INPUT_SCANCODE, msg.wParam ? 0 : KEYEVENTF_KEYUP
      );
      break;
    }

    // 通知消息已处理完
    Lock lock(&m_mutex);
    m_deskReady = true;
    m_deskReady.broadcast();
  }

  // 收尾清理
  deskEnter(desk);
  if (desk->m_window != nullptr) {
    DestroyWindow(desk->m_window);
  }
  if (desk->m_desk != nullptr) {
    closeDesktop(desk->m_desk);
  }
}
