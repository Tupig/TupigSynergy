/*
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "../app/MockEventQueue.h"
#include "IOSXKeyResource.h"
#include "OSXAutoTypes.h"
#include "OSXKeyState.h"
#include "base/Log.h"

#include <QTest>
#include <array>
#include <span>
#include <type_traits>
#include <utility>

class OSXKeyEventConversionTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void buildsNativeLayoutWithPlatformSpecialKeys()
  {
    MockEventQueue events;
    synergy::KeyMap keyMap;
    OSXKeyState state(&events, keyMap, {}, false);
    state.updateKeyMap();
    QVERIFY(keyMap.getNumGroups() > 0);

    constexpr std::array<std::pair<KeyID, int>, 3> specialKeys{
        {{kKeyLeft, kVK_LeftArrow}, {kKeyF5, kVK_F5}, {kKeyKP_Add, kVK_ANSI_KeypadPlus}}
    };
    for (int32_t group = 0; group < keyMap.getNumGroups(); ++group) {
      for (const auto &[key, virtualKey] : specialKeys) {
        const auto *entry = keyMap.findCompatibleKey(key, group, 0, KeyModifierShift | KeyModifierAlt);
        QVERIFY(entry);
        QCOMPARE(entry->size(), std::size_t{1});
        QCOMPARE(entry->front().m_button, static_cast<KeyButton>(virtualKey + 1));
      }
      QVERIFY(keyMap.isHalfDuplex(kKeyCapsLock, static_cast<KeyButton>(kVK_CapsLock + 1)));
    }
  }

  void convertsSpecialKeyWithoutConsultingLayout()
  {
    MockEventQueue events;
    OSXKeyState state(&events, {}, false);
    state.onKey(kVK_Shift + 1, true, KeyModifierShift | KeyModifierAltGr);
    using EventPtr = std::unique_ptr<std::remove_pointer_t<CGEventRef>, CFDeallocator>;
    const EventPtr press(CGEventCreateKeyboardEvent(nullptr, kVK_LeftArrow, true), CFRelease);
    QVERIFY(press);

    OSXKeyState::KeyIDs keys{kKeyReturn};
    KeyModifierMask modifiers = 0;
    const auto button = static_cast<KeyButton>(kVK_LeftArrow + 1);
    QCOMPARE(state.mapKeyFromEvent(keys, &modifiers, press.get()), button);
    QCOMPARE(keys, OSXKeyState::KeyIDs{kKeyLeft});
    QCOMPARE(modifiers, KeyModifierMask(KeyModifierShift));
    QCOMPARE(state.mapKeyFromEvent(keys, nullptr, press.get()), button);
    QCOMPARE(keys, OSXKeyState::KeyIDs{kKeyLeft});
  }

  void tracksNativeModifierTransitionsInShadowState()
  {
    MockEventQueue events;
    OSXKeyState state(&events, {}, false);
    int target = 0;
    constexpr KeyModifierMask active = KeyModifierShift | KeyModifierControl | KeyModifierAlt | KeyModifierSuper |
                                       KeyModifierCapsLock | KeyModifierNumLock;
    constexpr std::array<KeyButton, 6> buttons{kVK_Shift + 1,   kVK_Control + 1,  kVK_Option + 1,
                                               kVK_Command + 1, kVK_CapsLock + 1, kVK_ANSI_KeypadClear + 1};

    state.handleModifierKeys(&target, 0, active);
    QCOMPARE(state.getActiveModifiers(), active);
    for (const auto button : buttons) {
      QVERIFY(state.isKeyDown(button));
    }

    state.handleModifierKeys(&target, active, KeyModifierShift);
    QCOMPARE(state.getActiveModifiers(), KeyModifierMask(KeyModifierShift));
    QVERIFY(state.isKeyDown(buttons.front()));
    for (const auto button : std::span{buttons}.subspan(1)) {
      QVERIFY(!state.isKeyDown(button));
    }

    state.handleModifierKeys(&target, KeyModifierShift, 0);
    QCOMPARE(state.getActiveModifiers(), KeyModifierMask(0));
    QVERIFY(!state.isKeyDown(buttons.front()));
  }

  void convertsOrdinaryKeyWithOptionalModifierOutput_data()
  {
    QTest::addColumn<quint64>("flags");
    QTest::addColumn<bool>("expectsAltGr");
    QTest::newRow("plain") << quint64(0) << true;
    QTest::newRow("command-option-shortcut") << quint64(kCGEventFlagMaskCommand | kCGEventFlagMaskAlternate) << false;
    QTest::newRow("control-option-shortcut") << quint64(kCGEventFlagMaskControl | kCGEventFlagMaskAlternate) << false;
  }

  void convertsOrdinaryKeyWithOptionalModifierOutput()
  {
    QFETCH(quint64, flags);
    QFETCH(bool, expectsAltGr);
    const AutoTISInputSourceRef layout(TISCopyCurrentKeyboardLayoutInputSource(), CFRelease);
    if (!layout)
      QSKIP("No current keyboard layout is available");
    const auto data = static_cast<CFDataRef>(TISGetInputSourceProperty(layout.get(), kTISPropertyUnicodeKeyLayoutData));
    if (!data || CFDataGetLength(data) == 0)
      QSKIP("The current keyboard layout has no Unicode resource");

    const auto resource = reinterpret_cast<const UCKeyboardLayout *>(CFDataGetBytePtr(data));
    std::array<UniChar, 2> chars{};
    UniCharCount count = 0;
    uint32_t deadKey = 0;
    const auto status = UCKeyTranslate(
        resource, kVK_ANSI_A, kUCKeyActionDown, 0, LMGetKbdType(), 0, &deadKey, chars.size(), &count, chars.data()
    );
    if (status != noErr || count != 1 || chars.front() < 0x20 || chars.front() >= 0xe000)
      QSKIP("The active keyboard layout does not produce a plain character for this virtual key");

    MockEventQueue events;
    const OSXKeyState state(&events, {}, false);
    using EventPtr = std::unique_ptr<std::remove_pointer_t<CGEventRef>, CFDeallocator>;
    const EventPtr press(CGEventCreateKeyboardEvent(nullptr, kVK_ANSI_A, true), CFRelease);
    QVERIFY(press);
    CGEventSetFlags(press.get(), static_cast<CGEventFlags>(flags));
    const auto button = static_cast<KeyButton>(kVK_ANSI_A + 1);
    const OSXKeyState::KeyIDs expected{IOSXKeyResource::unicharToKeyID(chars.front())};
    QVERIFY(expected.front() != kKeyNone);

    OSXKeyState::KeyIDs keys;
    KeyModifierMask modifiers = KeyModifierAltGr;
    QCOMPARE(state.mapKeyFromEvent(keys, &modifiers, press.get()), button);
    QCOMPARE(keys, expected);
    QCOMPARE((modifiers & KeyModifierAltGr) != 0, expectsAltGr);
    QCOMPARE(state.mapKeyFromEvent(keys, nullptr, press.get()), button);
    QCOMPARE(keys, expected);

    const EventPtr release(CGEventCreateKeyboardEvent(nullptr, kVK_ANSI_A, false), CFRelease);
    QVERIFY(release);
    CGEventSetFlags(release.get(), static_cast<CGEventFlags>(flags));
    QCOMPARE(state.mapKeyFromEvent(keys, &modifiers, release.get()), button);
    QCOMPARE(keys, OSXKeyState::KeyIDs{kKeyNone});
    QVERIFY((modifiers & KeyModifierAltGr) == 0);
  }

private:
  Log m_log;
};

QTEST_GUILESS_MAIN(OSXKeyEventConversionTests)
#include "OSXKeyEventConversionTests.moc"
