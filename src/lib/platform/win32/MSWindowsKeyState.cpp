/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2012 - 2022, 2025 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2003 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "MSWindowsKeyState.h"

#include "MSWindowsDesks.h"
#include "MSWindowsHandle.h"
#include "arch/win32/XArchWindows.h"
#include "base/IEventQueue.h"
#include "base/Log.h"
#include "common/Constants.h"

// 扩展鼠标键
#if !defined(VK_XBUTTON1)
#define VK_XBUTTON1 0x05
#define VK_XBUTTON2 0x06
#endif

//
// MSWindowsKeyState
//

struct Win32Modifiers
{
public:
  UINT m_vk;
  KeyModifierMask m_mask;
};

static const Win32Modifiers s_modifiers[] = {{VK_SHIFT, KeyModifierShift},      {VK_LSHIFT, KeyModifierShift},
                                             {VK_RSHIFT, KeyModifierShift},     {VK_CONTROL, KeyModifierControl},
                                             {VK_LCONTROL, KeyModifierControl}, {VK_RCONTROL, KeyModifierControl},
                                             {VK_MENU, KeyModifierAlt},         {VK_LMENU, KeyModifierAlt},
                                             {VK_RMENU, KeyModifierAlt},        {VK_LWIN, KeyModifierSuper},
                                             {VK_RWIN, KeyModifierSuper}};

MSWindowsKeyState::MSWindowsKeyState(
    MSWindowsDesks *desks, void *eventTarget, IEventQueue *events, std::vector<std::string> layouts,
    bool isLangSyncEnabled
)
    : KeyState(events, std::move(layouts), isLangSyncEnabled),
      m_eventTarget(eventTarget),
      m_desks(desks),
      m_keyLayout(GetKeyboardLayout(0)),
      m_events(events),
      m_fixTimer(nullptr),
      m_lastDown(0),
      m_useSavedModifiers(false),
      m_savedModifiers(0),
      m_originalSavedModifiers(0)
{
  init();
}

MSWindowsKeyState::MSWindowsKeyState(
    MSWindowsDesks *desks, void *eventTarget, IEventQueue *events, synergy::KeyMap &keyMap,
    std::vector<std::string> layouts, bool isLangSyncEnabled
)
    : KeyState(events, keyMap, std::move(layouts), isLangSyncEnabled),
      m_eventTarget(eventTarget),
      m_desks(desks),
      m_keyLayout(GetKeyboardLayout(0)),
      m_events(events),
      m_fixTimer(nullptr),
      m_lastDown(0),
      m_useSavedModifiers(false),
      m_savedModifiers(0),
      m_originalSavedModifiers(0)
{
  init();
}

MSWindowsKeyState::~MSWindowsKeyState()
{
  disable();
}

void MSWindowsKeyState::init()
{
  // 找出 winNT 家族才有、win95 没有的符号
  HMODULE userModule = GetModuleHandle(L"user32.dll");
  m_ToUnicodeEx = (ToUnicodeEx_t)GetProcAddress(userModule, "ToUnicodeEx");
}

void MSWindowsKeyState::disable()
{
  if (m_fixTimer != nullptr) {
    m_events->removeHandler(EventTypes::Timer, m_fixTimer);
    m_events->deleteTimer(m_fixTimer);
    m_fixTimer = nullptr;
  }
  m_lastDown = 0;
}

KeyButton MSWindowsKeyState::virtualKeyToButton(UINT virtualKey) const
{
  return m_virtualKeyToButton[virtualKey & 0xffu];
}

void MSWindowsKeyState::setKeyLayout(HKL keyLayout)
{
  m_keyLayout = keyLayout;
}

bool MSWindowsKeyState::testAutoRepeat(bool press, bool isRepeat, KeyButton button)
{
  if (!isRepeat) {
    isRepeat = (press && m_lastDown != 0 && button == m_lastDown);
  }
  if (press) {
    m_lastDown = button;
  } else {
    m_lastDown = 0;
  }
  return isRepeat;
}

void MSWindowsKeyState::saveModifiers()
{
  m_savedModifiers = getActiveModifiers();
  m_originalSavedModifiers = m_savedModifiers;
}

void MSWindowsKeyState::useSavedModifiers(bool enable)
{
  if (enable != m_useSavedModifiers) {
    m_useSavedModifiers = enable;
    if (!m_useSavedModifiers) {
      // 把修饰键状态的变化转交给 KeyState 的状态
      KeyModifierMask mask = m_originalSavedModifiers ^ m_savedModifiers;
      getActiveModifiersRValue() = (getActiveModifiers() & ~mask) | (m_savedModifiers & mask);
    }
  }
}

KeyID MSWindowsKeyState::mapKeyFromEvent(WPARAM charAndVirtKey, LPARAM info, KeyModifierMask *maskOut) const
{
  static const KeyModifierMask s_controlAlt = KeyModifierControl | KeyModifierAlt;

  // 取出字符、虚拟键码，以及是否没走 AltGr
  auto wc = static_cast<WCHAR>((charAndVirtKey & 0xffffu));
  UINT vkCode = ((charAndVirtKey >> 16) & 0xffu);
  bool noAltGr = ((charAndVirtKey & 0xff000000u) != 0);

  // 有些键靠查表处理
  KeyID id = getKeyID(vkCode, (KeyButton)((info >> 16) & 0x1ffu));

  // 表里查不到就把字符映射成按键 ID
  if (id == kKeyNone && wc != 0) {
    // UTF16
    id = static_cast<KeyID>(wc) & 0xffffu;
  }

  // 设置修饰键掩码
  if (maskOut != nullptr) {
    KeyModifierMask active = getActiveModifiers();
    if (!noAltGr && (active & s_controlAlt) == s_controlAlt) {
      // !noAltGr 时我们只关心按键本身能不能对上，不管 AltGr。
      // AltGr 按着（也就是 Ctrl 和 Alt 都按着），但不想逼客户端
      // 也去匹配它，所以清掉。
      active &= ~s_controlAlt;
    }
    if (id == kKeyHangul) {
      // 如果是用 Shift+空格切换输入法模式，就把 Shift 修饰清掉。
      active &= ~KeyModifierShift;
    }
    *maskOut = active;
  }

  return id;
}

bool MSWindowsKeyState::didGroupsChange() const
{
  GroupList groups;
  return (getGroups(groups) && groups != m_groups);
}

UINT MSWindowsKeyState::mapKeyToVirtualKey(KeyID key) const
{
  if (key == kKeyNone) {
    return 0;
  }
  KeyToVKMap::const_iterator i = m_keyToVKMap.find(key);
  if (i == m_keyToVKMap.end()) {
    return 0;
  } else {
    return i->second;
  }
}

void MSWindowsKeyState::onKey(KeyButton button, bool down, KeyModifierMask newState)
{
  KeyState::onKey(button, down, newState);
}

void MSWindowsKeyState::sendKeyEvent(
    void *target, bool press, bool isAutoRepeat, KeyID key, KeyModifierMask mask, int32_t count, KeyButton button
)
{
  if (press || isAutoRepeat) {
    // 发键
    if (press && !isAutoRepeat) {
      KeyState::sendKeyEvent(target, true, false, key, mask, 1, button);
      if (count > 0) {
        --count;
      }
    }
    if (count >= 1) {
      KeyState::sendKeyEvent(target, true, true, key, mask, count, button);
    }
  } else {
    // 发松键
    KeyState::sendKeyEvent(target, false, false, key, mask, 1, button);
  }
}

void MSWindowsKeyState::fakeKeyDown(KeyID id, KeyModifierMask mask, KeyButton button, const std::string &lang)
{
  KeyState::fakeKeyDown(id, mask, button, lang);
}

bool MSWindowsKeyState::fakeKeyRepeat(
    KeyID id, KeyModifierMask mask, int32_t count, KeyButton button, const std::string &lang
)
{
  return KeyState::fakeKeyRepeat(id, mask, count, button, lang);
}

// 从 Windows Vista 起，模拟 Ctrl+Alt+Del 必须走 SendSAS（安全注意序列）。
//
// 微软文档说：
// > 要成功调用 SendSAS，应用必须以服务身份运行，或者在应用清单的
// > requestedExecutionLevel 元素里把 uiAccess 属性设为 "true"。
//
// 后台守护服务正好以服务身份跑，所以我们可以借它发这个事件。
// 办法是对守护服务创建的 `SendSAS` 事件调 `SetEvent`。
//
// 历史原因：以前还能用 `PostMessage` 发 `MOD_CONTROL | MOD_ALT, VK_DELETE`
// 当备胎，但微软出于安全考虑把这个口子堵了，改成强制走 `SendSAS` 事件——
// 这样 DoS 攻击和社会工程学攻击都更难搞。
bool MSWindowsKeyState::fakeCtrlAltDel()
{
  // 守护服务用默认权限创建这个事件，所以本进程必须提权才能打开它。
  // 没提权的话会拿到 access denied。
  MSWindowsHandle sendSasEvent(OpenEvent(EVENT_MODIFY_STATE, FALSE, LPCWSTR(kSendSasEventName)));
  if (!sendSasEvent.get()) {
    LOG_ERR(
        "couldn't open SAS event, unable to simulate ctrl+alt+del, error: %s",
        windowsErrorToString(GetLastError()).c_str()
    );
    return false;
  }

  // 注意：我们不直接调 SendSAS，而是设好事件，让守护服务去调。
  LOG_DEBUG("setting SAS event to simulate ctrl+alt+del");
  if (!SetEvent(sendSasEvent.get())) {
    LOG_ERR(
        "failed to set SAS event, unable to simulate ctrl+alt+del, error: %s",
        windowsErrorToString(GetLastError()).c_str()
    );
    return false;
  }

  return true;
}

KeyModifierMask MSWindowsKeyState::pollActiveModifiers() const
{
  KeyModifierMask state = 0;

  // 非切换型修饰键从我们自己的影子按键状态里取
  for (size_t i = 0; i < sizeof(s_modifiers) / sizeof(s_modifiers[0]); ++i) {
    KeyButton button = virtualKeyToButton(s_modifiers[i].m_vk);
    if (button != 0 && isKeyDown(button)) {
      state |= s_modifiers[i].m_mask;
    }
  }

  // 切换型修饰键可以从系统拿
  if ((GetKeyState(VK_CAPITAL) & 0x01) != 0) {
    state |= KeyModifierCapsLock;
  }
  if ((GetKeyState(VK_NUMLOCK) & 0x01) != 0) {
    state |= KeyModifierNumLock;
  }
  if ((GetKeyState(VK_SCROLL) & 0x01) != 0) {
    state |= KeyModifierScrollLock;
  }

  return state;
}

int32_t MSWindowsKeyState::pollActiveGroup() const
{
  // 找出将接收这个事件的线程
  HWND targetWindow = GetForegroundWindow();
  DWORD targetThread = GetWindowThreadProcessId(targetWindow, nullptr);

  // 取该线程的键盘布局
  HKL hkl = GetKeyboardLayout(targetThread);

  if (!hkl) {
    // GetKeyboardLayout 失败了。可能 targetWindow 是控制台窗口。
    // 那就改取桌面的键盘布局。
    targetWindow = GetDesktopWindow();
    targetThread = GetWindowThreadProcessId(targetWindow, nullptr);
    hkl = GetKeyboardLayout(targetThread);
  }

  // 取分组
  GroupMap::const_iterator i = m_groupMap.find(hkl);
  if (i == m_groupMap.end()) {
    LOG_VERBOSE("can't find keyboard layout %08x", hkl);
    return 0;
  }

  return i->second;
}

void MSWindowsKeyState::pollPressedKeys(KeyButtonSet &pressedKeys) const
{
  BYTE keyState[256];
  if (!GetKeyboardState(keyState)) {
    LOG_WARN(QT_TRANSLATE_NOOP("EngineLogMessages", "keyboard state is unexpected"));
    LOG_DEBUG("function 'GetKeyboardState' returned false on 'pollPressedKeys'");
    return;
  }
  for (KeyButton i = 1; i < 256; ++i) {
    if ((keyState[i] & 0x80) != 0) {
      KeyButton keyButton = virtualKeyToButton(i);
      if (keyButton != 0) {
        pressedKeys.insert(keyButton);
      }
    }
  }
}

void MSWindowsKeyState::fakeKey(const Keystroke &keystroke)
{
  switch (keystroke.m_type) {
  case Keystroke::KeyType::Button: {
    LOG(
        (CLOG_VERBOSE "  %03x (%08x) %s", keystroke.m_data.m_button.m_button, keystroke.m_data.m_button.m_client,
         keystroke.m_data.m_button.m_press ? "down" : "up")
    );
    KeyButton scanCode = keystroke.m_data.m_button.m_button;

    // Windows 对按键连击不发松开事件
    if (keystroke.m_data.m_button.m_repeat && !keystroke.m_data.m_button.m_press) {
      LOG_VERBOSE("  discard key repeat release");
      break;
    }

    // 找出这个键对应的虚拟键码
    WORD vk = (WORD)keystroke.m_data.m_button.m_client;
    DWORD flags = 0;

    if (keystroke.m_data.m_button.m_press == false)
      flags |= KEYEVENTF_KEYUP;

    // VK_SNAPSHOT 要特殊处理
    if (vk == VK_SNAPSHOT)
      scanCode = (getActiveModifiers() & KeyModifierAlt) ? 0x54 : 0x137;

    if (scanCode & 0x100)
      flags |= KEYEVENTF_EXTENDEDKEY;

    // vk,sc,flags,keystroke.m_data.m_button.m_repeat

    m_desks->fakeKeyEvent(vk, scanCode, flags, keystroke.m_data.m_button.m_repeat);

    // 合成事件
    // m_desks->fakeKeyEvent(button, vk,
    //						keystroke.m_data.m_button.m_press,
    //						keystroke.m_data.m_button.m_repeat);
    break;
  }

  case Keystroke::KeyType::Group:
    // 分组不恢复。想恢复，但没法保证恢复分组的动作一定排在
    // 那些按键事件后面被处理。
    if (!keystroke.m_data.m_group.m_restore) {
      if (keystroke.m_data.m_group.m_absolute) {
        LOG_VERBOSE("  group %d", keystroke.m_data.m_group.m_group);
        setWindowGroup(keystroke.m_data.m_group.m_group);
      } else {
        LOG_VERBOSE("  group %+d", keystroke.m_data.m_group.m_group);
        setWindowGroup(getEffectiveGroup(pollActiveGroup(), keystroke.m_data.m_group.m_group));
      }
    }
    break;
  }
}

KeyModifierMask &MSWindowsKeyState::getActiveModifiersRValue()
{
  if (m_useSavedModifiers) {
    return m_savedModifiers;
  } else {
    return KeyState::getActiveModifiersRValue();
  }
}
