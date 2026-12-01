/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "MSWindowsKeyState.h"
#include "arch/Arch.h"
#include "base/EventQueue.h"
#include "base/Log.h"

#include <QTest>

class MSWindowsKeyStateTests : public QObject
{
  Q_OBJECT
private Q_SLOTS:
  void initTestCase()
  {
    m_arch.init();
  }

  void repeatTracksPressReleaseSequence()
  {
    EventQueue events;
    synergy::KeyMap map;
    MSWindowsKeyState state(nullptr, nullptr, &events, map, {"en"}, false);
    QVERIFY(!state.testAutoRepeat(true, false, 30));
    QVERIFY(state.testAutoRepeat(true, false, 30));
    QVERIFY(!state.testAutoRepeat(true, false, 31));
    QVERIFY(!state.testAutoRepeat(false, false, 31));
    QVERIFY(!state.testAutoRepeat(true, false, 31));
    QVERIFY(state.testAutoRepeat(true, true, 32));
    state.disable();
    QVERIFY(!state.testAutoRepeat(true, false, 32));
  }

  void readsLayoutLanguage_data()
  {
    QTest::addColumn<quint32>("layout");
    QTest::addColumn<std::string>("expected");
    QTest::newRow("english") << quint32(0x0409) << std::string("en");
    QTest::newRow("simplified-chinese-ime") << quint32(0xe0010804) << std::string("zh");
    QTest::newRow("japanese-ime") << quint32(0xe0010411) << std::string("ja");
    QTest::newRow("no-layout") << quint32(0) << std::string();
    QTest::newRow("invalid-language-id") << quint32(0xffff) << std::string();
  }

  void readsLayoutLanguage()
  {
    QFETCH(quint32, layout);
    QFETCH(std::string, expected);
    const auto handle = reinterpret_cast<HKL>(static_cast<ULONG_PTR>(layout));
    QCOMPARE(MSWindowsKeyState::languageForLayout(handle), expected);
  }

  void savedModifiersMergeOnlyChangedBits()
  {
    EventQueue events;
    synergy::KeyMap map;
    MSWindowsKeyState state(nullptr, nullptr, &events, map, {"en"}, false);
    state.onKey(30, true, KeyModifierShift | KeyModifierControl);
    state.saveModifiers();
    QCOMPARE(state.getSavedModifiers(), KeyModifierMask(KeyModifierShift | KeyModifierControl));
    state.useSavedModifiers(true);
    state.setSavedModifiers(KeyModifierControl | KeyModifierAlt);
    // A newly observed modifier must survive restoring the saved state.
    state.onKey(31, true, KeyModifierShift | KeyModifierControl | KeyModifierSuper);
    state.useSavedModifiers(false);
    QCOMPARE(state.getActiveModifiers(), KeyModifierMask(KeyModifierControl | KeyModifierAlt | KeyModifierSuper));
    state.useSavedModifiers(false);
    QCOMPARE(state.getActiveModifiers(), KeyModifierMask(KeyModifierControl | KeyModifierAlt | KeyModifierSuper));
  }

  void mapsCapturedKeyEvents_data()
  {
    QTest::addColumn<quint32>("layout");
    QTest::addColumn<quint32>("virtualKey");
    QTest::addColumn<quint32>("character");
    QTest::addColumn<quint32>("scanCode");
    QTest::addColumn<quint32>("activeModifiers");
    QTest::addColumn<bool>("physicalControlAlt");
    QTest::addColumn<quint32>("expectedKey");
    QTest::addColumn<quint32>("expectedModifiers");

    constexpr quint32 english = 0x0409;
    constexpr quint32 japanese = 0x0411;
    constexpr quint32 korean = 0x0412;
    constexpr quint32 shift = KeyModifierShift;
    constexpr quint32 control = KeyModifierControl;
    constexpr quint32 controlAlt = KeyModifierControl | KeyModifierAlt;
    constexpr quint32 modified = shift | controlAlt;

    QTest::newRow("unicode-fallback") << english << quint32('A') << quint32(0x4e2d) << quint32(0x1e) << shift << false
                                      << quint32(0x4e2d) << shift;
    QTest::newRow("no-character") << english << quint32(VK_SPACE) << quint32(0) << quint32(0x39) << quint32(0) << false
                                  << quint32(kKeyNone) << quint32(0);
    QTest::newRow("altgr-character") << english << quint32('E') << quint32(0x20ac) << quint32(0x12) << modified << false
                                     << quint32(0x20ac) << shift;
    QTest::newRow("physical-control-alt")
        << english << quint32('E') << quint32(0x65) << quint32(0x12) << modified << true << quint32(0x65) << modified;
    QTest::newRow("left-control") << english << quint32(VK_CONTROL) << quint32(0) << quint32(0x1d) << control << false
                                  << quint32(kKeyControl_L) << control;
    QTest::newRow("right-control") << english << quint32(VK_CONTROL) << quint32(0) << quint32(0x11d) << control << false
                                   << quint32(kKeyControl_R) << control;
    QTest::newRow("enter") << english << quint32(VK_RETURN) << quint32(0x0d) << quint32(0x1c) << quint32(0) << false
                           << quint32(kKeyReturn) << quint32(0);
    QTest::newRow("keypad-enter") << english << quint32(VK_RETURN) << quint32(0x0d) << quint32(0x11c) << quint32(0)
                                  << false << quint32(kKeyKP_Enter) << quint32(0);
    QTest::newRow("japanese-kana") << japanese << quint32(VK_KANA) << quint32(0) << quint32(0) << shift << false
                                   << quint32(kKeyKana) << shift;
    QTest::newRow("japanese-kanji") << japanese << quint32(VK_KANJI) << quint32(0) << quint32(0) << shift << false
                                    << quint32(kKeyKanzi) << shift;
    QTest::newRow("korean-hangul") << korean << quint32(VK_HANGUL) << quint32(0) << quint32(0)
                                   << quint32(shift | control) << false << quint32(kKeyHangul) << control;
    QTest::newRow("korean-hanja") << korean << quint32(VK_HANJA) << quint32(0) << quint32(0) << shift << false
                                  << quint32(kKeyHanja) << shift;
  }

  void mapsCapturedKeyEvents()
  {
    QFETCH(quint32, layout);
    QFETCH(quint32, virtualKey);
    QFETCH(quint32, character);
    QFETCH(quint32, scanCode);
    QFETCH(quint32, activeModifiers);
    QFETCH(bool, physicalControlAlt);
    QFETCH(quint32, expectedKey);
    QFETCH(quint32, expectedModifiers);

    const auto systemLayout = GetKeyboardLayout(0);
    EventQueue events;
    synergy::KeyMap map;
    MSWindowsKeyState state(nullptr, nullptr, &events, map, {"en"}, false);
    state.setKeyLayout(reinterpret_cast<HKL>(static_cast<ULONG_PTR>(layout)));
    state.onKey(30, true, static_cast<KeyModifierMask>(activeModifiers));

    // Match the captured event encoding: character, virtual key, and physical Ctrl+Alt flag.
    const auto captured = MAKEWPARAM(static_cast<WORD>(character), MAKEWORD(virtualKey, physicalControlAlt ? 1 : 0));
    const auto info = static_cast<LPARAM>(scanCode) << 16;
    KeyModifierMask modifiers = 0;
    QCOMPARE(state.mapKeyFromEvent(captured, info, &modifiers), static_cast<KeyID>(expectedKey));
    QCOMPARE(modifiers, static_cast<KeyModifierMask>(expectedModifiers));
    QCOMPARE(state.mapKeyFromEvent(captured, info, nullptr), static_cast<KeyID>(expectedKey));
    QCOMPARE(GetKeyboardLayout(0), systemLayout);
  }

private:
  Arch m_arch;
  Log m_log;
};

QTEST_GUILESS_MAIN(MSWindowsKeyStateTests)
#include "MSWindowsKeyStateTests.moc"
