/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "OSXScreen.h"

#include <QTest>

#include <cstddef>
#include <limits>

class OSXScreenInputTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void mapsMouseButtonIds_data()
  {
    QTest::addColumn<quint16>("synergyId");
    QTest::addColumn<quint16>("macId");
    QTest::newRow("left") << quint16(kButtonLeft) << quint16(kButtonLeft);
    QTest::newRow("middle") << quint16(kButtonMiddle) << quint16(kMacButtonMiddle);
    QTest::newRow("right") << quint16(kButtonRight) << quint16(kMacButtonRight);
    QTest::newRow("extra-0") << quint16(kButtonExtra0) << quint16(kButtonExtra0);
    QTest::newRow("extra-1") << quint16(kButtonExtra1) << quint16(kButtonExtra1);
  }

  void mapsMouseButtonIds()
  {
    QFETCH(quint16, synergyId);
    QFETCH(quint16, macId);
    QCOMPARE(OSXScreen::mapSynergyButtonToMac(synergyId), ButtonID(macId));
    QCOMPARE(OSXScreen::mapMacButtonToSynergy(macId), ButtonID(synergyId));
  }

  void rejectsUnsupportedButtonIds()
  {
    for (const quint16 id : {quint16(kButtonNone), quint16(kButtonExtra1 + 1), std::numeric_limits<quint16>::max()}) {
      QCOMPARE(OSXScreen::mapSynergyButtonToMac(id), kButtonNone);
      QCOMPARE(OSXScreen::mapMacButtonToSynergy(id), kButtonNone);
    }
  }

  void ordersHotKeyRecordsByKeyThenMask()
  {
    // Reference identity is exercised without registering a system hotkey.
    alignas(std::max_align_t) std::byte referenceStorage{};
    const auto reference = reinterpret_cast<EventHotKeyRef>(&referenceStorage);
    const OSXScreen::HotKeyItem earlierKey(7, 9);
    const OSXScreen::HotKeyItem lowerMask(8, 1);
    const OSXScreen::HotKeyItem higherMask(8, 2);
    const OSXScreen::HotKeyItem matchingRecord(reference, 8, 1);

    QVERIFY(earlierKey.getRef() == nullptr);
    QVERIFY(matchingRecord.getRef() == reference);
    QVERIFY(earlierKey < lowerMask);
    QVERIFY(!(lowerMask < earlierKey));
    QVERIFY(lowerMask < higherMask);
    QVERIFY(!(higherMask < lowerMask));
    QVERIFY(!(lowerMask < matchingRecord));
    QVERIFY(!(matchingRecord < lowerMask));
  }

  void tracksExplicitButtonPressesAndReturnsTheFirstHeld()
  {
    OSXScreen::MouseButtonState buttons;
    QVERIFY(!buttons.any());
    QCOMPARE(buttons.getFirstButtonDown(), int8_t(-1));

    buttons.set(4, OSXScreen::kMouseButtonDown);
    buttons.set(0, OSXScreen::kMouseButtonDown);
    QVERIFY(buttons.any());
    QVERIFY(buttons.test(0));
    QVERIFY(buttons.test(4));
    QCOMPARE(buttons.getFirstButtonDown(), int8_t(0));

    buttons.set(0, OSXScreen::kMouseButtonUp);
    QVERIFY(!buttons.test(0));
    QCOMPARE(buttons.getFirstButtonDown(), int8_t(4));

    buttons.set(4, OSXScreen::kMouseButtonDragged);
    QVERIFY(!buttons.test(4));
    QVERIFY(!buttons.any());
    QCOMPARE(buttons.getFirstButtonDown(), int8_t(-1));
  }

  void overwritesAndResetsTheHeldButtonMask()
  {
    OSXScreen::MouseButtonState buttons;
    buttons.set(0, OSXScreen::kMouseButtonDown);
    buttons.overwrite((uint32_t{1} << 2) | (uint32_t{1} << 5) | (uint32_t{1} << 31));
    for (uint32_t button = 0; button < NumButtonIDs; ++button) {
      QCOMPARE(buttons.test(button), button == 2 || button == 5);
    }
    QCOMPARE(buttons.getFirstButtonDown(), int8_t(2));

    buttons.overwrite(uint32_t{1} << 31);
    QVERIFY(!buttons.any());
    buttons.set(2, OSXScreen::kMouseButtonDown);
    buttons.reset();
    QVERIFY(!buttons.any());
    QCOMPARE(buttons.getFirstButtonDown(), int8_t(-1));
  }
};

QTEST_APPLESS_MAIN(OSXScreenInputTests)
#include "OSXScreenInputTests.moc"
