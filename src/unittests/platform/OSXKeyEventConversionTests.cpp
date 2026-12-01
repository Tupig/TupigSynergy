/*
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "IOSXKeyResource.h"
#include "OSXAutoTypes.h"
#include "OSXKeyState.h"
#include "arch/Arch.h"
#include "base/EventQueue.h"
#include "base/Log.h"

#include <QTest>
#include <array>
#include <type_traits>

class OSXKeyEventConversionTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void convertsOrdinaryKeyWithOptionalModifierOutput()
  {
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

    Arch arch;
    Log log;
    EventQueue events;
    const OSXKeyState state(&events, {}, false);
    using EventPtr = std::unique_ptr<std::remove_pointer_t<CGEventRef>, CFDeallocator>;
    const EventPtr press(CGEventCreateKeyboardEvent(nullptr, kVK_ANSI_A, true), CFRelease);
    QVERIFY(press);
    CGEventSetFlags(press.get(), 0);
    const auto button = static_cast<KeyButton>(kVK_ANSI_A + 1);
    const OSXKeyState::KeyIDs expected{IOSXKeyResource::unicharToKeyID(chars.front())};
    QVERIFY(expected.front() != kKeyNone);

    OSXKeyState::KeyIDs keys;
    KeyModifierMask modifiers = 0;
    QCOMPARE(state.mapKeyFromEvent(keys, &modifiers, press.get()), button);
    QCOMPARE(keys, expected);
    QVERIFY(modifiers & KeyModifierAltGr);
    QCOMPARE(state.mapKeyFromEvent(keys, nullptr, press.get()), button);
    QCOMPARE(keys, expected);
  }
};

QTEST_GUILESS_MAIN(OSXKeyEventConversionTests)
#include "OSXKeyEventConversionTests.moc"
