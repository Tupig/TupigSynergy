/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "../app/MockEventQueue.h"
#include "OSXAutoTypes.h"
#include "OSXKeyState.h"
#include "OSXUchrKeyResource.h"
#include "base/Log.h"

#include <QTest>
#include <cstddef>
#include <type_traits>

namespace {
class ModifierEventQueue final : public MockEventQueue
{
public:
  void addEvent(Event &&event) override
  {
    const auto *key = static_cast<const IKeyState::KeyInfo *>(event.getData());
    if (key != nullptr) {
      events.push_back({event.getType(), event.getTarget(), *key});
    }
    Event::deleteData(event);
  }

  struct RecordedEvent
  {
    EventTypes type;
    void *target;
    IKeyState::KeyInfo key;
  };
  std::vector<RecordedEvent> events;
};
} // namespace

class OSXKeyResourceTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void missingLayoutIsInvalid()
  {
    const OSXUchrKeyResource resource(nullptr, 0);
    QVERIFY(!resource.isValid());
  }

  void parsesInMemoryKeyboardLayout()
  {
    struct Layout
    {
      UCKeyboardLayout header;
      UCKeyModifiersToTableNum modifiers;
      UCKeyToCharTableIndex table;
      UCKeyOutput outputs[3];
      UCKeySequenceDataIndex sequenceIndex;
      UInt16 sequenceEnd;
      UniChar sequence[2];
    };
    constexpr auto sequenceOffset = offsetof(Layout, sequenceIndex);
    constexpr auto sequenceStart = offsetof(Layout, sequence) - sequenceOffset;
    static_assert(
        offsetof(Layout, sequenceEnd) ==
        sequenceOffset + offsetof(UCKeySequenceDataIndex, charSequenceOffsets) + sizeof(UInt16)
    );

    Layout layout{};
    layout.header.keyLayoutHeaderFormat = kUCKeyLayoutHeaderFormat;
    layout.header.keyLayoutDataVersion = 0x0100;
    layout.header.keyboardTypeCount = 1;
    auto &type = layout.header.keyboardTypeList[0];
    type.keyModifiersToTableNumOffset = offsetof(Layout, modifiers);
    type.keyToCharTableIndexOffset = offsetof(Layout, table);
    type.keySequenceDataIndexOffset = sequenceOffset;
    layout.modifiers.keyModifiersToTableNumFormat = kUCKeyModifiersToTableNumFormat;
    layout.modifiers.modifiersCount = 1;
    layout.table.keyToCharTableIndexFormat = kUCKeyToCharTableIndexFormat;
    layout.table.keyToCharTableSize = 3;
    layout.table.keyToCharTableCount = 1;
    layout.table.keyToCharTableOffsets[0] = offsetof(Layout, outputs);
    layout.outputs[0] = 'a';
    layout.outputs[1] = kUCKeyOutputSequenceIndexMask;
    layout.outputs[2] = kUCKeyOutputStateIndexMask;
    layout.sequenceIndex.keySequenceDataIndexFormat = kUCKeySequenceDataIndexFormat;
    layout.sequenceIndex.charSequenceCount = 1;
    layout.sequenceIndex.charSequenceOffsets[0] = sequenceStart;
    layout.sequenceEnd = sequenceStart + sizeof(layout.sequence);
    layout.sequence[0] = 'b';
    layout.sequence[1] = 'c';

    constexpr uint32_t unknownKeyboard = 100;
    {
      const OSXUchrKeyResource resource(&layout.header, unknownKeyboard);
      QVERIFY(resource.isValid());
      const auto base = resource.getTableForModifier(0);
      QCOMPARE(resource.getKey(base, 0), KeyID('a'));
      QCOMPARE(resource.getKey(base, 1), kKeyNone);
      QCOMPARE(resource.getKey(base, 2), kKeyNone);
    }

    type.keyboardTypeFirst = type.keyboardTypeLast = 1;
    const OSXUchrKeyResource resource(&layout.header, unknownKeyboard);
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

  void legacyByteWithoutNativeEncodingIsDiscarded()
  {
    const AutoTISInputSourceRef source(TISCopyCurrentKeyboardInputSource(), CFRelease);
    const auto languages =
        source ? static_cast<CFArrayRef>(TISGetInputSourceProperty(source.get(), kTISPropertyInputSourceLanguages))
               : nullptr;
    if (languages && CFArrayGetCount(languages) != 0) {
      const auto primary = static_cast<CFStringRef>(CFArrayGetValueAtIndex(languages, 0));
      if (CFStringConvertIANACharSetNameToEncoding(primary) != kCFStringEncodingInvalidId)
        QSKIP("The active input source names a supported IANA encoding");
    }

    // The byte alone cannot identify a Unicode key without a source encoding.
    QCOMPARE(IOSXKeyResource::getKeyID(0xd6), kKeyNone);
  }

  void buildsMapFromEnabledLayouts()
  {
    synergy::KeyMap map;
    MockEventQueue events;
    OSXKeyState state(&events, map, {}, false);
    // Reads enabled layouts and builds the local map. No layout is selected.
    state.updateKeyMap();
    const auto *items = map.findCompatibleKey(kKeyF1, 0, 0, 0);
    QVERIFY(items && !items->empty());
    QCOMPARE(items->front().m_button, static_cast<KeyButton>(kVK_F1 + 1));
    QVERIFY(map.isHalfDuplex(kKeyCapsLock, static_cast<KeyButton>(kVK_CapsLock + 1)));
  }

  void convertsNativeModifierMasks_data()
  {
    QTest::addColumn<uint32_t>("flags");
    QTest::addColumn<int>("synergyMask");
    QTest::addColumn<int>("carbonMask");
    constexpr int carbonNumericPad = 1 << 16;
    QTest::newRow("none") << 0u << 0 << 0;
    QTest::newRow("shift") << uint32_t(kCGEventFlagMaskShift) << int(KeyModifierShift) << int(shiftKey);
    QTest::newRow("control") << uint32_t(kCGEventFlagMaskControl) << int(KeyModifierControl) << int(controlKey);
    QTest::newRow("option") << uint32_t(kCGEventFlagMaskAlternate) << int(KeyModifierAlt) << int(optionKey);
    QTest::newRow("command") << uint32_t(kCGEventFlagMaskCommand) << int(KeyModifierSuper) << int(cmdKey);
    QTest::newRow("caps-lock") << uint32_t(kCGEventFlagMaskAlphaShift) << int(KeyModifierCapsLock) << int(alphaLock);
    QTest::newRow("number-pad") << uint32_t(kCGEventFlagMaskNumericPad) << int(KeyModifierNumLock) << carbonNumericPad;
    QTest::newRow("multiple") << uint32_t(kCGEventFlagMaskShift | kCGEventFlagMaskCommand | kCGEventFlagMaskNumericPad)
                              << int(KeyModifierShift | KeyModifierSuper | KeyModifierNumLock)
                              << (shiftKey | cmdKey | carbonNumericPad);
    QTest::newRow("unmapped-function-flag") << uint32_t(kCGEventFlagMaskSecondaryFn) << 0 << 0;
  }

  void convertsNativeModifierMasks()
  {
    QFETCH(uint32_t, flags);
    QFETCH(int, synergyMask);
    QFETCH(int, carbonMask);
    MockEventQueue events;
    const OSXKeyState state(&events, {}, false);
    QCOMPARE(state.mapModifiersFromOSX(flags), KeyModifierMask(synergyMask));
    QCOMPARE(state.mapModifiersToCarbon(flags), KeyModifierMask(carbonMask));
  }

  void mapsShortcutWithoutRegisteringIt()
  {
    MockEventQueue events;
    OSXKeyState state(&events, {}, false);
    state.updateKeyMap();
    uint32_t virtualKey = 0;
    uint32_t modifiers = 0;
    const auto mask = KeyModifierShift | KeyModifierControl | KeyModifierCapsLock | KeyModifierNumLock;
    QVERIFY(state.mapSynergyHotKeyToMac(kKeyF1, mask, virtualKey, modifiers));
    QCOMPARE(virtualKey, uint32_t(kVK_F1));
    QCOMPARE(modifiers, uint32_t(shiftKey | controlKey | alphaLock | (1u << 16)));

    QVERIFY(!state.mapSynergyHotKeyToMac(KeyID(0x1fffff), 0, virtualKey, modifiers));
    QCOMPARE(virtualKey, uint32_t(kVK_F1));
    QCOMPARE(modifiers, uint32_t(shiftKey | controlKey | alphaLock | (1u << 16)));
  }

  void mapsFunctionKeyEventWithoutPosting()
  {
    MockEventQueue events;
    OSXKeyState state(&events, {}, false);
    using EventPtr = std::unique_ptr<std::remove_pointer_t<CGEventRef>, CFDeallocator>;
    const EventPtr down(CGEventCreateKeyboardEvent(nullptr, kVK_F1, true), CFRelease);
    const EventPtr up(CGEventCreateKeyboardEvent(nullptr, kVK_F1, false), CFRelease);
    QVERIFY(down);
    QVERIFY(up);

    OSXKeyState::KeyIDs keys;
    KeyModifierMask modifiers = KeyModifierAltGr;
    QCOMPARE(state.mapKeyFromEvent(keys, &modifiers, down.get()), static_cast<KeyButton>(kVK_F1 + 1));
    QCOMPARE(keys, OSXKeyState::KeyIDs{kKeyF1});
    QCOMPARE(modifiers & KeyModifierAltGr, 0);
    QCOMPARE(state.mapKeyFromEvent(keys, nullptr, up.get()), static_cast<KeyButton>(kVK_F1 + 1));
    QCOMPARE(keys, OSXKeyState::KeyIDs{kKeyNone});
  }

  void changesModifierStateInTheLocalEventQueue_data()
  {
    QTest::addColumn<int>("mask");
    QTest::addColumn<KeyID>("key");
    QTest::addColumn<KeyButton>("button");
    QTest::newRow("shift") << int(KeyModifierShift) << kKeyShift_L << KeyButton(kVK_Shift + 1);
    QTest::newRow("control") << int(KeyModifierControl) << kKeyControl_L << KeyButton(kVK_Control + 1);
    QTest::newRow("option") << int(KeyModifierAlt) << kKeyAlt_L << KeyButton(kVK_Option + 1);
    QTest::newRow("command") << int(KeyModifierSuper) << kKeySuper_L << KeyButton(kVK_Command + 1);
    QTest::newRow("caps-lock") << int(KeyModifierCapsLock) << kKeyCapsLock << KeyButton(kVK_CapsLock + 1);
    QTest::newRow("number-pad") << int(KeyModifierNumLock) << kKeyNumLock << KeyButton(kVK_ANSI_KeypadClear + 1);
  }

  void changesModifierStateInTheLocalEventQueue()
  {
    QFETCH(int, mask);
    QFETCH(KeyID, key);
    QFETCH(KeyButton, button);
    ModifierEventQueue queue;
    OSXKeyState state(&queue, {}, false);
    int target = 0;

    state.handleModifierKeys(&target, 0, mask);
    QVERIFY(state.isKeyDown(button));
    QCOMPARE(state.getActiveModifiers(), KeyModifierMask(mask));
    state.handleModifierKeys(&target, mask, mask);
    QCOMPARE(queue.events.size(), size_t(1));

    state.handleModifierKeys(&target, mask, 0);
    QVERIFY(!state.isKeyDown(button));
    QCOMPARE(state.getActiveModifiers(), KeyModifierMask(0));
    QCOMPARE(queue.events.size(), size_t(2));

    QCOMPARE(queue.events.front().type, EventTypes::KeyStateKeyDown);
    QCOMPARE(queue.events.front().key.m_mask, KeyModifierMask(mask));
    QCOMPARE(queue.events.back().type, EventTypes::KeyStateKeyUp);
    QCOMPARE(queue.events.back().key.m_mask, KeyModifierMask(0));
    for (const auto &event : queue.events) {
      QCOMPARE(event.target, static_cast<void *>(&target));
      QCOMPARE(event.key.m_key, key);
      QCOMPARE(event.key.m_button, button);
      QCOMPARE(event.key.m_count, 1);
    }
  }

private:
  Log m_log;
};

QTEST_GUILESS_MAIN(OSXKeyResourceTests)
#include "OSXKeyResourceTests.moc"
