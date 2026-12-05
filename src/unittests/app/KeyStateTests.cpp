/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Chris Rizzitello <https://github.com/Tupig/Tupig_synergy/issues>
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2011 Nick Bolton
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "KeyStateTests.h"
#include "KeyMap.h"
#include "base/EventQueue.h"
#include "common/PlatformInfo.h"

#include "MockEventQueue.h"
#include "MockKeyMap.h"
#include "MockKeyState.h"

#include <vector>

namespace {
struct ButtonEvent
{
  KeyButton button;
  bool press;
  bool repeat;
  uint32_t client;
  bool operator==(const ButtonEvent &) const = default;
};

using ButtonEvents = std::vector<ButtonEvent>;

// Capture the platform boundary as data; never create a native keyboard implementation.
class RecordingKeyState : public MockKeyState
{
public:
  using MockKeyState::MockKeyState;

  void fakeKey(const Keystroke &stroke) override
  {
    if (stroke.m_type != Keystroke::KeyType::Button) {
      QFAIL("Expected only button keystrokes from the single-group test map");
    }
    const auto &button = stroke.m_data.m_button;
    buttons.push_back({button.m_button, button.m_press, button.m_repeat, button.m_client});
  }

  bool fakeMediaKey(KeyID id) override
  {
    media.push_back(id);
    return true;
  }

  ButtonEvents buttons;
  std::vector<KeyID> media;
};
} // namespace

void KeyStateTests::initTestCase()
{
  m_arch.init();
}

void KeyStateTests::keyDown()
{
  synergy::KeyMap keyMap;
  EventQueue eventQueue;
  MockKeyState keyState(eventQueue, keyMap);

  keyState.onKey(1, true, KeyModifierAlt);

  QVERIFY(keyState.getKeyState(1));
}

void KeyStateTests::keyUp()
{
  MockEventQueue eventQueue;
  MockKeyState keyState(eventQueue, m_keymap);
  QVERIFY(!keyState.getKeyState(1));
}

void KeyStateTests::invalidKey()
{
  MockEventQueue eventQueue;
  MockKeyState keyState(eventQueue, m_keymap);

  keyState.onKey(0, true, KeyModifierAlt);

  QVERIFY(!keyState.getKeyState(0));
}

void KeyStateTests::onKey_aKeyDown_keyStateOne()
{
  MockEventQueue eventQueue;
  MockKeyState keyState(eventQueue, m_keymap);

  keyState.onKey(1, true, KeyModifierAlt);

  QVERIFY(keyState.getKeyState(1));
}

void KeyStateTests::onKey_aKeyUp_keyStateZero()
{
  MockEventQueue eventQueue;
  MockKeyState keyState(eventQueue, m_keymap);

  keyState.onKey(1, false, KeyModifierAlt);

  QVERIFY(!keyState.getKeyState(1));
}

void KeyStateTests::onKey_invalidKey_keyStateZero()
{
  MockEventQueue eventQueue;
  MockKeyState keyState(eventQueue, m_keymap);

  keyState.onKey(0, true, KeyModifierAlt);

  QVERIFY(!keyState.getKeyState(0));
}

void KeyStateTests::updateKeyState_pollDoesNothing_keyNotSet()
{
  MockEventQueue eventQueue;
  MockKeyState keyState(eventQueue, m_keymap);

  keyState.updateKeyState();

  QVERIFY(!keyState.isKeyDown(1));
}

void KeyStateTests::updateKeyState_activeModifiers_maskNotSet()
{
  MockEventQueue eventQueue;
  MockKeyState keyState(eventQueue, m_keymap);

  keyState.updateKeyState();

  QCOMPARE(0, keyState.getActiveModifiers());
}

void KeyStateTests::fakeKeyRepeat_invalidKey_returnsFalse()
{
  MockEventQueue eventQueue;
  MockKeyState keyState(eventQueue, m_keymap);

  QVERIFY(!keyState.fakeKeyRepeat(0, 0, 0, 0, "en"));
}

void KeyStateTests::fakeKeyUp_buttonNotDown_returnsFalse()
{
  MockEventQueue eventQueue;
  MockKeyState keyState(eventQueue, m_keymap);

  QVERIFY(!keyState.fakeKeyUp(0));
}

void KeyStateTests::isKeyDown_noKeysDown_returnsFalse()
{
  MockEventQueue eventQueue;
  MockKeyState keyState(eventQueue, m_keymap);

  QVERIFY(!keyState.isKeyDown(1));
}

void KeyStateTests::isKeyDown_keyDown_retrunsTrue()
{
  MockKeyMap keyMap;
  MockEventQueue eventQueue;
  MockKeyState keyState(eventQueue, keyMap);

  keyState.setPolledKeys({1});
  keyState.updateKeyState();

  QVERIFY(keyState.isKeyDown(1));
}

void KeyStateTests::updateKeyState_pollInsertsSingleKey_keyIsDown()
{
  MockKeyMap keyMap;
  MockEventQueue eventQueue;
  MockKeyState keyState(eventQueue, keyMap);

  keyState.setPolledKeys({1});
  keyState.updateKeyState();

  QVERIFY(keyState.isKeyDown(1));
}

void KeyStateTests::tracksMappedDownRepeatAndRelease()
{
  constexpr KeyButton local = 0x20;
  constexpr KeyButton remote = 0x40;
  constexpr uint32_t client = 0x71;
  synergy::KeyMap map;
  map.addKeyEntry({.m_id = 'a', .m_button = local, .m_client = client});
  map.finish();
  MockEventQueue queue;
  RecordingKeyState state(queue, map);

  state.fakeKeyDown('a', 0, remote, "en");
  QCOMPARE(state.buttons, (ButtonEvents{{local, true, false, client}}));
  QCOMPARE(state.getKeyState(local), 1);

  ButtonEvents repeat;
  if (synergy::platform::isWindows()) {
    repeat.push_back({local, false, true, client});
  }
  if (synergy::platform::isWindows() || synergy::platform::isMac()) {
    repeat.push_back({local, true, true, client});
  }
  state.buttons.clear();
  state.fakeKeyDown('a', 0, remote, "en");
  QCOMPARE(state.buttons, repeat);
  QCOMPARE(state.getKeyState(local), 1);

  state.buttons.clear();
  QVERIFY(state.fakeKeyRepeat('a', 0, 2, remote, "en"));
  auto twice = repeat;
  twice.insert(twice.end(), repeat.begin(), repeat.end());
  QCOMPARE(state.buttons, twice);
  QCOMPARE(state.getKeyState(local), 1);

  state.buttons.clear();
  QVERIFY(state.fakeKeyRepeat('a', 0, 0, remote, "en"));
  QVERIFY(!state.fakeKeyRepeat('z', 0, 1, remote, "en"));
  QVERIFY(!state.fakeKeyRepeat(kKeySetModifiers, 0, 1, remote, "en"));
  QVERIFY(state.buttons.empty());
  QVERIFY(state.isKeyDown(local));

  QVERIFY(state.fakeKeyUp(remote));
  QCOMPARE(state.buttons, (ButtonEvents{{local, false, false, client}}));
  QVERIFY(!state.isKeyDown(local));
  QVERIFY(!state.fakeKeyUp(remote));
  QCOMPARE(state.buttons.size(), 1u);
}

void KeyStateTests::handlesUnmappedAndIgnoredKeysWithoutKeyOutput()
{
  constexpr KeyButton toggle = 0x21;
  constexpr KeyButton remote = 0x41;
  synergy::KeyMap map;
  map.addKeyEntry({.m_id = kKeyCapsLock, .m_button = toggle, .m_generates = KeyModifierCapsLock, .m_lock = true});
  map.finish();
  MockEventQueue queue;
  RecordingKeyState state(queue, map);

  state.fakeKeyDown('z', 0, remote, "en");
  state.fakeKeyDown(kKeyCapsLock, 0, remote, "en");
  QVERIFY(state.buttons.empty());
  QVERIFY(state.media.empty());
  QVERIFY(!state.isKeyDown(toggle));

  state.fakeKeyDown(kKeyAudioDown, 0, remote, "en");
  QCOMPARE(state.media, (std::vector<KeyID>{kKeyAudioDown}));
  QVERIFY(state.buttons.empty());
  QVERIFY(!state.fakeKeyUp(remote));
}

void KeyStateTests::replacesHalfDuplexModifierPolicy()
{
  constexpr KeyButton button = 0x22;
  synergy::KeyMap map;
  MockEventQueue queue;
  MockKeyState state(queue, map);

  state.setHalfDuplexMask(KeyModifierCapsLock | KeyModifierNumLock | KeyModifierScrollLock);
  QVERIFY(map.isHalfDuplex(kKeyCapsLock, button));
  QVERIFY(map.isHalfDuplex(kKeyNumLock, button));
  QVERIFY(map.isHalfDuplex(kKeyScrollLock, button));
  QVERIFY(!map.isHalfDuplex('a', button));

  state.setHalfDuplexMask(KeyModifierNumLock);
  QVERIFY(!map.isHalfDuplex(kKeyCapsLock, button));
  QVERIFY(map.isHalfDuplex(kKeyNumLock, button));
  QVERIFY(!map.isHalfDuplex(kKeyScrollLock, button));

  state.setHalfDuplexMask(0);
  QVERIFY(!map.isHalfDuplex(kKeyNumLock, button));
}

void KeyStateTests::keepsModifierActiveUntilItsLastButtonIsReleased()
{
  constexpr KeyButton left = 0x23;
  constexpr KeyButton right = 0x24;
  constexpr KeyButton letter = 0x25;
  constexpr KeyButton remoteLeft = 0x43;
  constexpr KeyButton remoteRight = 0x44;
  constexpr KeyButton remoteLetter = 0x45;
  synergy::KeyMap map;
  map.addKeyEntry({.m_id = kKeyShift_L, .m_button = left, .m_generates = KeyModifierShift});
  map.addKeyEntry({.m_id = kKeyShift_R, .m_button = right, .m_generates = KeyModifierShift});
  map.addKeyEntry({.m_id = 'a', .m_button = letter});
  map.finish();
  MockEventQueue queue;
  RecordingKeyState state(queue, map);

  state.fakeKeyDown(kKeyShift_L, 0, remoteLeft, "en");
  state.fakeKeyDown(kKeyShift_R, KeyModifierShift, remoteRight, "en");
  QVERIFY(state.isKeyDown(left));
  QVERIFY(state.isKeyDown(right));
  QCOMPARE(state.getActiveModifiers(), KeyModifierMask{KeyModifierShift});

  QVERIFY(state.fakeKeyUp(remoteLeft));
  QVERIFY(!state.isKeyDown(left));
  QVERIFY(state.isKeyDown(right));
  QCOMPARE(state.getActiveModifiers(), KeyModifierMask{KeyModifierShift});

  state.fakeKeyDown('a', KeyModifierShift, remoteLetter, "en");
  QVERIFY(state.fakeKeyUp(remoteLetter));
  QCOMPARE(state.getActiveModifiers(), KeyModifierMask{KeyModifierShift});

  QVERIFY(state.fakeKeyUp(remoteRight));
  QVERIFY(!state.isKeyDown(right));
  QCOMPARE(state.getActiveModifiers(), KeyModifierMask{});
}

void KeyStateTests::appliesModifierCommandsWithoutBindingARemoteButton()
{
  constexpr KeyButton control = 0x26;
  constexpr KeyButton remote = 0x46;
  constexpr uint32_t client = 0x76;
  synergy::KeyMap map;
  map.addKeyEntry({.m_id = kKeyControl_L, .m_button = control, .m_generates = KeyModifierControl, .m_client = client});
  map.finish();
  MockEventQueue queue;
  RecordingKeyState state(queue, map);

  state.fakeKeyDown(kKeySetModifiers, KeyModifierControl, remote, "en");
  QCOMPARE(state.buttons, (ButtonEvents{{control, true, false, client}}));
  QVERIFY(state.isKeyDown(control));
  QCOMPARE(state.getActiveModifiers(), KeyModifierMask{KeyModifierControl});
  QVERIFY(!state.fakeKeyUp(remote));

  state.fakeKeyDown(kKeyClearModifiers, KeyModifierControl, remote, "en");
  QCOMPARE(state.buttons, (ButtonEvents{{control, true, false, client}, {control, false, false, client}}));
  QVERIFY(!state.isKeyDown(control));
  QCOMPARE(state.getActiveModifiers(), KeyModifierMask{});
  QVERIFY(!state.fakeKeyUp(remote));
}

void KeyStateTests::releasesOnlySyntheticKeysDuringBulkReset()
{
  constexpr KeyButton first = 0x27;
  constexpr KeyButton second = 0x28;
  constexpr KeyButton physical = 0x29;
  constexpr KeyButton remoteFirst = 0x47;
  constexpr KeyButton remoteSecond = 0x48;
  synergy::KeyMap map;
  map.addKeyEntry({.m_id = 'a', .m_button = first, .m_client = 0x77});
  map.addKeyEntry({.m_id = 'b', .m_button = second, .m_client = 0x78});
  map.finish();
  MockEventQueue queue;
  RecordingKeyState state(queue, map);

  state.setPolledKeys({physical});
  state.updateKeyState();
  QVERIFY(state.isKeyDown(physical));
  state.fakeKeyDown('a', 0, remoteFirst, "en");
  state.fakeKeyDown('b', 0, remoteSecond, "en");
  QVERIFY(state.isKeyDown(first));
  QVERIFY(state.isKeyDown(second));

  state.buttons.clear();
  state.fakeAllKeysUp();
  QCOMPARE(state.buttons, (ButtonEvents{{first, false, false, 0x77}, {second, false, false, 0x78}}));
  QVERIFY(!state.isKeyDown(first));
  QVERIFY(!state.isKeyDown(second));
  QVERIFY(state.isKeyDown(physical));
  QVERIFY(!state.fakeKeyUp(remoteFirst));
  QVERIFY(!state.fakeKeyUp(remoteSecond));

  state.buttons.clear();
  state.fakeAllKeysUp();
  QVERIFY(state.buttons.empty());
  QVERIFY(state.isKeyDown(physical));
}

QTEST_MAIN(KeyStateTests)
