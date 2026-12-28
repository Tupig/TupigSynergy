/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2004 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "MSWindowsEventQueueBuffer.h"

#include "arch/win32/ArchDaemonWindows.h"
#include "base/IEventQueue.h"

//
// MSWindowsEventQueueBuffer
//

MSWindowsEventQueueBuffer::MSWindowsEventQueueBuffer(IEventQueue *events) : m_events(events)
{
  // 记住线程，后面要向它投递消息。
  m_thread = GetCurrentThreadId();

  // 为自定义事件创建消息类型。
  m_userEvent = RegisterWindowMessage(L"SYNERGY_USER_EVENT");

  // 获取守护进程退出消息的类型。
  m_daemonQuit = ArchDaemonWindows::getDaemonQuitMessage();

  // 确保这个线程有消息队列。
  MSG dummy;
  PeekMessage(&dummy, nullptr, WM_USER, WM_USER, PM_NOREMOVE);

  m_dispatcher = QAbstractEventDispatcher::instance();
  if (m_dispatcher) {
    m_dispatcher->installNativeEventFilter(this);
  }
}

MSWindowsEventQueueBuffer::~MSWindowsEventQueueBuffer()
{
  if (m_dispatcher) {
    m_dispatcher->removeNativeEventFilter(this);
  }
}

bool MSWindowsEventQueueBuffer::nativeEventFilter(const QByteArray &eventType, void *message, qintptr *)
{
  if (eventType != "windows_generic_MSG")
    return false;
  const auto &msg = *static_cast<const MSG *>(message);
  if (msg.hwnd || (msg.message != m_userEvent && (m_daemonQuit == 0 || msg.message != m_daemonQuit)))
    return false;

  // Qt 用同一个 Win32 队列处理套接字通知，也会取走私有线程消息。
  // 但没有窗口时 DispatchMessage 无法送达这些消息，先留给核心正常分发。
  m_deferredMessages.push(msg);
  return true;
}

void MSWindowsEventQueueBuffer::waitForEvent(double timeout)
{
  // 先检查有没有消息。否则，如果队列里的消息在上次调用
  // GetMessage()/PeekMessage() 前就已存在，即使队列不为空，
  // MsgWaitForMultipleObjects() 也会阻塞。
  if (!isEmpty()) {
    return;
  }

  // 转换超时时间。
  DWORD t;
  if (timeout < 0.0) {
    t = INFINITE;
  } else {
    t = (DWORD)(1000.0 * timeout);
  }

  // 等待消息。线程取消无法打断等待，不过这里运行在主线程，
  // 而我们从不取消主线程，所以没关系。
  HANDLE dummy[1];
  MsgWaitForMultipleObjects(0, dummy, FALSE, t, m_supportedMessages);
}

IEventQueueBuffer::Type MSWindowsEventQueueBuffer::getEvent(Event &event, uint32_t &dataID)
{
  using enum IEventQueueBuffer::Type;
  // 注意：QS_ALLINPUT 已替换为 m_supportedMessages。
  //
  // 先查看消息。如果消息已发送到我们的窗口，等待 QS_ALLINPUT 会返回，
  // 但 GetMessage 会自行分发该消息并阻塞。PeekMessage 也会自行分发，
  // 但不会阻塞。
  if (!m_deferredMessages.empty()) {
    m_event = m_deferredMessages.front();
    m_deferredMessages.pop();
  } else if (!PeekMessage(&m_event, nullptr, 0, 0, PM_REMOVE)) {
    return Unknown;
  }
  if (m_event.message == WM_QUIT || (m_daemonQuit != 0 && m_event.message == m_daemonQuit)) {
    event = Event(EventTypes::Quit);
    return System;
  } else if (m_event.message == m_userEvent) {
    dataID = static_cast<uint32_t>(m_event.wParam);
    return User;
  } else {
    event = Event(EventTypes::System, m_events->getSystemTarget(), &m_event);
    return System;
  }
}

bool MSWindowsEventQueueBuffer::addEvent(uint32_t dataID)
{
  return (PostThreadMessage(m_thread, m_userEvent, static_cast<WPARAM>(dataID), 0) != 0);
}

bool MSWindowsEventQueueBuffer::isEmpty() const
{
  return m_deferredMessages.empty() && HIWORD(GetQueueStatus(m_supportedMessages)) == 0;
}
