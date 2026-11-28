/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "OSXAutoTypes.h"
#include "OSXUchrKeyResource.h"

#include <QTest>

class OSXKeyResourceTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void missingLayoutIsInvalid()
  {
    const OSXUchrKeyResource resource(nullptr, 0);
    QVERIFY(!resource.isValid());
  }

  void readsAppleUsLayoutWithoutChangingInputSource()
  {
    const void *keys[]{kTISPropertyInputSourceID};
    const void *values[]{CFSTR("com.apple.keylayout.US")};
    const AutoCFDictionary filter(
        CFDictionaryCreate(
            kCFAllocatorDefault, keys, values, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks
        ),
        CFRelease
    );
    QVERIFY(filter);
    const AutoCFArray layouts(TISCreateInputSourceList(filter.get(), true), CFRelease);
    QVERIFY(layouts);
    QVERIFY(CFArrayGetCount(layouts.get()) > 0);
    const auto layout = static_cast<TISInputSourceRef>(const_cast<void *>(CFArrayGetValueAtIndex(layouts.get(), 0)));
    const auto data = static_cast<CFDataRef>(TISGetInputSourceProperty(layout, kTISPropertyUnicodeKeyLayoutData));
    QVERIFY(data);
    QVERIFY(CFDataGetLength(data) > 0);

    const OSXUchrKeyResource resource(CFDataGetBytePtr(data), LMGetKbdType());
    QVERIFY(resource.isValid());
    QVERIFY(resource.getNumButtons() > kVK_ANSI_E);
    QVERIFY(resource.getNumButtons() > kVK_Space);
    QCOMPARE(resource.getNumModifierCombinations(), 32u);
    const auto base = resource.getTableForModifier(0);
    const auto shift = resource.getTableForModifier(shiftKey >> 8);
    const auto option = resource.getTableForModifier(optionKey >> 8);
    QVERIFY(base < resource.getNumTables());
    QVERIFY(shift < resource.getNumTables());
    QVERIFY(option < resource.getNumTables());
    QVERIFY(resource.getTableForModifier(256) < resource.getNumTables());
    QCOMPARE(resource.getKey(base, kVK_ANSI_A), KeyID('a'));
    QCOMPARE(resource.getKey(shift, kVK_ANSI_A), KeyID('A'));
    QCOMPARE(resource.getKey(base, kVK_Space), KeyID(' '));
    QCOMPARE(resource.getKey(base, kVK_Return), kKeyReturn);
    QCOMPARE(resource.getKey(option, kVK_ANSI_E), kKeyDeadAcute);
  }

  void mapsNativeControlCharacters()
  {
    QCOMPARE(IOSXKeyResource::getKeyID(0), kKeyNone);
    QCOMPARE(IOSXKeyResource::getKeyID('z'), KeyID('z'));
    QCOMPARE(IOSXKeyResource::getKeyID(0x01), kKeyHome);
    QCOMPARE(IOSXKeyResource::getKeyID(0x02), kKeyKP_Enter);
    QCOMPARE(IOSXKeyResource::getKeyID(0x03), kKeyKP_Enter);
    QCOMPARE(IOSXKeyResource::getKeyID(0x04), kKeyEnd);
    QCOMPARE(IOSXKeyResource::getKeyID(0x05), kKeyHelp);
    QCOMPARE(IOSXKeyResource::getKeyID(0x06), kKeyNone);
    QCOMPARE(IOSXKeyResource::getKeyID(0x08), kKeyBackSpace);
    QCOMPARE(IOSXKeyResource::getKeyID(0x09), kKeyTab);
    QCOMPARE(IOSXKeyResource::getKeyID(0x0b), kKeyPageUp);
    QCOMPARE(IOSXKeyResource::getKeyID(0x0c), kKeyPageDown);
    QCOMPARE(IOSXKeyResource::getKeyID(0x0d), kKeyReturn);
    QCOMPARE(IOSXKeyResource::getKeyID(0x10), kKeyNone);
    QCOMPARE(IOSXKeyResource::getKeyID(0x1b), kKeyEscape);
    QCOMPARE(IOSXKeyResource::getKeyID(0x1c), kKeyLeft);
    QCOMPARE(IOSXKeyResource::getKeyID(0x1d), kKeyRight);
    QCOMPARE(IOSXKeyResource::getKeyID(0x1e), kKeyUp);
    QCOMPARE(IOSXKeyResource::getKeyID(0x1f), kKeyDown);
    QCOMPARE(IOSXKeyResource::getKeyID(0x7f), kKeyDelete);
  }
};

QTEST_GUILESS_MAIN(OSXKeyResourceTests)
#include "OSXKeyResourceTests.moc"
