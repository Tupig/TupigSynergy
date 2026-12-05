/*
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "../app/MockEventQueue.h"
#include "OSXKeyState.h"
#include "base/Log.h"

#include <IOKit/hidsystem/IOLLEvent.h>
#include <QTest>

class OSXKeyOutputFlagsTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void projectsIndividualModifierPressAndRelease_data()
  {
    QTest::addColumn<quint16>("virtualKey");
    QTest::addColumn<quint64>("standard");
    QTest::addColumn<quint64>("device");
    QTest::newRow("shift") << quint16(kVK_Shift) << quint64(kCGEventFlagMaskShift) << quint64(NX_DEVICELSHIFTKEYMASK);
    QTest::newRow("control") << quint16(kVK_Control) << quint64(kCGEventFlagMaskControl)
                             << quint64(NX_DEVICELCTLKEYMASK);
    QTest::newRow("option") << quint16(kVK_Option) << quint64(kCGEventFlagMaskAlternate)
                            << quint64(NX_DEVICELALTKEYMASK);
    QTest::newRow("command") << quint16(kVK_Command) << quint64(kCGEventFlagMaskCommand)
                             << quint64(NX_DEVICELCMDKEYMASK);
    QTest::newRow("caps-lock") << quint16(kVK_CapsLock) << quint64(kCGEventFlagMaskAlphaShift) << quint64(0);
  }

  void projectsIndividualModifierPressAndRelease()
  {
    QFETCH(quint16, virtualKey);
    QFETCH(quint64, standard);
    QFETCH(quint64, device);
    MockEventQueue events;
    OSXKeyState state(&events, {}, false);

    QCOMPARE(state.getModifierStateAsOSXFlags(), CGEventFlags{});
    QCOMPARE(state.getKeyboardEventFlags(), CGEventFlags{});

    state.setKeyboardModifiers(virtualKey, true);
    QCOMPARE(state.getModifierStateAsOSXFlags(), CGEventFlags(standard));
    QCOMPARE(state.getKeyboardEventFlags(), CGEventFlags(standard | device));

    state.setKeyboardModifiers(virtualKey, false);
    QCOMPARE(state.getModifierStateAsOSXFlags(), CGEventFlags{});
    QCOMPARE(state.getKeyboardEventFlags(), CGEventFlags{});
  }

  void suppressesOnlyDeviceFlagsWhileCapsLockIsHeld()
  {
    MockEventQueue events;
    OSXKeyState state(&events, {}, false);
    constexpr CGEventFlags standard = kCGEventFlagMaskShift | kCGEventFlagMaskAlternate;
    constexpr CGEventFlags device = NX_DEVICELSHIFTKEYMASK | NX_DEVICELALTKEYMASK;

    state.setKeyboardModifiers(kVK_Shift, true);
    state.setKeyboardModifiers(kVK_Option, true);
    QCOMPARE(state.getModifierStateAsOSXFlags(), standard);
    QCOMPARE(state.getKeyboardEventFlags(), standard | device);

    state.setKeyboardModifiers(kVK_CapsLock, true);
    QCOMPARE(state.getModifierStateAsOSXFlags(), standard | kCGEventFlagMaskAlphaShift);
    QCOMPARE(state.getKeyboardEventFlags(), standard | kCGEventFlagMaskAlphaShift);

    state.setKeyboardModifiers(kVK_CapsLock, false);
    QCOMPARE(state.getModifierStateAsOSXFlags(), standard);
    QCOMPARE(state.getKeyboardEventFlags(), standard | device);

    state.setKeyboardModifiers(kVK_Shift, false);
    QCOMPARE(state.getModifierStateAsOSXFlags(), CGEventFlags(kCGEventFlagMaskAlternate));
    QCOMPARE(state.getKeyboardEventFlags(), CGEventFlags(kCGEventFlagMaskAlternate | NX_DEVICELALTKEYMASK));

    state.setKeyboardModifiers(kVK_Option, false);
    QCOMPARE(state.getModifierStateAsOSXFlags(), CGEventFlags{});
    QCOMPARE(state.getKeyboardEventFlags(), CGEventFlags{});
  }

  void nonmodifierDoesNotChangeHeldFlags()
  {
    MockEventQueue events;
    OSXKeyState state(&events, {}, false);
    constexpr CGEventFlags standard = kCGEventFlagMaskShift;
    constexpr CGEventFlags effective = standard | NX_DEVICELSHIFTKEYMASK;
    state.setKeyboardModifiers(kVK_Shift, true);

    for (const bool down : {true, false}) {
      state.setKeyboardModifiers(kVK_ANSI_A, down);
      QCOMPARE(state.getModifierStateAsOSXFlags(), standard);
      QCOMPARE(state.getKeyboardEventFlags(), effective);
    }
  }

private:
  Log m_log;
};

QTEST_APPLESS_MAIN(OSXKeyOutputFlagsTests)
#include "OSXKeyOutputFlagsTests.moc"
