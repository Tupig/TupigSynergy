/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Synergy Developers
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2004 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include "MouseTypes.h"
#include "OptionTypes.h"
#include "base/mt/CondVar.h"
#include "base/mt/Mutex.h"

#include <map>
#include <string>

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

class Event;
class EventQueueTimer;
class Thread;
class IJob;
class IScreenSaver;
class IEventQueue;

//! Microsoft Windows 的桌面（desk）处理
/*!
Windows 里的 desk 和 X11 的桌面只有一丁点像。desk 是窗口的另一块虚拟
表面，但限制一大堆：一个线程同一时刻只能跟一个 desk 打交道；线程装了钩子
或者持有窗口就没法切 desk；窗口不能同时存在于多个 desk 上，等等。基本上
除了跑登录窗口和屏保，它没别的用处——而它们也正是为此存在的。Synergy
必须处理它们，主要就是因为登录窗口和屏保；不过用户也能自己建 desk，
Synergy 也该能在那些上面跑。

这个类把所有 desk 的恶心事都封起来了。用它的代码不需要懂 desk。
*/
class MSWindowsDesks
{
public:
  //! 构造函数
  /*!
  \p isPrimary 为 true 表示这个 desk 属于主屏。
  \p screensaver 指向屏保对象，只用来查屏保是否活动。
  \p updateKeys 这个任务会被接管，在需要于当前 desk 所属的线程里
  更新按键状态时调用。
  \p hookLibrary 必须是钩子库的句柄。
  */
  MSWindowsDesks(bool isPrimary, bool useHooks, const IScreenSaver *screensaver, IEventQueue *events, IJob *updateKeys);
  ~MSWindowsDesks();

  //! @name 修改器
  //@{

  //! 打开 desk 跟踪
  /*!
  打开 desk 跟踪。开启期间，本对象会检查 desk 有没有变，
  并确保钩子装到了新的 desk 上。调 \c enable 之前，
  至少要先调一次 \c setShape。
  */
  void enable();

  //! 关掉 desk 跟踪
  /*!
  关掉 desk 跟踪。\sa enable。
  */
  void disable();

  //! 通知进入某个 desk
  /*!
  光标要进来之前，先把 desk 准备好。
  */
  void enter();

  //! 通知离开某个 desk
  /*!
  光标要离开之前，先把 desk 准备好。
  */
  void leave(HKL keyLayout);

  //! 通知选项有变化
  /*!
  把所有选项重置为默认值。
  */
  void resetOptions();

  //! 通知选项有变化
  /*!
  把选项设成给定值。不认识的选项忽略掉，\c options 里没给的选项不动。
  */
  void setOptions(const OptionsList &options);

  //! 更新按键状态
  /*!
  让按键状态刷新成物理键盘的实际状态和当前的键盘映射。
  */
  void updateKeys();

  //! 告诉 desk 新的尺寸
  /*!
  告诉各个 desk 显示尺寸变了。
  */
  void setShape(int32_t x, int32_t y, int32_t width, int32_t height, int32_t xCenter, int32_t yCenter, bool isMultimon);

  //! 安装/卸载屏保钩子
  /*!
  \p install 为 true 时装上屏保钩子；开了 desk 跟踪的话，每次 desk
  变化都会重新装一遍。\p install 为 false 时卸掉屏保钩子。
  */
  void installScreensaverHooks(bool install);

  //! 开始忽略用户输入
  /*!
  开始忽略用户输入，免得把我们自己合成的输入又收回来。
  */
  void fakeInputBegin();

  //! 停止忽略用户输入
  /*!
  撤销 \c fakeInputBegin() 干的事。
  */
  void fakeInputEnd();

  //@}
  //! @name 访问器
  //@{

  //! 取光标位置
  /*!
  把光标的当前位置写到 \c x 和 \c y 里。
  */
  void getCursorPos(int32_t &x, int32_t &y) const;

  //! 模拟按键按下/松开
  /*!
  合成一次 \c button 键的按下或松开。
  */
  void fakeKeyEvent(WORD virtualKey, WORD scanCode, DWORD flags, bool isAutoRepeat) const;

  //! 模拟鼠标键按下/松开
  /*!
  合成一次鼠标 \c id 键的按下或松开。
  */
  void fakeMouseButton(ButtonID id, bool press);

  //! 模拟鼠标移动
  /*!
  把鼠标合成移动到绝对坐标 \c x,y。
  */
  void fakeMouseMove(int32_t x, int32_t y) const;

  //! 模拟鼠标移动
  /*!
  把鼠标合成移动到相对坐标 \c dx,dy。
  */
  void fakeMouseRelativeMove(int32_t dx, int32_t dy) const;

  //! 模拟鼠标滚轮
  /*!
  在 \c axis 方向上合成一次滚动量为 \c delta 的滚轮事件。
  */
  void fakeMouseWheel(int32_t xDelta, int32_t yDelta) const;

  //@}

private:
  class Desk
  {
  public:
    std::wstring m_name;
    Thread *m_thread;
    DWORD m_threadID;
    DWORD m_targetID;
    HDESK m_desk;
    HWND m_window;
    HWND m_foregroundWindow;
    bool m_lowLevel;
  };
  using Desks = std::map<std::wstring, Desk *>;

  // 初始化与关闭相关的操作
  HCURSOR createBlankCursor() const;
  void destroyCursor(HCURSOR cursor) const;
  ATOM createDeskWindowClass(bool isPrimary) const;
  void destroyClass(ATOM windowClass) const;
  HWND createWindow(ATOM windowClass, const wchar_t *name) const;
  void destroyWindow(HWND) const;

  // 消息处理函数
  void deskMouseMove(int32_t x, int32_t y) const;
  void deskMouseRelativeMove(int32_t dx, int32_t dy) const;
  void deskEnter(Desk *desk);
  void deskLeave(Desk *desk, HKL keyLayout);
  void deskThread(const void *vdesk);

  // desk 切换的检查与处理
  Desk *addDesk(const std::wstring &name, HDESK hdesk);
  void removeDesks();
  void checkDesk();
  bool isDeskAccessible(const Desk *desk) const;
  void handleCheckDesk();

  // 跟 desk 线程通信
  void waitForDesk() const;
  void sendMessage(UINT, WPARAM, LPARAM) const;

  // 绕开底层钩子发出来的错乱键盘事件
  HWND getForegroundWindow() const;

  // desk API 的包装
  HDESK openInputDesktop();
  void closeDesktop(HDESK);
  std::wstring getDesktopName(HDESK);

  // 我们的 desk 窗口过程
  static LRESULT CALLBACK primaryDeskProc(HWND, UINT, WPARAM, LPARAM);
  static LRESULT CALLBACK secondaryDeskProc(HWND, UINT, WPARAM, LPARAM);

private:
  // 本屏幕是否被当作主屏使用
  bool m_isPrimary;

  // 是否安装钩子（调试时关掉钩子往往很有用）
  bool m_useHooks;

  // 鼠标是否已进入本屏幕
  bool m_isOnScreen;

  // 我们自己的资源
  ATOM m_deskClass;
  HCURSOR m_cursor;

  // 屏幕尺寸相关
  int32_t m_x = 0;
  int32_t m_y = 9;
  int32_t m_w = 0;
  int32_t m_h = 0;
  int32_t m_xCenter = 0;
  int32_t m_yCenter = 0;

  // 系统看起来接了多个显示器时为 true
  bool m_multimon = false;

  // 用来检查桌面切换的定时器
  EventQueueTimer *m_timer = nullptr;

  // 屏保相关
  DWORD m_threadID;
  const IScreenSaver *m_screensaver;
  bool m_screensaverNotify = false;

  // 当前的 desk 及其名字
  Desk *m_activeDesk = nullptr;
  std::wstring m_activeDeskName;

  // 每个桌面一个 desk 对象，外加一个条件变量跟它通信
  Mutex m_mutex;
  CondVar<bool> m_deskReady;
  Desks m_desks;

  // 键盘相关
  IJob *m_updateKeys;
  HKL m_keyLayout;

  // 选项
  bool m_leaveForegroundOption;

  IEventQueue *m_events;
};
