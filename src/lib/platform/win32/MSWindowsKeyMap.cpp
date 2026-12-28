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

// 扩展鼠标按钮。
#if !defined(VK_XBUTTON1)
#define VK_XBUTTON1 0x05
#define VK_XBUTTON2 0x06
#endif

//
// MSWindowsKeyState
//

std::string MSWindowsKeyState::languageForLayout(HKL layout)
{
  if (layout == nullptr) {
    return {};
  }

  const LCID locale = MAKELCID(LOWORD(layout), SORT_DEFAULT);
  constexpr int kBufferSize = 3; // 两个协议字符和结尾的空字符。
  char language[kBufferSize]{};
  if (GetLocaleInfoA(locale, LOCALE_SISO639LANGNAME, language, kBufferSize) != kBufferSize) {
    return {};
  }
  return std::string(language, kBufferSize - 1);
}

void MSWindowsKeyState::getKeyMap(synergy::KeyMap &keyMap)
{
  // 更新键盘分组。
  if (getGroups(m_groups)) {
    m_groupMap.clear();
    int32_t numGroups = (int32_t)m_groups.size();
    for (int32_t g = 0; g < numGroups; ++g) {
      m_groupMap[m_groups[g]] = g;
    }
  }
  HKL activeLayout = GetKeyboardLayout(0);

  // 清表
  memset(m_virtualKeyToButton, 0, sizeof(m_virtualKeyToButton));
  m_keyToVKMap.clear();

  synergy::KeyMap::KeyItem item;
  int32_t numGroups = (int32_t)m_groups.size();
  for (int32_t g = 0; g < numGroups; ++g) {
    item.m_group = g;
    ActivateKeyboardLayout(m_groups[g], 0);

    // 清表
    memset(m_buttonToVK, 0, sizeof(m_buttonToVK));
    memset(m_buttonToNumpadVK, 0, sizeof(m_buttonToNumpadVK));

    // 把按钮（扫描码）映射成虚拟键码
    for (KeyButton i = 1; i < 256; ++i) {
      UINT vk = MapVirtualKey(i, 1);
      if (vk == 0) {
        // 没映射
        continue;
      }

      // 某些虚拟键码要特殊对待
      switch (vk) {
      case VK_SHIFT:
        // 这一步对给客户端发对修饰键很重要。bug #242（ms 远程桌面右 Shift 失灵）
        // 的补丁把它删了、只认左 Shift，结果搞出了 bug #2799（osx 上右 Shift 失灵）。
        // 同样的错不能再犯：平台特有的 bug 要在只影响那个平台的代码里修。
        if (MapVirtualKey(VK_RSHIFT, 0) == i) {
          vk = VK_RSHIFT;
        } else {
          vk = VK_LSHIFT;
        }
        break;

      case VK_CONTROL:
        vk = VK_LCONTROL;
        break;

      case VK_MENU:
        vk = VK_LMENU;
        break;

      case VK_NUMLOCK:
        vk = VK_PAUSE;
        break;

      case VK_NUMPAD0:
      case VK_NUMPAD1:
      case VK_NUMPAD2:
      case VK_NUMPAD3:
      case VK_NUMPAD4:
      case VK_NUMPAD5:
      case VK_NUMPAD6:
      case VK_NUMPAD7:
      case VK_NUMPAD8:
      case VK_NUMPAD9:
      case VK_DECIMAL:
        // 小键盘键存在自己的表里
        m_buttonToNumpadVK[i] = vk;
        continue;

      case VK_LWIN:
      case VK_RWIN:
        break;

      case VK_RETURN:
      case VK_PRIOR:
      case VK_NEXT:
      case VK_END:
      case VK_HOME:
      case VK_LEFT:
      case VK_UP:
      case VK_RIGHT:
      case VK_DOWN:
      case VK_INSERT:
      case VK_DELETE:
        // 这些键还要补上扩展键位
        m_buttonToVK[i | 0x100u] = vk;
        break;
      }

      if (m_buttonToVK[i] == 0) {
        m_buttonToVK[i] = vk;
      }
    }

    // 接下来把虚拟键码映射回按钮。多个虚拟键码可能映射到同一个按钮。
    // 虚拟键码跟 m_buttonToVK 里的对上了，按钮就用原样；对不上的话，
    // 要么是小键盘键（按钮原样用），要么是个扩展按钮。
    for (UINT i = 1; i < 255; ++i) {
      // 跳过我们不要的虚拟键码
      switch (i) {
      case VK_LBUTTON:
      case VK_RBUTTON:
      case VK_MBUTTON:
      case VK_XBUTTON1:
      case VK_XBUTTON2:
      case VK_SHIFT:
      case VK_CONTROL:
      case VK_MENU:
        continue;
      }

      // 拿按钮
      KeyButton button = static_cast<KeyButton>(MapVirtualKey(i, 0));
      if (button == 0) {
        continue;
      }

      // 某些虚拟键码要特殊对待
      switch (i) {
      case VK_NUMPAD0:
      case VK_NUMPAD1:
      case VK_NUMPAD2:
      case VK_NUMPAD3:
      case VK_NUMPAD4:
      case VK_NUMPAD5:
      case VK_NUMPAD6:
      case VK_NUMPAD7:
      case VK_NUMPAD8:
      case VK_NUMPAD9:
      case VK_DECIMAL:
        m_buttonToNumpadVK[button] = i;
        break;

      default:
        // 虚拟键码对不上就补扩展键位
        if (m_buttonToVK[button] != i) {
          m_buttonToVK[button | 0x100u] = i;
        }
        break;
      }
    }

    // 补上扩展的 printscreen（alt+printscreen）
    // 或者其实是非扩展的 printscreen？
    // 扫描码和键盘输入这摊子事很复杂
    if (m_buttonToVK[0x54u] == 0) {
      m_buttonToVK[0x54u] = VK_SNAPSHOT;
    }

    // 填虚拟键码到按钮的表
    if (activeLayout == m_groups[g]) {
      for (KeyButton i = 0; i < 512; ++i) {
        if (m_buttonToVK[i] != 0) {
          if (m_virtualKeyToButton[m_buttonToVK[i]] == 0) {
            m_virtualKeyToButton[m_buttonToVK[i]] = i;
          }
        }
        if (m_buttonToNumpadVK[i] != 0) {
          if (m_virtualKeyToButton[m_buttonToNumpadVK[i]] == 0) {
            m_virtualKeyToButton[m_buttonToNumpadVK[i]] = i;
          }
        }
      }
    }

    // 补上小键盘键
    for (KeyButton i = 0; i < 512; ++i) {
      if (m_buttonToNumpadVK[i] != 0) {
        item.m_id = getKeyID(m_buttonToNumpadVK[i], i);
        item.m_button = i;
        item.m_required = KeyModifierNumLock;
        item.m_sensitive = KeyModifierNumLock | KeyModifierShift;
        item.m_generates = 0;
        item.m_client = m_buttonToNumpadVK[i];
        addKeyEntry(keyMap, item);
      }
    }

    // 补上其它键
    BYTE keys[256];
    memset(keys, 0, sizeof(keys));
    for (KeyButton i = 0; i < 512; ++i) {
      if (m_buttonToVK[i] != 0) {
        // 初始化条目
        item.m_id = getKeyID(m_buttonToVK[i], i);
        item.m_button = i;
        item.m_required = 0;
        item.m_sensitive = 0;
        item.m_client = m_buttonToVK[i];

        // 取修饰键的标志
        synergy::KeyMap::initModifierKey(item);

        if (item.m_id == 0) {
          // 把虚拟键码翻成字符，分别在有无 Shift、大写锁定、
          // AltGr 的情况下各翻一次。
          struct Modifier
          {
            UINT m_vk1;
            UINT m_vk2;
            BYTE m_state;
            KeyModifierMask m_mask;
          };
          static const Modifier modifiers[] = {
              {VK_SHIFT, VK_SHIFT, 0x80u, KeyModifierShift},
              {VK_CAPITAL, VK_CAPITAL, 0x01u, KeyModifierCapsLock},
              {VK_CONTROL, VK_MENU, 0x80u, KeyModifierAltGr}
          };
          static const size_t s_numModifiers = sizeof(modifiers) / sizeof(modifiers[0]);
          static const size_t s_numCombinations = 1 << s_numModifiers;
          KeyID id[s_numCombinations];

          bool anyFound = false;
          KeyButton button = static_cast<KeyButton>(i & 0xffu);
          for (size_t j = 0; j < s_numCombinations; ++j) {
            for (size_t k = 0; k < s_numModifiers; ++k) {
              // if ((j & (1 << k)) != 0) {
              //  http://msdn.microsoft.com/en-us/library/ke55d167.aspx
              if ((j & (1i64 << k)) != 0) {
                keys[modifiers[k].m_vk1] = modifiers[k].m_state;
                keys[modifiers[k].m_vk2] = modifiers[k].m_state;
              } else {
                keys[modifiers[k].m_vk1] = 0;
                keys[modifiers[k].m_vk2] = 0;
              }
            }
            id[j] = getIDForKey(item, button, m_buttonToVK[i], keys, m_groups[g]);
            if (id[j] != 0) {
              anyFound = true;
            }
          }

          if (anyFound) {
            // 判断我们对哪些修饰键敏感。
            // 修饰键一变 KeyID 就跟着变的，就叫敏感。
            item.m_sensitive = 0;
            for (size_t k = 0; k < s_numModifiers; ++k) {
              for (size_t j = 0; j < s_numCombinations; ++j) {
                // if (id[j] != id[j ^ (1u << k)]) {
                //  http://msdn.microsoft.com/en-us/library/ke55d167.aspx
                if (id[j] != id[j ^ (1ui64 << k)]) {
                  item.m_sensitive |= modifiers[k].m_mask;
                  break;
                }
              }
            }

            // 每个组合都存一份。映射表会自动丢掉重复项，
            // 比如对 Shift 不敏感的键，未按 Shift 和按了 Shift 的两份一样。
            for (size_t j = 0; j < s_numCombinations; ++j) {
              item.m_id = id[j];
              item.m_required = 0;
              for (size_t k = 0; k < s_numModifiers; ++k) {
                if ((j & (1i64 << k)) != 0) {
                  item.m_required |= modifiers[k].m_mask;
                }
              }
              addKeyEntry(keyMap, item);
            }
          }
        } else {
          // 表里查到了
          switch (m_buttonToVK[i]) {
          case VK_TAB:
            // 顺便补上 kKeyLeftTab
            item.m_id = kKeyLeftTab;
            item.m_required |= KeyModifierShift;
            item.m_sensitive |= KeyModifierShift;
            addKeyEntry(keyMap, item);
            item.m_id = kKeyTab;
            item.m_required &= ~KeyModifierShift;
            break;

          case VK_CANCEL:
            item.m_required |= KeyModifierControl;
            item.m_sensitive |= KeyModifierControl;
            break;
          }

          addKeyEntry(keyMap, item);
        }
      }
    }
  }

  // 恢复键盘布局
  ActivateKeyboardLayout(activeLayout, 0);
}

bool MSWindowsKeyState::getGroups(GroupList &groups) const
{
  // 取键盘布局
  uint32_t newNumLayouts = GetKeyboardLayoutList(0, nullptr);
  if (newNumLayouts == 0) {
    LOG_VERBOSE("can't get keyboard layouts");
    return false;
  }
  HKL *newLayouts = new HKL[newNumLayouts];
  newNumLayouts = GetKeyboardLayoutList(newNumLayouts, newLayouts);
  if (newNumLayouts == 0) {
    LOG_VERBOSE("can't get keyboard layouts");
    delete[] newLayouts;
    return false;
  }

  groups.clear();
  groups.insert(groups.end(), newLayouts, newLayouts + newNumLayouts);
  delete[] newLayouts;
  return true;
}

void MSWindowsKeyState::setWindowGroup(int32_t group)
{
  HWND targetWindow = GetForegroundWindow();

  bool sysCharSet = true;
  // XXX -- 得判断 m_groups[group] 能不能配系统字符集用。

  if (!PostMessage(targetWindow, WM_INPUTLANGCHANGEREQUEST, sysCharSet ? 1 : 0, (LPARAM)m_groups[group])) {
    LOG_WARN(QT_TRANSLATE_NOOP("EngineLogMessages", "failed to post change language message"));
  }

  // XXX -- 故意留个短延迟，让目标窗口先处理完这条消息、再看到键盘事件。
  // 说不上为什么非得这样——消息按理是按顺序到的。但不延迟的话，
  // 我们的一部分键盘事件会凭空消失。
  Sleep(100);
}

KeyID MSWindowsKeyState::getKeyID(UINT virtualKey, KeyButton button) const
{
  // 有些虚拟键码数值相同。
  // VK_HANGUL == VK_KANA、VK_HANJA == VK_KANJI，都是切换输入法模式的。
  // 但对应的 X11 keysym 不一样，所以要区分开。
  if ((LOWORD(m_keyLayout) & 0xffffu) == 0x0412u) { // 0x0412 : Korean Locale ID
    if (virtualKey == VK_HANGUL || virtualKey == VK_HANJA) {
      // 用 Shift+空格切输入模式时扩展位不会置上，手动补上才能拿到对的按键 ID。
      button |= 0x100u;
    }
  }

  if ((button & 0x100u) != 0) {
    virtualKey += 0x100u;
  }
  return s_virtualKey[virtualKey];
}

UINT MSWindowsKeyState::mapButtonToVirtualKey(KeyButton button) const
{
  return m_buttonToVK[button];
}

KeyID MSWindowsKeyState::getIDForKey(
    synergy::KeyMap::KeyItem &, KeyButton button, UINT virtualKey, PBYTE keyState, HKL hkl
) const
{
  WCHAR unicode[2];
  int n = m_ToUnicodeEx(virtualKey, button, keyState, unicode, sizeof(unicode) / sizeof(unicode[0]), 0, hkl);
  KeyID id = static_cast<KeyID>(unicode[0]);

  switch (n) {
  case -1: {
    // 死键（dead key：按下后不直接出字符，要等下一个键组合）。往键盘上补一个空格，
    // 退出死键模式，之后用不同修饰键再调这个函数就不会受影响。

    BYTE emptyState[256] = {};
    n = m_ToUnicodeEx(VK_SPACE, 0, emptyState, unicode, sizeof(unicode) / sizeof(unicode[0]), 0, hkl);

    // 换个思路：也可以直接看返回的 unicode 缓冲里的死键字符，
    // 不靠 getDeadKey 提供映射。
    return synergy::KeyMap::getDeadKey(id);
  }
  default:
  case 0:
    // 没映射
    return kKeyNone;

  case 1:
    return id;

  case 2:
    // 缓冲里剩了个死键。以前这里会递归，但据说会栈溢出，
    // 所以现在直接返回没有键。
    return kKeyNone;
  }
}

void MSWindowsKeyState::addKeyEntry(synergy::KeyMap &keyMap, synergy::KeyMap::KeyItem &item)
{
  keyMap.addKeyEntry(item);
  if (item.m_group == 0) {
    m_keyToVKMap[item.m_id] = static_cast<UINT>(item.m_client);
  }
}
