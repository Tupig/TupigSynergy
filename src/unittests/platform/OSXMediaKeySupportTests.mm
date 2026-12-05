/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "OSXMediaKeySupport.h"
#include "base/Log.h"

#import <AppKit/AppKit.h>
#import <IOKit/hidsystem/ev_keymap.h>

#include <QTest>

extern "C" int convertKeyIDToNXKeyType(KeyID id);

namespace {
CGEventRef makeMediaKeyEvent(uint32_t type, bool down, bool repeat, short subtype = 8)
{
  const int data = static_cast<int>((type << 16) | (down ? 0 : 0x100) | (repeat ? 0x1 : 0));
  NSEvent *event = [NSEvent otherEventWithType:NSEventTypeSystemDefined
                                      location:NSMakePoint(0, 0)
                                 modifierFlags:0xa00
                                     timestamp:0
                                  windowNumber:0
                                       context:nil
                                       subtype:subtype
                                         data1:data
                                         data2:-1];
  return CGEventCreateCopy(event.CGEvent);
}
} // namespace

class OSXMediaKeySupportTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void convertsOutboundMediaKeys_data()
  {
    QTest::addColumn<KeyID>("key");
    QTest::addColumn<int>("nativeType");
    QTest::newRow("audio-up") << kKeyAudioUp << int(NX_KEYTYPE_SOUND_UP);
    QTest::newRow("audio-down") << kKeyAudioDown << int(NX_KEYTYPE_SOUND_DOWN);
    QTest::newRow("brightness-up") << kKeyBrightnessUp << int(NX_KEYTYPE_BRIGHTNESS_UP);
    QTest::newRow("brightness-down") << kKeyBrightnessDown << int(NX_KEYTYPE_BRIGHTNESS_DOWN);
    QTest::newRow("mute") << kKeyAudioMute << int(NX_KEYTYPE_MUTE);
    QTest::newRow("eject") << kKeyEject << int(NX_KEYTYPE_EJECT);
    QTest::newRow("play") << kKeyAudioPlay << int(NX_KEYTYPE_PLAY);
    QTest::newRow("next") << kKeyAudioNext << int(NX_KEYTYPE_NEXT);
    QTest::newRow("previous") << kKeyAudioPrev << int(NX_KEYTYPE_PREVIOUS);
    QTest::newRow("no-key") << kKeyNone << -1;
    QTest::newRow("ordinary-key") << KeyID('a') << -1;
  }

  void convertsOutboundMediaKeys()
  {
    QFETCH(KeyID, key);
    QFETCH(int, nativeType);
    QCOMPARE(convertKeyIDToNXKeyType(key), nativeType);
  }

  void recognizesAndDecodesMediaKeys_data()
  {
    QTest::addColumn<quint32>("nativeType");
    QTest::addColumn<KeyID>("expectedKey");
    QTest::newRow("audio-up") << quint32(NX_KEYTYPE_SOUND_UP) << kKeyAudioUp;
    QTest::newRow("audio-down") << quint32(NX_KEYTYPE_SOUND_DOWN) << kKeyAudioDown;
    QTest::newRow("brightness-up") << quint32(NX_KEYTYPE_BRIGHTNESS_UP) << kKeyBrightnessUp;
    QTest::newRow("brightness-down") << quint32(NX_KEYTYPE_BRIGHTNESS_DOWN) << kKeyBrightnessDown;
    QTest::newRow("mute") << quint32(NX_KEYTYPE_MUTE) << kKeyAudioMute;
    QTest::newRow("eject") << quint32(NX_KEYTYPE_EJECT) << kKeyEject;
    QTest::newRow("play") << quint32(NX_KEYTYPE_PLAY) << kKeyAudioPlay;
    QTest::newRow("next") << quint32(NX_KEYTYPE_NEXT) << kKeyAudioNext;
    QTest::newRow("fast") << quint32(NX_KEYTYPE_FAST) << kKeyAudioNext;
    QTest::newRow("previous") << quint32(NX_KEYTYPE_PREVIOUS) << kKeyAudioPrev;
    QTest::newRow("rewind") << quint32(NX_KEYTYPE_REWIND) << kKeyAudioPrev;
  }

  void recognizesAndDecodesMediaKeys()
  {
    QFETCH(quint32, nativeType);
    QFETCH(KeyID, expectedKey);
    const auto event = makeMediaKeyEvent(nativeType, true, false);
    QVERIFY(event);
    const auto release = qScopeGuard([&] { CFRelease(event); });

    QVERIFY(isMediaKeyEvent(event));
    KeyID key = kKeyNone;
    bool down = false;
    bool repeat = true;
    QVERIFY(getMediaKeyEventInfo(event, &key, &down, &repeat));
    QCOMPARE(key, expectedKey);
    QVERIFY(down);
    QVERIFY(!repeat);
  }

  void decodesReleasedRepeatingMediaKeyAndOptionalOutputs()
  {
    const auto event = makeMediaKeyEvent(NX_KEYTYPE_PLAY, false, true);
    QVERIFY(event);
    const auto release = qScopeGuard([&] { CFRelease(event); });

    KeyID key = kKeyNone;
    bool down = true;
    bool repeat = false;
    QVERIFY(getMediaKeyEventInfo(event, &key, &down, &repeat));
    QCOMPARE(key, kKeyAudioPlay);
    QVERIFY(!down);
    QVERIFY(repeat);
    QVERIFY(getMediaKeyEventInfo(event, nullptr, nullptr, nullptr));
  }

  void rejectsEventsThatAreNotKnownMediaKeys()
  {
    const auto unknown = makeMediaKeyEvent(0xffff, true, false);
    QVERIFY(unknown);
    const auto releaseUnknown = qScopeGuard([&] { CFRelease(unknown); });
    QVERIFY(!isMediaKeyEvent(unknown));

    const auto wrongSubtype = makeMediaKeyEvent(NX_KEYTYPE_PLAY, true, false, 0);
    QVERIFY(wrongSubtype);
    const auto releaseWrongSubtype = qScopeGuard([&] { CFRelease(wrongSubtype); });
    QVERIFY(!isMediaKeyEvent(wrongSubtype));
  }

private:
  Log m_log;
};

QTEST_GUILESS_MAIN(OSXMediaKeySupportTests)
#include "OSXMediaKeySupportTests.moc"
