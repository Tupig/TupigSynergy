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

// 屏蔽 GetVersionEx 的警告；这个编译单元间接用到了它。
#pragma warning(disable : 4996)

//
// 加入向后兼容的多显示器支持，并屏蔽误报。
// 据了解，MinGW 还不支持这个功能。
//
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4706) // assignment within conditional
#include <multimon.h>
#pragma warning(pop)
#endif

// X 按钮相关定义。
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

// WM_POWERBROADCAST 相关定义。
#if !defined(PBT_APMRESUMEAUTOMATIC)
#define PBT_APMRESUMEAUTOMATIC 0x0012
#endif

//
// MSWindowsScreen
//

void MSWindowsScreen::warpCursor(int32_t x, int32_t y)
{
  // 移动鼠标。
  warpCursorNoFlush(x, y);

  // 移除移动鼠标之前以及移动时的所有输入事件。
  MSG msg;
  while (PeekMessage(&msg, nullptr, SYNERGY_MSG_INPUT_FIRST, SYNERGY_MSG_INPUT_LAST, PM_REMOVE)) {
    // 不做任何事。
  }

  // 保存位置，用来算下一次移动的增量。
  saveMousePosition(x, y);
}

void MSWindowsScreen::saveMousePosition(int32_t x, int32_t y)
{
  m_xCursor = x;
  m_yCursor = y;

  LOG_VERBOSE("saved mouse position for next delta: %+d,%+d", x, y);
}

uint32_t MSWindowsScreen::registerHotKey(KeyID key, KeyModifierMask mask)
{
  // 只允许指定的修饰键（如 Shift 和 Control）。
  if ((mask & ~(KeyModifierShift | KeyModifierControl | KeyModifierAlt | KeyModifierSuper)) != 0) {
    // 这里本该发出警告，但它几乎总会出现，可能让人困惑。
    LOG_DEBUG("could not map hotkey id=%04x mask=%04x", key, mask);
    return 0;
  }

  // 没有按键就返回失败。
  if (key == kKeyNone && mask == 0) {
    return 0;
  }

  // 转成 win32 格式。
  UINT modifiers = 0;
  if ((mask & KeyModifierShift) != 0) {
    modifiers |= MOD_SHIFT;
  }
  if ((mask & KeyModifierControl) != 0) {
    modifiers |= MOD_CONTROL;
  }
  if ((mask & KeyModifierAlt) != 0) {
    modifiers |= MOD_ALT;
  }
  if ((mask & KeyModifierSuper) != 0) {
    modifiers |= MOD_WIN;
  }
  UINT vk = m_keyState->mapKeyToVirtualKey(key);
  if (key != kKeyNone && vk == 0) {
    // 无法映射按键。
    // 这里本该发出警告，但它几乎总会出现，可能让人困惑。
    LOG_DEBUG("could not map hotkey id=%04x mask=%04x", key, mask);
    return 0;
  }

  // 选取热键 id。
  uint32_t id;
  if (!m_oldHotKeyIDs.empty()) {
    id = m_oldHotKeyIDs.back();
    m_oldHotKeyIDs.pop_back();
  } else {
    // id = m_hotKeys.size() + 1;
    id = (uint32_t)m_hotKeys.size() + 1;
  }

  // 如果热键只有修饰键，就单独处理。
  bool err;
  if (key == kKeyNone) {
    // 检查是否已经注册。
    err = (m_hotKeyToIDMap.count(HotKeyItem(vk, modifiers)) > 0);
  } else {
    // 向操作系统注册。
    err = (RegisterHotKey(nullptr, id, modifiers, vk) == 0);
  }

  if (!err) {
    m_hotKeys.insert(std::make_pair(id, HotKeyItem(vk, modifiers)));
    m_hotKeyToIDMap[HotKeyItem(vk, modifiers)] = id;
  } else {
    m_oldHotKeyIDs.push_back(id);
    m_hotKeys.erase(id);
    LOG_WARN(
        "failed to register hotkey %s (id=%04x mask=%04x)", synergy::KeyMap::formatKey(key, mask).c_str(), key, mask
    );

    return 0;
  }

  LOG_DEBUG(
      "registered hotkey %s (id=%04x mask=%04x) as id=%d", synergy::KeyMap::formatKey(key, mask).c_str(), key, mask, id
  );
  return id;
}

void MSWindowsScreen::unregisterHotKey(uint32_t id)
{
  // 查找热键。
  HotKeyMap::iterator i = m_hotKeys.find(id);
  if (i == m_hotKeys.end()) {
    return;
  }

  // 在操作系统中注销。
  bool err;
  if (i->second.getVirtualKey() != 0) {
    err = !UnregisterHotKey(nullptr, id);
  } else {
    err = false;
  }
  if (err) {
    LOG_WARN("failed to unregister hotkey id=%d", id);
  } else {
    LOG_DEBUG("unregistered hotkey id=%d", id);
  }

  // 从映射表中移除热键，记下旧 id 以便复用。
  m_hotKeyToIDMap.erase(i->second);
  m_hotKeys.erase(i);
  m_oldHotKeyIDs.push_back(id);
}

void MSWindowsScreen::fakeInputBegin()
{
  assert(m_isPrimary);

  if (!m_isOnScreen) {
    m_keyState->useSavedModifiers(true);
  }
  m_desks->fakeInputBegin();
}

void MSWindowsScreen::fakeInputEnd()
{
  assert(m_isPrimary);

  m_desks->fakeInputEnd();
  if (!m_isOnScreen) {
    m_keyState->useSavedModifiers(false);
  }
}

int32_t MSWindowsScreen::getJumpZoneSize() const
{
  return 1;
}

bool MSWindowsScreen::isAnyMouseButtonDown(uint32_t &buttonID) const
{
  static const char *buttonToName[] = {"<invalid>",    "Left Button", "Middle Button",
                                       "Right Button", "X Button 1",  "X Button 2"};

  for (uint32_t i = 1; i < sizeof(m_buttons) / sizeof(m_buttons[0]); ++i) {
    if (m_buttons[i]) {
      buttonID = i;
      LOG_DEBUG("locked by \"%s\"", buttonToName[i]);
      return true;
    }
  }

  return false;
}

void MSWindowsScreen::getCursorCenter(int32_t &x, int32_t &y) const
{
  x = m_xCenter;
  y = m_yCenter;
}

void MSWindowsScreen::fakeMouseButton(ButtonID id, bool press)
{
  m_desks->fakeMouseButton(id, press);

  if (id == kButtonLeft) {
    m_buttons[kButtonLeft] = press;
  }
}

void MSWindowsScreen::fakeMouseMove(int32_t x, int32_t y)
{
  m_desks->fakeMouseMove(x, y);
}

void MSWindowsScreen::fakeMouseRelativeMove(int32_t dx, int32_t dy) const
{
  m_desks->fakeMouseRelativeMove(dx, dy);
}

void MSWindowsScreen::fakeMouseWheel(ScrollDelta delta) const
{
  delta = applyScrollModifier(delta);
  m_desks->fakeMouseWheel(delta.x, delta.y);
}

void MSWindowsScreen::updateKeys()
{
  m_desks->updateKeys();
}

void MSWindowsScreen::fakeKeyDown(KeyID id, KeyModifierMask mask, KeyButton button, const std::string &lang)
{
  PlatformScreen::fakeKeyDown(id, mask, button, lang);
  updateMouseKeys();
}

bool MSWindowsScreen::fakeKeyRepeat(
    KeyID id, KeyModifierMask mask, int32_t count, KeyButton button, const std::string &lang
)
{
  bool result = PlatformScreen::fakeKeyRepeat(id, mask, count, button, lang);
  updateMouseKeys();
  return result;
}

bool MSWindowsScreen::fakeKeyUp(KeyButton button)
{
  bool result = PlatformScreen::fakeKeyUp(button);
  updateMouseKeys();
  return result;
}

void MSWindowsScreen::fakeAllKeysUp()
{
  PlatformScreen::fakeAllKeysUp();
  updateMouseKeys();
}

void MSWindowsScreen::warpCursorNoFlush(int32_t x, int32_t y)
{
  // 移动鼠标前发送一个我们能识别的事件。
  PostThreadMessage(GetCurrentThreadId(), SYNERGY_MSG_PRE_WARP, x, y);

  // 移动鼠标，希望能在前后两条消息之间插入一个鼠标移动事件。
  setThisCursorPos(x, y);

  // 检查鼠标位置是否设置正确。
  POINT cursorPos;
  getThisCursorPos(&cursorPos);

  // 高 DPI（屏幕缩放）设置下，SetCursorPos 和 GetCursorPos 有 bug 或舍入误差。
  // 这里检查 Vista/7 登录界面；这个功能主要给客户端用，所以只在客户端检查。
  if (!isPrimary()) {
    if ((cursorPos.x != x) && (cursorPos.y != y)) {
      LOG_DEBUG("function 'SetCursorPos' failed; trying 'fakeMouseMove'");
      LOG_DEBUG("cursor pos %d, %d expected pos %d, %d", cursorPos.x, cursorPos.y, x, y);
      // Vista/7 登录界面上 SetCursorPos 不起作用，可能是 MS 的安全功能。
      // 可以改用 fakeMouseMove，它会调用 mouse_event。注意：实现这个函数时，
      // 它有个恼人的副作用：鼠标会回到屏幕中央，而不是正确的离开位置。
      // 这可能和把鼠标移到屏幕中央的做法有关（见 onMouseMove 定义处的注释）。
      fakeMouseMove(x, y);
    }
  }

  // 让出 CPU。移动鼠标时存在时序竞争（结果取决于事件先后顺序）：
  //   硬件鼠标事件发生
  //   鼠标 hook（拦截事件的回调）所在进程没拿到 CPU，所以没有被调用
  //   我们发送 PRE_WARP、调用 SetCursorPos()、发送 POST_WARP
  //   我们处理所有这些事件并更新 m_x、m_y
  //   我们的时间片结束
  //   hook 被调用
  //   hook 发来移动前位置的鼠标事件
  //   我们拿到 CPU
  //   我们算出了错误的鼠标移动
  // 移动鼠标之前，需要 hook 先处理完此前发生的所有鼠标事件，
  // 但还不清楚怎么保证这一点。这里让出 CPU 可能减少出错的机会。
  // 我们还会检查幅度很大的移动，它们的距离可能接近屏幕宽度或高度的一半。
  Arch::sleep(0.0);

  // 移动鼠标后发送一个我们能识别的事件。
  PostThreadMessage(GetCurrentThreadId(), SYNERGY_MSG_POST_WARP, 0, 0);
}

void MSWindowsScreen::setupMouseKeys()
{
  // 只需要在副屏启用鼠标键功能（用键盘控制鼠标）。
  // 这样没有真实鼠标时，windows 也会显示鼠标指针。
  if (m_isPrimary) {
    // 静默返回，避免多余日志。
    return;
  }

  // 检查是否有鼠标，可以是真实鼠标，也可以是鼠标键模拟的鼠标。
  m_hasMouse = (GetSystemMetrics(SM_MOUSEPRESENT) != 0);
  if (m_hasMouse) {
    // 静默返回，避免多余日志。
    return;
  }

  // 程序关闭时不要再次配置鼠标键。系统设置或硬件变化等事件
  // 随时可能触发这个函数。
  if (!m_isEnabled) {
    LOG_DEBUG("mouse keys setup skipped, screen is not enabled");
    return;
  }

  m_mouseKeys.cbSize = sizeof(m_mouseKeys);
  m_gotMouseKeys = (SystemParametersInfo(SPI_GETMOUSEKEYS, m_mouseKeys.cbSize, &m_mouseKeys, 0) != 0);
  if (!m_gotMouseKeys) {
    LOG_ERR("unable to get old mouse keys settings, error: %d", GetLastError());
    return;
  }

  updateMouseKeys();
}

void MSWindowsScreen::updateMouseKeys()
{
  if (m_hasMouse || !m_gotMouseKeys || m_isPrimary) {
    // 静默返回，避免多余日志。
    return;
  }

  DWORD oldFlags = m_mouseKeys.dwFlags;

  // 打开 windows 的鼠标键辅助功能，文档中称为 'MouseKeys'。
  // 这样没有真实鼠标时也能看到鼠标指针。
  //
  // 以前只在 num lock 打开时设置 `MKF_REPLACENUMBERS` 标志。
  // 但这个隐藏行为很奇怪，用户大概也想不到；一直设置 `MKF_REPLACENUMBERS`
  // 更合适。这样程序退出后即使鼠标键仍开着，本地键盘的小键盘也仍然输入数字，
  // 而不是移动鼠标指针，避免让人大吃一惊。
  //
  // windows 11 默认在系统托盘显示鼠标键状态，但打开这个功能可能会让
  // 不熟悉鼠标键的用户感到困惑。
  m_mouseKeys.dwFlags = MKF_AVAILABLE | MKF_MOUSEKEYSON | MKF_REPLACENUMBERS;

  // 只有设置不同时才更新鼠标键，避免多余操作。
  if (oldFlags == m_mouseKeys.dwFlags) {
    // 静默返回，避免多余日志。
    return;
  }

  // 以前会恢复原来的鼠标键设置，但反复开关鼠标键可能让指针一直不可见，
  // 即使有真实鼠标也是如此。以后可以考虑把恢复旧鼠标键标志作为用户选项，
  // 比如给偶尔直接使用 windows 客户端、用小键盘控制指针的用户。
  LOG_INFO(QT_TRANSLATE_NOOP("EngineLogMessages", "enabling mouse keys for cursor visibility"));
  LOG_DEBUG("setting mouse keys flags: 0x%08x", m_mouseKeys.dwFlags);
  const auto ok = SystemParametersInfo(SPI_SETMOUSEKEYS, m_mouseKeys.cbSize, &m_mouseKeys, SPIF_SENDCHANGE);
  if (!ok) {
    LOG_ERR("failed to set mouse keys, error: %d", GetLastError());
  } else {
    LOG_VERBOSE("mouse keys enabled successfully");
  }
}

void MSWindowsScreen::fakeLocalKey(KeyButton button, bool press) const
{
  INPUT input;
  input.type = INPUT_KEYBOARD;
  input.ki.wVk = m_keyState->mapButtonToVirtualKey(button);
  DWORD pressFlag = press ? KEYEVENTF_EXTENDEDKEY : KEYEVENTF_KEYUP;
  input.ki.dwFlags = pressFlag;
  input.ki.time = 0;
  input.ki.dwExtraInfo = 0;
  if (SendInput(1, &input, sizeof(input)) == 0) {
    // UIPI（用户界面权限隔离）会阻止向提权窗口注入输入；只记一次日志，不逐键记录。
    static bool s_loggedBlock = false;
    if (!s_loggedBlock) {
      s_loggedBlock = true;
      LOG_WARN(
          QT_TRANSLATE_NOOP("EngineLogMessages", "SendInput blocked, input dropped (target window may run elevated)")
      );
    }
  }
}
