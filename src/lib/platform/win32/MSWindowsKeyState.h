/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2003 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include "KeyState.h"

#include <string>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

class Event;
class EventQueueTimer;
class MSWindowsDesks;
class IEventQueue;

//! Microsoft Windows 的按键映射器
/*!
这个类把 KeyID 映射成按键动作。
*/
class MSWindowsKeyState : public KeyState
{
public:
  MSWindowsKeyState(
      MSWindowsDesks *desks, void *eventTarget, IEventQueue *events, std::vector<std::string> layouts,
      bool isLangSyncEnabled
  );
  MSWindowsKeyState(
      MSWindowsDesks *desks, void *eventTarget, IEventQueue *events, synergy::KeyMap &keyMap,
      std::vector<std::string> layouts, bool isLangSyncEnabled
  );
  virtual ~MSWindowsKeyState();

  //! @name 修改器
  //@{

  //! 处理屏幕停用
  /*!
  屏幕停用时调用。处理平台的各种坑要用到它。
  */
  void disable();

  //! 设置活动键盘布局
  /*!
  查询键盘时使用 \p keyLayout。
  */
  void setKeyLayout(HKL keyLayout);

  //! 测试并设置连击状态
  /*!
  给定键正在自动连击（autorepeat：按住不放系统自动重复发键）就返回 true，
  并更新内部状态。
  */
  bool testAutoRepeat(bool press, bool isRepeat, KeyButton);

  //! 记住修饰键状态
  /*!
  记下当前的非切换型修饰键状态。
  */
  void saveModifiers();

  //! 设置生效的修饰键状态
  /*!
  \p enable 为 \c true 时，把非切换型修饰键状态临时换成上一次
  \c saveModifiers 存下来的状态；为 \c false 时恢复成当前状态。
  这是给「光标在副屏上、要在主屏合成按键」用的。光标在副屏上时，
  我们捕获所有非切换型修饰键状态，只在内部跟踪、不下发。于是
  假如 Alt+F1 要合成 Alt+X，我们不能只合成 X，还得连 Alt 一起合成——
  尽管内部修饰键状态显示 Alt 按着，但本地应用根本没收到过
  Alt 按下的事件。
  */
  void useSavedModifiers(bool enable);

  //@}
  //! @name 访问器
  //@{

  //! 虚拟键码映射成按钮
  /*!
  返回 \p virtualKey 对应的按钮。
  */
  KeyButton virtualKeyToButton(UINT virtualKey) const;

  //! The two-character language code used by the sharing protocol, if available.
  static std::string languageForLayout(HKL layout);

  //! 把按键事件映射成按键
  /*!
  把按键事件转成 KeyID，并把影子修饰键状态转成修饰键掩码。
  */
  KeyID mapKeyFromEvent(WPARAM charAndVirtKey, LPARAM info, KeyModifierMask *maskOut) const;

  //! 检查键盘分组有没有变化
  /*!
  上一次 updateKeys() 之后，键盘分组的数量或顺序变了才返回 true。
  */
  bool didGroupsChange() const;

  //! 按键映射成虚拟键码
  /*!
  返回 \p key 对应的虚拟键码，没有就返回 0。
  */
  UINT mapKeyToVirtualKey(KeyID key) const;

  //! 虚拟键码加按钮映射成 KeyID
  /*!
  返回虚拟键码 \p virtualKey 加按钮 \p button（button 要带上扩展键位）
  对应的 KeyID，没有这个键就返回 kKeyNone。
  */
  KeyID getKeyID(UINT virtualKey, KeyButton button) const;

  //! 按钮映射成虚拟键码
  /*!
  返回按钮 \p button（要带上扩展键位）对应的虚拟键码，
  没有这个键就返回 kKeyNone。
  */
  UINT mapButtonToVirtualKey(KeyButton button) const;

  //@}

  // IKeyState 接口实现
  void fakeKeyDown(KeyID id, KeyModifierMask mask, KeyButton button, const std::string &lang) override;
  bool fakeKeyRepeat(KeyID id, KeyModifierMask mask, int32_t count, KeyButton button, const std::string &lang) override;
  bool fakeCtrlAltDel() override;
  KeyModifierMask pollActiveModifiers() const override;
  int32_t pollActiveGroup() const override;
  void pollPressedKeys(KeyButtonSet &pressedKeys) const override;

  // KeyState 接口实现
  void onKey(KeyButton button, bool down, KeyModifierMask newState) override;
  void sendKeyEvent(
      void *target, bool press, bool isAutoRepeat, KeyID key, KeyModifierMask mask, int32_t count, KeyButton button
  ) override;

  // 单元测试用的访问器
  KeyButton getLastDown() const
  {
    return m_lastDown;
  }
  void setLastDown(KeyButton value)
  {
    m_lastDown = value;
  }
  KeyModifierMask getSavedModifiers() const
  {
    return m_savedModifiers;
  }
  void setSavedModifiers(KeyModifierMask value)
  {
    m_savedModifiers = value;
  }

protected:
  // KeyState 接口实现
  void getKeyMap(synergy::KeyMap &keyMap) override;
  void fakeKey(const Keystroke &keystroke) override;
  KeyModifierMask &getActiveModifiersRValue() override;

private:
  using GroupList = std::vector<HKL>;

  bool getGroups(GroupList &) const;
  void setWindowGroup(int32_t group);

  KeyID getIDForKey(synergy::KeyMap::KeyItem &item, KeyButton button, UINT virtualKey, PBYTE keyState, HKL hkl) const;

  void addKeyEntry(synergy::KeyMap &keyMap, synergy::KeyMap::KeyItem &item);

  void init();

private:
  MSWindowsKeyState(const MSWindowsKeyState &) = delete;
  MSWindowsKeyState &operator=(const MSWindowsKeyState &) = delete;

private:
  using GroupMap = std::map<HKL, int32_t>;
  using KeyToVKMap = std::map<KeyID, UINT>;

  void *m_eventTarget;
  MSWindowsDesks *m_desks;
  HKL m_keyLayout;
  UINT m_buttonToVK[512];
  UINT m_buttonToNumpadVK[512];
  KeyButton m_virtualKeyToButton[256];
  KeyToVKMap m_keyToVKMap;
  IEventQueue *m_events;

  // 用来检查并修正按键状态的定时器
  EventQueueTimer *m_fixTimer;

  // 分组（也就是键盘布局）
  GroupList m_groups;
  GroupMap m_groupMap;

  // 我们最后一次发出按下事件的那个按钮。如果最后一个按键事件
  // 是松开，它就是 0。低层键盘钩子分辨不出事件是不是连击，
  // 所以我们靠它来合成连击。
  KeyButton m_lastDown;

  // 修饰键跟踪
  bool m_useSavedModifiers;
  KeyModifierMask m_savedModifiers;
  KeyModifierMask m_originalSavedModifiers;

  // 指向 ToUnicodeEx。win95 家族上它是 nullptr。
  typedef int(WINAPI *ToUnicodeEx_t)(
      UINT wVirtKey, UINT wScanCode, PBYTE lpKeyState, LPWSTR pwszBuff, int cchBuff, UINT wFlags, HKL dwhkl
  );
  ToUnicodeEx_t m_ToUnicodeEx;

  static const KeyID s_virtualKey[];
};
