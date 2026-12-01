/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Chris Rizzitello <https://github.com/Tupig/Tupig_synergy/issues>
 * SPDX-FileCopyrightText: (C) 2016 Symless Ltd.
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */
#include "KeyMapTests.h"

#include "KeyMap.h"
#include "KeyMapDetail.h"

#include <algorithm>

using namespace synergy;
using KeyItemList = KeyMap::KeyItemList;
using KeyEntryList = std::vector<KeyItemList>;

void KeyMapTests::findBestKey_requiredDown_matchExactFirstItem()
{
  KeyEntryList entryList;
  KeyItemList itemList;
  KeyMap::KeyItem item;
  item.m_required = KeyModifierShift;
  item.m_sensitive = KeyModifierShift;
  KeyModifierMask desiredState = KeyModifierShift;
  itemList.push_back(item);
  entryList.push_back(itemList);

  QCOMPARE(input::detail::findBestKeyIndex(entryList, desiredState), 0);
}

void KeyMapTests::findBestKey_requiredAndExtraSensitiveDown_matchExactFirstItem()
{
  KeyEntryList entryList;
  KeyItemList itemList;
  KeyMap::KeyItem item;
  item.m_required = KeyModifierShift;
  item.m_sensitive = KeyModifierShift | KeyModifierAlt;
  KeyModifierMask desiredState = KeyModifierShift;
  itemList.push_back(item);
  entryList.push_back(itemList);

  QCOMPARE(input::detail::findBestKeyIndex(entryList, desiredState), 0);
}

void KeyMapTests::findBestKey_requiredAndExtraSensitiveDown_matchExactSecondItem()
{
  KeyEntryList entryList;
  KeyItemList itemList1;
  KeyMap::KeyItem item1;
  item1.m_required = KeyModifierAlt;
  item1.m_sensitive = KeyModifierShift | KeyModifierAlt;
  KeyMap::KeyItemList itemList2;
  KeyMap::KeyItem item2;
  item2.m_required = KeyModifierShift;
  item2.m_sensitive = KeyModifierShift | KeyModifierAlt;
  KeyModifierMask desiredState = KeyModifierShift;
  itemList1.push_back(item1);
  itemList2.push_back(item2);
  entryList.push_back(itemList1);
  entryList.push_back(itemList2);
  QCOMPARE(input::detail::findBestKeyIndex(entryList, desiredState), 1);
}

void KeyMapTests::findBestKey_extraSensitiveDown_matchExactSecondItem()
{
  KeyEntryList entryList;
  KeyItemList itemList1;
  KeyMap::KeyItem item1;
  item1.m_required = 0;
  item1.m_sensitive = KeyModifierAlt;
  KeyMap::KeyItemList itemList2;
  KeyMap::KeyItem item2;
  item2.m_required = 0;
  item2.m_sensitive = KeyModifierShift;
  KeyModifierMask desiredState = KeyModifierAlt;
  itemList1.push_back(item1);
  itemList2.push_back(item2);
  entryList.push_back(itemList1);
  entryList.push_back(itemList2);

  QCOMPARE(input::detail::findBestKeyIndex(entryList, desiredState), 1);
}

void KeyMapTests::findBestKey_noRequiredDown_matchOneRequiredChangeItem()
{
  KeyEntryList entryList;
  KeyItemList itemList1;
  KeyMap::KeyItem item1;
  item1.m_required = KeyModifierShift | KeyModifierAlt;
  item1.m_sensitive = KeyModifierShift | KeyModifierAlt;
  KeyMap::KeyItemList itemList2;
  KeyMap::KeyItem item2;
  item2.m_required = KeyModifierShift;
  item2.m_sensitive = KeyModifierShift | KeyModifierAlt;
  KeyModifierMask desiredState = 0;
  itemList1.push_back(item1);
  itemList2.push_back(item2);
  entryList.push_back(itemList1);
  entryList.push_back(itemList2);

  QCOMPARE(input::detail::findBestKeyIndex(entryList, desiredState), 1);
}

void KeyMapTests::findBestKey_onlyOneRequiredDown_matchTwoRequiredChangesItem()
{
  KeyEntryList entryList;
  KeyItemList itemList1;
  KeyMap::KeyItem item1;
  item1.m_required = KeyModifierShift | KeyModifierAlt | KeyModifierControl;
  item1.m_sensitive = KeyModifierShift | KeyModifierAlt | KeyModifierControl;
  KeyItemList itemList2;
  KeyMap::KeyItem item2;
  item2.m_required = KeyModifierShift | KeyModifierAlt;
  item2.m_sensitive = KeyModifierShift | KeyModifierAlt | KeyModifierControl;
  KeyModifierMask desiredState = 0;
  itemList1.push_back(item1);
  itemList2.push_back(item2);
  entryList.push_back(itemList1);
  entryList.push_back(itemList2);

  QCOMPARE(input::detail::findBestKeyIndex(entryList, desiredState), 1);
}

void KeyMapTests::findBestKey_noRequiredDown_cannotMatch()
{
  KeyEntryList entryList;
  KeyItemList itemList;
  KeyMap::KeyItem item;
  item.m_required = 0xffffffff;
  item.m_sensitive = 0xffffffff;
  KeyModifierMask desiredState = 0;
  itemList.push_back(item);
  entryList.push_back(itemList);

  QCOMPARE(input::detail::findBestKeyIndex(entryList, desiredState), -1);
}

void KeyMapTests::isCommand()
{
  KeyMap keyMap;
  KeyModifierMask mask = KeyModifierShift;
  QVERIFY(!keyMap.isCommand(mask));

  mask = KeyModifierControl;
  QVERIFY(keyMap.isCommand(mask));

  mask = KeyModifierAlt;
  QVERIFY(keyMap.isCommand(mask));

  mask = KeyModifierAltGr;
  QVERIFY(keyMap.isCommand(mask));

  mask = KeyModifierMeta;
  QVERIFY(keyMap.isCommand(mask));

  mask = KeyModifierSuper;
  QVERIFY(keyMap.isCommand(mask));
}

void KeyMapTests::mapkey()
{
  KeyMap keyMap{};
  KeyMap::Keystroke stroke('A', true, false, 1);
  KeyMap::KeyItem keyItem;
  keyItem.m_button = 'A';
  keyItem.m_group = 1;
  keyItem.m_id = 'A';
  keyMap.addKeyEntry(keyItem);
  keyMap.finish();
  KeyMap::Keystrokes strokes{stroke};
  KeyMap::ModifierToKeys activeModifiers{};
  KeyModifierMask currentState{};
  KeyModifierMask desiredMask{};
  auto result = keyMap.mapKey(strokes, kKeySetModifiers, 1, activeModifiers, currentState, desiredMask, false, "en");
  QVERIFY(result != nullptr);
  desiredMask = KeyModifierControl;
  result = keyMap.mapKey(strokes, kKeySetModifiers, 1, activeModifiers, currentState, desiredMask, false, "en");
  QVERIFY(result == nullptr);
}

void KeyMapTests::groupCommandsProduceRelativeOffsets()
{
  KeyMap map;
  KeyMap::Keystrokes strokes;
  KeyMap::ModifierToKeys active;
  KeyModifierMask state = 0;
  for (const auto id : {kKeyNextGroup, kKeyPrevGroup}) {
    strokes.clear();
    QVERIFY(!map.mapKey(strokes, id, 0, active, state, 0, false, ""));
    QCOMPARE(strokes.size(), 1u);
    QCOMPARE(strokes.front().m_type, KeyMap::Keystroke::KeyType::Group);
    const auto &group = strokes.front().m_data.m_group;
    QCOMPARE(group.m_group, id == kKeyNextGroup ? 1 : -1);
    QVERIFY(!group.m_absolute);
    QVERIFY(!group.m_restore);
  }
  QVERIFY(active.empty());
  QCOMPARE(state, KeyModifierMask{});
}

void KeyMapTests::mapCommandKeyChecksModifiersAndUnknownKeys()
{
  KeyMap map;
  constexpr KeyButton control = 0x10;
  constexpr KeyButton letter = 0x20;
  map.addKeyEntry({});
  KeyMap::KeyItem modifier;
  modifier.m_id = kKeyControl_L;
  modifier.m_button = control;
  modifier.m_generates = KeyModifierControl;
  map.addKeyEntry(modifier);
  KeyMap::KeyItem key;
  key.m_id = 'c';
  key.m_button = letter;
  map.addKeyEntry(key);
  map.finish();

  std::vector<KeyID> ids;
  map.foreachKey(
      [](KeyID id, int32_t, KeyMap::KeyItem &, void *out) { static_cast<std::vector<KeyID> *>(out)->push_back(id); },
      &ids
  );
  std::ranges::sort(ids);
  QCOMPARE(ids, (std::vector<KeyID>{'c', kKeyControl_L}));

  KeyMap::Keystrokes strokes;
  KeyMap::ModifierToKeys active;
  KeyModifierMask state = 0;
  const auto *mapped = map.mapKey(strokes, 'c', 0, active, state, KeyModifierControl, false, "");
  QVERIFY(mapped);
  QCOMPARE(mapped->m_button, letter);
  const auto buttonPress = [&](KeyButton button) {
    return std::ranges::find_if(strokes, [button](const auto &stroke) {
      return stroke.m_type == KeyMap::Keystroke::KeyType::Button && stroke.m_data.m_button.m_press &&
             stroke.m_data.m_button.m_button == button;
    });
  };
  const auto controlPress = buttonPress(control);
  const auto letterPress = buttonPress(letter);
  QVERIFY(letterPress != strokes.end() && controlPress < letterPress);

  strokes.clear();
  QVERIFY(!map.mapKey(strokes, 'z', 0, active, state, KeyModifierControl, false, ""));
  QVERIFY(strokes.empty());
}

void KeyMapTests::setAndClearModifiersCheckMissingKeys()
{
  KeyMap map;
  constexpr KeyButton control = 0x10;
  KeyMap::KeyItem modifier;
  modifier.m_id = kKeyControl_L;
  modifier.m_button = control;
  modifier.m_generates = KeyModifierControl;
  map.addKeyEntry(modifier);
  map.finish();

  KeyMap::Keystrokes strokes;
  KeyMap::ModifierToKeys active;
  KeyModifierMask state = 0;
  QVERIFY(map.mapKey(strokes, kKeySetModifiers, 0, active, state, KeyModifierControl, false, ""));
  QCOMPARE(state, static_cast<KeyModifierMask>(KeyModifierControl));
  strokes.clear();
  QVERIFY(map.mapKey(strokes, kKeyClearModifiers, 0, active, state, KeyModifierControl, false, ""));
  QCOMPARE(state, KeyModifierMask{});
  QCOMPARE(strokes.size(), 1u);
  QCOMPARE(strokes.front().m_type, KeyMap::Keystroke::KeyType::Button);
  QCOMPARE(strokes.front().m_data.m_button.m_button, control);
  QVERIFY(!strokes.front().m_data.m_button.m_press);
  strokes.clear();
  QVERIFY(!map.mapKey(strokes, kKeySetModifiers, 0, active, state, KeyModifierAlt, false, ""));
  QVERIFY(strokes.empty());
  QCOMPARE(state, KeyModifierMask{});
}

void KeyMapTests::mapKey_plainKey_mapsToItsButton()
{
  KeyMap keyMap;
  KeyMap::KeyItem item;
  item.m_id = 'a';
  item.m_group = 0;
  item.m_button = 0x20;
  keyMap.addKeyEntry(item);
  keyMap.finish();

  KeyMap::Keystrokes strokes;
  KeyMap::ModifierToKeys activeModifiers;
  KeyModifierMask currentState = 0;
  const auto *mapped = keyMap.mapKey(strokes, 'a', 0, activeModifiers, currentState, 0, false, "");

  QVERIFY(mapped != nullptr);
  QCOMPARE(mapped->m_button, static_cast<KeyButton>(0x20));
  QVERIFY(!strokes.empty());
}

void KeyMapTests::mapKey_selectsValidLanguageGroup_data()
{
  QTest::addColumn<std::string>("language");
  QTest::addColumn<int>("activeGroup");
  QTest::addColumn<int>("expectedGroup");
  QTest::newRow("valid-language") << std::string("en") << 0 << 1;
  QTest::newRow("empty-language") << std::string() << 1 << 1;
  QTest::newRow("stale-layout-list") << std::string("zh") << 1 << 1;
  QTest::newRow("unknown-language") << std::string("ja") << 1 << 1;
}

void KeyMapTests::mapKey_selectsValidLanguageGroup()
{
  QFETCH(std::string, language);
  QFETCH(int, activeGroup);
  QFETCH(int, expectedGroup);

  KeyMap keyMap;
  KeyMap::KeyItem item;
  item.m_id = 'a';
  item.m_group = 0;
  item.m_button = 0x20;
  keyMap.addKeyEntry(item);
  item.m_group = 1;
  item.m_button = 0x21;
  keyMap.addKeyEntry(item);
  keyMap.setLanguageData({"", "en", "zh"});
  keyMap.finish();

  KeyMap::Keystrokes strokes;
  KeyMap::ModifierToKeys modifiers;
  KeyModifierMask state = 0;
  const auto *mapped = keyMap.mapKey(strokes, 'a', activeGroup, modifiers, state, 0, false, language);
  QVERIFY(mapped);
  QCOMPARE(mapped->m_group, expectedGroup);
  QCOMPARE(mapped->m_button, static_cast<KeyButton>(0x20 + expectedGroup));
}

void KeyMapTests::mapKey_unknownKey_returnsNull()
{
  KeyMap keyMap;
  keyMap.finish();

  KeyMap::Keystrokes strokes;
  KeyMap::ModifierToKeys activeModifiers;
  KeyModifierMask currentState = 0;
  const auto *mapped = keyMap.mapKey(strokes, 'z', 0, activeModifiers, currentState, 0, false, "");

  QVERIFY(mapped == nullptr);
  QVERIFY(strokes.empty());
}

void KeyMapTests::mapKey_requiredModifier_synthesizesModifierPress()
{
  KeyMap keyMap;

  KeyMap::KeyItem shift;
  shift.m_id = kKeyShift_L;
  shift.m_group = 0;
  shift.m_button = 0x10;
  shift.m_generates = KeyModifierShift;
  keyMap.addKeyEntry(shift);

  KeyMap::KeyItem letter;
  letter.m_id = 'a';
  letter.m_group = 0;
  letter.m_button = 0x20;
  letter.m_required = KeyModifierShift;
  letter.m_sensitive = KeyModifierShift;
  keyMap.addKeyEntry(letter);
  keyMap.finish();

  KeyMap::Keystrokes strokes;
  KeyMap::ModifierToKeys activeModifiers;
  KeyModifierMask currentState = 0;
  const auto *mapped = keyMap.mapKey(strokes, 'a', 0, activeModifiers, currentState, KeyModifierShift, false, "");

  QVERIFY(mapped != nullptr);
  QCOMPARE(mapped->m_button, static_cast<KeyButton>(0x20));

  // the end-to-end path must press the shift key before the letter
  bool shiftPressed = false;
  bool letterPressed = false;
  for (const auto &stroke : strokes) {
    if (stroke.m_type != KeyMap::Keystroke::KeyType::Button) {
      continue;
    }
    if (stroke.m_data.m_button.m_button == 0x10 && stroke.m_data.m_button.m_press) {
      shiftPressed = true;
    }
    if (stroke.m_data.m_button.m_button == 0x20 && stroke.m_data.m_button.m_press) {
      letterPressed = true;
    }
  }
  QVERIFY(shiftPressed);
  QVERIFY(letterPressed);
}

void KeyMapTests::mapKey_composesButtonsInOrder()
{
  KeyMap keyMap;
  KeyMap::KeyItem item;
  item.m_id = 'a';
  item.m_button = 0x20;
  keyMap.addKeyEntry(item);
  item.m_id = 'b';
  item.m_button = 0x21;
  keyMap.addKeyEntry(item);
  keyMap.finish();

  const KeyID unavailable[] = {'z', 'b'};
  QVERIFY(!keyMap.addKeyCombinationEntry('c', 0, unavailable, 2));
  const KeyID sequence[] = {'a', 'b'};
  QVERIFY(keyMap.addKeyCombinationEntry('c', 0, sequence, 2));
  QVERIFY(!keyMap.addKeyCombinationEntry('c', 0, sequence, 2));

  KeyMap::Keystrokes strokes;
  KeyMap::ModifierToKeys modifiers;
  KeyModifierMask state = 0;
  const auto *mapped = keyMap.mapKey(strokes, 'c', 0, modifiers, state, 0, false, "");
  QVERIFY(mapped);
  QCOMPARE(mapped->m_button, static_cast<KeyButton>(0x21));

  std::vector<KeyButton> presses;
  for (const auto &stroke : strokes) {
    if (stroke.m_type == KeyMap::Keystroke::KeyType::Button && stroke.m_data.m_button.m_press)
      presses.push_back(stroke.m_data.m_button.m_button);
  }
  const std::vector<KeyButton> expected{0x20, 0x21};
  QCOMPARE(presses, expected);
}

void KeyMapTests::addKeyCombination_rejectsEmptySequence()
{
  KeyMap keyMap;
  KeyMap::KeyItem item;
  item.m_id = 'a';
  item.m_button = 0x20;
  keyMap.addKeyEntry(item);
  keyMap.finish();

  QVERIFY(!keyMap.addKeyCombinationEntry('c', 0, nullptr, 0));
  const KeyID sequence[] = {'a'};
  QVERIFY(keyMap.addKeyCombinationEntry('c', 0, sequence, 1));
}

void KeyMapTests::addKeyAlias_preservesExistingMappingAndUsesSource()
{
  KeyMap keyMap;
  KeyMap::KeyItem item;
  item.m_id = 'a';
  item.m_button = 0x20;
  keyMap.addKeyEntry(item);
  item.m_id = 'b';
  item.m_button = 0x21;
  keyMap.addKeyEntry(item);
  keyMap.finish();

  keyMap.addKeyAliasEntry('b', 0, 0, 0, 'a', 0, 0);
  keyMap.addKeyAliasEntry('c', 0, 0, 0, 'a', 0, 0);
  keyMap.addKeyAliasEntry('d', 0, 0, 0, 'z', 0, 0);

  const auto *existing = keyMap.findCompatibleKey('b', 0, 0, 0);
  const auto *alias = keyMap.findCompatibleKey('c', 0, 0, 0);
  QVERIFY(existing && existing->size() == 1);
  QVERIFY(alias && alias->size() == 1);
  QCOMPARE(existing->front().m_button, static_cast<KeyButton>(0x21));
  QCOMPARE(alias->front().m_button, static_cast<KeyButton>(0x20));
  QVERIFY(!keyMap.findCompatibleKey('d', 0, 0, 0));
}

void KeyMapTests::halfDuplexButtonsAndModifiersAreIndependent()
{
  KeyMap keyMap;
  keyMap.addHalfDuplexButton(0x20);
  keyMap.addHalfDuplexModifier(kKeyCapsLock);

  QVERIFY(keyMap.isHalfDuplex('a', 0x20));
  QVERIFY(keyMap.isHalfDuplex(kKeyCapsLock, 0x21));
  QVERIFY(!keyMap.isHalfDuplex('a', 0x21));
  keyMap.clearHalfDuplexModifiers();
  QVERIFY(keyMap.isHalfDuplex('a', 0x20));
  QVERIFY(!keyMap.isHalfDuplex(kKeyCapsLock, 0x21));
}

void KeyMapTests::parseModifiers_plusKey_keepsPlusAsKey()
{
  std::string keystroke = "Control+Shift++";
  KeyModifierMask mask = 0;

  QVERIFY(KeyMap::parseModifiers(keystroke, mask));
  QCOMPARE(mask, static_cast<KeyModifierMask>(KeyModifierControl | KeyModifierShift));
  QCOMPARE(keystroke, std::string("+"));
}

void KeyMapTests::parseKey_plusSymbol_parsesAsAsciiKey()
{
  KeyID key = kKeyNone;

  QVERIFY(KeyMap::parseKey("+", key));
  QCOMPARE(key, static_cast<KeyID>('+'));
}

QTEST_MAIN(KeyMapTests)
