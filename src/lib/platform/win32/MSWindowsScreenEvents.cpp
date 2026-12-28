/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 - 2026 Synergy Developers
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2002 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "MSWindowsScreen.h"

#include "App.h"
#include "ClientApp.h"
#include "Clipboard.h"
#include "KeyMap.h"
#include "MSWindowsClipboard.h"
#include "MSWindowsDesks.h"
#include "MSWindowsDropTarget.h"
#include "MSWindowsEventQueueBuffer.h"
#include "MSWindowsKeyState.h"
#include "MSWindowsScreenSaver.h"
#include "ScreenException.h"
#include "Win32DropData.h"
#include "arch/Arch.h"
#include "arch/win32/ArchMiscWindows.h"
#include "arch/win32/XArchWindows.h"
#include "base/IEventQueue.h"
#include "base/Log.h"
#include "base/TMethodJob.h"
#include "client/Client.h"
#include "common/Constants.h"
#include "common/Settings.h"

#include <Shlobj.h>
#include <algorithm>
#include <comutil.h>
#include <string.h>

// 屏蔽 GetVersionEx 的警告，本编译单元间接用到了它。
#pragma warning(disable : 4996)

//
// 加上向后兼容的多显示器支持（并屏蔽误报的警告）。
// 据我所知 MinGW 上还不支持。
//
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4706) // assignment within conditional
#include <multimon.h>
#pragma warning(pop)
#endif

// X 按键相关。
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

// WM_POWERBROADCAST 相关。
#if !defined(PBT_APMRESUMEAUTOMATIC)
#define PBT_APMRESUMEAUTOMATIC 0x0012
#endif

//
// MSWindowsScreen
//

void MSWindowsScreen::sendEvent(EventTypes type, void *data)
{
  m_events->addEvent(Event(type, getEventTarget(), data));
}

void MSWindowsScreen::sendClipboardEvent(EventTypes type, ClipboardID id)
{
  ClipboardInfo *info = (ClipboardInfo *)malloc(sizeof(ClipboardInfo));
  if (info == nullptr) {
    LOG_ERR("malloc failed on %s:%s", __FILE__, __LINE__);
    return;
  }
  info->m_id = id;
  info->m_sequenceNumber = m_sequenceNumber;
  sendEvent(type, info);
}

void MSWindowsScreen::handleSystemEvent(const Event &event)
{
  MSG *msg = static_cast<MSG *>(event.getData());
  assert(msg != nullptr);

  if (onPreDispatch(msg->hwnd, msg->message, msg->wParam, msg->lParam)) {
    return;
  }
  TranslateMessage(msg);
  DispatchMessage(msg);
}

void MSWindowsScreen::updateButtons()
{
  int numButtons = GetSystemMetrics(SM_CMOUSEBUTTONS);
  m_buttons[kButtonNone] = false;
  m_buttons[kButtonLeft] = (GetKeyState(VK_LBUTTON) < 0);
  m_buttons[kButtonRight] = (GetKeyState(VK_RBUTTON) < 0);
  m_buttons[kButtonMiddle] = (GetKeyState(VK_MBUTTON) < 0);
  m_buttons[kButtonExtra0 + 0] = (numButtons >= 4) && (GetKeyState(VK_XBUTTON1) < 0);
  m_buttons[kButtonExtra0 + 1] = (numButtons >= 5) && (GetKeyState(VK_XBUTTON2) < 0);
}

IKeyState *MSWindowsScreen::getKeyState() const
{
  return m_keyState;
}

bool MSWindowsScreen::onPreDispatch(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
  // 处理事件。
  switch (message) {
  case SYNERGY_MSG_SCREEN_SAVER:
    return onScreensaver(wParam != 0);

  case SYNERGY_MSG_DEBUG:
    LOG_VERBOSE("hook: 0x%08x 0x%08x", wParam, lParam);
    return true;
  }

  if (m_isPrimary) {
    return onPreDispatchPrimary(hwnd, message, wParam, lParam);
  }

  return false;
}

bool MSWindowsScreen::onPreDispatchPrimary(HWND, UINT message, WPARAM wParam, LPARAM lParam)
{
  LOG_VERBOSE("handling pre-dispatch primary");

  // 处理事件。
  switch (message) {
  case SYNERGY_MSG_MARK:
    return onMark(static_cast<uint32_t>(wParam));

  case SYNERGY_MSG_KEY:
    return onKey(wParam, lParam);

  case SYNERGY_MSG_MOUSE_BUTTON:
    return onMouseButton(wParam, lParam);

  case SYNERGY_MSG_MOUSE_MOVE:
    return onMouseMove(static_cast<int32_t>(wParam), static_cast<int32_t>(lParam));

  case SYNERGY_MSG_MOUSE_WHEEL:
    return onMouseWheel(static_cast<int32_t>(lParam), static_cast<int32_t>(wParam));

  case SYNERGY_MSG_PRE_WARP: {
    // 保存位置，用来算下一次移动的增量。
    saveMousePosition(static_cast<int32_t>(wParam), static_cast<int32_t>(lParam));

    // 我们挪动了鼠标。在找到与 warp 对应的后续事件之前，一律丢弃。事件的
    // 发送位置见 warpCursorNoFlush()。丢掉匹配的 post-warp 事件后，就能确定
    // warp 事件已经被跳过了。
    MSG msg;
    do {
      GetMessage(&msg, nullptr, SYNERGY_MSG_MOUSE_MOVE, SYNERGY_MSG_POST_WARP);
    } while (msg.message != SYNERGY_MSG_POST_WARP);
  }
    return true;

  case SYNERGY_MSG_POST_WARP:
    LOG_WARN(QT_TRANSLATE_NOOP("EngineLogMessages", "unmatched post warp"));
    return true;

  case WM_HOTKEY:
    // 这些消息直接丢弃。热键会在常规按键处理里捕获，那里能同时拿到按下和
    // 释放。我们只注册热键，别的应用就不会对这个组合键有反应。
    break;
  }

  return false;
}

bool MSWindowsScreen::onEvent(HWND, UINT msg, WPARAM wParam, LPARAM, LRESULT *result)
{
  switch (msg) {

  case WM_CLIPBOARDUPDATE: {
    DWORD clipboardSequenceNumber = GetClipboardSequenceNumber();
    LOG_DEBUG("clipboard update: sequence number %d, current %d", clipboardSequenceNumber, m_clipboardSequenceNumber);

    if (clipboardSequenceNumber && (clipboardSequenceNumber != m_clipboardSequenceNumber)) {
      m_clipboardSequenceNumber = clipboardSequenceNumber;
      onClipboardChange();
    }
    return 0; // message processed
  }

  case WM_DISPLAYCHANGE:
    return onDisplayChange();

  /* Windows 10 上睡眠之后收不到 WM_POWERBROADCAST。
   We receive only WM_TIMECHANGE hence this message is used to resume.*/
  case WM_TIMECHANGE:
    m_events->addEvent( //
        Event(EventTypes::ScreenResume, getEventTarget(), nullptr, Event::EventFlags::DeliverImmediately)
    );
    break;

  case WM_POWERBROADCAST:
    switch (wParam) {
    case PBT_APMRESUMEAUTOMATIC:
    case PBT_APMRESUMECRITICAL:
    case PBT_APMRESUMESUSPEND:
      m_events->addEvent(
          Event(EventTypes::ScreenResume, getEventTarget(), nullptr, Event::EventFlags::DeliverImmediately)
      );
      break;

    case PBT_APMSUSPEND:
      m_events->addEvent(
          Event(EventTypes::ScreenSuspend, getEventTarget(), nullptr, Event::EventFlags::DeliverImmediately)
      );
      break;
    }
    *result = TRUE;
    return true;

  case WM_DEVICECHANGE: {
    // 重新初始化鼠标键，以防鼠标被插拔；也就是说，如果客户端上的鼠标被拔掉，
    // 要保证光标还看得见。
    // 每一次独立的硬件变化都会触发设备变更事件，用 USB 切换器的话会刷出很多。
    // 在这里记日志会很有用，但太吵了。
    setupMouseKeys();
  } break;

  case WM_SETTINGCHANGE:
    // 有时在鼠标键设置变化时触发，但看着不太可靠。
    // 消息循环不管什么原因停止处理时，这些事件随时可能到达（比如程序正在退出）。
    // 这可能是 bug，也可能是我们控制不了的。
    // 在某些应用会把鼠标键关掉的场景里，强制打开鼠标键也许有用。
    if (wParam == SPI_SETMOUSEKEYS) {
      LOG_DEBUG("mouse keys setting was changed");
      setupMouseKeys();
    }
    break;
  }

  return false;
}

bool MSWindowsScreen::onMark(uint32_t mark)
{
  m_markReceived = mark;
  return true;
}

bool MSWindowsScreen::onKey(WPARAM wParam, LPARAM lParam)
{
  static const KeyModifierMask s_ctrlAlt = KeyModifierControl | KeyModifierAlt;

  LOG_VERBOSE(
      "event: Key char=%d, vk=0x%02x, nagr=%d, lParam=0x%08x", (wParam & 0xffffu), (wParam >> 16) & 0xffu,
      (wParam & 0x1000000u) ? 1 : 0, lParam
  );

  // 取事件信息。
  KeyButton button = (KeyButton)((lParam & 0x01ff0000) >> 16);
  bool down = ((lParam & 0x80000000u) == 0x00000000u);
  KeyModifierMask oldState = pollActiveModifiers();

  // 检查自动重复。
  if (m_keyState->testAutoRepeat(down, (lParam & 0x40000000u), button)) {
    lParam |= 0x40000000u;
  }

  // 按键值为零时，得猜按键应该是什么。这些是合成得很差的键事件，罗技那类
  // 把鼠标按键映射成键盘键的软件就爱这么干。
  // 或者干脆把这些事件扔掉。
  if (button == 0) {
    button = m_keyState->virtualKeyToButton((wParam >> 16) & 0xffu);
    if (button == 0) {
      return true;
    }
  }

  // 记下键盘状态
  m_keyState->onKey(button, down, oldState);

  if (!down && m_isPrimary && !m_isOnScreen) {
    PrimaryKeyDownList::iterator find = std::find(m_primaryKeyDownList.begin(), m_primaryKeyDownList.end(), button);
    if (find != m_primaryKeyDownList.end()) {
      LOG_VERBOSE("release key button %d on primary", *find);
      m_hook.setMode(kHOOK_WATCH_JUMP_ZONE);
      fakeLocalKey(*find, false);
      m_primaryKeyDownList.erase(find);
      m_hook.setMode(kHOOK_RELAY_EVENTS);
      return true;
    }
  }

  // Windows 在鼠标或按键事件里不告诉我们修饰键状态，只能自己推。多数应用会用
  // GetKeyState() 甚至 GetAsyncKeyState()，我们用不了，因为钩子不放行好几个
  // 修饰键的事件。不放行是有原因的：否则即便在副屏上，系统也会在主屏上正常处理
  // 它们，按 Alt 会激活菜单，按 Windows 键会打开开始菜单。既然钩子不放行这些
  // 事件，GetKeyState() 反映不出事件效果也就很正常了。奇怪的是
  // GetAsyncKeyState() 也一样，这很反常。
  //
  // 总之，对于那些不放行的修饰键，只能自己跟踪状态。pollActiveModifiers() 干
  // 的就是这事，但得先更新键盘状态再调它才准。而设置修饰键状态、设置按键按下/
  // 抬起状态的唯一入口都是 onKey()，所以 onKey() 得调两次。
  KeyModifierMask state = pollActiveModifiers();
  m_keyState->onKey(button, down, state);

  // 检查热键。
  if (oldState != state) {
    // 修饰键被按下/释放。
    if (onHotKey(0, lParam)) {
      return true;
    }
  } else {
    // 非修饰键被按下/释放。
    if (onHotKey(wParam, lParam)) {
      return true;
    }
  }

  // 不要反复发送修饰键。
  if (isModifierRepeat(oldState, state, wParam)) {
    return true;
  }

  // 消息早于最后一次标记变更投递的，忽略。
  if (!ignore()) {
    // 检查 ctrl+alt+del。这个组合不能传给客户端。用户可以用 ctrl+alt+pause 来
    // 模拟它。
    UINT virtKey = ((wParam >> 16) & 0xffu);
    if (virtKey == VK_DELETE && (state & s_ctrlAlt) == s_ctrlAlt) {
      LOG_DEBUG("discard ctrl+alt+del");
      return true;
    }

    // 检查 ctrl+alt+del 模拟。
    if ((virtKey == VK_PAUSE || virtKey == VK_CANCEL) && (state & s_ctrlAlt) == s_ctrlAlt) {
      LOG_DEBUG("emulate ctrl+alt+del");
      // 换掉 wParam 和 lParam，当作按下了 VK_DELETE 来处理。映射按键时要求
      // 不使用 AltGr（wParam 里的 0x10000 标志），也不使用小键盘 Delete 键
      // （lParam 里的 0x01000000 标志）。
      wParam = (VK_DELETE << 16) | 0x01000000u;
      lParam &= 0xfe000000;
      lParam |= m_keyState->virtualKeyToButton(VK_DELETE) << 16;
      lParam |= 0x01000001;
    }

    // 处理按键
    KeyModifierMask mask;
    KeyID key = m_keyState->mapKeyFromEvent(wParam, lParam, &mask);
    button = static_cast<KeyButton>((lParam & 0x01ff0000u) >> 16);
    if (key != kKeyNone) {
      // 发出去。
      m_keyState->sendKeyEvent(
          getEventTarget(), ((lParam & 0x80000000u) == 0), ((lParam & 0x40000000u) != 0), key, mask,
          (int32_t)(lParam & 0xffff), button
      );
    } else {
      LOG_VERBOSE("cannot map key");
    }
  }

  return true;
}

bool MSWindowsScreen::onHotKey(WPARAM wParam, LPARAM lParam)
{
  // 取按键信息。
  KeyModifierMask state = getActiveModifiers();
  UINT virtKey = ((wParam >> 16) & 0xffu);
  UINT modifiers = 0;
  if ((state & KeyModifierShift) != 0) {
    modifiers |= MOD_SHIFT;
  }
  if ((state & KeyModifierControl) != 0) {
    modifiers |= MOD_CONTROL;
  }
  if ((state & KeyModifierAlt) != 0) {
    modifiers |= MOD_ALT;
  }
  if ((state & KeyModifierSuper) != 0) {
    modifiers |= MOD_WIN;
  }

  // 查找热键 id。
  HotKeyToIDMap::const_iterator i = m_hotKeyToIDMap.find(HotKeyItem(virtKey, modifiers));
  if (i == m_hotKeyToIDMap.end()) {
    return false;
  }

  // 判断事件类型。
  EventTypes type;
  if ((lParam & 0x80000000u) == 0u) {
    if ((lParam & 0x40000000u) != 0u) {
      // 忽略按键重复，但仍算作热键。
      return true;
    }
    type = EventTypes::PrimaryScreenHotkeyDown;
  } else {
    type = EventTypes::PrimaryScreenHotkeyUp;
  }

  // 生成事件
  m_events->addEvent(Event(type, getEventTarget(), HotKeyInfo::alloc(i->second)));

  return true;
}

bool MSWindowsScreen::onMouseButton(WPARAM wParam, LPARAM lParam)
{
  // 查是哪个按钮
  bool pressed = mapPressFromEvent(wParam, lParam);
  ButtonID button = mapButtonFromEvent(wParam, lParam);

  // 保持影子按键状态最新。
  if (button >= kButtonLeft && button <= kButtonExtra0 + 1) {
    m_buttons[button] = pressed;
  }

  // 消息早于最后一次标记变更投递的，忽略。
  if (!ignore()) {
    KeyModifierMask mask = m_keyState->getActiveModifiers();
    if (pressed) {
      LOG_VERBOSE("event: button press button=%d", button);
      if (button != kButtonNone) {
        sendEvent(EventTypes::PrimaryScreenButtonDown, ButtonInfo::alloc(button, mask));
      }
    } else {
      LOG_VERBOSE("event: button release button=%d", button);
      if (button != kButtonNone) {
        sendEvent(EventTypes::PrimaryScreenButtonUp, ButtonInfo::alloc(button, mask));
      }
    }
  }

  return true;
}

// 鼠标移动是这样通过网络发给客户端的：
//   1. Synergy 检查服务端屏幕上的鼠标位置
//   2. 记录增量（当前 x,y 减去上次 x,y）
//   3. 把当前 x,y 记为「上次」（下次算增量用）
//   4. 在服务端把光标放回屏幕中心
//      - 记住此时光标在服务端是隐藏的
//      - 这一步实际又把当前 x,y 记了一次「上次」（确实如此）
//   5. 把增量移动发给客户端（可能是 +1,+1 或 -1,+4 这样）
bool MSWindowsScreen::onMouseMove(int32_t mx, int32_t my)
{
  // 计算移动增量（相对上一次已知鼠标位置）
  int32_t x = mx - m_xCursor;
  int32_t y = my - m_yCursor;

  LOG_VERBOSE("mouse move - motion delta: %+d=(%+d - %+d),%+d=(%+d - %+d)", x, mx, m_xCursor, y, my, m_yCursor);

  // 鼠标没动，或消息早于最后一次标记变更投递的，忽略。
  if (ignore() || (x == 0 && y == 0)) {
    return true;
  }

  // 保存位置，用来算下一次移动的增量。
  saveMousePosition(mx, my);

  if (m_isOnScreen) {
    // 在主屏上的移动。
    sendEvent(EventTypes::PrimaryScreenMotionOnPrimary, MotionInfo::alloc(m_xCursor, m_yCursor));
  } else {
    // 移动发生在副屏上，所以把鼠标挪回服务端屏幕的中心。不这么做的话，鼠标
    // 会总是试图回到副屏上最初的进入点。
    LOG_VERBOSE("centering cursor on motion: %+d,%+d", m_xCenter, m_yCenter);
    warpCursorNoFlush(m_xCenter, m_yCenter);

    // 检查这次移动。如果距离接近从屏幕中心到边缘的长度，
    // 那多半是假移动，应当忽略（进一步说明见 warpCursorNoFlush()）。
    static int32_t bogusZoneSize = 10;
    if (-x + bogusZoneSize > m_xCenter - m_x || x + bogusZoneSize > m_x + m_w - m_xCenter ||
        -y + bogusZoneSize > m_yCenter - m_y || y + bogusZoneSize > m_y + m_h - m_yCenter) {

      LOG_DEBUG("dropped bogus delta motion: %+d,%+d", x, y);
    } else {
      // 发送移动
      sendEvent(EventTypes::PrimaryScreenMotionOnSecondary, MotionInfo::alloc(x, y));
    }
  }

  return true;
}

bool MSWindowsScreen::onMouseWheel(int32_t xDelta, int32_t yDelta)
{
  // 消息早于最后一次标记变更投递的，忽略。
  if (!ignore()) {
    LOG_VERBOSE("event: button wheel delta=%+d,%+d", xDelta, yDelta);
    sendEvent(EventTypes::PrimaryScreenWheel, WheelInfo::alloc(xDelta, yDelta));
  }
  return true;
}

bool MSWindowsScreen::onScreensaver(bool activated)
{
  // 队列里已经有其他屏保消息时，忽略这条。这很重要，因为
  // checkStarted() 有意带了延迟，跟不上满速的 CPU 事件，
  // 屏保事件一多就会落后。而这种情况很容易发生：Windows 会
  // 一直发 SC_SCREENSAVE 直到屏保启动，哪怕屏保是关掉的！
  MSG msg;
  if (PeekMessage(&msg, nullptr, SYNERGY_MSG_SCREEN_SAVER, SYNERGY_MSG_SCREEN_SAVER, PM_NOREMOVE)) {
    return true;
  }

  if (activated) {
    if (!m_screensaverActive && m_screensaver->checkStarted(SYNERGY_MSG_SCREEN_SAVER, FALSE, 0)) {
      m_screensaverActive = true;
      sendEvent(EventTypes::PrimaryScreenSaverActivated);
    }
  } else {
    if (m_screensaverActive) {
      m_screensaverActive = false;
      sendEvent(EventTypes::PrimaryScreenSaverDeactivated);
    }
  }

  return true;
}

bool MSWindowsScreen::onDisplayChange()
{
  // 屏幕分辨率可能变了。先存下旧尺寸。
  int32_t xOld = m_x, yOld = m_y, wOld = m_w, hOld = m_h;

  // 更新尺寸
  updateScreenShape();

  // 分辨率没变就什么都不做。
  if (xOld != m_x || yOld != m_y || wOld != m_w || hOld != m_h) {
    if (m_isPrimary) {
      if (!m_isOnScreen) {
        LOG_VERBOSE("centering cursor on display change: %+d, %+d", m_xCenter, m_yCenter);
        warpCursor(m_xCenter, m_yCenter);
      }

      // 在屏幕上时把尺寸变化告诉钩子。
      else {
        m_hook.setZone(m_x, m_y, m_w, m_h, getJumpZoneSize());
      }
    }

    // 发送新的屏幕信息。
    sendEvent(EventTypes::ScreenShapeChanged);

    LOG_DEBUG("screen shape: %d,%d %dx%d %s", m_x, m_y, m_w, m_h, m_multimon ? "(multi-monitor)" : "");
  }

  return true;
}

void MSWindowsScreen::onClipboardChange()
{
  // 通知客户端有人改了剪贴板（除非所有者是我们自己）。
  if (!MSWindowsClipboard::isOwnedBySynergy()) {
    if (m_ownClipboard) {
      LOG_DEBUG("clipboard changed: lost ownership");
      m_ownClipboard = false;
      sendClipboardEvent(EventTypes::ClipboardGrabbed, kClipboardClipboard);
      sendClipboardEvent(EventTypes::ClipboardGrabbed, kClipboardSelection);
    }
  } else if (!m_ownClipboard) {
    LOG_DEBUG("clipboard changed: %s owned", kAppId);
    m_ownClipboard = true;
  }
}

ButtonID MSWindowsScreen::mapButtonFromEvent(WPARAM msg, LPARAM button) const
{
  switch (msg) {
  case WM_LBUTTONDOWN:
  case WM_LBUTTONDBLCLK:
  case WM_LBUTTONUP:
  case WM_NCLBUTTONDOWN:
  case WM_NCLBUTTONDBLCLK:
  case WM_NCLBUTTONUP:
    return kButtonLeft;

  case WM_MBUTTONDOWN:
  case WM_MBUTTONDBLCLK:
  case WM_MBUTTONUP:
  case WM_NCMBUTTONDOWN:
  case WM_NCMBUTTONDBLCLK:
  case WM_NCMBUTTONUP:
    return kButtonMiddle;

  case WM_RBUTTONDOWN:
  case WM_RBUTTONDBLCLK:
  case WM_RBUTTONUP:
  case WM_NCRBUTTONDOWN:
  case WM_NCRBUTTONDBLCLK:
  case WM_NCRBUTTONUP:
    return kButtonRight;

  case WM_XBUTTONDOWN:
  case WM_XBUTTONDBLCLK:
  case WM_XBUTTONUP:
  case WM_NCXBUTTONDOWN:
  case WM_NCXBUTTONDBLCLK:
  case WM_NCXBUTTONUP:
    switch (button) {
    case XBUTTON1:
      if (GetSystemMetrics(SM_CMOUSEBUTTONS) >= 4) {
        return kButtonExtra0;
      }
      break;

    case XBUTTON2:
      if (GetSystemMetrics(SM_CMOUSEBUTTONS) >= 5) {
        return kButtonExtra1;
      }
      break;
    }
    return kButtonNone;

  default:
    return kButtonNone;
  }
}

bool MSWindowsScreen::mapPressFromEvent(WPARAM msg, LPARAM) const
{
  switch (msg) {
  case WM_LBUTTONDOWN:
  case WM_MBUTTONDOWN:
  case WM_RBUTTONDOWN:
  case WM_XBUTTONDOWN:
  case WM_LBUTTONDBLCLK:
  case WM_MBUTTONDBLCLK:
  case WM_RBUTTONDBLCLK:
  case WM_XBUTTONDBLCLK:
  case WM_NCLBUTTONDOWN:
  case WM_NCMBUTTONDOWN:
  case WM_NCRBUTTONDOWN:
  case WM_NCXBUTTONDOWN:
  case WM_NCLBUTTONDBLCLK:
  case WM_NCMBUTTONDBLCLK:
  case WM_NCRBUTTONDBLCLK:
  case WM_NCXBUTTONDBLCLK:
    return true;

  case WM_LBUTTONUP:
  case WM_MBUTTONUP:
  case WM_RBUTTONUP:
  case WM_XBUTTONUP:
  case WM_NCLBUTTONUP:
  case WM_NCMBUTTONUP:
  case WM_NCRBUTTONUP:
  case WM_NCXBUTTONUP:
    return false;

  default:
    return false;
  }
}

LRESULT CALLBACK MSWindowsScreen::wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
  assert(s_screen != nullptr);

  LRESULT result = 0;
  if (!s_screen->onEvent(hwnd, msg, wParam, lParam, &result)) {
    result = DefWindowProc(hwnd, msg, wParam, lParam);
  }

  return result;
}

bool MSWindowsScreen::isModifierRepeat(KeyModifierMask oldState, KeyModifierMask state, WPARAM wParam) const
{
  bool result = false;

  if (oldState == state && state != 0) {
    UINT virtKey = ((wParam >> 16) & 0xffu);
    if ((state & KeyModifierShift) != 0 && (virtKey == VK_LSHIFT || virtKey == VK_RSHIFT)) {
      result = true;
    }
    if ((state & KeyModifierControl) != 0 && (virtKey == VK_LCONTROL || virtKey == VK_RCONTROL)) {
      result = true;
    }
    if ((state & KeyModifierAlt) != 0 && (virtKey == VK_LMENU || virtKey == VK_RMENU)) {
      result = true;
    }
    if ((state & KeyModifierSuper) != 0 && (virtKey == VK_LWIN || virtKey == VK_RWIN)) {
      result = true;
    }
  }

  return result;
}
